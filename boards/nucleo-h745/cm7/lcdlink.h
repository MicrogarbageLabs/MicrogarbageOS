/* ============================================================
 *  lcdlink.h — the first USB serial port (PORT_SCREEN) as a screen and a
 *  keyboard. There is memory for one screen, so the others stay terminals.
 *
 *  A terminal that opens the port gets the shell. The PC's viewer
 *  (mgLCD) opens it and says hello
 *  (gfx/display_link.h; listen.h hears it): what was running stops, and the port carries a
 *  picture one way and keys the other, with the program the viewer
 *  asked for on them, until it's closed. A guest that opens the display
 *  has it; what others print is on a terminal drawn there.
 *  Public domain (CC0). No warranty.
 * ============================================================ */
#ifndef BOARD_LCDLINK_H
#define BOARD_LCDLINK_H

#include "ports.h"

#include <stdbool.h>
#include <stdint.h>

/* The port is a screen now. */
bool lcdlink_on(void);
/* And a character LCD: programs made for one (NAME-lcd.elf) go first. */
bool lcdlink_text(void);

/* The main loop's turn: takes in what the PC sent, draws the terminal and
 * sends the picture. True if it did anything. Never waits. */
bool lcdlink_poll(void);

/* The port was closed, or opened: back to a terminal's, with nothing typed.
 * opens: port_opens as it was then. What comes after another opening
 * waits until this is told of that one too. */
void lcdlink_reset(uint32_t opens);

/* A hello came on another port: says which has the screen. */
void lcdlink_refuse(PortId p);

/* The program ended: the viewer is told. */
void lcdlink_ended(void);

#endif /* BOARD_LCDLINK_H */
