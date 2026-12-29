/* ============================================================
 *  hxuu_guest.h — a graphical interface for a guest, with hxuui
 *
 *      static int volume = 40, mute;
 *      static void ok(void) { hxuu_hide(NULL); }
 *
 *      HXUU_WINDOW(sound, "Sound",
 *          HXUU_SLIDER("Volume", &volume, 0, 100),
 *          HXUU_CHECK("Mute", &mute),
 *          HXUU_BUTTON("OK", ok));
 *
 *      int main(void) {
 *          if (hxuu_guest_open() < 0) return 1;
 *          hxuu_show(&sound);
 *          while (hxuu_guest_step()) { }   // your own work goes here
 *          hxuu_guest_close();
 *          return 0;
 *      }
 *
 *  The windows and items are hxuui's (github.com/MicrogarbageLabs/hxuui):
 *  hxuui.h says what there is. This opens the display and the keys for it,
 *  and draws it through gfx.h, so the host does the drawing and the guest
 *  keeps no picture.
 *
 *  Compile with it: hxuui's src/gui.c and none of its other files, and
 *  gfx.c and input.c. examples/common/get-hxuui.sh fetches hxuui.
 *
 *  A canvas may use hxuui's drawing functions or gfx.h's; both go to the
 *  same place. All but hxuu_get: there's no picture here to read.
 *
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#ifndef MICROGARBAGE_HXUU_GUEST_H
#define MICROGARBAGE_HXUU_GUEST_H

#include "hxuui.h"

int  hxuu_guest_open(void);            /* 0, or -errno: no screen, or taken. Without
                                        * a keyboard it can still show things */
int  hxuu_guest_step(void);            /* keys, drawing, and sleep until the next is
                                        * due, 60 a second; fewer if drawing or the
                                        * screen takes longer. 0 once every window
                                        * is closed */
void hxuu_guest_close(void);

#endif /* MICROGARBAGE_HXUU_GUEST_H */
