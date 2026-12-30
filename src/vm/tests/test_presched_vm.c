/* ============================================================
 *  test_presched_vm.c — VMs as tasks of the preemptive scheduler:
 *  they sleep when they say so, one that never lets go can be
 *  ended, and one that's loaded and not started doesn't run.
 *  Public domain (CC0). No warranty.
 * ============================================================ */
#define HXTESTS_IMPLEMENTATION
#define HXTESTS_SUITE "presched_vm"
#include "hxtests.h"

#include "vm/vm_ecall.h"
#include "vm/vm_system.h"

#include <stdint.h>
#include <string.h>

static uint8_t  g_shared[64 * 1024], g_local[256 * 1024];
static VmSystem g_sys;

static void le(uint8_t *p, uint32_t v, int bytes) { for (int i = 0; i < bytes; i++) p[i] = (uint8_t)(v >> (8 * i)); }

/* An ELF of nothing but these instructions, at 0. */
static size_t elf_of(uint8_t *buf, const uint32_t *code, uint32_t count) {
    memset(buf, 0, 84);
    memcpy(buf, "\x7F" "ELF\1\1\1", 7);
    le(buf + 16, 2, 2); le(buf + 18, 0xF3, 2); le(buf + 20, 1, 4);
    le(buf + 28, 52, 4); le(buf + 40, 52, 2); le(buf + 42, 32, 2); le(buf + 44, 1, 2);
    uint8_t *ph = buf + 52;
    le(ph, 1, 4); le(ph + 4, 84, 4); le(ph + 16, count * 4, 4); le(ph + 20, count * 4, 4);
    le(ph + 24, 5, 4); le(ph + 28, 4, 4);
    for (uint32_t i = 0; i < count; i++) le(buf + 84 + 4 * i, code[i], 4);
    return 84 + count * 4;
}

#define LI(rd, imm)  ((uint32_t)(imm) << 20 | (uint32_t)(rd) << 7 | 0x13u)
#define LUI(rd, up)  ((uint32_t)(up) << 12 | (uint32_t)(rd) << 7 | 0x37u)
#define ECALL        0x73u
#define FOREVER      0x6Fu                 /* j . */

static uint16_t load(const uint32_t *code, uint32_t count, bool start) {
    uint8_t elf[256];
    size_t  n = elf_of(elf, code, count);
    VmLoadVmResult r = vm_system_load_vm_stopped(&g_sys, elf, n, 4096, VM_BACKING_COPY_RAM, VM_BACKING_COPY_RAM);
    HXREQUIRE_EQ_INT(VM_SYS_OK, r.code);
    if (start) HXREQUIRE(vm_system_start_vm(&g_sys, (uint16_t)r.assigned_vm_id));
    return (uint16_t)r.assigned_vm_id;
}

static uint16_t g_naps, g_spins, g_oversleeps, g_waits;
static uint64_t g_nap_took, g_stop_took;

/* The host's own task, above them. */
static void host(void *arg) {
    (void)arg;
    PreSched *s = g_sys._pre.sched;
    uint64_t  t0 = presched_total_ticks(s);
    while (!g_sys.vms[g_naps]->halted) presched_sleep(s, 1);
    g_nap_took = presched_total_ticks(s) - t0;
    t0 = presched_total_ticks(s);
    vm_pre_stop(&g_sys._pre, g_spins, 130);
    vm_pre_stop(&g_sys._pre, g_oversleeps, 131);
    while (!g_sys.vms[g_spins]->halted || !g_sys.vms[g_oversleeps]->halted) presched_sleep(s, 1);
    g_stop_took = presched_total_ticks(s) - t0;
}

HXTEST(sleeping_stopping_and_starting) {
    VmSystemConfig cfg = {
        .shared_storage = g_shared, .shared_storage_size = sizeof g_shared,
        .local_storage = g_local, .local_storage_size = sizeof g_local,
        .max_vms = 4, .spawn_data_kb = 4, .ticks_per_second = 1000,
    };
    HXREQUIRE(vm_system_init(&g_sys, &cfg));
    const uint32_t naps[] = { LI(10, 60), LUI(17, 0), LI(17, SYS_SLEEP_TICKS), ECALL,    /* a0 is 0 after it */
                              0x00750513u /* addi a0, a0, 7 */, LI(17, SYS_EXIT), ECALL };
    const uint32_t spins[] = { FOREVER };
    const uint32_t oversleeps[] = { LUI(10, 1000), LI(17, SYS_SLEEP_TICKS), ECALL, FOREVER };
    const uint32_t waits[] = { LI(10, 9), LI(17, SYS_EXIT), ECALL };
    g_naps = load(naps, 7, true);
    g_spins = load(spins, 1, true);
    g_oversleeps = load(oversleeps, 4, true);
    g_waits = load(waits, 3, false);
    HXREQUIRE(presched_add_task_prio(g_sys._pre.sched, host, NULL, PRESCHED_PRIO_MAX) >= 0);
    HXREQUIRE(vm_system_run(&g_sys, 0));

    HXCHECK_EQ_INT(7, (int)g_sys.vms[g_naps]->regs[VM_REG_A0]);
    HXCHECK(g_nap_took >= 60);
    HXCHECK_EQ_INT(130, (int)g_sys.vms[g_spins]->regs[VM_REG_A0]);
    HXCHECK_EQ_INT(131, (int)g_sys.vms[g_oversleeps]->regs[VM_REG_A0]);
    HXCHECK(g_stop_took < 1000);
    HXCHECK(!g_sys.vms[g_waits]->halted);
    HXCHECK_EQ_INT(0, (int)g_sys.vms[g_waits]->instructions_retired);
    for (uint16_t i = 0; i < 4; i++) HXCHECK(vm_system_unload_vm(&g_sys, i));
}

HXTESTS_MAIN()
