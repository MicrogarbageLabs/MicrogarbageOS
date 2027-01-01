/* ============================================================
 *  screen.h — the memory of a screen up to 320x240 in 8 bits, and the
 *  guests' display and keyboard on it. The board has no LCD yet: two
 *  things take turns at being one, the PC's viewer over USB (lcdlink.h)
 *  and `bench lcd` (lcdbench.h).
 *  Public domain (CC0). No warranty.
 * ============================================================ */
#ifndef BOARD_SCREEN_H
#define BOARD_SCREEN_H

#include "gfx/display.h"
#include "gfx/text_lcd.h"
#include "input/input.h"

#include <stdbool.h>
#include <stdint.h>

extern Display screen_display;
extern TextLcd screen_text;
extern Input   screen_input;

/* Blank, with two buffers, for the guests from now on, and the keyboard
 * started again with the layout. False: it's too big, or makes no sense, or
 * there's no VM system. No guest may be running. */
bool screen_open(const DisplayInfo *info, const DisplayBackend *backend, void *ctx,
                 const InputLayout *layout);
/* The same for a character LCD: SYS_LCD_* and no pixels. */
bool screen_open_text(const TextLcdInfo *info, const TextLcdBackend *backend, void *ctx,
                      const InputLayout *layout);
/* The guests have none: SYS_GFX_OPEN, SYS_LCD_OPEN and SYS_INPUT_OPEN say so. */
void screen_close(void);

/* The buffers' memory, while there's no screen: for the translator (vmhost.c),
 * until screen_open. NULL while there is one. */
void *screen_spare(uint32_t *bytes);

#endif /* BOARD_SCREEN_H */
