/* ============================================================
 *  vm_host_term.c — the guests' console on a small screen
 *  See vm/vm_host_term.h. Public domain (CC0). No warranty.
 * ============================================================ */

#include "vm/vm_host_term.h"
#include "vm/vm_host_gfx.h"
#include "vm/vm_host_input.h"
#include "vm/vm_host_text_lcd.h"

#include <string.h>

/* Under the preemptive scheduler the guests write from tasks of their own, while
 * the host's draws. */
#if GARBAGE_SCHED_MODE == GARBAGE_SCHED_PREEMPTIVE
static void term_lock(void)   { vm_pre_lock(VM_LOCK_SCREEN); }
static void term_unlock(void) { vm_pre_unlock(VM_LOCK_SCREEN); }
#else
static void term_lock(void)   {}
static void term_unlock(void) {}
#endif

static int con_read(VmHostTransport *t, void *buf, unsigned cap) {
    term_lock();
    int n = (int)term_read(((VmHostTerm *)t->ctx)->term, buf, cap);
    term_unlock();
    return n;
}

static int con_write(VmHostTransport *t, const void *buf, unsigned n) {
    term_lock();
    term_write(((VmHostTerm *)t->ctx)->term, buf, n);
    term_unlock();
    return (int)n;
}

static int con_flush(VmHostTransport *t) { (void)t; return 0; }

/* Keys arrive as they're typed, and nothing echoes them, always. */
static int con_set_raw(VmHostTransport *t, bool enable) { (void)t; (void)enable; return 0; }

static bool con_size(VmHostTransport *t, int *rows, int *cols) {
    const Term *term = ((VmHostTerm *)t->ctx)->term;
    *rows = term->rows;
    *cols = term->cols;
    return true;
}

void vm_host_term_fit(const DisplayInfo *info, int scale, int *cols, int *rows) {
    if (scale < 1) scale = 1;
    *cols = info->width / (TERM_CELL_W * scale);
    *rows = info->height / (TERM_CELL_H * scale);
}

static void console(VmHostTerm *c, Term *term, Input *input) {
    c->term = term;
    c->input = input;
    c->away = true;                       /* as if a guest had just given it back */
    c->transport = (VmHostTransport){
        .read_nonblock = con_read, .write = con_write, .flush = con_flush,
        .set_raw = con_set_raw, .is_terminal = true, .ctx = c, .size = con_size,
    };
}

bool vm_host_term_init(VmHostTerm *c, Term *term, Display *display, Input *input, int scale) {
    int cols, rows;
    memset(c, 0, sizeof *c);
    if (scale < 1) scale = 1;
    vm_host_term_fit(&display->info, scale, &cols, &rows);
    if (term->cols > cols || term->rows > rows) return false;
    console(c, term, input);
    c->display = display;
    c->scale = scale;
    c->x = (display->info.width - term->cols * TERM_CELL_W * scale) / 2;
    c->y = (display->info.height - term->rows * TERM_CELL_H * scale) / 2;
    return true;
}

bool vm_host_term_init_text(VmHostTerm *c, Term *term, TextLcd *lcd, Input *input) {
    memset(c, 0, sizeof *c);
    if (term->cols > lcd->info.cols || term->rows > lcd->info.rows) return false;
    console(c, term, input);
    c->lcd = lcd;
    return true;
}

void vm_host_term_key(VmHostTerm *c, VmSystem *sys, uint8_t usage, bool down, uint32_t now_ms) {
    term_lock();
    uint8_t held = c->input->held_mods;
    if (down && usage == INPUT_KEY_BACKSPACE && (held & 0x11) && (held & 0x04)) {
        /* The one on this console: there may be a shell on another. */
        for (uint16_t vm = 0; vm < VM_SCHED_MAX_VMS; vm++)
            if (vm_host_get_transport_for_vm(vm) == &c->transport && vm_system_stop_child_of(sys, vm, 130)) break;
    } else {
        input_key(c->input, usage, down, now_ms);
    }
    term_unlock();
}

static void read_keys(VmHostTerm *c) {
    InputEvent e;
    if (vm_host_input_in_use()) { c->keys_away = true; return; }
    if (c->keys_away) {                   /* what was meant for the guest that had it */
        c->keys_away = false;
        input_restart(c->input);
    }
    while (input_read(c->input, &e)) (void)term_key(c->term, &e);
}

/* Characters go to characters: the terminal's own signs (boxes, blocks) have
 * none there, and the display shows its '?'. */
static bool poll_text(VmHostTerm *c, uint32_t now_ms) {
    Term *t = c->term;
    bool  waits = false;
    if (vm_host_text_lcd_in_use()) {
        c->away = true;
        return text_lcd_poll(c->lcd);
    }
    if (c->away) {
        text_lcd_reset(c->lcd);
        c->away = false;
        t->changed = true;
        c->last = now_ms - VM_TERM_HOLD_MS;
    }
    if (t->changed) {
        waits = now_ms - c->last < (t->hold ? VM_TERM_HOLD_MS : VM_TERM_FRAME_MS);
        if (!waits) {
            TextLcdCursor cursor = TEXT_LCD_NO_CURSOR;
            int at_row = 0, at_col = 0;
            for (int row = 0; row < t->rows; row++)
                for (int col = 0; col < t->cols; col++) {
                    TermCell cell = term_cell(t, row, col);
                    uint8_t  ch = cell.ch < 0x80 ? cell.ch : '?';
                    (void)text_lcd_write(c->lcd, (unsigned)col, (unsigned)row, &ch, 1);
                    if (cell.attrs & TERM_CURSOR) { cursor = TEXT_LCD_CURSOR_LINE; at_row = row; at_col = col; }
                }
            text_lcd_cursor(c->lcd, (unsigned)at_col, (unsigned)at_row, cursor);
            t->changed = t->whole = false;
            c->last = now_ms;
        }
    }
    return text_lcd_poll(c->lcd) || waits;
}

static bool poll(VmHostTerm *c, uint32_t now_ms) {
    read_keys(c);
    if (c->lcd) return poll_text(c, now_ms);
    if (vm_host_gfx_in_use()) {
        c->away = true;
        c->drawn = false;
        return false;
    }
    if (c->away) {
        if (!display_reset(c->display)) return true;
        c->away = false;
        term_redraw(c->term);
        c->last = now_ms - VM_TERM_HOLD_MS;
    }
    if (!c->drawn) {
        uint32_t since = now_ms - c->last;
        if (!c->term->changed && !c->term->whole) return false;
        if (since < (c->term->hold ? VM_TERM_HOLD_MS : VM_TERM_FRAME_MS)) return true;
        GfxSurface *s = display_draw(c->display);
        if (!s) return true;
        c->last = now_ms;
        c->drawn = term_draw(c->term, s, c->x, c->y, c->scale);
        if (!c->drawn) return false;
    }
    if (display_present(c->display, 0) == DISPLAY_BUSY) return true;
    c->drawn = false;
    return false;
}

bool vm_host_term_poll(VmHostTerm *c, uint32_t now_ms) {
    term_lock();
    bool more = poll(c, now_ms);
    term_unlock();
    return more;
}
