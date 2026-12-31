/* ============================================================
 *  shell.h — a small command line for the board, on whatever console
 *  the bytes come from (a USB serial port, the UART, or RTT). Type help.
 *
 *  Not Microgarbage OS's shell, which runs in a VM on each serial port
 *  (vmhost.h): this one runs the board's commands, on RTT and on a port
 *  whose OS shell has exited.
 *  Public domain (CC0). No warranty.
 * ============================================================ */
#ifndef BOARD_SHELL_H
#define BOARD_SHELL_H

#include "vmhost.h"

typedef unsigned ShellConsole;             /* a VmPort, or RTT */
enum { SHELL_RTT = VM_PORTS, SHELL_CONSOLES };

void shell_prompt(ShellConsole to);
/* One typed byte, and the console it came from: echoes it, and runs the
 * line at Enter. That console gets the output, and RTT gets it all. */
void shell_input(ShellConsole from, char c);

#endif /* BOARD_SHELL_H */
