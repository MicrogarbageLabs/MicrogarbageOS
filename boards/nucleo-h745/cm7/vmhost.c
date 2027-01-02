/* ============================================================
 *  vmhost.c — see vmhost.h. A slimmed copy of examples/05_shell's
 *  host.c bring-up, with static memory and no OS underneath.
 *  Public domain (CC0). No warranty.
 * ============================================================ */
#include "vmhost.h"
#include "board.h"
#include "h745.h"
#include "guests.h"
#include "lcdlink.h"
#include "screen.h"
#include "vm_console.h"
#include "storage/trashfs.h"
#include "vm/host_platform.h"
#include "vm/vm_host_fs.h"
#include "vm/vm_host_platform.h"
#include "vm/vm_host_stdio.h"
#include "vm/vm_host_transport.h"
#include "vm/vm_host_tui.h"
#include "vm/vm_jit.h"
#include "vm/vm_system.h"
#include "vm/presched.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* The VMs' memory, in AXI SRAM (.axibss, h745_cm7.ld): DTCM is too small. */
enum {
    MAX_VMS       = 2 * PORT_COUNT,          /* a shell on each port, and a program each runs */
    COPIED_VMS    = 1,                     /* the rest run in flash; this one's from /td0 */
    SPAWN_DATA_KB = 16,                    /* each VM's data, heap and stack */
    SHARED_BYTES  = 16 * 1024,             /* what the slabs take for these two: */
    LOCAL_BYTES   = 212 * 1024,            /* vm_system_local_required_xip(10, 16, 1), rounded up */
};
#define AXI __attribute__((section(".axibss"), aligned(8)))
static uint8_t  g_shared[SHARED_BYTES] AXI;
static uint8_t  g_local[LOCAL_BYTES] AXI;
static VmSystem g_sys AXI;
static bool     g_ready;

/* The ports: what the first guest on each is, and the console it was given. */
static struct { bool busy; uint16_t vm; VmHostTransport *t, *other; } g_port[PORT_COUNT];

#define D2 __attribute__((section(".d2bss"), aligned(8)))
/* The tasks' stacks: the main loop's, in DTCM, and in D2's SRAM one for each VM
 * and one more, since a VM that has ended may still be on its way out. */
enum { MAIN_STACK = 8 * 1024, VM_STACK = 6 * 1024, VM_PRIORITY = PRESCHED_PRIO_LEVELS / 2 };
static uint64_t g_main_stack[MAIN_STACK / 8];
static uint64_t g_vm_stacks[MAX_VMS + 1][VM_STACK / 8] D2;
static int      g_main_task = -1;

/* ---- The disks: /td0, a trashfs RAM disk in D3's SRAM (.d3bss:
 * h745_cm7.ld), and /host, the programs in flash ---- */

enum { TD0_BYTES = 64 * 1024, HOST_FILES = 32 };
static uint8_t       g_td0[TD0_BYTES] __attribute__((section(".d3bss"), aligned(8)));
/* A full-screen program on each port: two copies of an 80x30 screen each. */
static VmTuiSession  g_screens[PORT_COUNT] D2;
static TrashfsVolume g_td0_vol;
static VmRomFile     g_host[HOST_FILES];

static bool put_file(TrashfsVolume *vol, const char *path, const void *data, uint32_t len) {
    TrashfsFile f;
    if (trashfs_open(vol, path, TRASHFS_O_CREAT | TRASHFS_O_TRUNC, &f) != TRASHFS_OK) return false;
    const uint8_t *p = data;
    uint32_t off = 0, w = 0;
    while (off < len && trashfs_write(&f, p + off, len - off, &w, 0) == TRASHFS_OK && w > 0) off += w;
    trashfs_close(&f);
    return off == len;
}

static const char k_readme[] =
    "Microgarbage OS on the Nucleo-H745ZI-Q.\n"
    "\n"
    "  /td0/    a RAM disk to write on (64 K): gone at reset\n"
    "  /host/   the programs built into the firmware, read-only: they\n"
    "           run where they are, in its flash\n"
    "\n"
    "Run one by name: cd /host, then snake.elf (or /host/snake.elf).\n"
    "Benchmarks: coremark.elf, linpack.elf (linpacks.elf: single\n"
    "precision), whetstone.elf; fputest.elf checks the FPU's bits.\n"
    "exit goes back to the board's command line; vm shell comes back.\n";

static const char *disks_init(void) {
    if (trashfs_format(g_td0, TD0_BYTES, 0, 0) != TRASHFS_OK ||
        trashfs_mount(&g_td0_vol, g_td0, TD0_BYTES) != TRASHFS_OK) return "/td0 didn't format";
    trashfs_mkdir(&g_td0_vol, "/home", 0);
    trashfs_mkdir(&g_td0_vol, "/tmp", 0);
    put_file(&g_td0_vol, "/readme.txt", k_readme, sizeof k_readme - 1);

    if (guest_app_count > HOST_FILES) return "/host has no room for all the programs";
    for (unsigned i = 0; i < guest_app_count; i++)
        g_host[i] = (VmRomFile){ guest_apps[i].name, guest_apps[i].start,
                                 (uint32_t)(guest_apps[i].end - guest_apps[i].start) };
    if (!vm_host_fs_mount_trashfs("td0", &g_td0_vol) ||
        !vm_host_fs_mount_rom("host", g_host, guest_app_count)) return "the disks didn't mount";
    return NULL;
}

/* ---- Bring-up ------------------------------------------------------- */

/* The translator's code (vm/vm_jit.h): the ITCM, the M7's zero-wait
 * instruction RAM at 0, which nothing else uses. Its first KB left out,
 * so a null pointer's call still lands nowhere useful. Two big programs at
 * once don't fit in it, and what doesn't is interpreted. So when that happens
 * it moves to the screen's memory in AXI SRAM, 128 KB of it,
 * while there's no screen: a little slower (CoreMark by a twentieth), for the
 * caches. It moves back when a program has ended. */
#define JIT_CODE      ((void *)0x00000400)
#define JIT_CODE_SIZE (64u * 1024u - 0x400u)
#define JIT_TOO_MANY  8u                   /* blocks that didn't fit, since it was last at home */
#define JIT_ROOM_MS   1000u                /* how often code that isn't used makes way */
static bool     g_code_away;
static uint32_t g_refused_then;            /* before it was last put somewhere */

static void code_in(void *mem, uint32_t bytes, bool away) {
    presched_hold();                       /* no VM is in the old code, or the new */
    vm_jit_set_code_buffer(mem, bytes);
    presched_release();
    g_code_away = away;
    g_refused_then = vm_jit_refused();
}

void vmhost_code_home(void) {
    if (g_code_away) code_in(JIT_CODE, JIT_CODE_SIZE, false);
}

static void place_code(void) {
    static uint32_t next;
    static unsigned loaded;
    unsigned now_loaded = 0;
    for (unsigned i = 0; i < VM_SCHED_MAX_VMS; i++) now_loaded += g_sys.vms[i] != NULL;
    if (now_loaded < loaded) vmhost_code_home();
    loaded = now_loaded;

    uint32_t bytes;
    void *spare = screen_spare(&bytes);
    if (!g_code_away && spare && vm_jit_refused() - g_refused_then >= JIT_TOO_MANY) code_in(spare, bytes, true);

    const uint32_t now = host_platform_monotonic_ms(NULL);
    if ((int32_t)(now - next) < 0) return;
    next = now + JIT_ROOM_MS;
    presched_hold();
    vm_jit_make_room();
    presched_release();
}

const char *vmhost_init(void) {
    RCC_AHB2ENR |= RCC_AHB2ENR_SRAM123;    /* D2's SRAM: off after reset */
    (void)RCC_AHB2ENR;
    vm_jit_set_code_buffer(JIT_CODE, JIT_CODE_SIZE);
    VmSystemConfig cfg = {
        .shared_storage      = g_shared,
        .shared_storage_size = sizeof g_shared,
        .local_storage       = g_local,
        .local_storage_size  = sizeof g_local,
        .max_vms             = MAX_VMS,
        .copied_vms          = COPIED_VMS,
        .spawn_data_kb       = SPAWN_DATA_KB,
        .tick_source         = host_platform_monotonic_ms,
        .ticks_per_second    = 1000,
    };
    if (!vm_system_init(&g_sys, &cfg)) {
        static char why[96];
        snprintf(why, sizeof why, "vm_system_init failed: the local slab needs %u bytes, has %u",
                 (unsigned)vm_system_local_required_xip(MAX_VMS, SPAWN_DATA_KB, COPIED_VMS), (unsigned)LOCAL_BYTES);
        return why;
    }

    presched_use_stacks(g_sys._pre.sched, g_vm_stacks, VM_STACK, MAX_VMS + 1);

    VmHostStdioConfig sio = { 0 };
    if (!vm_host_install_stdio_ex(&g_sys, &sio)) return "the console service didn't install";
    if (!vm_host_install_fs(&g_sys)) return "the file service didn't install";

    /* The PRNG's seed: the cycle counter, which differs at every boot
     * by however long USB took to come up. */
    DEMCR |= DEMCR_TRCENA;
    DWT_LAR = 0xC5ACCE55u;
    DWT_CTRL |= DWT_CTRL_CYCCNTENA;
    VmHostPlatformConfig pcfg = { 0 };
    pcfg.realtime_source = host_platform_realtime;
    pcfg.rand_seed = ((uint64_t)DWT_CYCCNT << 32) ^ host_platform_monotonic_ms(NULL) ^ 0x9E3779B97F4A7C15ull;
    if (!vm_host_install_platform(&g_sys, &pcfg)) return "the platform service didn't install";
    vm_host_tui_set_pool(g_screens, PORT_COUNT);
    if (!vm_host_install_tui(&g_sys)) return "the TUI service didn't install";

    const char *err = disks_init();
    if (err) return err;
    g_ready = true;
    return NULL;
}

static const char *load(PortId port, const Guest *g) {
    /* XIP: the code and constants run from flash, where the image is. */
    VmLoadVmResult r = vm_system_load_vm_stopped(&g_sys, g->start, (size_t)(g->end - g->start),
                                                 SPAWN_DATA_KB * 1024u, VM_BACKING_XIP, VM_BACKING_XIP);
    if (r.code == VM_SYS_ERR_FULL) return "no free VM slot";
    if (r.code == VM_SYS_ERR_NO_ARENA_SPACE) return "out of VM memory";
    if (r.code != VM_SYS_OK) return "the ELF didn't load";
    g_port[port].t = g_port[port].other ? g_port[port].other : vm_console(port);
    g_port[port].vm = (uint16_t)r.assigned_vm_id;
    g_port[port].busy = true;
    vm_host_set_transport_for_vm(g_port[port].vm, g_port[port].t);
    if (vm_system_start_vm(&g_sys, g_port[port].vm)) return NULL;
    g_port[port].busy = false;
    (void)vm_system_unload_vm(&g_sys, g_port[port].vm);
    return "no free task";
}

static const Guest *find(const char *name, const Guest *in, unsigned count) {
    size_t n = strlen(name);
    for (unsigned i = 0; i < count; i++)   /* "hello.elf": "hello" will do */
        if (!strcmp(name, in[i].name) || (!strncmp(name, in[i].name, n) && !strcmp(in[i].name + n, ".elf")))
            return &in[i];
    return NULL;
}

const char *vmhost_start(PortId port, const char *name) {
    if (!g_ready) return "the VM system isn't running";
    if (g_port[port].busy) return "a guest is running there already";
    char made_for_it[40];
    const Guest *g = NULL;
    if (port == PORT_SCREEN && lcdlink_text() && text_lcd_program(made_for_it, sizeof made_for_it, name) &&
        ((g = find(made_for_it, guest_drawers, guest_drawer_count)) ||
         (g = find(made_for_it, guest_apps, guest_app_count)))) return load(port, g);
    if (!strcmp(name, guest_os_shell.name)) return load(port, &guest_os_shell);
    g = find(name, guest_apps, guest_app_count);
    if (g) return load(port, g);
    g = find(name, guest_drawers, guest_drawer_count);
    if (!g) return "no such guest";
    return port == PORT_SCREEN && lcdlink_on() ? load(port, g)
         : "it draws on a screen: run it from mgLCD on the PC";
}

void vmhost_set_console(PortId port, VmHostTransport *t) { g_port[port].other = t; }

/* The port's first guest is only unloaded here, so its id stays its own; what
 * it runs is known by the console they share. */
void vmhost_stop(PortId port) {
    if (!g_port[port].busy) return;
    const VmCpu *first = g_sys.vms[g_port[port].vm];
    while (!first->halted) {               /* again and again: it may have been starting another */
        for (uint16_t i = 0; i < VM_SCHED_MAX_VMS; i++)
            if (g_sys.vms[i] && vm_host_get_transport_for_vm(i) == g_port[port].t) vm_pre_stop(&g_sys._pre, i, 0);
        board_pause();
    }
    (void)vm_system_unload_vm(&g_sys, g_port[port].vm);
    g_port[port].busy = false;
}

void vmhost_end(uint16_t vm) {
    const VmCpu *cpu = g_sys.vms[vm];
    vm_pre_stop(&g_sys._pre, vm, 0);
    while (cpu && !cpu->halted) board_pause();
    (void)vm_system_unload_vm(&g_sys, vm);
}

static size_t add_names(char *list, size_t len, size_t size, const Guest *in, unsigned count) {
    for (unsigned i = 0; i < count && len < size; i++)
        len += (size_t)snprintf(list + len, size - len, "|%.*s", (int)(strlen(in[i].name) - 4), in[i].name);
    return len;
}

const char *vmhost_guests(PortId port) {
    static char list[200];
    size_t len = (size_t)snprintf(list, sizeof list, "%s", guest_os_shell.name);
    if (port == PORT_SCREEN && lcdlink_on()) len = add_names(list, len, sizeof list, guest_drawers, guest_drawer_count);
    add_names(list, len, sizeof list, guest_apps, guest_app_count);
    return list;
}

void vmhost_poll(void) {
    for (PortId p = 0; p < PORT_COUNT; p++) {
        if (!g_port[p].busy || !g_sys.vms[g_port[p].vm]->halted) continue;
        (void)vm_system_unload_vm(&g_sys, g_port[p].vm);
        g_port[p].busy = false;
    }
    if (g_ready) place_code();
}

bool vmhost_busy(PortId port) { return g_port[port].busy; }

bool vmhost_any_busy(void) {
    for (PortId p = 0; p < PORT_COUNT; p++)
        if (g_port[p].busy) return true;
    return false;
}

VmSystem *vmhost_system(void) { return g_ready ? &g_sys : NULL; }

/* ---- Memory --------------------------------------------------------- */

void *_sbrk(intptr_t incr);              /* syscalls.c */
extern char _sdata, _ebss, _estack, _stack_size, _saxibss, _eaxibss, _heap_end;

static void region(const char *name, unsigned used, unsigned size) {
    printf("  %-26s %4u K of %4u K\n", name, (used + 1023u) / 1024u, (size + 1023u) / 1024u);
}

void vmhost_print_memory(void) {
    char *brk = _sbrk(0);
    printf("DTCM (128 K):\n");
    region("data and bss", (unsigned)(&_ebss - &_sdata), (unsigned)(&_estack - &_sdata) - (unsigned)(uintptr_t)&_stack_size);
    region("stack (reserved)", (unsigned)(uintptr_t)&_stack_size, (unsigned)(uintptr_t)&_stack_size);
    printf("AXI SRAM (512 K):\n");
    region("library and VM memory", (unsigned)(&_eaxibss - &_saxibss), (unsigned)(&_eaxibss - &_saxibss));
    region("heap (malloc)", (unsigned)(brk - &_eaxibss), (unsigned)(&_heap_end - &_eaxibss));
    if (!g_ready) {
        printf("VM system: not running\n");
        return;
    }
    printf("VM system:\n");
    region("local slab (per VM)", (unsigned)vm_system_local_bytes_used(&g_sys), (unsigned)slab_bytes_used(g_sys.local_slab) + (unsigned)slab_bytes_free(g_sys.local_slab));
    region("shared slab", (unsigned)vm_system_shared_bytes_used(&g_sys), (unsigned)slab_bytes_used(g_sys.shared_slab) + (unsigned)slab_bytes_free(g_sys.shared_slab));
    unsigned programs = 0;
    for (unsigned i = 0; i < guest_app_count; i++) programs += g_host[i].size;
    printf("  /td0  %4u K free of %4u K;  /host %4u K of programs, in flash\n",
           (unsigned)(trashfs_free_blocks(&g_td0_vol) * TRASHFS_BLOCK_SIZE / 1024u), TD0_BYTES / 1024u,
           programs / 1024u);
    unsigned loaded = 0;
    for (unsigned i = 0; i < VM_SCHED_MAX_VMS; i++) loaded += g_sys.vms[i] != NULL;
    printf("  local slab peak %u K; %u of %u VMs loaded\n",
           (unsigned)(slab_bytes_peak(g_sys.local_slab) + 1023u) / 1024u,
           loaded, (unsigned)MAX_VMS);
}

/* ---- Tasks ---------------------------------------------------------- */

void vmhost_among_guests(bool on) {
    presched_set_priority(presched_create(0), g_main_task, on ? VM_PRIORITY : VM_PRIORITY + 1);
}

void vmhost_run(void (*main_loop)(void *)) {
    PreSched *s = presched_create(0);
    g_main_task = presched_add_task_stack(s, main_loop, NULL, VM_PRIORITY + 1, g_main_stack, sizeof g_main_stack);
    presched_run(s);
    for (;;) {}
}

void vmhost_print_tasks(void) {
    static uint64_t was[PRESCHED_MAX_TASKS + 1], ran_was[VM_SCHED_MAX_VMS], switches_was, ticks_was;
    const PreSched *s = presched_create(0);
    const unsigned  mhz = (unsigned)(board_clock()->sys_hz / 1000000u);
    uint64_t now[PRESCHED_MAX_TASKS + 1], all = 0;
    for (int i = 0; i <= PRESCHED_MAX_TASKS; i++) {
        now[i] = presched_task_cycles(s, i);
        if (now[i] < was[i]) was[i] = 0;       /* another task's place */
        all += now[i] - was[i];
    }
    printf("  task        processor  stack left\n");
    for (int i = 0; i <= PRESCHED_MAX_TASKS; i++) {
        const uint32_t left = presched_stack_free(s, i);
        if (!left) continue;
        const uint64_t cycles = now[i] - was[i];
        char name[16] = "(ended)";
        uint64_t ran = 0;
        vm_pre_lock(VM_LOCK_SYSTEM);           /* so that no VM goes meanwhile */
        for (uint16_t vm = 0; vm < VM_SCHED_MAX_VMS; vm++)
            if (g_ready && g_sys.vms[vm] && g_sys._pre.task_for_vm[vm] == i) {
                snprintf(name, sizeof name, "VM %u", (unsigned)vm);
                ran = g_sys.vms[vm]->instructions_retired;
                if (ran < ran_was[vm]) ran_was[vm] = 0;
                const uint64_t before = ran_was[vm];
                ran_was[vm] = ran;
                ran -= before;
            }
        vm_pre_unlock(VM_LOCK_SYSTEM);
        if (i == g_main_task) strcpy(name, "main loop");
        if (i == PRESCHED_MAX_TASKS) strcpy(name, "idle");
        const unsigned h = all ? (unsigned)(cycles * 10000u / all) : 0;
        printf("  %-10s %5u.%02u%%  %6u", name, h / 100u, h % 100u, (unsigned)left);
        if (ran && cycles) {
            const unsigned mips10 = (unsigned)(ran * mhz * 10u / cycles);
            printf("   %u.%u million instructions a second of it", mips10 / 10u, mips10 % 10u);
        }
        printf("\n");
        was[i] = now[i];
    }
    const uint64_t switches = presched_switches(s), ticks = presched_total_ticks(s);
    printf("  translated code in %s; %u blocks haven't fitted\n", g_code_away ? "AXI SRAM, 128 K" : "ITCM, 63 K",
           (unsigned)vm_jit_refused());
    if (ticks > ticks_was)
        printf("  %u switches a second\n", (unsigned)((switches - switches_was) * 1000u / (ticks - ticks_was)));
    uint32_t mean, most;
    board_pause_late(&mean, &most);
    printf("  the main loop, above the VMs, goes on %u.%02u us after the tick that wakes it, %u.%02u at most\n",
           (unsigned)(mean / mhz), (unsigned)(mean % mhz * 100u / mhz), (unsigned)(most / mhz),
           (unsigned)(most % mhz * 100u / mhz));
    switches_was = switches;
    ticks_was = ticks;
}
