/* ============================================================
 *  input.h — key events, from a guest
 *
 *      if (input_open() < 0) return 1;         // none, or taken
 *      InputEvent e;
 *      while (input_wait(&e))
 *          if (e.kind == INPUT_DOWN && e.key == INPUT_KEY_ESCAPE) break;
 *
 *  A key has a `key`, its place on the keyboard, and a `text`, what
 *  it types with Shift and the locks as they are. Type with `text`,
 *  on INPUT_DOWN and INPUT_REPEAT; do the rest with `key`.
 *
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#ifndef MICROGARBAGE_GUEST_INPUT_H
#define MICROGARBAGE_GUEST_INPUT_H

#include "input/input_events.h"

int  input_open(void);                 /* 0, or -errno */
void input_close(void);
int  input_poll(InputEvent *e);        /* 1 and an event, or 0 at once */
int  input_wait(InputEvent *e);        /* sleeps until there's one; 0 on an error */

#endif /* MICROGARBAGE_GUEST_INPUT_H */
