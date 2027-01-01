/* ============================================================
 *  main.c — the M7's program: a heartbeat on LD1, Microgarbage OS's
 *  shell in a VM on each serial port that's open, the four USB ones (CN13)
 *  and the UART (the ST-LINK's), all at once (vmhost.h), and the board's command
 *  line (shell.h) on RTT, and on a port when no guest has it. The PC's
 *  viewer makes the first USB port a screen and a keyboard instead (lcdlink.h).
 *  Public domain (CC0). No warranty.
 * ============================================================ */
#include "board.h"
#include "h745.h"
#include "lcdlink.h"
#include "listen.h"
#include "ports.h"
#include "rtt.h"
#include "shell.h"
#include "usb_cdc.h"
#include "vmhost.h"
#include "vm/host_platform.h"

#include <stdbool.h>
#include <stdio.h>

static const char *g_usb_error, *g_vm_error;

static void banner(void) {
    uint32_t idc = DBGMCU_IDC;
    const ClockInfo *clk = board_clock();
    printf("\nMicrogarbage OS on the Nucleo-H745ZI-Q\n");
    printf("Cortex-M7 at %u MHz (buses %u and %u MHz) from the %s, chip 0x%03x rev 0x%04x\n",
           (unsigned)(clk->sys_hz / 1000000u), (unsigned)(clk->ahb_hz / 1000000u),
           (unsigned)(clk->apb_hz / 1000000u), clk->hse ? "ST-LINK's 8 MHz" : "HSI",
           (unsigned)(idc & 0xFFFu), (unsigned)(idc >> 16));
    if (clk->error) printf("clock: staying on the HSI: %s\n", clk->error);
    if (g_usb_error) printf("usb: %s\n", g_usb_error);
    if (g_vm_error) printf("vm: %s\n", g_vm_error);
    if (!g_vm_error) printf("There's an OS shell on each serial port, %u over USB (CN13) and the UART: help for its commands.\n", (unsigned)USB_PORTS);
    printf("The board's own commands: help, once the OS shell exits (or on RTT).\n");
}

/* The banner and the OS shell. */
static void welcome(PortId port) {
    board_console_to(port);
    banner();
    if (vmhost_busy(port)) {
        printf("A guest is still running here: press Enter.\n");
    } else {
        const char *err = vmhost_start(port, "shell");
        if (err) {
            printf("vm: the OS shell didn't start: %s\n", err);
            shell_prompt(port);
        }
    }
    board_console_to(PORT_RTT);
}

static void ended(PortId port) {
    if (port == PORT_SCREEN && lcdlink_on()) {
        lcdlink_ended();
        return;
    }
    board_console_to(port);
    printf("\nBack on the board's command line: vm shell for the OS shell.\n");
    shell_prompt(port);
}

static void main_loop(void *arg) {
    (void)arg;
    board_console_to(PORT_RTT);
    shell_prompt(PORT_RTT);
    listen_init();

    bool     was_busy[PORT_COUNT] = { false };
    uint32_t next_beat = 0;
    for (;;) {
        /* A terminal that just opened a port missed the banner, and gets
         * the OS shell: until then the port has none, nor its memory. One
         * that comes back to a shell still running gets its prompt at Enter. */
        for (PortId p = 0; p < PORT_COUNT; p++) {
            uint32_t  opens;
            PortEvent event = port_event(p, &opens);
            if (event != PORT_SAME) listen_reset(p, opens);
            if (event != PORT_SAME && p == PORT_SCREEN) lcdlink_reset(opens);
            if (event == PORT_OPENED) welcome(p);
        }

        lcdlink_poll();
        for (PortId p = 0; p < PORT_COUNT; p++) {
            LinkHello hello;
            if (p != PORT_SCREEN && listen_poll(p, &hello)) lcdlink_refuse(p);
        }
        int c;
        /* While a guest runs on a port, what's typed there is its input. */
        for (PortId p = 0; p < PORT_COUNT; p++)
            while (!vmhost_busy(p) && (c = port_getc(p)) >= 0) shell_input(p, (char)c);
        while ((c = rtt_getc()) >= 0) shell_input(PORT_RTT, (char)c);

        vmhost_poll();
        for (PortId p = 0; p < PORT_COUNT; p++) {    /* whoever ended it */
            bool busy = vmhost_busy(p);
            if (was_busy[p] && !busy) ended(p);
            was_busy[p] = busy;
        }

        uint32_t now = host_platform_monotonic_ms(NULL);
        if ((int32_t)(now - next_beat) >= 0) {
            board_led_toggle(LED_GREEN);
            next_beat = now + 500u;
        }
        /* Above the VMs, so it mustn't stay: 2 KB a millisecond go through a
         * port's buffer, more than either port sends. */
        board_pause();
    }
}

int main(void) {
    board_init();
    setvbuf(stdout, NULL, _IONBF, 0);
    g_usb_error = usb_cdc_init();
    g_vm_error = vmhost_init();
    vmhost_run(main_loop);
}
