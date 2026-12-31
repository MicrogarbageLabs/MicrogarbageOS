/* ============================================================
 *  board.h — the Nucleo-H745ZI-Q's LEDs and console, for the M7.
 *
 *  LD1 green PB0, LD2 yellow PE1, LD3 red PB14. The console is USART3
 *  on PD8 (TX) and PD9 (RX), 115200 8N1: the onboard ST-LINK's virtual
 *  COM port, or a USB-serial adapter on those pins. The board's own
 *  messages always go to RTT (rtt.h), and to the UART and the USB serial
 *  ports on CN13 (usb_cdc.h) when board_console_to says: each has a guest
 *  of its own on it most of the time.
 *  Public domain (CC0). No warranty.
 * ============================================================ */
#ifndef BOARD_H
#define BOARD_H

#include "clock.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { LED_GREEN, LED_YELLOW, LED_RED };

void board_init(void);                     /* clocks (clock.h), LEDs, SysTick, console */
const ClockInfo *board_clock(void);        /* what board_init set the clocks to */
void board_led(int led, int on);
void board_led_toggle(int led);

enum { CONSOLE_RTT = 0, CONSOLE_UART = 1, CONSOLE_USB = 2 };   /* USB port p: CONSOLE_USB << p */
void board_console_write(const char *data, size_t len);   /* printf's too */
void board_console_to(unsigned consoles);  /* where that goes, besides RTT: CONSOLE_... */

/* The UART. Its bytes wait in a buffer of 2 KB, and an interrupt sends them:
 * 11 a millisecond. */
int board_uart_getc(void);                 /* a byte typed there, or -1 */
size_t board_uart_room(void);
void board_uart_write(const char *data, size_t len);   /* waits for room */
void USART3_IRQHandler(void);
void board_pause(void);                    /* a millisecond for the other tasks */
/* How long after the tick a task that paused went on, in cycles: the mean and
 * the most since the last call. That's how long a switch takes to happen. */
void board_pause_late(uint32_t *mean, uint32_t *most);
void board_fault_blink(void);              /* never returns */
void board_pin_af(int port, int pin, uint32_t af);   /* a pin to an alternate function */

#endif /* BOARD_H */
