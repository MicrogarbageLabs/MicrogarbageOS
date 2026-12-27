/* ============================================================
 *  gui.h — a small graphical interface for a guest
 *
 *      static int volume = 40, mute;
 *      static void ok(void) { gui_hide(NULL); }
 *
 *      GUI_WINDOW(sound, "Sound",
 *          GUI_SLIDER("Volume", &volume, 0, 100),
 *          GUI_CHECK("Mute", &mute),
 *          GUI_BUTTON("OK", ok));
 *
 *      int main(void) {
 *          if (gui_open() < 0) return 1;
 *          gui_show(&sound);
 *          while (gui_step()) { }          // your own work goes here
 *          gui_close();
 *          return 0;
 *      }
 *
 *  A window is a list of items, top to bottom, that show variables of
 *  yours. Change a variable and the screen follows: gui_step looks for
 *  what differs from the last time and draws only that. There are no
 *  coordinates: items take the screen's width, and a window too tall for
 *  it scrolls. So one program fits 128x64 and 400x240, where everything
 *  is twice the size to be read as easily: see gui_scale.
 *
 *  Meant for 1-bit screens; on an 8-bit one the same shapes take their
 *  colours from gui_colors.
 *
 *  Keys: Tab and up/down move, left/right change, Enter or space press,
 *  Page Up and Page Down change by ten, Escape closes the window on top.
 *  In a text field letters type, left/right, Home and End move along it,
 *  and Enter goes to the next item unless the field has an action.
 *
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#ifndef MICROGARBAGE_GUEST_GUI_H
#define MICROGARBAGE_GUEST_GUI_H

#include "gfx.h"
#include "input.h"

#include <stdint.h>

typedef struct { int16_t x, y, w, h; } GuiBox;

enum {
    GUI_KIND_TEXT, GUI_KIND_VALUE, GUI_KIND_BAR, GUI_KIND_ICON, GUI_KIND_LINE, GUI_KIND_CANVAS,
    /* these take the keys */
    GUI_KIND_BUTTON, GUI_KIND_CHECK, GUI_KIND_NUMBER, GUI_KIND_SLIDER, GUI_KIND_CHOICE, GUI_KIND_LIST,
    GUI_KIND_FIELD
};
enum { GUI_LEFT = 0, GUI_CENTER, GUI_RIGHT };

typedef struct {
    uint8_t     kind;
    uint8_t     beside;                /* 1: on the same row as the item before */
    uint8_t     align;                 /* GUI_TEXT: GUI_LEFT... */
    uint8_t     scale;                 /* GUI_TEXT, GUI_VALUE: letters this many times
                                        * the size of the others */
    uint8_t     decimals;              /* 1 shows 225 as 22.5 */
    int16_t     width, height;         /* pixels, times gui_scale; 0: what fits */
    const char *text;
    const char *unit;                  /* after the number */
    int        *value;
    int         min, max, step;
    const char *const *names;          /* a choice's or a list's; or a value's */
    const int  *length;                /* how many names, if that changes */
    const int  *enabled;               /* greyed out while this is 0 */
    void      (*action)(void);         /* pressed, or changed from the keyboard; a
                                        * field's: Enter */
    char       *typed;                 /* GUI_FIELD: the text, ending in 0 */
    const char *accept;                /* GUI_FIELD: the characters it takes; NULL: all */
    void      (*draw)(GuiBox box);     /* GUI_CANVAS */
    const GfxPicture *picture;         /* GUI_ICON: 1-bit, width x height, drawn
                                        * gui_scale times as big */
} GuiItem;

/* What the library remembers about an item. */
typedef struct {
    GuiBox   box;                      /* from the top of the window's contents */
    int16_t  top;                      /* a list's first line in view */
    int16_t  row;
    uint32_t seen;                     /* what it showed when last drawn */
} GuiState;

typedef struct {
    const char    *title;              /* NULL: none */
    const GuiItem *items;
    GuiState      *state;
    int16_t        count;
    uint8_t        dialog;             /* only as big as it needs, in a frame */
    uint8_t        stay;               /* 1: Escape doesn't close it */
    GuiBox         place;              /* w 0: whole screen, or a dialog in the middle */
    /* the library's */
    GuiBox         box;
    int16_t        focus, scroll, tall, split;
    int            cursor, from;       /* in the field with the keys: the character the
                                        * cursor is before, and the first in view */
    uint32_t       seen;
} GuiWindow;

/* ---- windows ----
 * GUI_WINDOW fills the screen; GUI_DIALOG is a box over what's there. */
#define GUI_WINDOW(name, title_, ...) GUI_WINDOW_(name, title_, 0, __VA_ARGS__)
#define GUI_DIALOG(name, title_, ...) GUI_WINDOW_(name, title_, 1, __VA_ARGS__)
#define GUI_WINDOW_(name, title_, dialog_, ...)                                      \
    static const GuiItem name##_items[] = { __VA_ARGS__ };                           \
    static GuiState name##_state[sizeof name##_items / sizeof name##_items[0]];      \
    static GuiWindow name = { .title = (title_), .items = name##_items,              \
        .state = name##_state, .dialog = (dialog_), .focus = -1,                     \
        .count = (int16_t)(sizeof name##_items / sizeof name##_items[0]) }

/* ---- items ----
 * Any field above can follow: GUI_BUTTON("OK", ok, .beside = 1). */
#define GUI_TEXT(...)      { .kind = GUI_KIND_TEXT, .text = __VA_ARGS__ }
#define GUI_LINE()         { .kind = GUI_KIND_LINE }
#define GUI_VALUE(text_, ...)               /* to read: a number, or .names = , .max = */ \
    { .kind = GUI_KIND_VALUE, .text = (text_), .value = __VA_ARGS__ }
#define GUI_BAR(text_, value_, min_, ...)   /* how full something is */              \
    { .kind = GUI_KIND_BAR, .text = (text_), .value = (value_), .min = (min_), .max = __VA_ARGS__ }
#define GUI_ICON(picture_, width_, ...)     /* picture, width, height */             \
    { .kind = GUI_KIND_ICON, .picture = (picture_), .width = (width_), .height = __VA_ARGS__ }
#define GUI_CANVAS(draw_, ...)              /* yours; drawn when *value changes */   \
    { .kind = GUI_KIND_CANVAS, .draw = (draw_), .value = __VA_ARGS__ }
#define GUI_BUTTON(text_, ...)              /* text, action */                       \
    { .kind = GUI_KIND_BUTTON, .text = (text_), .action = __VA_ARGS__ }
#define GUI_CHECK(text_, ...)               /* text, &flag */                        \
    { .kind = GUI_KIND_CHECK, .text = (text_), .value = __VA_ARGS__ }
#define GUI_NUMBER(text_, value_, min_, ...)                                         \
    { .kind = GUI_KIND_NUMBER, .text = (text_), .value = (value_), .min = (min_), .max = __VA_ARGS__ }
#define GUI_SLIDER(text_, value_, min_, ...)                                         \
    { .kind = GUI_KIND_SLIDER, .text = (text_), .value = (value_), .min = (min_), .max = __VA_ARGS__ }
#define GUI_CHOICE(text_, value_, names_, ...)      /* names, how many */            \
    { .kind = GUI_KIND_CHOICE, .text = (text_), .value = (value_), .names = (names_), .max = __VA_ARGS__ }
#define GUI_LIST(value_, names_, ...)               /* names, how many */            \
    { .kind = GUI_KIND_LIST, .value = (value_), .names = (names_), .max = __VA_ARGS__ }
/* char name[16]; GUI_FIELD("Name", name, sizeof name). It holds printable
 * ASCII, which is what the font has, and changes as it is typed. */
#define GUI_FIELD(text_, typed_, ...)               /* text, buffer, its size */     \
    { .kind = GUI_KIND_FIELD, .text = (text_), .typed = (typed_), .max = __VA_ARGS__ }

/* ---- running it ---- */

int  gui_open(void);                   /* 0, or -errno: no screen, or taken */
void gui_close(void);
int  gui_step(void);                   /* keys, drawing, a short sleep; 0 once every
                                        * window is closed */
void gui_show(GuiWindow *w);           /* on top; up to GUI_MAX_WINDOWS */
void gui_hide(GuiWindow *w);           /* NULL: the one on top */
void gui_redraw(void);                 /* everything: after changing gui_colors */

#define GUI_MAX_WINDOWS 6

/* How big everything is: 1 has letters 8 pixels high, 2 has 16. gui_open takes
 * what the screen's own description says, or else 2 from 320x200 up. Read it to
 * draw a canvas to match; gui_resize changes it, 1 to GUI_MAX_SCALE. */
extern int gui_scale;
void gui_resize(int scale);
#define GUI_MAX_SCALE 4

/* By what they're for. gui_open sets them for the screen's format. A canvas
 * should draw with ink on paper. */
typedef struct {
    uint8_t paper, ink;
    uint8_t title, title_ink;
    uint8_t focus, focus_ink;          /* the item with the keys */
    uint8_t line, fill;                /* outlines; bars and knobs */
} GuiColors;
extern GuiColors gui_colors;

#endif /* MICROGARBAGE_GUEST_GUI_H */
