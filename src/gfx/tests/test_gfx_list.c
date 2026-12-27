/* ============================================================
 *  test_gfx_list.c — command lists: what they draw, and lists
 *  that are wrong
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#define HXTESTS_IMPLEMENTATION
#define HXTESTS_SUITE "gfx_list"
#include "hxtests.h"

#include "gfx/gfx.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define W 60
#define H 40

static uint8_t    g_px[2][GFX_BYTES(W, H, 8)];
static GfxSurface g_s, g_want;
static uint32_t   g_list[256];
static uint32_t   g_bytes;
static uint8_t    g_mem[256];               /* what a stamp may read: 0x1000.. */

static const void *resolve(void *ctx, uint32_t addr, uint32_t bytes) {
    (void)ctx;
    if (addr < 0x1000 || (uint64_t)addr + bytes > 0x1000 + sizeof g_mem) return NULL;
    return g_mem + (addr - 0x1000);
}

static void start(int format) {
    memset(g_px, 0, sizeof g_px);
    gfx_surface_init(&g_s, g_px[0], W, H, (unsigned)format);
    gfx_surface_init(&g_want, g_px[1], W, H, (unsigned)format);
    g_bytes = 0;
}

/* Adds a command and what follows it; fills in the header. */
static void add(void *cmd, unsigned op, unsigned size, const void *more, unsigned more_size) {
    GfxCmd h = { (uint16_t)op, (uint16_t)((size + more_size + 3u) & ~3u) };
    uint8_t *at = (uint8_t *)g_list + g_bytes;
    memset(at, 0, h.bytes);
    memcpy(cmd, &h, sizeof h);
    memcpy(at, cmd, size);
    if (more_size) memcpy(at + size, more, more_size);
    g_bytes += h.bytes;
}
#define ADD(op, type, ...) \
    do { type c_ = { { 0, 0 }, __VA_ARGS__ }; add(&c_, op, sizeof c_, NULL, 0); } while (0)

static GfxListResult run(uint32_t *done) {
    return gfx_list_run(&g_s, g_list, g_bytes, 0, resolve, NULL, done);
}

HXTEST(every_command_is_its_call) {
    static const uint8_t k_pat[8] = { 0xAA, 0x55, 0xF0, 0x0F, 1, 2, 4, 8 };
    static const GfxPoint k_tri[3] = { { 40, 2 }, { 55, 20 }, { 35, 18 } };
    for (unsigned i = 0; i < sizeof g_mem; i++) g_mem[i] = (uint8_t)(i * 37);
    for (int format = 1; format <= 8; format += 7) {
        start(format);
        ADD(GFX_OP_CLEAR, GfxCmdClear, 1, { 0 });
        ADD(GFX_OP_CLIP, GfxCmdRect, 2, 1, 55, 37, 0, { 0 });
        ADD(GFX_OP_FILL, GfxCmdRect, 0, 0, 20, 20, 0, { 0 });
        ADD(GFX_OP_PATTERN, GfxCmdPattern, 22, 3, 12, 12, 1, 0, { 0 },
            { 0xAA, 0x55, 0xF0, 0x0F, 1, 2, 4, 8 });
        ADD(GFX_OP_INVERT, GfxCmdRect, 5, 5, 30, 9, 1, { 0 });
        ADD(GFX_OP_RECT, GfxCmdRect, 1, 22, 14, 9, 0, { 0 });
        ADD(GFX_OP_ROUND, GfxCmdRound, 18, 22, 15, 12, 4, 0, 1);
        ADD(GFX_OP_ROUND, GfxCmdRound, 20, 24, 11, 8, 3, 1, 0);
        ADD(GFX_OP_ELLIPSE, GfxCmdEllipse, 45, 30, 9, 6, 0, 1, { 0 });
        ADD(GFX_OP_ELLIPSE, GfxCmdEllipse, 45, 30, 5, 3, 1, 0, { 0 });
        ADD(GFX_OP_LINE, GfxCmdLine, -5, 39, 60, 1, 0, { 0 });
        GfxCmdPoly poly = { { 0, 0 }, 3, GFX_POLY_FILLED, 0 };
        add(&poly, GFX_OP_POLY, sizeof poly, k_tri, sizeof k_tri);
        GfxCmdText text = { { 0, 0 }, 3, 10, 5, GFX_FONT_PROP, 2, 1, 0, 1, 0 };
        add(&text, GFX_OP_TEXT, sizeof text, "Hello", 5);
        ADD(GFX_OP_STAMP, GfxCmdStamp, 0x1000, 4, 30, 25, 3, 2, 17, 9,
            GFX_1BIT, GFX_OPAQUE, 1, 0, 0, { 0 });

        GfxSurface *w = &g_want;
        GfxImage img = { g_mem, 4, 32, 64, GFX_1BIT };
        gfx_clear(w, 1);
        gfx_clip(w, 2, 1, 55, 37);
        gfx_fill(w, 0, 0, 20, 20, 0);
        gfx_pattern(w, 22, 3, 12, 12, k_pat, 1, 0);
        gfx_invert(w, 5, 5, 30, 9, 1);
        gfx_rect(w, 1, 22, 14, 9, 0);
        gfx_round_fill(w, 18, 22, 15, 12, 4, 0);
        gfx_round(w, 20, 24, 11, 8, 3, 1);
        gfx_ellipse_fill(w, 45, 30, 9, 6, 0);
        gfx_ellipse(w, 45, 30, 5, 3, 1);
        gfx_line(w, -5, 39, 60, 1, 0);
        gfx_poly(w, k_tri, 3, GFX_POLY_FILLED, 0);
        gfx_text(w, 3, 10, "Hello", 5, GFX_FONT_PROP, 2, 1, 0, true);
        gfx_stamp(w, 30, 25, &img, 3, 2, 17, 9, GFX_OPAQUE, 1, 0, 0);

        uint32_t done = 0;
        HXREQUIRE_EQ_INT(GFX_LIST_OK, run(&done));
        HXREQUIRE_EQ_INT((int)g_bytes, (int)done);
        HXREQUIRE(memcmp(g_px[0], g_px[1], sizeof g_px[0]) == 0);
    }
}

HXTEST(stops_at_the_cost_and_goes_on_from_there) {
    start(8);
    for (int i = 0; i < 10; i++) ADD(GFX_OP_FILL, GfxCmdRect, 0, i, W, 1, (uint8_t)(i + 1), { 0 });
    uint32_t at = 0;
    int      calls = 0;
    while (at < g_bytes) {
        uint32_t done = 0;
        HXREQUIRE_EQ_INT(GFX_LIST_OK, gfx_list_run(&g_s, (uint8_t *)g_list + at, g_bytes - at,
                                                   1, NULL, NULL, &done));
        HXREQUIRE_EQ_INT((int)sizeof(GfxCmdRect), (int)done);   /* never none */
        at += done;
        calls++;
    }
    HXCHECK_EQ_INT(10, calls);
    for (int i = 0; i < 10; i++) HXCHECK_EQ_INT(i + 1, gfx_get(&g_s, W - 1, i));
}

HXTEST(wrong_lists_are_refused_and_what_came_before_is_drawn) {
    uint32_t done;
    start(8);
    ADD(GFX_OP_CLEAR, GfxCmdClear, 9, { 0 });
    ADD(99, GfxCmdClear, 1, { 0 });
    HXCHECK_EQ_INT(GFX_LIST_BAD, run(&done));
    HXCHECK_EQ_INT((int)sizeof(GfxCmdClear), (int)done);
    HXCHECK_EQ_INT(9, gfx_get(&g_s, 5, 5));

    start(8);                                       /* cut short */
    ADD(GFX_OP_FILL, GfxCmdRect, 0, 0, 9, 9, 1, { 0 });
    g_bytes -= 4;
    HXCHECK_EQ_INT(GFX_LIST_BAD, run(&done));
    g_bytes = 2;
    HXCHECK_EQ_INT(GFX_LIST_BAD, run(&done));

    start(8);                                       /* a length too small, and odd */
    ADD(GFX_OP_FILL, GfxCmdRect, 0, 0, 9, 9, 1, { 0 });
    ((GfxCmd *)g_list)->bytes = 4;
    HXCHECK_EQ_INT(GFX_LIST_BAD, run(&done));
    ((GfxCmd *)g_list)->bytes = 0;
    HXCHECK_EQ_INT(GFX_LIST_BAD, run(&done));
    ((GfxCmd *)g_list)->bytes = sizeof(GfxCmdRect) + 1;
    HXCHECK_EQ_INT(GFX_LIST_BAD, run(&done));

    start(8);                                       /* more points than sent */
    GfxCmdPoly poly = { { 0, 0 }, 3, GFX_POLY_OPEN, 1 };
    GfxPoint   two[2] = { { 0, 0 }, { 5, 5 } };
    add(&poly, GFX_OP_POLY, sizeof poly, two, sizeof two);
    HXCHECK_EQ_INT(GFX_LIST_BAD, run(&done));

    start(1);                                       /* an 8-bit image on a 1-bit screen */
    ADD(GFX_OP_STAMP, GfxCmdStamp, 0x1000, 8, 0, 0, 0, 0, 8, 8, GFX_8BIT, GFX_COPY, 0, 0, 0, { 0 });
    HXCHECK_EQ_INT(GFX_LIST_BAD, run(&done));
}

HXTEST(stamps_read_only_what_they_may) {
    uint32_t done;
    struct { uint32_t addr, stride; uint16_t sx, sy, w, h; GfxListResult want; } k[] = {
        { 0x1000, 16, 0, 0, 16, 16, GFX_LIST_OK },        /* all 256 bytes */
        { 0x1000, 16, 0, 0, 16, 17, GFX_LIST_FAULT },
        { 0x1000, 16, 1, 0, 16, 16, GFX_LIST_FAULT },     /* a column past */
        { 0x1001, 16, 0, 0, 16, 16, GFX_LIST_FAULT },
        { 0x1000, 16, 0, 15, 16, 1, GFX_LIST_OK },
        { 0x1000, 16, 0, 16, 16, 1, GFX_LIST_FAULT },
        { 0x0FFF, 16, 0, 0, 1, 1, GFX_LIST_FAULT },
        { 0xFFFFFFF0u, 16, 0, 0, 16, 2, GFX_LIST_FAULT }, /* past 4 GB */
        { 0x1000, 0xFFFFFFFFu, 0, 0, 1, 2, GFX_LIST_FAULT },
        { 0x1000, 0x80000000u, 0, 2, 1, 1, GFX_LIST_FAULT },
        { 0x1000, 16, 65535, 0, 65535, 1, GFX_LIST_BAD },
        { 0, 0, 0, 0, 0, 0, GFX_LIST_OK },                /* nothing */
    };
    for (unsigned i = 0; i < sizeof k / sizeof k[0]; i++) {
        start(8);
        ADD(GFX_OP_STAMP, GfxCmdStamp, k[i].addr, k[i].stride, 0, 0, k[i].sx, k[i].sy,
            k[i].w, k[i].h, GFX_8BIT, GFX_COPY, 0, 0, 0, { 0 });
        HXCHECK_EQ_INT((int)k[i].want, (int)run(&done));
    }
}

HXTEST(a_1_bit_stamp_reads_its_last_part_byte) {
    uint32_t done;
    for (int right = 1; right <= 24; right++) {
        for (int past = 0; past <= 1; past++) {
            uint32_t bytes = (uint32_t)(right + 7) / 8u;
            start(1);
            ADD(GFX_OP_STAMP, GfxCmdStamp, 0x1000 + (uint32_t)sizeof g_mem - bytes + (uint32_t)past, 4,
                0, 0, (uint16_t)(right - 1), 0, 1, 1, GFX_1BIT, GFX_COPY, 0, 0, 0, { 0 });
            HXCHECK_EQ_INT(past ? GFX_LIST_FAULT : GFX_LIST_OK, (int)run(&done));
        }
    }
}

HXTEST(random_lists_do_no_harm) {
    uint32_t rng = 7;
    for (int round = 0; round < 60000; round++) {
        start(round & 1 ? 1 : 8);
        uint32_t words = 1 + rng % 40u;
        uint32_t *copy = malloc(words * 4u);           /* exact: the sanitizer watches */
        HXREQUIRE(copy != NULL);
        for (uint32_t i = 0; i < words; i++) {
            rng = rng * 1664525u + 1013904223u;
            copy[i] = rng ^ rng >> 13;
        }
        /* Mostly plausible headers, so the fields are what's random. */
        for (uint32_t at = 0; at < words; ) {
            rng = rng * 1664525u + 1013904223u;
            uint32_t op = 1 + (rng >> 8) % 12u, n = 2 + (rng >> 16) % 9u;
            copy[at] = op | (n * 4u) << 16;
            if (op == GFX_OP_STAMP && at + 1 < words) copy[at + 1] = 0x1000 + (rng >> 24);
            at += n;
        }
        uint32_t done = 0;
        (void)gfx_list_run(&g_s, copy, words * 4u, 20000, resolve, NULL, &done);
        HXREQUIRE(done <= words * 4u && done % 4u == 0);
        free(copy);
    }
}

HXTESTS_MAIN()
