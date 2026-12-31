/* ============================================================
 *  shell.c — see shell.h. A line editor (backspace, Ctrl-C; arrow keys
 *  are ignored) for each console, and a table of commands. Output goes
 *  through printf, to the console the command came from.
 *  Public domain (CC0). No warranty.
 * ============================================================ */
#include "shell.h"
#include "board.h"
#include "h745.h"
#include "lcdbench.h"
#include "usb_cdc.h"
#include "vmhost.h"
#include "vm/host_platform.h"

#include <stdio.h>
#include <string.h>

enum { LINE_MAX = 80, ARGS_MAX = 4 };

typedef struct {
    char     line[LINE_MAX];
    unsigned len;
    int      escape;                       /* inside an escape sequence: 1 after ESC, 2 after ESC [ */
    char     last;
} Editor;
static Editor       g_editor[SHELL_CONSOLES];
static ShellConsole g_from;                /* the running command's */

static const char *const k_ports[] = { "usb1", "usb2", "usb3", "usb4", "uart" };
#define PORT_ARGS "usb1|usb2|usb3|usb4|uart"
_Static_assert(sizeof k_ports / sizeof k_ports[0] == VM_PORTS, "every port has a name");

typedef struct {
    const char *name, *args, *help;
    void (*run)(int argc, char **argv);
} Command;

static void cmd_help(int argc, char **argv);

static void cmd_info(int argc, char **argv) {
    (void)argc; (void)argv;
    const ClockInfo *clk = board_clock();
    uint32_t idc = DBGMCU_IDC, ms = host_platform_monotonic_ms(NULL);
    printf("STM32H745, chip 0x%03x rev 0x%04x, unique ID %08x%08x%08x\n",
           (unsigned)(idc & 0xFFFu), (unsigned)(idc >> 16),
           (unsigned)UID_WORD(0), (unsigned)UID_WORD(1), (unsigned)UID_WORD(2));
    printf("Cortex-M7 at %u MHz, buses %u and %u MHz, from the %s%s%s\n",
           (unsigned)(clk->sys_hz / 1000000u), (unsigned)(clk->ahb_hz / 1000000u),
           (unsigned)(clk->apb_hz / 1000000u), clk->hse ? "ST-LINK's 8 MHz" : "HSI", clk->error ? ": " : "", clk->error ? clk->error : "");
    printf("up %u.%03u s\n", (unsigned)(ms / 1000u), (unsigned)(ms % 1000u));
}

static void cmd_led(int argc, char **argv) {
    static const char *const names[] = { "green", "yellow", "red" };
    int led = -1;
    for (int i = 0; argc == 3 && i < 3; i++)
        if (!strcmp(argv[1], names[i])) led = i;
    if (led < 0) {
        printf("usage: led green|yellow|red on|off|toggle\n");
        return;
    }
    if (!strcmp(argv[2], "on")) board_led(led, 1);
    else if (!strcmp(argv[2], "off")) board_led(led, 0);
    else if (!strcmp(argv[2], "toggle")) board_led_toggle(led);
    else printf("usage: led green|yellow|red on|off|toggle\n");
}

static void cmd_usb(int argc, char **argv) {
    (void)argc; (void)argv;
    UsbCdcStatus s = usb_cdc_status(0);
    printf("CN13: configured %s, %u bus resets\n", s.configured ? "yes" : "no", (unsigned)s.resets);
    for (unsigned p = 0; p < USB_PORTS; p++) {
        const UsbCdcStatus one = usb_cdc_status(p);
        printf("%s: %s, opened %u times; %u baud, which USB ignores\n", k_ports[p], usb_cdc_open(p) ? "open" : "closed",
               (unsigned)usb_cdc_opens(p), (unsigned)one.baud);
    }
    if (board_clock()->usb48)
        printf("48 MHz: PLL3, from the ST-LINK's 8 MHz\n");
    else
        printf("48 MHz: the HSI48, trim %s\n", (s.crs_isr & 1u) ? "locked to the host's frames"
                                               : (s.crs_isr & 6u) ? "warning or error" : "waiting");
}

static void cmd_reset(int argc, char **argv) {
    (void)argc; (void)argv;
    printf("resetting\n");
    host_platform_sleep_ms(50);            /* let that reach the terminal */
    SCB_AIRCR = 0x05FA0004u;
    for (;;) {}
}

/* The port that's named, or else the one it's typed on (from RTT, the first
 * USB one, which "usb" is too); or -1. */
static int port_named(const char *name) {
    if (!name) return g_from == SHELL_RTT ? VM_USB : (int)g_from;
    if (!strcmp(name, "usb")) return VM_USB;
    for (int p = 0; p < (int)VM_PORTS; p++)
        if (!strcmp(name, k_ports[p])) return p;
    return -1;
}

static void cmd_vm(int argc, char **argv) {
    int port = argc == 2 || argc == 3 ? port_named(argc == 3 ? argv[2] : NULL) : -1;
    if (port < 0) {
        printf("usage: vm %s [" PORT_ARGS "]\n", vmhost_guests(VM_USB));
        return;
    }
    const char *err = vmhost_start((VmPort)port, argv[1]);
    if (err) printf("vm: %s\n", err);
    else printf("%s is running, on %s\n", argv[1], k_ports[port]);
}

static void cmd_stop(int argc, char **argv) {
    int port = argc == 2 ? port_named(argv[1]) : -1;
    if (argc > 2 || (argc == 2 && port < 0)) {
        printf("usage: stop [" PORT_ARGS "]\n");
        return;
    }
    for (int p = 0; p < (int)VM_PORTS; p++) {
        if ((port >= 0 && port != p) || !vmhost_busy((VmPort)p)) continue;
        vmhost_stop((VmPort)p);
        printf("ended what ran on %s\n", k_ports[p]);
    }
}

/* The OS shell's benchmarks, built natively (bench/nbench.hxproj) from
 * the sources its /host disk's VM programs are built from: the same
 * work, without the VM. */
int bench_coremark_main(void);
int bench_linpack_main(void);
int bench_linpacks_main(void);
int bench_whetstone_main(void);

static void cmd_bench(int argc, char **argv) {
    static const struct { const char *name; int (*run)(void); } k[] = {
        { "coremark",  bench_coremark_main },
        { "linpack",   bench_linpack_main },
        { "linpacks",  bench_linpacks_main },
        { "whetstone", bench_whetstone_main },
        { "lcd",       lcdbench_main },
    };
    const size_t n = sizeof k / sizeof k[0];
    bool all = argc == 2 && !strcmp(argv[1], "all"), any = false;
    for (size_t i = 0; i < n; i++) {
        if (!all && (argc != 2 || strcmp(argv[1], k[i].name))) continue;
        printf("%s natively on the Cortex-M7 at %u MHz (-O2)%s:\n", k[i].name,
               (unsigned)(board_clock()->sys_hz / 1000000u), k[i].run == lcdbench_main ? "" : ", no VM");
        k[i].run();
        any = true;
    }
    if (!any) printf("usage: bench coremark|linpack|linpacks|whetstone|lcd|all\n");
}

static void cmd_mem(int argc, char **argv) {
    (void)argc; (void)argv;
    vmhost_print_memory();
}

static void cmd_tasks(int argc, char **argv) {
    (void)argc; (void)argv;
    vmhost_print_tasks();
}

static const Command k_commands[] = {
    { "help",  "",                        "this list",                       cmd_help },
    { "info",  "",                        "the chip, its clocks and uptime", cmd_info },
    { "led",   "green|yellow|red on|off|toggle", "an LED (green is the heartbeat)", cmd_led },
    { "usb",   "",                        "the USB serial ports (CN13)",             cmd_usb },
    { "vm",    "NAME [" PORT_ARGS "]", "run a built-in guest in a VM, here or on that port", cmd_vm },
    { "stop",  "[" PORT_ARGS "]", "end the guests on that port, or on all of them", cmd_stop },
    { "mem",   "",                        "the memory, and the VMs' share",  cmd_mem },
    { "tasks", "",                        "the tasks' share of the processor since the last time, and their stacks", cmd_tasks },
    { "bench", "coremark|linpack|linpacks|whetstone|lcd|all",
                                          "a benchmark natively, to compare with the VM's; lcd: a small screen's interface", cmd_bench },
    { "reset", "",                        "restart the chip",                cmd_reset },
};

static void cmd_help(int argc, char **argv) {
    (void)argc; (void)argv;
    for (size_t i = 0; i < sizeof k_commands / sizeof k_commands[0]; i++)
        printf("  %s%s%s\n      %s\n", k_commands[i].name, *k_commands[i].args ? " " : "",
               k_commands[i].args, k_commands[i].help);
}

static void run_line(char *line) {
    char *argv[ARGS_MAX + 1];
    int   argc = 0;
    for (char *p = strtok(line, " \t"); p && argc <= ARGS_MAX; p = strtok(NULL, " \t"))
        argv[argc++] = p;
    if (!argc) return;
    for (size_t i = 0; i < sizeof k_commands / sizeof k_commands[0]; i++) {
        if (!strcmp(argv[0], k_commands[i].name)) {
            k_commands[i].run(argc, argv);
            return;
        }
    }
    printf("%s: no such command (try help)\n", argv[0]);
}

static unsigned console(ShellConsole of) {
    return of == SHELL_RTT ? CONSOLE_RTT : of == VM_UART ? CONSOLE_UART : (unsigned)CONSOLE_USB << of;
}

void shell_prompt(ShellConsole to) {
    board_console_to(console(to));
    board_console_write("> ", 2);
    board_console_to(CONSOLE_RTT);
}

void shell_input(ShellConsole from, char c) {
    Editor *e = &g_editor[from];
    if (e->escape == 1) {
        e->escape = (c == '[' || c == 'O') ? 2 : 0;
        return;
    }
    if (e->escape == 2) {                  /* ends at its final byte, @ to ~ */
        if (c >= 0x40 && c <= 0x7E) e->escape = 0;
        return;
    }
    char last = e->last;
    e->last = c;
    board_console_to(console(from));
    if (c == 0x1B) {
        e->escape = 1;
    } else if (c == '\n' && last == '\r') {
        /* the second half of a \r\n */
    } else if (c == '\r' || c == '\n') {
        board_console_write("\n", 1);
        e->line[e->len] = 0;
        e->len = 0;
        g_from = from;
        vmhost_among_guests(true);         /* a benchmark isn't to stop the VMs */
        run_line(e->line);
        vmhost_among_guests(false);
        /* It may have given this port to a guest. */
        if (from == SHELL_RTT || !vmhost_busy(from))
            shell_prompt(from);
    } else if (c == 0x08 || c == 0x7F) {   /* backspace */
        if (e->len) {
            e->len--;
            board_console_write("\b \b", 3);
        }
    } else if (c == 0x03) {                /* Ctrl-C */
        board_console_write("^C\n", 3);
        e->len = 0;
        shell_prompt(from);
    } else if (c >= 0x20 && c <= 0x7E && e->len < LINE_MAX - 1) {
        e->line[e->len++] = c;
        board_console_write(&c, 1);
    }
    board_console_to(CONSOLE_RTT);
}
