/* ============================================================
 *  vm_host_term.h — the guests' console on a small screen
 *
 *  Joins a terminal (term/term.h) to a display and a keyboard as a
 *  VmHostTransport: what guests print is drawn, what's typed they
 *  read. The shell and the TUI programs need no change.
 *
 *  A guest that opens the display (SYS_GFX_OPEN) or the keyboard's
 *  events (SYS_INPUT_OPEN) has them to itself; when it closes them,
 *  or ends, the terminal takes them back as it left them.
 *
 *    static VmHostTerm con;
 *    vm_host_term_init(&con, &term, &display, &input, 1);
 *    vm_host_set_transport(&con.transport);
 *    ...
 *    each key:             vm_host_term_key(&con, &sys, usage, down, now);
 *    every few ms:         vm_host_term_poll(&con, now);
 *
 *  All from the thread that runs the VMs. Install vm_host_gfx and
 *  vm_host_input with the same display and input.
 *
 *  Or to a character LCD (gfx/text_lcd.h), with vm_host_text_lcd
 *  installed: vm_host_term_init_text instead, and a Term of its
 *  columns and rows. So printf is all a program needs to show a line.
 *
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#ifndef VM_HOST_TERM_H
#define VM_HOST_TERM_H

#include "gfx/display.h"
#include "gfx/text_lcd.h"
#include "input/input.h"
#include "term/term.h"
#include "vm/vm_host_transport.h"
#include "vm/vm_system.h"

#include <stdbool.h>
#include <stdint.h>

/* The screen is drawn at most this often. */
#ifndef VM_TERM_FRAME_MS
#define VM_TERM_FRAME_MS  16
#endif
/* A program that began a frame and doesn't end it is shown anyway. */
#define VM_TERM_HOLD_MS   100

typedef struct {
    VmHostTransport transport;
    Term    *term;
    Display *display;            /* NULL: it's on `lcd` */
    TextLcd *lcd;
    Input   *input;
    int      x, y, scale;        /* where the grid is */
    bool     away;               /* a guest has, or had, the display */
    bool     keys_away;
    bool     drawn;              /* and still to be presented */
    uint32_t last;               /* when it was last drawn */
} VmHostTerm;

/* The terminal, already set up, goes in the middle of the display. False if it
 * doesn't fit. */
bool vm_host_term_init(VmHostTerm *c, Term *term, Display *display, Input *input, int scale);

/* The same on a character LCD. The terminal is no bigger than it. */
bool vm_host_term_init_text(VmHostTerm *c, Term *term, TextLcd *lcd, Input *input);

/* How many characters fit. */
void vm_host_term_fit(const DisplayInfo *info, int scale, int *cols, int *rows);

/* A key went down or up: on to the input, but for Ctrl+Alt+Backspace, which
 * ends the program in front on this console and leaves the shell. */
void vm_host_term_key(VmHostTerm *c, VmSystem *sys, uint8_t usage, bool down, uint32_t now_ms);

/* Reads the keys, draws and presents. True while there's something still to
 * show. Never waits. */
bool vm_host_term_poll(VmHostTerm *c, uint32_t now_ms);

#endif /* VM_HOST_TERM_H */
