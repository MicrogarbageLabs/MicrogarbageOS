/* ============================================================
 *  term.c — a terminal on a small screen
 *  See term/term.h. Public domain (CC0). No warranty.
 * ============================================================ */

#include "term/term.h"
#include "term_glyphs.h"

#include <string.h>

enum { FG = 7, BG = 0 };             /* the default colours */

static const TermCell k_blank = { ' ', FG, BG, TERM_DEFAULT_FG | TERM_DEFAULT_BG };

static int clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

/* ---- lines ---- */

/* Row `r` of the screen; on the main screen, less than 0 is what has
 * scrolled off. */
static TermCell *line_of(const Term *t, int r) {
    if (t->on_alt) return t->alt + r * t->cols;
    int n = t->rows + t->history;
    return t->main + ((t->first + r + n) % n) * t->cols;
}

/* An erased cell keeps the background in use. */
static TermCell erased(const Term *t) {
    TermCell c = k_blank;
    c.bg = t->at.pen.bg;
    if (!(t->at.pen.attrs & TERM_DEFAULT_BG)) c.attrs &= (uint8_t)~TERM_DEFAULT_BG;
    return c;
}

static void fill(TermCell *to, int count, TermCell c) {
    while (count-- > 0) *to++ = c;
}

static void erase(Term *t, int row, int from, int to) {
    fill(line_of(t, row) + from, to - from, erased(t));
}

static void erase_rows(Term *t, int from, int to) {
    for (; from < to; from++) erase(t, from, 0, t->cols);
}

static void copy_row(Term *t, int to, int from) {
    memcpy(line_of(t, to), line_of(t, from), (size_t)t->cols * sizeof(TermCell));
}

/* Rows top..bottom move up n (down, if n < 0); blank ones come in. */
static void shift_rows(Term *t, int top, int bottom, int n) {
    int size = bottom - top;
    n = clamp(n, -size, size);
    if (n > 0 && !t->on_alt && top == 0 && bottom == t->rows) {
        /* The whole screen: turn the ring, and what goes is kept. */
        t->first = (t->first + n) % (t->rows + t->history);
        t->kept = clamp(t->kept + n, 0, t->history);
        if (t->view) t->view = clamp(t->view + n, 0, t->kept);    /* stay on what's being read */
        erase_rows(t, bottom - n, bottom);
        return;
    }
    if (n > 0) {
        for (int r = top; r < bottom - n; r++) copy_row(t, r, r + n);
        erase_rows(t, bottom - n, bottom);
    } else if (n < 0) {
        for (int r = bottom - 1; r >= top - n; r--) copy_row(t, r, r + n);
        erase_rows(t, top, top - n);
    }
}

/* ---- the cursor ---- */

static void go(Term *t, int row, int col) {
    t->at.row = (int16_t)clamp(row, 0, t->rows - 1);
    t->at.col = (int16_t)clamp(col, 0, t->cols - 1);
    t->at.wrap = false;
}

static void down(Term *t) {
    if (t->at.row == t->bottom - 1) shift_rows(t, t->top, t->bottom, 1);
    else if (t->at.row < t->rows - 1) t->at.row++;
    t->at.wrap = false;
}

static void up(Term *t) {
    if (t->at.row == t->top) shift_rows(t, t->top, t->bottom, -1);
    else if (t->at.row > 0) t->at.row--;
    t->at.wrap = false;
}

static void put(Term *t, uint8_t ch) {
    if (t->at.wrap) {
        t->at.col = 0;
        down(t);
    }
    TermCell c = t->at.pen;
    c.ch = ch;
    line_of(t, t->at.row)[t->at.col] = c;
    /* The last column: the next character wraps, not this one. */
    if (t->at.col < t->cols - 1) t->at.col++;
    else t->at.wrap = !t->no_wrap;
}

static void put_unicode(Term *t, uint32_t u) {
    if (u < 0x20 || (u >= 0x7F && u < 0xA0)) return;
    for (size_t i = 0; i < sizeof k_same / sizeof k_same[0]; i++)
        if (u == k_same[i].from) { u = k_same[i].to; break; }
    if (u < 0x7F) { put(t, (uint8_t)u); return; }
    uint8_t unknown = 0;
    for (int i = 0; i < GLYPH_COUNT; i++) {
        if (u == k_glyphs[i].unicode) { put(t, (uint8_t)(0x80 + i)); return; }
        if (k_glyphs[i].unicode == GLYPH_UNKNOWN) unknown = (uint8_t)(0x80 + i);
    }
    put(t, u >= 0xC0 && u <= 0xFF ? (uint8_t)k_unaccented[u - 0xC0] : unknown);
}

static void reset(Term *t) {
    t->on_alt = false;
    t->at = (TermCursor){ .pen = k_blank };
    t->saved = t->saved_main = t->at;
    t->top = 0;
    t->bottom = t->rows;
    t->cursor_hidden = t->no_wrap = t->app_keys = t->hold = false;
    t->kept = t->view = 0;
    erase_rows(t, 0, t->rows);
}

static void alternate(Term *t, bool on, bool with_cursor) {
    if (t->on_alt == on) return;
    if (on && with_cursor) t->saved_main = t->at;
    t->on_alt = on;
    t->view = 0;
    t->top = 0;
    t->bottom = t->rows;
    if (on) erase_rows(t, 0, t->rows);
    else if (with_cursor) t->at = t->saved_main;
}

/* ---- what's typed ---- */

/* All of it or none: half an escape sequence is worse than a key lost. */
static bool type(Term *t, const char *s, unsigned n) {
    if (n > TERM_INPUT - t->in_count) return false;
    while (n--) t->in[(t->in_head + t->in_count++) % TERM_INPUT] = (uint8_t)*s++;
    return true;
}

unsigned term_read(Term *t, void *out, unsigned max) {
    uint8_t *to = out;
    unsigned n = 0;
    for (; n < max && t->in_count; n++, t->in_count--) {
        to[n] = t->in[t->in_head];
        t->in_head = (t->in_head + 1u) % TERM_INPUT;
    }
    return n;
}

static unsigned number(char *to, unsigned v) {
    char digits[10];
    unsigned n = 0, i = 0;
    do digits[n++] = (char)('0' + v % 10u); while (v /= 10u);
    while (n) to[i++] = digits[--n];
    return i;
}

/* ESC [ a ; b end, leaving out what isn't needed: `a` when it and b are 1. */
static bool type_csi(Term *t, unsigned a, unsigned b, char end) {
    char s[24] = "\x1b[";
    unsigned n = 2;
    if (a > 1 || b > 1 || end == '~') n += number(s + n, a);
    if (b > 1) { s[n++] = ';'; n += number(s + n, b); }
    s[n++] = end;
    return type(t, s, n);
}

static unsigned utf8(char *to, uint32_t u) {
    if (u < 0x80) { to[0] = (char)u; return 1; }
    if (u < 0x800) {
        to[0] = (char)(0xC0 | (u >> 6));
        to[1] = (char)(0x80 | (u & 0x3F));
        return 2;
    }
    to[0] = (char)(0xE0 | ((u >> 12) & 0x0F));
    to[1] = (char)(0x80 | ((u >> 6) & 0x3F));
    to[2] = (char)(0x80 | (u & 0x3F));
    return 3;
}

/* What a key with Ctrl or Alt types: by its place, since such a key has no
 * text. 0: nothing. */
static char plain_char(unsigned key) {
    static const char k_rest[] = "\r\x1b\x7f\t -=[]\\\\;'`,./";   /* from Enter */
    if (key >= INPUT_KEY_A && key < INPUT_KEY_A + 26) return (char)('a' + (key - INPUT_KEY_A));
    if (key >= INPUT_KEY_1 && key < INPUT_KEY_0) return (char)('1' + (key - INPUT_KEY_1));
    if (key == INPUT_KEY_0) return '0';
    if (key >= INPUT_KEY_ENTER && key < INPUT_KEY_ENTER + sizeof k_rest - 1)
        return k_rest[key - INPUT_KEY_ENTER];
    return 0;
}

static bool type_moving(Term *t, unsigned key, unsigned mod) {
    static const uint8_t k_f[] = { 15, 17, 18, 19, 20, 21, 23, 24 };       /* F5 to F12 */
    char end = 0;
    switch (key) {
    case INPUT_KEY_UP:        end = 'A'; break;
    case INPUT_KEY_DOWN:      end = 'B'; break;
    case INPUT_KEY_RIGHT:     end = 'C'; break;
    case INPUT_KEY_LEFT:      end = 'D'; break;
    case INPUT_KEY_HOME:      end = 'H'; break;
    case INPUT_KEY_END:       end = 'F'; break;
    case INPUT_KEY_INSERT:    return type_csi(t, 2, mod, '~');
    case INPUT_KEY_DELETE:    return type_csi(t, 3, mod, '~');
    case INPUT_KEY_PAGE_UP:   return type_csi(t, 5, mod, '~');
    case INPUT_KEY_PAGE_DOWN: return type_csi(t, 6, mod, '~');
    default: break;
    }
    bool f1_to_4 = key >= INPUT_KEY_F1 && key < INPUT_KEY_F1 + 4;
    if (f1_to_4) end = (char)('P' + (key - INPUT_KEY_F1));
    if (end && mod == 1 && (f1_to_4 || t->app_keys)) return type(t, (char[]){ '\x1b', 'O', end }, 3);
    if (end) return type_csi(t, 1, mod, end);
    if (key >= INPUT_KEY_F1 + 4 && key < INPUT_KEY_F1 + 12)
        return type_csi(t, k_f[key - INPUT_KEY_F1 - 4], mod, '~');
    return false;
}

bool term_key(Term *t, const InputEvent *e) {
    if (e->kind != INPUT_DOWN && e->kind != INPUT_REPEAT) return false;
    bool ctrl = (e->mods & INPUT_CTRL) != 0, alt = (e->mods & INPUT_ALT) != 0;
    bool shift = (e->mods & INPUT_SHIFT) != 0, typed;
    char s[8];
    unsigned n = 0;

    if (shift && !ctrl && !alt && (e->key == INPUT_KEY_PAGE_UP || e->key == INPUT_KEY_PAGE_DOWN)) {
        int page = t->rows > 1 ? t->rows - 1 : 1;
        term_look(t, e->key == INPUT_KEY_PAGE_UP ? page : -page);
        return false;
    }
    if (e->mods & INPUT_GUI) return false;

    if (alt) s[n++] = '\x1b';
    if (e->key == INPUT_KEY_ENTER || e->key == INPUT_KEY_PAD_ENTER) s[n++] = '\r';
    else if (e->key == INPUT_KEY_BACKSPACE) s[n++] = ctrl ? '\b' : '\x7f';
    else if (e->key == INPUT_KEY_ESCAPE) s[n++] = '\x1b';
    else if (e->key == INPUT_KEY_TAB && shift) { s[n++] = '\x1b'; s[n++] = '['; s[n++] = 'Z'; }
    else if (e->text) n += utf8(s + n, e->text);
    else if (ctrl || alt) {
        char c = plain_char(e->key);
        if (!c) n = 0;
        else if (!ctrl) s[n++] = c >= 'a' && c <= 'z' && shift ? (char)(c - 32) : c;
        else if (c >= 'a' && c <= 'z') s[n++] = (char)(c & 0x1F);
        else if (c >= '[' && c <= ']') s[n++] = (char)(c & 0x1F);
        else if (c == ' ' || c == '2') s[n++] = 0;
        else if (c == '-' || c == '/') s[n++] = 0x1F;
        else if (c == '6') s[n++] = 0x1E;
        else s[n++] = c;
    } else n = 0;

    if (n) typed = type(t, s, n);
    else typed = type_moving(t, e->key, 1u + (shift ? 1u : 0u) + (alt ? 2u : 0u) + (ctrl ? 4u : 0u));
    if (typed && t->view) term_look(t, -t->view);
    return typed;
}

void term_look(Term *t, int lines) {
    int view = t->on_alt ? 0 : clamp(t->view + clamp(lines, -t->kept, t->kept), 0, t->kept);
    if (view != t->view) t->changed = true;
    t->view = view;
}

/* ---- escape sequences ---- */

enum { GROUND, ESC, ESC_SKIP, CSI, STRING, STRING_ESC };

/* The nearest of the 6x6x6 cube and the greys. */
static uint8_t nearest(unsigned r, unsigned g, unsigned b) {
    unsigned cr = r < 48 ? 0 : r < 115 ? 1 : (r - 35) / 40;
    unsigned cg = g < 48 ? 0 : g < 115 ? 1 : (g - 35) / 40;
    unsigned cb = b < 48 ? 0 : b < 115 ? 1 : (b - 35) / 40;
    if (cr == cg && cg == cb && r > 3 && r < 247) return (uint8_t)(232 + clamp(((int)r - 3) / 10, 0, 23));
    return (uint8_t)(16 + 36 * cr + 6 * cg + cb);
}

static void set_color(TermCell *pen, bool back, int color) {
    uint8_t flag = back ? TERM_DEFAULT_BG : TERM_DEFAULT_FG;
    if (color < 0) pen->attrs |= flag;
    else pen->attrs &= (uint8_t)~flag;
    *(back ? &pen->bg : &pen->fg) = (uint8_t)(color < 0 ? (back ? BG : FG) : color);
}

static void style(Term *t) {
    TermCell *pen = &t->at.pen;
    for (unsigned i = 0; i < t->param_count; i++) {
        unsigned p = t->param[i];
        if (p == 0) *pen = k_blank;
        else if (p == 1) pen->attrs |= TERM_BOLD;
        else if (p == 2) pen->attrs |= TERM_DIM;
        else if (p == 4) pen->attrs |= TERM_UNDERLINE;
        else if (p == 7) pen->attrs |= TERM_REVERSE;
        else if (p == 22) pen->attrs &= (uint8_t)~(TERM_BOLD | TERM_DIM);
        else if (p == 24) pen->attrs &= (uint8_t)~TERM_UNDERLINE;
        else if (p == 27) pen->attrs &= (uint8_t)~TERM_REVERSE;
        else if (p >= 30 && p <= 37) set_color(pen, false, (int)p - 30);
        else if (p >= 40 && p <= 47) set_color(pen, true, (int)p - 40);
        else if (p >= 90 && p <= 97) set_color(pen, false, (int)p - 82);
        else if (p >= 100 && p <= 107) set_color(pen, true, (int)p - 92);
        else if (p == 39 || p == 49) set_color(pen, p == 49, -1);
        else if (p == 38 || p == 48) {
            unsigned left = t->param_count - i;
            if (left >= 3 && t->param[i + 1] == 5) {
                set_color(pen, p == 48, (uint8_t)t->param[i + 2]);
                i += 2;
            } else if (left >= 5 && t->param[i + 1] == 2) {
                set_color(pen, p == 48, nearest((uint8_t)t->param[i + 2], (uint8_t)t->param[i + 3],
                                                (uint8_t)t->param[i + 4]));
                i += 4;
            } else return;                               /* cut short: no telling what follows */
        }
    }
}

static void private_mode(Term *t, unsigned mode, bool on) {
    switch (mode) {
    case 1:    t->app_keys = on; break;
    case 7:    t->no_wrap = !on; t->at.wrap = false; break;
    case 25:   t->cursor_hidden = !on; break;
    case 47:
    case 1047: alternate(t, on, false); break;
    case 1049: alternate(t, on, true); break;
    case 2026: t->hold = on; break;
    default:   break;                                    /* the mouse, and more */
    }
}

static void erase_screen(Term *t, unsigned what) {
    int row = t->at.row;
    if (what == 0) {
        erase(t, row, t->at.col, t->cols);
        erase_rows(t, row + 1, t->rows);
    } else if (what == 1) {
        erase_rows(t, 0, row);
        erase(t, row, 0, t->at.col + 1);
    } else if (what == 2) {
        erase_rows(t, 0, t->rows);
    } else if (what == 3) {
        t->kept = t->view = 0;
    }
}

/* n cells at the cursor go (n > 0) or come in; the rest of the line moves. */
static void shift_cells(Term *t, int n) {
    TermCell *line = line_of(t, t->at.row);
    int col = t->at.col, room = t->cols - col;
    n = clamp(n, -room, room);
    unsigned keep = (unsigned)(room - (n < 0 ? -n : n));
    if (n > 0) {
        memmove(line + col, line + col + n, keep * sizeof *line);
        erase(t, t->at.row, t->cols - n, t->cols);
    } else {
        memmove(line + col - n, line + col, keep * sizeof *line);
        erase(t, t->at.row, col, col - n);
    }
}

static void report(Term *t) {
    if (t->param[0] == 5) (void)type(t, "\x1b[0n", 4);
    if (t->param[0] == 6) {
        char s[24] = "\x1b[";
        unsigned n = 2;
        n += number(s + n, (unsigned)t->at.row + 1u);
        s[n++] = ';';
        n += number(s + n, (unsigned)t->at.col + 1u);
        s[n++] = 'R';
        (void)type(t, s, n);
    }
}

static void csi(Term *t, char end) {
    unsigned p0 = t->param[0];
    int n = p0 ? (int)p0 : 1, row = t->at.row, col = t->at.col;
    if (t->private_mark == '?') {
        if (end == 'h' || end == 'l')
            for (unsigned i = 0; i < t->param_count; i++) private_mode(t, t->param[i], end == 'h');
        return;
    }
    if (t->private_mark || t->intermediate) return;      /* the cursor's shape, say */
    bool in_region = row >= t->top && row < t->bottom;
    switch (end) {
    /* Up and down stop at the scrolling region's edge from inside it. */
    case 'A': go(t, clamp(row - n, in_region ? t->top : 0, t->rows), col); break;
    case 'B': case 'e': go(t, clamp(row + n, 0, (in_region ? t->bottom : t->rows) - 1), col); break;
    case 'C': case 'a': go(t, row, col + n); break;
    case 'D': go(t, row, col - n); break;
    case 'E': go(t, clamp(row + n, 0, (in_region ? t->bottom : t->rows) - 1), 0); break;
    case 'F': go(t, clamp(row - n, in_region ? t->top : 0, t->rows), 0); break;
    case 'G': case '`': go(t, row, n - 1); break;
    case 'd': go(t, n - 1, col); break;
    case 'H': case 'f': go(t, n - 1, (t->param[1] ? t->param[1] : 1) - 1); break;
    case 'J': erase_screen(t, p0); t->at.wrap = false; break;
    case 'K':
        if (p0 <= 2) erase(t, row, p0 ? 0 : col, p0 == 1 ? col + 1 : t->cols);
        t->at.wrap = false;
        break;
    case 'L': if (in_region) { shift_rows(t, row, t->bottom, -n); go(t, row, 0); } break;
    case 'M': if (in_region) {
        /* Not off the top of the screen: these lines aren't history. */
        int size = t->bottom - row;
        n = clamp(n, 0, size);
        for (int r = row; r < t->bottom - n; r++) copy_row(t, r, r + n);
        erase_rows(t, t->bottom - n, t->bottom);
        go(t, row, 0);
    } break;
    case 'P': shift_cells(t, n); t->at.wrap = false; break;
    case '@': shift_cells(t, -n); t->at.wrap = false; break;
    case 'X': erase(t, row, col, clamp(col + n, 0, t->cols)); t->at.wrap = false; break;
    case 'S': shift_rows(t, t->top, t->bottom, n); break;
    case 'T': shift_rows(t, t->top, t->bottom, -n); break;
    case 'r': {
        int top = n - 1, bottom = t->param[1] ? t->param[1] : t->rows;
        if (bottom > t->rows) bottom = t->rows;
        if (top + 1 < bottom) {
            t->top = (int16_t)top;
            t->bottom = (int16_t)bottom;
            go(t, 0, 0);
        }
        break;
    }
    case 's': t->saved = t->at; break;
    case 'u': t->at = t->saved; break;
    case 'm': style(t); break;
    case 'n': report(t); break;
    case 'c': if (!p0) (void)type(t, "\x1b[?6c", 5); break;
    default: break;
    }
}

static void escape(Term *t, char c) {
    t->state = GROUND;
    switch (c) {
    case '[':
        t->state = CSI;
        t->private_mark = t->intermediate = 0;
        t->param_count = 1;
        memset(t->param, 0, sizeof t->param);
        break;
    case ']': case 'P': case 'X': case '^': case '_': t->state = STRING; break;   /* a title, say */
    case '7': t->saved = t->at; break;
    case '8': t->at = t->saved; break;
    case 'D': down(t); break;
    case 'E': down(t); t->at.col = 0; break;
    case 'M': up(t); break;
    case 'c': reset(t); break;
    default:
        if (c >= ' ' && c <= '/') t->state = ESC_SKIP;   /* a character set: one more byte */
        break;
    }
}

static void control(Term *t, uint8_t c) {
    switch (c) {
    case '\b': if (t->at.col > 0) t->at.col--; t->at.wrap = false; break;
    case '\t': go(t, t->at.row, (t->at.col | 7) + 1); break;
    case '\n': case '\v': case '\f': down(t); t->at.col = 0; break;
    case '\r': t->at.col = 0; t->at.wrap = false; break;
    default: break;
    }
}

static void csi_byte(Term *t, uint8_t c) {
    if (c >= '0' && c <= '9') {
        uint16_t *p = &t->param[t->param_count - 1];
        *p = (uint16_t)clamp(*p * 10 + (c - '0'), 0, 9999);
    } else if (c == ';' || c == ':') {
        if (t->param_count < TERM_PARAMS) t->param_count++;
        else t->param[TERM_PARAMS - 1] = 0;
    } else if (c >= '<' && c <= '?') t->private_mark = c;
    else if (c >= ' ' && c <= '/') t->intermediate = c;
    else if (c >= '@') {
        t->state = GROUND;
        csi(t, (char)c);
    }
}

static void printed(Term *t, uint8_t c) {
    if (t->more && (c & 0xC0) == 0x80) {
        t->unicode = t->unicode << 6 | (c & 0x3Fu);
        if (!--t->more) put_unicode(t, t->unicode);
        return;
    }
    if (t->more) { t->more = 0; put_unicode(t, 0xFFFD); }   /* cut short */
    if (c < 0x80) put_unicode(t, c);
    else if (c >= 0xC2 && c < 0xE0) { t->unicode = c & 0x1Fu; t->more = 1; }
    else if (c >= 0xE0 && c < 0xF0) { t->unicode = c & 0x0Fu; t->more = 2; }
    else if (c >= 0xF0 && c < 0xF5) { t->unicode = c & 0x07u; t->more = 3; }
    else put_unicode(t, 0xFFFD);
}

void term_write(Term *t, const void *text, size_t bytes) {
    const uint8_t *p = text;
    if (bytes) t->changed = true;
    for (; bytes--; p++) {
        uint8_t c = *p;
        if (t->state == STRING || t->state == STRING_ESC) {
            /* To BEL or ESC \, and not shown. */
            if (c == '\a' || c == 0x18 || (t->state == STRING_ESC && c == '\\')) t->state = GROUND;
            else t->state = c == 0x1B ? STRING_ESC : STRING;
        }
        else if (c == 0x1B) { t->state = ESC; t->more = 0; }
        else if (c == 0x18 || c == 0x1A) t->state = GROUND;
        else if (c < 0x20) { t->more = 0; control(t, c); }  /* even inside a sequence */
        else if (t->state == GROUND) printed(t, c);
        else if (t->state == ESC) escape(t, (char)c);
        else if (t->state == ESC_SKIP) t->state = c <= '/' ? ESC_SKIP : GROUND;
        else csi_byte(t, c);
    }
}

/* ---- drawing ---- */

/* On a 1-bit screen a colour is ink when it's bright enough to have been
 * meant to show. */
static bool bright(uint8_t c) {
    if (c < 16) return c != 0 && c != 8;
    if (c >= 232) return c >= 244;
    c -= 16;
    return c / 36 >= 2 || c / 6 % 6 >= 2 || c % 6 >= 3;
}

/* The colours to draw it in, and on 1-bit whether it's drawn at all. */
static void colors(const TermCell *c, uint8_t format, uint8_t *fg, uint8_t *bg) {
    uint8_t f = c->fg, b = c->bg;
    bool swap = ((c->attrs & TERM_REVERSE) != 0) != ((c->attrs & TERM_CURSOR) != 0);
    bool block = c->ch >= 0x80 && c->ch < 0x80 + GLYPH_BLOCKS;
    if (format == GFX_1BIT) {
        /* Text is always legible: ink on paper, or the other way on a bright
         * background. Blocks are pictures: each part as bright as it is. */
        b = bright(b);
        f = block ? bright(f) : !b;
    } else {
        if (c->attrs & TERM_DIM) f = f < 8 || f == 15 ? 8 : f < 16 ? (uint8_t)(f - 8) : f;
        else if ((c->attrs & TERM_BOLD) && f < 8) f = (uint8_t)(f + 8);
        if ((c->attrs & TERM_CURSOR) && f == b) f = b == 15 ? 0 : 15;
    }
    if (format == GFX_1BIT && (c->attrs & TERM_CURSOR) && f == b) f = !b;
    *fg = swap ? b : f;
    *bg = swap ? f : b;
}

static void draw_sign(GfxSurface *s, int x, int y, int scale, const TermGlyph *g, uint8_t fg, uint8_t bg) {
    gfx_fill(s, x, y, TERM_CELL_W * scale, TERM_CELL_H * scale, bg);
    for (int r = 0; r < TERM_CELL_H; r++) {
        for (int c = 0; c < TERM_CELL_W; ) {
            int from = c;
            while (c < TERM_CELL_W && (g->rows[r] & (0x80u >> c))) c++;
            if (c > from) gfx_fill(s, x + from * scale, y + r * scale, (c - from) * scale, scale, fg);
            else c++;
        }
    }
}

/* What belongs on the surface at a place. */
TermCell term_cell(const Term *t, int row, int col) {
    TermCell c = line_of(t, row - t->view)[col];
    if (!t->view && !t->cursor_hidden && row == t->at.row && col == t->at.col) c.attrs |= TERM_CURSOR;
    return c;
}

static bool same(TermCell a, TermCell b) {
    return a.ch == b.ch && a.fg == b.fg && a.bg == b.bg && a.attrs == b.attrs;
}

static bool draw_row(Term *t, GfxSurface *s, int row, int x, int y, int scale) {
    TermCell *shown = t->shown + row * t->cols;
    char run[64];
    bool drew = false;
    for (int col = 0; col < t->cols; ) {
        TermCell c = term_cell(t, row, col);
        if (!t->whole && same(c, shown[col])) { col++; continue; }
        uint8_t fg, bg;
        int from = col, n = 0;
        colors(&c, s->format, &fg, &bg);
        drew = true;
        if (c.ch >= 0x80) {
            draw_sign(s, x + col * TERM_CELL_W * scale, y, scale, &k_glyphs[c.ch - 0x80], fg, bg);
            shown[col++] = c;
            n = 1;
        } else {
            /* As many as look alike and need it, together. */
            TermCell next = c;
            do {
                run[n++] = (char)next.ch;
                shown[col++] = next;
                if (col == t->cols || n == (int)sizeof run) break;
                next = term_cell(t, row, col);
            } while (next.ch < 0x80 && next.fg == c.fg && next.bg == c.bg && next.attrs == c.attrs &&
                     (t->whole || !same(next, shown[col])));
            gfx_text(s, x + from * TERM_CELL_W * scale, y, run, (unsigned)n, GFX_FONT_MONO, scale, fg, bg, true);
        }
        if (c.attrs & TERM_UNDERLINE)
            gfx_fill(s, x + from * TERM_CELL_W * scale, y + (TERM_CELL_H - 1) * scale,
                     n * TERM_CELL_W * scale, scale, fg);
    }
    return drew;
}

bool term_draw(Term *t, GfxSurface *s, int x, int y, int scale) {
    bool drew = false;
    if (!t->changed && !t->whole) return false;
    if (scale < 1) scale = 1;
    for (int r = 0; r < t->rows; r++) drew |= draw_row(t, s, r, x, y + r * TERM_CELL_H * scale, scale);
    t->changed = t->whole = false;
    return drew;
}

void term_redraw(Term *t) { t->whole = true; }

/* ---- */

bool term_init(Term *t, int cols, int rows, int history, TermCell *cells, size_t count) {
    memset(t, 0, sizeof *t);
    if (cols < 1 || rows < 1 || history < 0 || cols > 1024 || rows > 1024 || history > 16384 ||
        !cells || count < TERM_CELLS(cols, rows, history)) return false;
    t->cols = (int16_t)cols;
    t->rows = (int16_t)rows;
    t->history = (int16_t)history;
    t->main = cells;
    t->alt = t->main + (size_t)cols * (size_t)(rows + history);
    t->shown = t->alt + (size_t)cols * (size_t)rows;
    fill(cells, (int)TERM_CELLS(cols, rows, history), k_blank);
    reset(t);
    t->changed = t->whole = true;
    return true;
}
