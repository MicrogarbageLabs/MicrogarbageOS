/* ============================================================
 *  pretend_keyboard.h — a USB keyboard on a pretend port, whose keys
 *  are the window's (display_hxui.h) or typed from a string. They come
 *  back through the USB host as they would on a device with a real one.
 *
 *  There is one. The window's thread gives it keys; all of this is for
 *  one other thread. Public domain (CC0). No warranty.
 * ============================================================ */

#ifndef PRETEND_KEYBOARD_H
#define PRETEND_KEYBOARD_H

#include "input/input.h"
#include "usb/usb_keyboard.h"
#include "usb/usb_sim.h"

/* The port, for the window. The layout is what --type's text is typed on. */
UsbSim *pretend_keyboard_init(const UsbKeyboardEvents *events, const InputLayout *layout, bool plugged_in);

/* A key every 50 ms from half a second in, as if somebody typed. \n is
 * Enter, \t Tab, \e Escape, \b Backspace, \u \d \l \r the arrows. NULL: none. */
void pretend_keyboard_type(const char *text);

/* As often as you like; it does something once a millisecond. leds: what
 * input_leds says, or 0. */
void pretend_keyboard_poll(uint32_t now_ms, uint8_t leds);

#endif /* PRETEND_KEYBOARD_H */
