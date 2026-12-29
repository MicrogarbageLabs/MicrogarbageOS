/* ============================================================
 *  guests.h — the guest ELFs built into the firmware (guests.c): the
 *  OS shell, and the programs that vmhost.c copies into /host.
 *  Public domain (CC0). No warranty.
 * ============================================================ */
#ifndef BOARD_GUESTS_H
#define BOARD_GUESTS_H

#include <stdint.h>

typedef struct {
    const char    *name;
    const uint8_t *start, *end;
} Guest;

extern const Guest    guest_os_shell;
extern const Guest    guest_menu, guest_panel;    /* for lcdbench.c, which has a display for them */
extern const Guest    guest_drawers[];             /* those two, and others that need a screen */
extern const unsigned guest_drawer_count;
extern const Guest    guest_apps[];
extern const unsigned guest_app_count;

#endif /* BOARD_GUESTS_H */
