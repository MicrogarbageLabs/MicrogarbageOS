/* ============================================================
 *  vm_console.h — the guests' consoles: a VmHostTransport
 *  (vm/vm_host_transport.h) for each serial port, the USB ones (CN13,
 *  usb_cdc.h) and the UART (board.h).
 *
 *  Output turns a lone \n into \r\n, as a terminal wants. They say how much
 *  room they have, so a guest whose port is full sleeps while the others
 *  run: the UART sends 11 bytes a millisecond, and USB some hundreds.
 *  What little is written without asking waits for room, up to 50 ms.
 *  Nothing waits while no terminal has a USB port open: the bytes are
 *  dropped. The UART can't tell, and always sends.
 *  Public domain (CC0). No warranty.
 * ============================================================ */
#ifndef BOARD_VM_CONSOLE_H
#define BOARD_VM_CONSOLE_H

#include "vm/vm_host_transport.h"

VmHostTransport *vm_console_usb(unsigned port);    /* 0 to USB_PORTS - 1 */
VmHostTransport *vm_console_uart(void);

#endif /* BOARD_VM_CONSOLE_H */
