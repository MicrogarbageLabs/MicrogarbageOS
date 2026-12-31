/* ============================================================
 *  vmhost.h — Microgarbage OS's VMs on the M7: the VM system, its
 *  services (console, files, platform, TUI), the disks (/td0, a RAM
 *  disk; /host, the programs built into the firmware, read and run in
 *  its flash), and the guests (guests.h): the OS shell, and the programs.
 *
 *  Each VM is a task of the preemptive scheduler (vm/presched.h), and
 *  so is the board's main loop, above them. A guest is started on one of the
 *  serial ports (CN13's four and the UART), its console (vm_console.h), and what it runs is on that
 *  one too, so there can be a shell on each, with a program each. Their
 *  memory is in AXI SRAM.
 *  Public domain (CC0). No warranty.
 * ============================================================ */
#ifndef BOARD_VMHOST_H
#define BOARD_VMHOST_H

#include "usb_cdc.h"
#include "vm/vm_host_transport.h"
#include "vm/vm_system.h"

#include <stdbool.h>

/* The VM system and its services. NULL, or why it couldn't. */
const char *vmhost_init(void);

/* CN13's first port (the one that can be a screen: lcdlink.h), the rest of
 * them after it, and the UART. */
typedef unsigned VmPort;
enum { VM_USB = 0, VM_UART = USB_PORTS, VM_PORTS };

/* Starts a guest built into the firmware on a port, by name: "shell" (the
 * OS shell), or a program ("snake", or "snake.elf"). NULL, or why it
 * couldn't. */
const char *vmhost_start(VmPort port, const char *name);

/* Ends the port's guest, and the program that one runs, and waits until they
 * have. Not while holding a lock they may want. */
void vmhost_stop(VmPort port);

/* Another console than the port's own for the guests started from now on, or
 * NULL for its own again (lcdlink.h's terminal). */
void vmhost_set_console(VmPort port, VmHostTransport *t);

/* The names of the built-in guests: "shell|car|count|...". Those that draw
 * are among them while there is a screen on that port (lcdlink.h). */
const char *vmhost_guests(VmPort port);

/* The main loop's turn: clears away the guests that have ended, and finds the
 * translated code a better place. */
void vmhost_poll(void);

/* The translated code leaves the screen's memory, which is wanted (screen.c). */
void vmhost_code_home(void);

/* Ends a VM and unloads it, for lcdbench.c. */
void vmhost_end(uint16_t vm);

/* Whether a guest is running on the port. */
bool vmhost_busy(VmPort port);
bool vmhost_any_busy(void);

/* The VM system, for lcdbench.c; NULL if it isn't running. */
VmSystem *vmhost_system(void);

/* Prints the memory: the regions, the VM system's slabs and the disks. */
void vmhost_print_memory(void);

/* Prints the tasks: the processor's time since the last call, how fast the
 * VMs among them ran, and how much of their stacks they never used. */
void vmhost_print_tasks(void);

/* The board's main loop as a task, and the VMs: never returns. */
_Noreturn void vmhost_run(void (*main_loop)(void *));

/* What the main loop does next may take long: it's no longer above the VMs
 * but takes turns with them; or it's above them again. */
void vmhost_among_guests(bool on);

#endif /* BOARD_VMHOST_H */
