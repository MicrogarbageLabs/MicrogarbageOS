/* ============================================================
 *  test_term.c — the terminal: what's printed, typed and drawn
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#define HXTESTS_IMPLEMENTATION
#define HXTESTS_SUITE "term"
#include "hxtests.h"

#include "input/input.h"
#include "term/term.h"

#include <stdio.h>
#include <string.h>

#define E "\x1b"
enum { COLS = 10, ROWS = 4, HIST = 6 };

static TermCell g_cells[TERM_CELLS(COLS, ROWS, HIST)];
static Term     T;

static void start(void) { HXREQUIRE(term_init(&T, COLS, ROWS, HIST, g_cells, sizeof g_cells / sizeof g_cells[0])); }
static void out(const char *s) { term_write(&T, s, strlen(s)); }

/* The screen as text: rows joined by '|', trailing blanks left out; signs
 * beyond ASCII are '*'. */
static const char *screen(void) {
    static char s[(COLS + 1) * ROWS + 1];
    char *p = s;
    for (int r = 0; r < T.rows; r++) {
        char *end = p;
        for (int c = 0; c < T.cols; c++) {
            uint8_t ch = term_cell(&T, r, c).ch;
            *p++ = ch >= 0x80 ? '*' : (char)ch;
            if (ch != ' ') end = p;
        }
        p = end;
        *p++ = '|';
    }
    p[-1] = 0;
    return s;
}

#define SCREEN(want) HXCHECK_EQ_STR(want, screen())
#define AT(r, c) do { HXCHECK_EQ_INT(r, T.at.row); HXCHECK_EQ_INT(c, T.at.col); } while (0)

static void shows(const char *text, const char *want) {
    start();
    out(text);
    HXCHECK_EQ_STR(want, screen());
}

HXTEST(sizes) {
    start();
    HXCHECK(!term_init(&T, COLS, ROWS, HIST, g_cells, sizeof g_cells / sizeof g_cells[0] - 1));
    HXCHECK(!term_init(&T, 0, ROWS, 0, g_cells, 100));
    HXCHECK(!term_init(&T, COLS, 0, 0, g_cells, 100));
    HXCHECK(!term_init(&T, COLS, ROWS, -1, g_cells, 1000));
    HXCHECK(term_init(&T, 1, 1, 0, g_cells, 3));         /* the smallest there is */
    out("ab\ncd" E "[5L" E "[5M" E "[9@" E "[9P" E "[9X" E "[2T" E "[2S");
}

HXTEST(lines) {
    shows("ab\ncd", "ab|cd||");
    AT(1, 2);
    shows("ab\r\ncd", "ab|cd||");
    shows("abc\rx", "xbc|||");
    shows("abc\b\bx", "axc|||");
    shows("\b\bx", "x|||");
    shows("a\tb\tc", "a       bc|||");                    /* the last column is as far as it goes */
    shows("a\x07\x01" "b", "ab|||");
}

HXTEST(wrapping) {
    shows("0123456789", "0123456789|||");
    AT(0, 9);                                            /* still there, not on the next row */
    out("a");
    SCREEN("0123456789|a||");
    AT(1, 1);
    shows("0123456789\nb", "0123456789|b||");            /* one new line, not two */
    shows("0123456789\rb", "b123456789|||");
    shows("0123456789 \rb", "0123456789|b||");           /* how a line editor makes it wrap */
    shows(E "[?7l0123456789ab", "012345678b|||");
    shows(E "[?7l0123456789" E "[?7hab", "012345678a|b||");
    shows("0123456789" E "[Ka", "012345678a|||");
}

HXTEST(scrolling_and_looking_back) {
    shows("1\n2\n3\n4\n5\n6", "3|4|5|6");
    HXCHECK_EQ_INT(2, T.kept);
    term_look(&T, 1);
    SCREEN("2|3|4|5");
    out("\n7");                                          /* what's being read stays put */
    SCREEN("2|3|4|5");
    term_look(&T, 100);
    SCREEN("1|2|3|4");
    term_look(&T, -1);
    SCREEN("2|3|4|5");
    term_look(&T, -100);
    SCREEN("4|5|6|7");
    out("\n8\n9\na\nb\nc\nd\ne\nf\ng\nh");               /* more than is kept */
    SCREEN("e|f|g|h");
    HXCHECK_EQ_INT(HIST, T.kept);
    term_look(&T, 100);
    SCREEN("8|9|a|b");
    out("\ni");                                          /* the oldest goes from under the reader */
    SCREEN("9|a|b|c");
    out(E "[3J");
    HXCHECK_EQ_INT(0, T.kept);
    SCREEN("f|g|h|i");
    /* None kept at all. */
    HXREQUIRE(term_init(&T, COLS, ROWS, 0, g_cells, sizeof g_cells / sizeof g_cells[0]));
    out("1\n2\n3\n4\n5\n6\n7\n8\n9");
    term_look(&T, 5);
    SCREEN("6|7|8|9");
}

HXTEST(moving) {
    start();
    out(E "[3;4H"); AT(2, 3);
    out(E "[A"); AT(1, 3);
    out(E "[2B"); AT(3, 3);
    out(E "[2C"); AT(3, 5);
    out(E "[D"); AT(3, 4);
    out(E "[99A" E "[99D"); AT(0, 0);
    out(E "[99;99H"); AT(3, 9);
    out(E "[H"); AT(0, 0);
    out(E "[0;0f"); AT(0, 0);
    out(E "[2E"); AT(2, 0);
    out("ab" E "[F"); AT(1, 0);
    out(E "[5G"); AT(1, 4);
    out(E "[3d"); AT(2, 4);
    out(E "7" E "[H" E "8"); AT(2, 4);
    out(E "[s" E "[H" E "[u"); AT(2, 4);
    out(E "M"); AT(1, 4);
    out(E "D"); AT(2, 4);
    out(E "E"); AT(3, 0);
    shows("0123456789" E "[Db", "01234567b9|||");        /* moving ends a pending wrap */
}

HXTEST(erasing) {
#define FULL "aaaa\nbbbb\ncccc\ndddd" E "[2;3H"
    shows(FULL E "[J",  "aaaa|bb||");
    shows(FULL E "[1J", "|   b|cccc|dddd");
    shows(FULL E "[2J", "|||");
    AT(1, 2);
    shows(FULL E "[K",  "aaaa|bb|cccc|dddd");
    shows(FULL E "[1K", "aaaa|   b|cccc|dddd");
    shows(FULL E "[2K", "aaaa||cccc|dddd");
    shows(FULL E "[X",  "aaaa|bb b|cccc|dddd");
    shows(FULL E "[99X", "aaaa|bb|cccc|dddd");
    shows("abcdef" E "[3G" E "[2P", "abef|||");
    shows("abcdef" E "[3G" E "[2@", "ab  cdef|||");
    shows("0123456789" E "[3G" E "[3@", "01   23456|||");
    shows("0123456789" E "[3G" E "[99P", "01|||");
    start();
    out(E "[44m" E "[K");                                /* in the background in use */
    HXCHECK_EQ_INT(4, term_cell(&T, 0, 5).bg);
}

HXTEST(inserting_and_regions) {
    shows(FULL E "[L",  "aaaa||bbbb|cccc");
    shows(FULL E "[M",  "aaaa|cccc|dddd|");
    shows("1\n2\n3\n4" E "[H" E "[2M", "3|4||");
    HXCHECK_EQ_INT(0, T.kept);                           /* deleted, not scrolled off */
    shows("1\n2\n3\n4" E "[2S", "3|4||");
    shows("1\n2\n3\n4" E "[T", "|1|2|3");
    shows("1\n2\n3\n4" E "[H" E "M", "|1|2|3");
    shows("1\n2\n3\n4" E "[2;3r" E "[3H\nx", "1|3|x|4");
    HXCHECK_EQ_INT(0, T.kept);
    shows("1\n2\n3\n4" E "[2;3r" E "[2H" E "My", "1|y|2|4");
    shows("1\n2\n3\n4" E "[2;3r" E "[4H\nx", "1|2|3|x");    /* below it: nothing scrolls */
    shows("1\n2\n3\n4" E "[2;3r" E "[4H" E "[L", "1|2|3|4");
    start();
    out(E "[2;3r" E "[3H" E "[9A"); AT(1, 0);
    out(E "[9B"); AT(2, 0);
    out(E "[3;2r"); HXCHECK_EQ_INT(1, T.top);            /* nonsense: as it was */
    out(E "[r"); HXCHECK_EQ_INT(4, T.bottom);
}

HXTEST(colors) {
    TermCell c;
    start();
    out("a" E "[1;31;44mb" E "[22;39;49mc" E "[97;100md" E "[38;5;200me" E "[48;2;255;0;0mf" E "[0mg" E "[4;7;2mh" E "[24;27mi");
    c = term_cell(&T, 0, 0);
    HXCHECK_EQ_INT(TERM_DEFAULT_FG | TERM_DEFAULT_BG, c.attrs);
    c = term_cell(&T, 0, 1);
    HXCHECK_EQ_INT(1, c.fg); HXCHECK_EQ_INT(4, c.bg); HXCHECK_EQ_INT(TERM_BOLD, c.attrs);
    c = term_cell(&T, 0, 2);
    HXCHECK_EQ_INT(7, c.fg); HXCHECK_EQ_INT(0, c.bg); HXCHECK_EQ_INT(TERM_DEFAULT_FG | TERM_DEFAULT_BG, c.attrs);
    c = term_cell(&T, 0, 3); HXCHECK_EQ_INT(15, c.fg); HXCHECK_EQ_INT(8, c.bg);
    c = term_cell(&T, 0, 4); HXCHECK_EQ_INT(200, c.fg);
    c = term_cell(&T, 0, 5); HXCHECK_EQ_INT(196, c.bg);
    c = term_cell(&T, 0, 6); HXCHECK_EQ_INT(TERM_DEFAULT_FG | TERM_DEFAULT_BG, c.attrs);
    c = term_cell(&T, 0, 7);
    HXCHECK_EQ_INT(TERM_DEFAULT_FG | TERM_DEFAULT_BG | TERM_UNDERLINE | TERM_REVERSE | TERM_DIM, c.attrs);
    c = term_cell(&T, 0, 8);
    HXCHECK_EQ_INT(TERM_DEFAULT_FG | TERM_DEFAULT_BG | TERM_DIM, c.attrs);
    out(E "[m" E "[38;5m" E "[38;2;1;2mj");              /* cut short */
    HXCHECK_EQ_INT(7, term_cell(&T, 0, 9).fg);
}

HXTEST(alternate_screen) {
    shows("one\ntwo" E "[?1049h", "|||");
    out(E "[Hgame\n\n\n\n\nx");
    SCREEN("|||x");
    HXCHECK_EQ_INT(0, T.kept);
    out(E "[?1049l!");
    SCREEN("one|two!||");
    out("?" E "[?1049l" ".");                            /* twice does no harm */
    SCREEN("one|two!?.||");
    out(E "[?1049h" "x" E "[?1049h" "y");
    SCREEN("|      xy||");
    out(E "[?1049l" ",");
    SCREEN("one|two!?.,||");
    out(E "[?1049hA" E "c");                             /* a reset leaves it too */
    SCREEN("|||");
    HXCHECK(!T.on_alt);
}

HXTEST(skipped) {
    shows(E "[2 qa" E "]0;a title\x07" "b" E "]2;x" E "\\c" E "(Bd" E "[>1;2me" E "[?1002hf" E "=g", "abcdefg|||");
    shows(E "[1;2;3;4;5;6;7;8;9;10;11;12;13;14;15;16;17;18;19;20;999999999999mx", "x|||");
    shows(E "[3\x18" "ab", "ab|||");                     /* called off */
    shows(E "[3" E "[2Cx", "  x|||");
}

HXTEST(unicode) {
    shows("\xe2\x96\x88\xe2\x94\x8c\xc2\xa3", "***|||");
    HXCHECK(term_cell(&T, 0, 0).ch != term_cell(&T, 0, 1).ch);
    shows("caf\xc3\xa9 \xe2\x80\x9cq\xe2\x80\x9d", "cafe \"q\"|||");
    shows("\xf0\x9f\x98\x80!", "*!|||");                 /* one it doesn't have: one box */
    shows("\xff" "a\xe2\x96" "b\xe2\x96\n" "c", "*a*b|c||");
    start();
    term_write(&T, "\xe2", 1); term_write(&T, "\x96", 1); term_write(&T, "\x88x", 2);
    SCREEN("*x|||");
}

/* ---- keys ---- */

static const char *typed(unsigned key, unsigned mods, uint32_t text) {
    static char s[TERM_INPUT + 1];
    InputEvent e = { .kind = INPUT_DOWN, .mods = (uint8_t)mods, .key = (uint16_t)key, .text = text };
    term_key(&T, &e);
    s[term_read(&T, s, TERM_INPUT)] = 0;
    return s;
}
#define TYPES(want, key, mods, text) HXCHECK_EQ_STR(want, typed(key, mods, text))
#define LETTER(c) (INPUT_KEY_A + ((c) - 'a'))

HXTEST(keys) {
    start();
    TYPES("a", LETTER('a'), 0, 'a');
    TYPES("\xc2\xa3", INPUT_KEY_1 + 2, INPUT_SHIFT, 0xA3);
    TYPES("\r", INPUT_KEY_ENTER, 0, '\n');
    TYPES("\r", INPUT_KEY_PAD_ENTER, 0, '\n');
    TYPES("\t", INPUT_KEY_TAB, 0, '\t');
    TYPES(E "[Z", INPUT_KEY_TAB, INPUT_SHIFT, '\t');
    TYPES("\x7f", INPUT_KEY_BACKSPACE, 0, 0);
    TYPES(E, INPUT_KEY_ESCAPE, 0, 0);
    TYPES("\x03", LETTER('c'), INPUT_CTRL, 0);
    TYPES("\x1c", 0x31, INPUT_CTRL, 0);
    TYPES("\x1f", 0x38, INPUT_CTRL, 0);
    TYPES(E "x", LETTER('x'), INPUT_ALT, 0);
    TYPES(E "X", LETTER('x'), INPUT_ALT | INPUT_SHIFT, 0);
    TYPES(E ";", 0x33, INPUT_ALT, 0);
    TYPES(E "\x03", LETTER('c'), INPUT_ALT | INPUT_CTRL, 0);
    TYPES("", LETTER('l'), INPUT_GUI, 0);
    TYPES("", INPUT_KEY_LEFT_SHIFT, INPUT_SHIFT, 0);
    TYPES("", INPUT_KEY_LEFT_CTRL, INPUT_CTRL, 0);

    TYPES(E "[A", INPUT_KEY_UP, 0, 0);
    TYPES(E "[D", INPUT_KEY_LEFT, 0, 0);
    TYPES(E "[1;5C", INPUT_KEY_RIGHT, INPUT_CTRL, 0);
    TYPES(E "[1;4B", INPUT_KEY_DOWN, INPUT_SHIFT | INPUT_ALT, 0);
    TYPES(E "[H", INPUT_KEY_HOME, 0, 0);
    TYPES(E "[F", INPUT_KEY_END, 0, 0);
    TYPES(E "[3~", INPUT_KEY_DELETE, 0, 0);
    TYPES(E "[5~", INPUT_KEY_PAGE_UP, 0, 0);
    TYPES(E "[6;5~", INPUT_KEY_PAGE_DOWN, INPUT_CTRL, 0);
    TYPES(E "OP", INPUT_KEY_F1, 0, 0);
    TYPES(E "[1;2S", INPUT_KEY_F1 + 3, INPUT_SHIFT, 0);
    TYPES(E "[15~", INPUT_KEY_F1 + 4, 0, 0);
    TYPES(E "[24~", INPUT_KEY_F1 + 11, 0, 0);
    out(E "[?1h"); TYPES(E "OA", INPUT_KEY_UP, 0, 0);
    out(E "[?1l"); TYPES(E "[A", INPUT_KEY_UP, 0, 0);

    InputEvent up = { .kind = INPUT_UP, .key = LETTER('a') };
    HXCHECK(!term_key(&T, &up));
    HXCHECK_EQ_INT(0, (int)T.in_count);
}

HXTEST(keys_that_look_back) {
    shows("1\n2\n3\n4\n5\n6", "3|4|5|6");
    TYPES("", INPUT_KEY_PAGE_UP, INPUT_SHIFT, 0);
    SCREEN("1|2|3|4");
    TYPES("a", LETTER('a'), 0, 'a');                     /* typing comes back */
    SCREEN("3|4|5|6");
}

HXTEST(a_full_buffer_takes_whole_keys_only) {
    char s[TERM_INPUT];
    InputEvent a = { .kind = INPUT_DOWN, .key = LETTER('a'), .text = 'a' }, up = { .kind = INPUT_DOWN, .key = INPUT_KEY_UP };
    start();
    for (int i = 0; i < TERM_INPUT - 2; i++) HXREQUIRE(term_key(&T, &a));
    HXCHECK(!term_key(&T, &up));
    HXCHECK(term_key(&T, &a));
    HXCHECK_EQ_INT(5, (int)term_read(&T, s, 5));
    HXCHECK(term_key(&T, &up));                          /* round the end */
    HXCHECK_EQ_INT(TERM_INPUT - 6 + 3, (int)term_read(&T, s, sizeof s));
    HXCHECK_EQ_MEM("a" E "[A", s + TERM_INPUT - 7, 4);
}

HXTEST(answers) {
    char s[32];
    start();
    out("ab\nc" E "[6n");
    s[term_read(&T, s, 31)] = 0;
    HXCHECK_EQ_STR(E "[2;2R", s);
    out(E "[5n");
    s[term_read(&T, s, 31)] = 0;
    HXCHECK_EQ_STR(E "[0n", s);
}

/* ---- drawing ---- */

static uint8_t    g_px[2][GFX_BYTES(2 * COLS * TERM_CELL_W + 8, 2 * ROWS * TERM_CELL_H + 8, 8)];
static GfxSurface g_s[2];

static void surfaces(unsigned format) {
    memset(g_px, 0, sizeof g_px);
    for (int i = 0; i < 2; i++)
        HXREQUIRE(gfx_surface_init(&g_s[i], g_px[i], 2 * COLS * TERM_CELL_W + 8, 2 * ROWS * TERM_CELL_H + 8, format));
}

HXTEST(drawn_as_text) {
    start();
    surfaces(GFX_8BIT);
    out("Hi" E "[1;31;44m!" E "[0;4mu" E "[0;7mr" E "[m\n" E "[?25l");
    HXCHECK(term_draw(&T, &g_s[0], 3, 2, 1));
    HXCHECK(!term_draw(&T, &g_s[0], 3, 2, 1));           /* nothing new */
    gfx_text(&g_s[1], 3, 2, "Hi", 2, GFX_FONT_MONO, 1, 7, 0, true);
    gfx_text(&g_s[1], 15, 2, "!", 1, GFX_FONT_MONO, 1, 9, 4, true);
    gfx_text(&g_s[1], 21, 2, "u", 1, GFX_FONT_MONO, 1, 7, 0, true);
    gfx_fill(&g_s[1], 21, 9, 6, 1, 7);
    gfx_text(&g_s[1], 27, 2, "r", 1, GFX_FONT_MONO, 1, 0, 7, true);
    HXCHECK_EQ_MEM(g_px[1], g_px[0], sizeof g_px[0]);
}

HXTEST(drawn_in_ink) {
    start();
    surfaces(GFX_1BIT);
    /* Dark text still shows; a bright background turns it over; blocks are as
     * bright as their colours. */
    out(E "[?25l" E "[30ma" E "[0;42mb" E "[0;44;30m\xe2\x96\x80" E "[0;32m\xe2\x96\x88" E "[30m\xe2\x96\x88");
    term_draw(&T, &g_s[0], 0, 0, 2);
    gfx_text(&g_s[1], 0, 0, "a", 1, GFX_FONT_MONO, 2, 1, 0, true);
    gfx_text(&g_s[1], 12, 0, "b", 1, GFX_FONT_MONO, 2, 0, 1, true);
    gfx_fill(&g_s[1], 24, 8, 12, 8, 1);
    gfx_fill(&g_s[1], 36, 0, 12, 16, 1);
    HXCHECK_EQ_MEM(g_px[1], g_px[0], sizeof g_px[0]);
}

HXTEST(the_cursor_shows_and_hides) {
    start();
    surfaces(GFX_1BIT);
    out("a");
    term_draw(&T, &g_s[0], 0, 0, 1);
    for (int y = 0; y < 8; y++)
        for (int x = 6; x < 12; x++) HXCHECK_EQ_INT(1, gfx_get(&g_s[0], x, y));
    out("\x1b[?25l");
    HXCHECK(term_draw(&T, &g_s[0], 0, 0, 1));
    HXCHECK_EQ_INT(0, gfx_get(&g_s[0], 8, 4));
    /* On a cell of one colour it still shows. */
    out(E "[?25h" E "[37;47m \b");
    term_draw(&T, &g_s[0], 0, 0, 1);
    HXCHECK_EQ_INT(0, gfx_get(&g_s[0], 8, 4));
    start();
    surfaces(GFX_8BIT);
    out(E "[42;32m \b");
    term_draw(&T, &g_s[0], 0, 0, 1);
    HXCHECK(gfx_get(&g_s[0], 2, 4) != 2);
}

HXTEST(looking_back_is_drawn) {
    start();
    surfaces(GFX_1BIT);
    out("1\n2\n3\n4\n5");
    term_draw(&T, &g_s[0], 0, 0, 1);
    term_look(&T, 1);
    HXCHECK(term_draw(&T, &g_s[0], 0, 0, 1));
    term_look(&T, 1);                                    /* there's no more */
    HXCHECK(!term_draw(&T, &g_s[0], 0, 0, 1));
}

/* Drawing only the changes must come to the same picture as drawing it all,
 * whatever is thrown at it, and nothing may go wrong (the sanitizers watch). */
HXTEST(anything_at_all) {
    static const char k_bits[] = E E E "[[[[;;??0123456789ABCDHJKLMPSTXd@rmhlsu78cn abc\n\n\r\b\t\xe2\x96\x88\xc3\xa9(]\\\x07";
    static const char *const k_whole[] = { E "[?1049h", E "[?1049l", E "[2;3r", E "[r", E "[41m", E "[7m", E "[0m", E "[M" };
    static Term fresh;
    static TermCell copy[TERM_CELLS(COLS, ROWS, HIST)];
    uint32_t seed = 12345;
    start();
    for (int round = 0; round < 3000; round++) {
        char s[24];
        for (unsigned i = 0; i < sizeof s; i++) {
            seed = seed * 1664525u + 1013904223u;
            s[i] = seed >> 29 ? k_bits[(seed >> 8) % (sizeof k_bits - 1)] : (char)(seed >> 16);
        }
        if (round % 1000 == 0) surfaces(round % 2000 ? GFX_8BIT : GFX_1BIT), term_redraw(&T);
        term_write(&T, s, sizeof s);
        out(k_whole[(seed >> 12) % 8]);
        term_look(&T, (int)(seed >> 20) % 5 - 2);
        HXREQUIRE(T.at.row >= 0 && T.at.row < ROWS && T.at.col >= 0 && T.at.col < COLS);
        HXREQUIRE(T.top >= 0 && T.top < T.bottom && T.bottom <= ROWS && T.view <= T.kept);
        term_draw(&T, &g_s[0], 1, 1, 1);
        /* The same screen, all of it. */
        memcpy(copy, g_cells, sizeof copy);
        fresh = T;
        fresh.main = copy;
        fresh.alt = copy + (T.alt - T.main);
        fresh.shown = copy + (T.shown - T.main);
        term_redraw(&fresh);
        memset(g_px[1], 0, sizeof g_px[1]);
        term_draw(&fresh, &g_s[1], 1, 1, 1);
        HXREQUIRE(memcmp(g_px[0], g_px[1], sizeof g_px[0]) == 0);
        T.in_count = 0;
    }
}

HXTESTS_MAIN()
