/* ============================================================
 *  gui.c — a small graphical interface for a guest. See gui.h.
 *
 *  Each step hashes what every item shows and compares it with the last
 *  time. What differs is a rectangle to paint; each rectangle is painted
 *  from the topmost window that covers it upwards. Nothing under a window
 *  is saved: it is drawn again.
 *
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#include "gui.h"
#include "vm_runtime.h"

/* Sizes grow with gui_scale; lines stay one pixel wide. */
#define U(n)       ((n) * gui_scale)
#define ROW        U(10)               /* a line of text and its margin */
#define BUTTON_H   U(12)                 /* a line of paper above it */
#define FIELD_H    U(13)               /* likewise; a frame, and text clear of it */
#define TITLE_H    U(11)
#define PAD        U(2)                /* the window's edge to its items */
#define GAP        U(4)                /* between items on a row */
#define BAR_W      U(4)                /* the scroll bar's */
#define CONTROL    U(40)               /* a control's least width... */
#define CONTROL_MAX U(140)             /* ...and most */
#define FRAME      2                   /* a dialog's: a line of paper, one of ink */
#define AREAS      6

GuiColors gui_colors;
int       gui_scale = 1;

static GuiWindow *g_stack[GUI_MAX_WINDOWS];
static int        g_windows;
static GuiBox     g_area[AREAS];       /* to be painted */
static int        g_areas;
static int        g_keys;              /* there's an input to read */

/* ---- numbers and boxes ---- */

static int least(int a, int b) { return a < b ? a : b; }
static int most(int a, int b) { return a > b ? a : b; }

static GuiBox box(int x, int y, int w, int h) {
    GuiBox b = { (int16_t)x, (int16_t)y, (int16_t)w, (int16_t)h };
    return b;
}

static GuiBox overlap(GuiBox a, GuiBox b) {
    int x0 = most(a.x, b.x), y0 = most(a.y, b.y);
    int x1 = least(a.x + a.w, b.x + b.w), y1 = least(a.y + a.h, b.y + b.h);
    return box(x0, y0, most(x1 - x0, 0), most(y1 - y0, 0));
}

static int empty(GuiBox b) { return b.w <= 0 || b.h <= 0; }

static int covers(GuiBox a, GuiBox b) {
    return a.x <= b.x && a.y <= b.y && a.x + a.w >= b.x + b.w && a.y + a.h >= b.y + b.h;
}

static GuiBox around(GuiBox a, GuiBox b) {
    int x = least(a.x, b.x), y = least(a.y, b.y);
    return box(x, y, most(a.x + a.w, b.x + b.w) - x, most(a.y + a.h, b.y + b.h) - y);
}

static GuiBox screen(void) { return box(0, 0, gfx_screen.width, gfx_screen.height); }

static void mark(GuiBox b) {
    b = overlap(b, screen());
    if (empty(b)) return;
    for (int i = 0; i < g_areas; i++) {
        if (!empty(overlap(g_area[i], b))) {   /* may now touch others: start again */
            b = around(g_area[i], b);
            g_area[i] = g_area[--g_areas];
            i = -1;
        }
    }
    if (g_areas == AREAS) {
        b = around(g_area[--g_areas], b);
        mark(b);
        return;
    }
    g_area[g_areas++] = b;
}

/* Where v is from min to max, as 0 to `wide` pixels. Without a 64-bit
 * division, which a guest doesn't have. */
static int place_of(const GuiItem *it, int wide) {
    int      v = most(least(*it->value, it->max), it->min);
    unsigned at = (unsigned)v - (unsigned)it->min, span = (unsigned)it->max - (unsigned)it->min;
    if (it->max <= it->min || wide <= 0) return 0;
    while (span >> 20) { span >>= 1; at >>= 1; }
    return (int)(at * (unsigned)wide / span);
}

/* v in decimal with its unit; returns out. */
static const char *format(char out[32], const GuiItem *it, int v) {
    char     digits[12];
    int      n = 0, at = 0;
    unsigned u = v < 0 ? 0u - (unsigned)v : (unsigned)v;
    do { digits[n++] = (char)('0' + u % 10u); u /= 10u; } while (u);
    while (n <= it->decimals && n < 11) digits[n++] = '0';
    if (v < 0) out[at++] = '-';
    while (n--) {
        out[at++] = digits[n];
        if (n && n == it->decimals) out[at++] = '.';
    }
    if (it->unit)
        for (const char *u8 = it->unit; *u8 && at < 31; ) out[at++] = *u8++;
    out[at] = 0;
    return out;
}

/* ---- items ---- */

static int enabled(const GuiItem *it) { return !it->enabled || *it->enabled; }
static int takes_keys(const GuiItem *it) { return it->kind >= GUI_KIND_BUTTON && enabled(it); }
static int scale_of(const GuiItem *it) { return U(it->scale ? it->scale : 1); }
static int names_of(const GuiItem *it) { return it->length ? *it->length : it->max; }
static int text_width(const char *s, int scale) { return s ? gfx_text_size(s, GFX_FONT_PROP, scale) : 0; }

/* A label and then something to its right. */
static int has_control(const GuiItem *it) {
    return it->kind == GUI_KIND_VALUE || it->kind == GUI_KIND_BAR || it->kind == GUI_KIND_CHECK ||
           it->kind == GUI_KIND_NUMBER || it->kind == GUI_KIND_SLIDER || it->kind == GUI_KIND_CHOICE ||
           it->kind == GUI_KIND_FIELD;
}

static int stretches(const GuiItem *it) {
    return !it->height && (it->kind == GUI_KIND_LIST || it->kind == GUI_KIND_CANVAS);
}

/* The widest number it can show. */
static int number_width(const GuiItem *it) {
    char s[32];
    if (it->kind == GUI_KIND_VALUE) return text_width(format(s, it, *it->value), scale_of(it));
    int a = text_width(format(s, it, it->min), gui_scale);
    return most(a, text_width(format(s, it, it->max), gui_scale));
}

static int names_width(const GuiItem *it, int scale) {
    int w = 0;
    for (int i = 0; i < names_of(it); i++) w = most(w, text_width(it->names[i], scale));
    return w;
}

static int control_width(const GuiItem *it) {
    switch (it->kind) {
    case GUI_KIND_VALUE:  return it->names ? names_width(it, scale_of(it)) : number_width(it);
    case GUI_KIND_CHECK:  return U(9);
    case GUI_KIND_NUMBER: return number_width(it) + U(14);
    case GUI_KIND_CHOICE: return names_width(it, gui_scale) + U(14);
    case GUI_KIND_SLIDER: return CONTROL + GAP + number_width(it);
    case GUI_KIND_FIELD:  return most(least(it->max - 1, 16) * U(6) + U(5), U(20));
    default:              return CONTROL;
    }
}

static int natural_width(const GuiItem *it) {
    int text = text_width(it->text, scale_of(it));
    if (it->width) return U(it->width);
    if (has_control(it)) return U(2) + (text ? text + GAP : 0) + control_width(it);
    if (it->kind == GUI_KIND_BUTTON) return most(text + U(12), U(44));
    if (it->kind == GUI_KIND_LIST) return names_width(it, gui_scale) + U(10);
    return most(text + U(2), U(8));
}

/* Takes the row's spare width, before items that are as wide as their text. */
static int wants_width(const GuiItem *it) {
    return it->kind == GUI_KIND_LIST || it->kind == GUI_KIND_CANVAS || it->kind == GUI_KIND_SLIDER ||
           it->kind == GUI_KIND_BAR || it->kind == GUI_KIND_FIELD;
}

static int natural_height(const GuiItem *it) {
    if (it->height) return U(it->height);
    switch (it->kind) {
    case GUI_KIND_LINE:   return U(5);
    case GUI_KIND_BUTTON: return BUTTON_H;
    case GUI_KIND_FIELD:  return FIELD_H;
    case GUI_KIND_LIST:   return 3 + 2 * ROW;
    case GUI_KIND_CANVAS: return U(20);
    default:              return 8 * scale_of(it) + U(2);
    }
}

static int list_lines(const GuiState *st) { return most((st->box.h - 2) / ROW, 1); }

/* ---- layout: rows of items, from the top ---- */

/* The part of a window its items are in, on the screen. */
static GuiBox inside(const GuiWindow *w) {
    int edge = w->dialog ? FRAME : 0, title = w->title ? TITLE_H : 0;
    return box(w->box.x + edge + PAD, w->box.y + edge + title + U(1),
               w->box.w - 2 * (edge + PAD), w->box.h - 2 * edge - title - (w->dialog ? U(2) : U(1)));
}

static GuiBox on_screen(const GuiWindow *w, int i) {
    GuiBox v = inside(w), b = w->state[i].box;
    return box(v.x + b.x, v.y + b.y - w->scroll, b.w, b.h);
}

static int row_end(const GuiWindow *w, int i) {
    do i++; while (i < w->count && w->items[i].beside);
    return i;
}

/* Sets the box and returns how tall the items are; `spare` is shared among
 * the rows that stretch. */
static int lay_rows(GuiWindow *w, int width, int spare) {
    int y = 0, row = 0, stretchy = 0;
    for (int i = 0, end; i < w->count; i = end) {
        int any = 0;
        end = row_end(w, i);
        for (int k = i; k < end; k++) any |= stretches(&w->items[k]);
        stretchy += any;
    }
    for (int i = 0, end; i < w->count; i = end, row++) {
        int tall = 0, any = 0, open = 0, wanting = 0, x = 0;
        end = row_end(w, i);
        int left = width - GAP * (end - i - 1);        /* less than nothing: all give some up */
        for (int k = i; k < end; k++) {
            tall = most(tall, natural_height(&w->items[k]));
            any |= stretches(&w->items[k]);
            left -= natural_width(&w->items[k]);
            if (!w->items[k].width) { open++; wanting += wants_width(&w->items[k]); }
        }
        if (left < 0) wanting = 0;
        if (any && spare > 0) {
            int share = spare / stretchy--;
            tall += share;
            spare -= share;
        }
        for (int k = i; k < end; k++) {
            const GuiItem *it = &w->items[k];
            int wide = natural_width(it), high = natural_height(it);
            if (!it->width && (!wanting || wants_width(it))) {
                int part = left / (wanting ? wanting-- : open--);
                wide = most(wide + part, 0);
                left -= part;
            }
            if (stretches(it)) high = it->kind == GUI_KIND_LIST ? 2 + (tall - 3) / ROW * ROW : tall - 1;
            w->state[k].box = box(x, stretches(it) ? y : y + (tall - high) / 2, wide, high);
            w->state[k].row = (int16_t)row;
            x += wide + GAP;
        }
        y += tall;
    }
    return y;
}

static void lay_out(GuiWindow *w) {
    GuiBox all = screen();
    int edge = w->dialog ? FRAME : 0;
    int extra_w = 2 * (edge + PAD), extra_h = 2 * edge + (w->title ? TITLE_H : 0) + (w->dialog ? U(2) : U(1));

    /* Labels alone on their rows share a column, so the controls line up. */
    w->split = 0;
    for (int i = 0; i < w->count; i++)
        if (has_control(&w->items[i]) && row_end(w, i) == i + 1 && !w->items[i].beside && w->items[i].text)
            w->split = (int16_t)most(w->split, text_width(w->items[i].text, scale_of(&w->items[i])) + GAP);

    w->box = w->place;
    if (!w->place.w) {
        w->box = all;
        if (w->dialog) {
            int wide = text_width(w->title, gui_scale) + U(8);
            for (int i = 0, end; i < w->count; i = end) {
                int sum = -GAP;
                end = row_end(w, i);
                for (int k = i; k < end; k++) {
                    const GuiItem *it = &w->items[k];
                    int n = natural_width(it);
                    if (end == i + 1 && !it->width && has_control(it))
                        n = most(n, U(2) + w->split + control_width(it));
                    sum += n + GAP;
                }
                wide = most(wide, sum);
            }
            int high = lay_rows(w, wide, 0) + extra_h;
            wide = least(wide + extra_w + (high > all.h ? BAR_W : 0), all.w);
            high = least(high, all.h);
            w->box = box((all.w - wide) / 2, (all.h - high) / 2, wide, high);
        }
    }
    GuiBox v = inside(w);
    w->tall = (int16_t)lay_rows(w, v.w, 0);
    if (w->tall < v.h) w->tall = (int16_t)lay_rows(w, v.w, v.h - w->tall);
    if (w->tall > v.h) (void)lay_rows(w, v.w - BAR_W, 0);
}

/* What's right of the label, for an item at b. A field may be as wide as
 * there's room for. */
static GuiBox control_box(const GuiWindow *w, int i, GuiBox b) {
    const GuiItem *it = &w->items[i];
    int text = text_width(it->text, scale_of(it)), alone = !it->beside && row_end(w, i) == i + 1;
    int at = U(1) + (alone ? w->split : text ? text + GAP : 0), wide = b.w - at - U(1);
    if (it->kind == GUI_KIND_FIELD) return box(b.x + at, b.y + U(1), wide + U(1), b.h - U(1));
    return box(b.x + at, b.y, least(wide, CONTROL_MAX), b.h);
}

/* ---- text fields ---- */

/* It's the program's buffer: it may have changed, and not end in a 0. */
static int typed_length(const GuiItem *it) {
    int n = 0;
    while (n < it->max - 1 && it->typed[n]) n++;
    return n;
}

static int char_width(char c) {
    char s[2] = { c, 0 };
    return gfx_text_size(s, GFX_FONT_PROP, gui_scale);
}

static int field_room(GuiBox control) { return control.w - 2 - U(3); }    /* for its text */

/* Keeps the cursor in the text and in view, with as much text as fits. */
static void settle_field(GuiWindow *w) {
    const GuiItem *it = &w->items[w->focus];
    int length = typed_length(it), room = field_room(control_box(w, w->focus, w->state[w->focus].box));
    int wide = 0;
    w->cursor = least(w->cursor, length);
    if (w->cursor <= w->from) w->from = most(w->cursor - 1, 0);    /* and what's before it */
    for (int i = w->from; i < w->cursor; i++) wide += char_width(it->typed[i]);
    while (wide > room && w->from < w->cursor) wide -= char_width(it->typed[w->from++]);
    for (int i = w->cursor; i < length && wide <= room; i++) wide += char_width(it->typed[i]);
    while (w->from > 0 && (wide += char_width(it->typed[w->from - 1])) <= room) w->from--;
}

static void insert(GuiWindow *w, const GuiItem *it, char c) {
    int         length = typed_length(it);
    const char *a = it->accept;
    while (a && *a && *a != c) a++;
    if (length >= it->max - 1 || (a && !*a)) return;
    for (int i = length + 1; i > w->cursor; i--) it->typed[i] = it->typed[i - 1];     /* and the 0 */
    it->typed[w->cursor++] = c;
}

static void rub_out(const GuiItem *it, int at) {
    int length = typed_length(it);
    if (at >= length) return;
    for (int i = at; i < length - 1; i++) it->typed[i] = it->typed[i + 1];
    it->typed[length - 1] = 0;
}

/* ---- focus ---- */

static void set_focus(GuiWindow *w, int i) {
    w->focus = (int16_t)i;
    if (i < 0 || w->items[i].kind != GUI_KIND_FIELD) return;
    w->cursor = typed_length(&w->items[i]);
}

static int next_item(const GuiWindow *w, int from, int by) {
    for (int n = 0, i = from; n < w->count; n++) {
        i += by;
        if (i < 0) i = w->count - 1;
        if (i >= w->count) i = 0;
        if (takes_keys(&w->items[i])) return i;
    }
    return -1;
}

static void scroll_to(GuiWindow *w, int at) {
    int high = inside(w).h, down = at > w->scroll;
    at = most(least(at, w->tall - high), 0);
    if (down && at <= w->scroll) return;         /* at the end */
    /* Not through the middle of a row, unless it's a tall one. */
    for (int i = 0, end; i < w->count; i = end) {
        GuiBox b = w->state[i].box;
        end = row_end(w, i);
        for (int k = i + 1; k < end; k++) b = around(b, w->state[k].box);
        if (b.y < at && at < b.y + b.h && b.h <= high / 2) {
            at = down ? b.y + b.h : b.y;
            break;
        }
    }
    if (at == w->scroll) return;
    w->scroll = (int16_t)at;
    mark(w->box);
}

/* -1: the item with the keys is above what's in view; 1: below; 0: in it. */
static int out_of_view(const GuiWindow *w) {
    if (w->focus < 0) return 0;
    GuiBox b = w->state[w->focus].box;
    if (b.y + least(b.h, ROW) > w->scroll + inside(w).h) return 1;
    return b.y + b.h - least(b.h, ROW) < w->scroll ? -1 : 0;
}

static void focus_on(GuiWindow *w, int i) {
    if (i != w->focus) set_focus(w, i);
    if (i < 0) return;
    GuiBox b = w->state[i].box;
    int    high = inside(w).h;
    /* What comes before the first item that takes keys can only be seen so. */
    int top = next_item(w, -1, 1) == i && b.y + b.h <= high ? 0 : b.y;
    if (top < w->scroll) scroll_to(w, top);
    else if (b.y + b.h > w->scroll + high) scroll_to(w, least(b.y, b.y + b.h - high));
}

/* Up and down: the nearest row that way, and on it the nearest item. */
static int item_beyond(const GuiWindow *w, int by) {
    int best = -1, best_far = 0;
    if (w->focus < 0) return -1;
    GuiBox f = w->state[w->focus].box;
    for (int i = 0; i < w->count; i++) {
        int rows = (w->state[i].row - w->state[w->focus].row) * by;
        if (rows <= 0 || !takes_keys(&w->items[i])) continue;
        int dx = w->state[i].box.x + w->state[i].box.w / 2 - (f.x + f.w / 2);
        int far = rows * 65536 + (dx < 0 ? -dx : dx);
        if (best < 0 || far < best_far) { best = i; best_far = far; }
    }
    return best;
}

/* ---- painting ---- */

/* One pixel in four, to grey out what's there: at one in two these letters
 * can't be read. */
static const uint32_t k_mesh_rows[2] = { 0x88888888u, 0x22222222u };
static const GfxPicture k_mesh = { k_mesh_rows, 4, GFX_1BIT };

static void grey_out(GuiBox b, int paper) {
    for (int y = b.y; y < b.y + b.h; y += 2)
        for (int x = b.x; x < b.x + b.w; x += 32)
            gfx_stamp(x, y, &k_mesh, 0, 0, 32, 2, GFX_MASK, paper, 0, 0);
}

/* A triangle pointing left (by -1) or right, 4 wide and 7 high. */
static void arrow(int x, int y, int by, int color) {
    int last = U(4) - 1;
    for (int i = 0; i <= last; i++) {
        int across = by < 0 ? x + i : x + last - i;
        gfx_fill_rect(across, y + last - i, 1, 2 * i + 1, color);
    }
}

/* An icon, by its runs of ink: a stamp is only ever as big as its image. */
static void draw_icon(const GuiItem *it, GuiBox b, int ink) {
    const GfxPicture *p = it->picture;
    for (int y = 0; y < it->height; y++) {
        const uint8_t *row = (const uint8_t *)p->pixels + (uint32_t)y * p->stride;
        for (int x = 0, from = 0; x <= it->width; x++) {
            if (x < it->width && row[x >> 3] >> (7 - (x & 7)) & 1) continue;
            if (x > from) gfx_fill_rect(b.x + U(from), b.y + U(y), U(x - from), U(1), ink);
            from = x + 1;
        }
    }
}

static void draw_list(const GuiItem *it, const GuiState *st, GuiBox b, int focused) {
    const GuiColors *c = &gui_colors;
    int lines = list_lines(st), count = names_of(it), bar = count > lines ? BAR_W : 0;
    gfx_rect(b.x, b.y, b.w, b.h, c->line);
    for (int i = 0; i < lines && st->top + i < count; i++) {
        int y = b.y + 1 + i * ROW, at = st->top + i, chosen = at == *it->value;
        if (chosen && focused) gfx_fill_rect(b.x + 1, y, b.w - 2 - bar, ROW, c->focus);
        else if (chosen) gfx_rect(b.x + 2, y, b.w - 4 - bar, ROW, c->line);
        gfx_text(b.x + U(4), y + U(1), it->names[at], GFX_FONT_PROP, gui_scale, chosen && focused ? c->focus_ink : c->ink, -1);
    }
    if (bar) {
        int room = b.h - 4, size = most(room * lines / count, U(4));
        gfx_fill_rect(b.x + b.w - BAR_W, b.y + 2 + (room - size) * st->top / (count - lines),
                      U(2), size, c->fill);
    }
}

/* The number, or the name it stands for. */
static const char *shown(char s[32], const GuiItem *it) {
    int v = *it->value;
    if (!it->names) return format(s, it, v);
    return v >= 0 && v < names_of(it) ? it->names[v] : "";
}

/* What's right of a label, in the box b. */
static void draw_control(const GuiItem *it, GuiBox b, int ink, int line, int fill) {
    char s[32];
    int  v = *it->value, mid = b.y + b.h / 2;
    switch (it->kind) {
    case GUI_KIND_VALUE:
        gfx_text(b.x, b.y + U(1), shown(s, it), GFX_FONT_PROP, scale_of(it), ink, -1);
        break;
    case GUI_KIND_CHECK:
        gfx_rect(b.x, mid - U(4), U(8) + 1, U(8) + 1, line);
        if (v) gfx_fill_rect(b.x + U(2), mid - U(2), U(4) + 1, U(4) + 1, fill);
        break;
    case GUI_KIND_BAR:
        gfx_rect(b.x, b.y + U(1), b.w, b.h - U(2), line);
        gfx_fill_rect(b.x + 2, b.y + U(1) + 2, place_of(it, b.w - 4), b.h - U(2) - 4, fill);
        break;
    case GUI_KIND_SLIDER: {
        int wide = b.w - GAP - number_width(it), at = place_of(it, wide - U(3));
        gfx_fill_rect(b.x, mid, wide, 1, line);
        gfx_fill_rect(b.x + at, mid - U(3), U(3), U(6) + 1, fill);
        gfx_text(b.x + wide + GAP, b.y + U(1), format(s, it, v), GFX_FONT_PROP, gui_scale, ink, -1);
        break;
    }
    default: {                                   /* a number or a choice */
        const char *t = shown(s, it);
        int wide = control_width(it);
        arrow(b.x, mid - U(4), -1, fill);
        arrow(b.x + wide - U(4), mid - U(4), 1, fill);
        gfx_text(b.x + (wide - text_width(t, gui_scale)) / 2, b.y + U(1), t, GFX_FONT_PROP, gui_scale, ink, -1);
        break;
    }
    }
}

/* With the keys it's paper in the row's ink, with a cursor. That doesn't
 * blink: a screen where nothing happens is sent nothing. */
static void draw_field(const GuiWindow *w, const GuiItem *it, GuiBox b, int focused) {
    const GuiColors *c = &gui_colors;
    int  i = focused ? w->from : 0, length = typed_length(it), n = 0;
    int  x = b.x + 1 + U(2), end = x + field_room(b), start = x;
    char part[32];
    if (focused) gfx_fill_rect(b.x + 1, b.y + 1, b.w - 2, b.h - 2, c->paper);
    else gfx_rect(b.x, b.y, b.w, b.h, c->line);
    for (int at = x; i <= length; i++) {
        /* It fills the gap between two letters; after the last, stay clear of it. */
        if (focused && i == w->cursor) gfx_fill_rect(i < length ? at - U(1) : at, b.y + 1, U(1), b.h - 2, c->ink);
        int wide = i < length ? char_width(it->typed[i]) : 0, over = i == length || at + wide > end;
        if (n && (over || n == (int)sizeof part - 1)) {
            part[n] = 0;
            gfx_text(start, b.y + (b.h - U(8)) / 2, part, GFX_FONT_PROP, gui_scale, c->ink, -1);
            n = 0;
        }
        if (over) break;
        if (!n) start = at;
        part[n++] = it->typed[i];
        at += wide;
    }
}

static void draw_item(const GuiWindow *w, int i, GuiBox b, int focused) {
    const GuiItem   *it = &w->items[i];
    const GuiColors *c = &gui_colors;
    int paper = focused ? c->focus : c->paper, ink = focused ? c->focus_ink : c->ink;
    int line = focused ? c->focus_ink : c->line, fill = focused ? c->focus_ink : c->fill;
    int text = text_width(it->text, scale_of(it));

    if (it->kind == GUI_KIND_LINE) {
        gfx_fill_rect(b.x, b.y + b.h / 2, b.w, 1, c->line);
    } else if (it->kind == GUI_KIND_TEXT) {
        int x = it->align == GUI_CENTER ? (b.w - text) / 2 : it->align == GUI_RIGHT ? b.w - text : U(1);
        if (it->text) gfx_text(b.x + most(x, 0), b.y + U(1), it->text, GFX_FONT_PROP, scale_of(it), ink, -1);
    } else if (it->kind == GUI_KIND_ICON) {
        draw_icon(it, b, ink);
    } else if (it->kind == GUI_KIND_CANVAS) {
        if (it->draw) it->draw(b);
    } else if (it->kind == GUI_KIND_LIST) {
        draw_list(it, &w->state[i], b, focused);
    } else if (it->kind == GUI_KIND_BUTTON) {
        int wide = least(b.w, it->width ? U(it->width) : most(text + U(12), U(44)));
        int x = b.x + (b.w - wide) / 2, y = b.y + U(1), high = b.h - U(1);
        if (focused) gfx_fill_round_rect(x, y, wide, high, U(3), c->focus);
        else gfx_round_rect(x, y, wide, high, U(3), c->line);
        gfx_text(x + (wide - text) / 2, y + (high - U(7)) / 2, it->text, GFX_FONT_PROP, gui_scale, ink, -1);
    } else {
        int field = it->kind == GUI_KIND_FIELD, top = field ? U(1) : 0;
        int above = field ? top + (b.h - top - 8 * scale_of(it)) / 2 : U(1);
        if (focused) gfx_fill_rect(b.x, b.y + top, b.w, b.h - top, c->focus);
        if (it->text) gfx_text(b.x + U(1), b.y + above, it->text, GFX_FONT_PROP, scale_of(it), ink, -1);
        if (field) draw_field(w, it, control_box(w, i, b), focused);
        else draw_control(it, control_box(w, i, b), ink, line, fill);
    }
    if (!enabled(it)) grey_out(b, paper);
}

static void clip(GuiBox b) { gfx_clip(b.x, b.y, b.w, b.h); }

static void paint_window(const GuiWindow *w, GuiBox area, int on_top) {
    const GuiColors *c = &gui_colors;
    GuiBox b = w->box, v = inside(w);
    area = overlap(area, b);
    if (empty(area)) return;
    clip(area);
    gfx_clear(c->paper);
    if (w->dialog) {
        gfx_rect(b.x + 1, b.y + 1, b.w - 2, b.h - 2, c->line);
        b = box(b.x + 1, b.y + 1, b.w - 2, b.h - 2);
    }
    if (w->title) {
        gfx_fill_rect(b.x, b.y, b.w, TITLE_H, c->title);
        gfx_text(b.x + U(3), b.y + U(2), w->title, GFX_FONT_PROP, gui_scale, c->title_ink, -1);
    }
    if (w->tall > v.h && v.h > 4) {
        int size = most(v.h * v.h / w->tall, U(4));
        int at = least((v.h - size) * w->scroll / (w->tall - v.h), v.h - size);
        gfx_fill_rect(v.x + v.w - U(2), v.y + at, U(2), size, c->fill);
    }
    for (int i = 0; i < w->count; i++) {
        GuiBox at = on_screen(w, i);
        GuiBox part = overlap(overlap(at, v), area);
        if (empty(part)) continue;
        clip(part);
        draw_item(w, i, at, on_top && w->focus == i);
    }
}

static void paint(GuiBox area) {
    int from = g_windows - 1;
    while (from >= 0 && !covers(g_stack[from]->box, area)) from--;
    if (from < 0) {
        clip(area);
        gfx_clear(gui_colors.paper);
        from = 0;
    }
    for (int i = from; i < g_windows; i++) paint_window(g_stack[i], area, i == g_windows - 1);
}

/* ---- what has changed ---- */

static uint32_t hash_int(uint32_t h, uint32_t v) {
    for (int i = 0; i < 4; i++, v >>= 8) h = (h ^ (v & 0xFFu)) * 16777619u;
    return h;
}

static uint32_t hash_text(uint32_t h, const char *s) {
    if (s) while (*s) h = (h ^ (uint8_t)*s++) * 16777619u;
    return (h ^ 0xFFu) * 16777619u;              /* "ab","c" isn't "a","bc" */
}

static uint32_t hash_item(const GuiItem *it, GuiState *st, int focused) {
    uint32_t h = hash_text(2166136261u, it->text);
    h = hash_int(h, (uint32_t)(focused | (enabled(it) ? 2 : 0)));
    if (it->value) h = hash_int(h, (uint32_t)*it->value);
    if (it->unit) h = hash_text(h, it->unit);
    if (it->typed)
        for (int i = 0, n = typed_length(it); i < n; i++) h = hash_int(h, (uint8_t)it->typed[i]);
    if (it->names && it->kind != GUI_KIND_LIST && *it->value >= 0 && *it->value < names_of(it))
        h = hash_text(h, it->names[*it->value]);
    if (it->kind == GUI_KIND_LIST) {
        int lines = list_lines(st), count = names_of(it), top = st->top;
        if (*it->value >= 0 && *it->value < top) top = *it->value;
        if (*it->value < count) top = most(top, *it->value - lines + 1);
        top = most(least(top, count - lines), 0);
        st->top = (int16_t)top;
        h = hash_int(hash_int(h, (uint32_t)top), (uint32_t)count);
        for (int i = top; i < top + lines && i < count; i++) h = hash_text(h, it->names[i]);
    }
    return h;
}

static void look(void) {
    for (int n = 0; n < g_windows; n++) {
        GuiWindow *w = g_stack[n];
        int on_top = n == g_windows - 1;
        if (w->focus < 0 || !takes_keys(&w->items[w->focus])) set_focus(w, next_item(w, w->focus, 1));
        int typing = w->focus >= 0 && w->items[w->focus].kind == GUI_KIND_FIELD;
        if (typing) settle_field(w);
        uint32_t t = hash_text(2166136261u, w->title);
        if (t != w->seen) {
            w->seen = t;
            mark(box(w->box.x, w->box.y, w->box.w, TITLE_H + FRAME));
        }
        for (int i = 0; i < w->count; i++) {
            uint32_t h = hash_item(&w->items[i], &w->state[i], on_top && w->focus == i);
            if (typing && w->focus == i) h = hash_int(h, (uint32_t)w->cursor);
            if (h == w->state[i].seen) continue;
            w->state[i].seen = h;
            mark(overlap(on_screen(w, i), inside(w)));
        }
    }
}

/* ---- keys ---- */

/* By so many steps; a choice goes round. */
static void change(const GuiItem *it, int steps) {
    int was = *it->value;
    if (it->kind == GUI_KIND_CHOICE) {
        int n = names_of(it);
        if (n <= 0) return;
        *it->value = ((was + (steps < 0 ? -1 : 1)) % n + n) % n;
    } else {
        int64_t v = (int64_t)was + (int64_t)steps * (it->step ? it->step : 1);
        *it->value = v < it->min ? it->min : v > it->max ? it->max : (int)v;
    }
    if (*it->value != was && it->action) it->action();
}

/* Up and down in a list; 0: it's at the end already. */
static int move_in_list(const GuiItem *it, int by) {
    int was = *it->value, last = names_of(it) - 1;
    int to = most(least(was + by, last), 0);
    if (last < 0 || to == was) return 0;
    *it->value = to;
    return 1;
}

static void press(const GuiItem *it) {
    if (it->kind == GUI_KIND_CHOICE) { change(it, 1); return; }
    if (it->kind == GUI_KIND_CHECK) *it->value = !*it->value;
    if (it->action && it->kind != GUI_KIND_NUMBER && it->kind != GUI_KIND_SLIDER) it->action();
}

/* Keys for the field that has them; 0: not one of its. */
static int type_in(GuiWindow *w, const GuiItem *it, const InputEvent *e) {
    int length = typed_length(it), at = least(w->cursor, length);
    int types = e->text >= 32 && e->text < 127 && !(e->mods & (INPUT_CTRL | INPUT_ALT | INPUT_GUI));
    w->cursor = at;
    switch (types ? 0 : e->key) {
    case 0:                   if (types) insert(w, it, (char)e->text); break;
    case INPUT_KEY_BACKSPACE: if (at > 0) rub_out(it, w->cursor = at - 1); break;
    case INPUT_KEY_DELETE:    rub_out(it, at); break;
    case INPUT_KEY_LEFT:      w->cursor = most(at - 1, 0); break;
    case INPUT_KEY_RIGHT:     w->cursor = least(at + 1, length); break;
    case INPUT_KEY_HOME:      w->cursor = 0; break;
    case INPUT_KEY_END:       w->cursor = length; break;
    default: return 0;
    }
    focus_on(w, w->focus);                       /* it may have been out of view */
    return 1;
}

static void on_key(const InputEvent *e) {
    GuiWindow     *w = g_stack[g_windows - 1];
    const GuiItem *it = w->focus >= 0 && takes_keys(&w->items[w->focus]) ? &w->items[w->focus] : 0;
    int first = e->kind == INPUT_DOWN, away = out_of_view(w), by = 0, to;
    int adjusts = it && (it->kind == GUI_KIND_NUMBER || it->kind == GUI_KIND_SLIDER || it->kind == GUI_KIND_CHOICE);

    if (it && it->kind == GUI_KIND_FIELD && type_in(w, it, e)) return;
    switch (e->key) {
    case INPUT_KEY_ESCAPE:
        if (first && !w->stay) gui_hide(w);
        break;
    case INPUT_KEY_TAB:
        if (away) { focus_on(w, w->focus); break; }
        to = next_item(w, w->focus, e->mods & INPUT_SHIFT ? -1 : 1);
        if (to >= 0) focus_on(w, to);
        break;
    case INPUT_KEY_ENTER: case INPUT_KEY_PAD_ENTER: case INPUT_KEY_SPACE:
        if (away) focus_on(w, w->focus);         /* first show what it is */
        else if (first && it && it->kind == GUI_KIND_FIELD && !it->action) focus_on(w, next_item(w, w->focus, 1));
        else if (first && it) press(it);
        break;
    case INPUT_KEY_UP: case INPUT_KEY_DOWN:
        by = e->key == INPUT_KEY_UP ? -1 : 1;
        if (away) { scroll_to(w, w->scroll + by * ROW); break; }
        if (it && it->kind == GUI_KIND_LIST && move_in_list(it, by)) break;
        to = item_beyond(w, by);
        if (to >= 0) focus_on(w, to);
        else scroll_to(w, w->scroll + by * ROW);
        break;
    case INPUT_KEY_LEFT: case INPUT_KEY_RIGHT:
        by = e->key == INPUT_KEY_LEFT ? -1 : 1;
        if (away) break;
        if (adjusts) { change(it, by); break; }
        for (int i = w->focus + by; it && i >= 0 && i < w->count; i += by) {
            if (w->state[i].row != w->state[w->focus].row) break;
            if (takes_keys(&w->items[i])) { focus_on(w, i); break; }
        }
        break;
    case INPUT_KEY_PAGE_UP: case INPUT_KEY_PAGE_DOWN:
        by = e->key == INPUT_KEY_PAGE_UP ? 1 : -1;
        if (away) scroll_to(w, w->scroll - by * inside(w).h);
        else if (adjusts) change(it, by * 10);
        else if (it && it->kind == GUI_KIND_LIST) (void)move_in_list(it, -by * list_lines(&w->state[w->focus]));
        else scroll_to(w, w->scroll - by * inside(w).h);
        break;
    default: break;
    }
}

/* ---- running it ---- */

void gui_redraw(void) { mark(screen()); }

void gui_resize(int scale) {
    gui_scale = most(least(scale, GUI_MAX_SCALE), 1);
    for (int i = 0; i < g_windows; i++) {
        GuiWindow *w = g_stack[i];
        lay_out(w);
        w->scroll = 0;
        focus_on(w, w->focus);
    }
    gui_redraw();
}

void gui_hide(GuiWindow *w) {
    int at = g_windows - 1;
    while (at >= 0 && w && g_stack[at] != w) at--;
    if (at < 0) return;
    mark(g_stack[at]->box);
    for (g_windows--; at < g_windows; at++) g_stack[at] = g_stack[at + 1];
}

void gui_show(GuiWindow *w) {
    gui_hide(w);
    if (g_windows == GUI_MAX_WINDOWS) return;
    lay_out(w);
    set_focus(w, next_item(w, -1, 1));
    w->scroll = 0;
    g_stack[g_windows++] = w;
    mark(w->box);
}

int gui_open(void) {
    static const GuiColors k_mono = { 0, 1, 1, 0, 1, 0, 1, 1 };
    static const GuiColors k_color = { 231, 235, 24, 231, 31, 231, 240, 31 };
    int r = gfx_open();
    if (r < 0) return r;
    g_windows = g_areas = 0;
    gui_colors = gfx_screen.format == GFX_8BIT ? k_color : k_mono;
    int wide = gfx_screen.width, high = gfx_screen.height;
    gui_resize(gfx_screen.scale ? gfx_screen.scale : most(wide, high) >= 320 && least(wide, high) >= 200 ? 2 : 1);
    g_keys = input_open() >= 0;        /* without keys it can still show things */
    return 0;
}

void gui_close(void) {
    if (g_keys) input_close();
    g_keys = 0;
    gfx_close();
}

int gui_step(void) {
    InputEvent e;
    while (g_windows && g_keys && input_poll(&e))
        if (e.kind == INPUT_DOWN || e.kind == INPUT_REPEAT) {
            on_key(&e);
            /* The next key must find the focus where this one left it. */
            if (g_windows) look();
        }
    if (!g_windows) return 0;
    look();
    if (g_areas) {
        for (int i = 0; i < g_areas; i++) paint(g_area[i]);
        g_areas = 0;
        gfx_unclip();
        gfx_present(0);
    }
    _vm_sys1(SYS_SLEEP_TICKS, 10);
    return 1;
}
