/* ============================================================
 *  test_usb_host.c — the USB host and keyboard driver, against a
 *  pretend keyboard that is strict, and sometimes broken
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#define HXTESTS_IMPLEMENTATION
#define HXTESTS_SUITE "usb_host"
#include "hxtests.h"

#include "usb/usb_host.h"
#include "usb/usb_keyboard.h"
#include "usb/usb_sim.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static UsbSim      g_sim;
static UsbHost     g_host;
static UsbKeyboard g_kbd;
static uint32_t    g_now;
static char        g_log[4096];           /* "+04 -04 ": A down, A up; "in ", "out " */

static void on_key(void *ctx, uint8_t usage, bool down) {
    char b[8];
    HXCHECK(ctx == &g_log);
    snprintf(b, sizeof b, "%c%02X ", down ? '+' : '-', usage);
    HXREQUIRE(strlen(g_log) + 8 < sizeof g_log);
    strcat(g_log, b);
}
static void on_plugged(void *ctx, bool in) { (void)ctx; strcat(g_log, in ? "in " : "out "); }
static const UsbKeyboardEvents k_events = { on_key, on_plugged };

static void start(void) {
    g_now = 0xFFFFFF00u;                  /* the clock wraps early on */
    g_log[0] = 0;
    usb_sim_init(&g_sim);
    usb_keyboard_init(&g_kbd, &k_events, &g_log);
    usb_host_init(&g_host, &usb_sim, &g_sim);
    HXREQUIRE(usb_host_add_class(&g_host, &usb_keyboard_class, &g_kbd));
}

static void run(unsigned ms) {
    while (ms--) usb_host_poll(&g_host, g_now++);
}

static void type(uint8_t usage) {
    HXREQUIRE(usb_sim_key(&g_sim, usage, true));
    HXREQUIRE(usb_sim_key(&g_sim, usage, false));
}

static void expect(const char *log) {
    HXCHECK_EQ_STR(log, g_log);
    g_log[0] = 0;
}

HXTEST(a_keyboard_is_found_and_types) {
    start();
    run(500);
    HXCHECK_EQ_INT(USB_EMPTY, g_host.state);
    HXCHECK_EQ_INT(0, (int)g_sim.stages);
    usb_sim_plug(&g_sim, true);
    run(100);
    HXCHECK_EQ_INT(USB_SETTLING, g_host.state);
    HXCHECK_EQ_INT(0, (int)g_sim.stages);              /* it's given time */
    run(200);
    HXCHECK_EQ_INT(USB_READY, g_host.state);
    HXCHECK_EQ_INT(0x1209, g_host.vendor);
    HXCHECK_EQ_INT(1, g_sim.address);
    HXCHECK_EQ_INT(1, g_sim.boot);
    expect("in ");
    type(0x04); type(0x05);
    run(100);
    expect("+04 -04 +05 -05 ");                        /* two taps between polls: all of it */
}

HXTEST(modifiers_and_many_keys) {
    start();
    usb_sim_plug(&g_sim, true);
    run(300);
    expect("in ");
    usb_sim_key(&g_sim, 0xE1, true);
    type(0x04);
    usb_sim_key(&g_sim, 0xE1, false);
    run(100);
    expect("+E1 +04 -04 -E1 ");
    for (uint8_t u = 0x10; u < 0x18; u++) usb_sim_key(&g_sim, u, true);     /* eight */
    run(200);
    expect("+10 +11 +12 +13 +14 +15 ");                /* six can be told apart */
    usb_sim_key(&g_sim, 0xE0, true);                   /* a modifier still counts */
    usb_sim_key(&g_sim, 0x10, false);
    usb_sim_key(&g_sim, 0x11, false);
    run(200);
    expect("+E0 -10 -11 +16 +17 ");
}

HXTEST(unplugging_lets_go_of_the_keys) {
    start();
    usb_sim_plug(&g_sim, true);
    run(300);
    usb_sim_key(&g_sim, 0xE0, true);
    usb_sim_key(&g_sim, 0x04, true);
    run(100);
    expect("in +E0 +04 ");
    usb_sim_plug(&g_sim, false);
    run(2);
    expect("-04 -E0 out ");
    HXCHECK_EQ_INT(USB_EMPTY, g_host.state);
    usb_sim_plug(&g_sim, true);
    run(300);
    type(0x05);
    run(50);
    expect("in +05 -05 ");
}

HXTEST(a_quick_swap_is_noticed) {
    start();
    usb_sim_plug(&g_sim, true);
    run(300);
    usb_sim_key(&g_sim, 0x04, true);
    run(20);
    expect("in +04 ");
    usb_sim_plug(&g_sim, false);
    usb_sim_plug(&g_sim, true);                        /* both between two polls */
    run(300);
    type(0x06);
    run(50);
    expect("-04 out in +06 -06 ");
}

/* Pulled out at every moment of being set up, then put back. */
HXTEST(unplugged_at_any_moment) {
    for (unsigned at = 0; at < 250; at++) {
        start();
        usb_sim_plug(&g_sim, true);
        run(at);
        usb_sim_plug(&g_sim, false);
        run(3);
        HXREQUIRE_EQ_INT(USB_EMPTY, g_host.state);
        HXREQUIRE(g_log[0] == 0 || !strcmp(g_log, "in out "));
        g_log[0] = 0;
        usb_sim_plug(&g_sim, true);
        run(300);
        type(0x04);
        run(50);
        HXREQUIRE_EQ_STR("in +04 -04 ", g_log);
    }
}

/* One stage lost, whichever it is: found again, and no key is made up. */
HXTEST(any_one_lost_stage_is_recovered_from) {
    for (unsigned at = 0; at < 40; at++) {
        start();
        usb_sim_plug(&g_sim, true);
        bool failed = false;
        for (int ms = 0; ms < 2000; ms++) {
            if (!failed && g_sim.stages >= at) { g_sim.fail = 1; failed = true; }
            run(1);
        }
        HXREQUIRE_EQ_INT(USB_READY, g_host.state);
        type(0x04);
        run(50);
        HXREQUIRE(strstr(g_log, "+04 -04 ") != NULL);
    }
}

HXTEST(one_that_never_answers_is_given_up) {
    start();
    g_sim.silent = true;
    usb_sim_plug(&g_sim, true);
    run(10000);
    HXCHECK_EQ_INT(USB_FAILED, g_host.state);
    HXCHECK_EQ_INT(3, (int)g_sim.stages);              /* three tries */
    HXCHECK_EQ_INT(3, (int)g_sim.cancels);
    expect("");
    g_sim.silent = false;                              /* and the next one works */
    usb_sim_plug(&g_sim, false);
    usb_sim_plug(&g_sim, true);
    run(300);
    expect("in ");
}

HXTEST(one_that_stops_answering_is_reset) {
    start();
    usb_sim_plug(&g_sim, true);
    run(300);
    usb_sim_key(&g_sim, 0x04, true);
    run(50);
    g_sim.fail = 5;
    run(1000);
    HXCHECK_EQ_INT(USB_READY, g_host.state);
    HXCHECK(!strncmp(g_log, "in +04 -04 out in ", 18));
}

HXTEST(rubbish_the_first_time_is_read_again) {
    start();
    g_sim.junk_configs = 1;
    usb_sim_plug(&g_sim, true);
    run(600);
    expect("in ");
    start();
    g_sim.junk_configs = 100;
    usb_sim_plug(&g_sim, true);
    run(2000);
    HXCHECK_EQ_INT(USB_FAILED, g_host.state);
}

HXTEST(a_halted_endpoint_is_cleared) {
    start();
    usb_sim_plug(&g_sim, true);
    run(300);
    type(0x04);                                        /* an odd toggle before it */
    usb_sim_key(&g_sim, 0x05, true);
    run(50);
    g_sim.halt = true;
    run(50);
    HXCHECK(!g_sim.halt);
    usb_sim_key(&g_sim, 0x05, false);
    type(0x06);
    run(100);
    expect("in +04 -04 +05 -05 +06 -06 ");
    HXCHECK_EQ_INT(0, (int)g_sim.dropped);
}

HXTEST(one_that_refuses_the_hid_requests_still_works) {
    start();
    g_sim.refuse_hid = true;
    usb_sim_plug(&g_sim, true);
    run(300);
    HXCHECK_EQ_INT(USB_READY, g_host.state);
    HXCHECK(g_host.pipes[0].open);
}

HXTEST(the_lights) {
    start();
    usb_keyboard_leds(&g_kbd, 1);
    usb_sim_plug(&g_sim, true);
    run(300);
    HXCHECK_EQ_INT(1, g_sim.leds);
    usb_keyboard_leds(&g_kbd, 3);
    run(5);
    HXCHECK_EQ_INT(3, g_sim.leds);
    usb_sim_plug(&g_sim, false);
    usb_sim_plug(&g_sim, true);                        /* the next is told too */
    run(300);
    HXCHECK_EQ_INT(3, g_sim.leds);
}

HXTEST(what_isnt_a_keyboard_is_left_alone) {
    static const uint8_t stick[32] = {
        9, 2, 32, 0, 1, 1, 0, 0x80, 50,
        9, 4, 0, 0, 2, 8, 6, 0x50, 0,
        7, 5, 0x81, 2, 64, 0, 0,
        7, 5, 0x02, 2, 64, 0, 0,
    };
    start();
    g_sim.config = stick;
    usb_sim_plug(&g_sim, true);
    run(500);
    HXCHECK_EQ_INT(USB_UNSUPPORTED, g_host.state);
    HXCHECK_EQ_INT(0, g_sim.configured);
    expect("");
    unsigned n = g_sim.stages;
    run(1000);
    HXCHECK_EQ_INT((int)n, (int)g_sim.stages);
}

/* Cut short, over what is left of the last keyboard's: the leftovers would
 * make it whole again. */
HXTEST(a_descriptor_cut_short_isnt_followed) {
    uint8_t cut[59];
    for (int bytes = 10; bytes < 34; bytes++) {
        start();
        usb_sim_plug(&g_sim, true);
        run(300);
        HXREQUIRE_EQ_INT(USB_READY, g_host.state);
        memcpy(cut, g_sim.config, sizeof cut);
        cut[2] = (uint8_t)bytes;                       /* the endpoint ends at 34 */
        g_sim.config = cut;
        usb_sim_plug(&g_sim, false);
        usb_sim_plug(&g_sim, true);
        run(300);
        HXREQUIRE_EQ_INT(USB_UNSUPPORTED, g_host.state);
    }
}

HXTEST(only_the_default_setting_counts) {
    uint8_t other[59];
    start();
    memcpy(other, g_sim.config, sizeof other);
    other[9 + 3] = 1;
    g_sim.config = other;
    usb_sim_plug(&g_sim, true);
    run(300);
    HXCHECK_EQ_INT(USB_UNSUPPORTED, g_host.state);
}

HXTEST(a_new_address_is_given_time) {
    start();
    usb_sim_plug(&g_sim, true);
    for (int i = 0; i < 300 && !g_sim.address; i++) run(1);
    HXREQUIRE_EQ_INT(1, g_sim.address);
    unsigned n = g_sim.stages;
    for (int i = 0; i < 20; i++) usb_host_poll(&g_host, g_now);
    HXCHECK_EQ_INT((int)n, (int)g_sim.stages);
    run(20);
    HXCHECK(g_sim.stages > n);
}

HXTEST(errors_now_and_then_are_put_up_with) {
    start();
    usb_sim_plug(&g_sim, true);
    run(300);
    for (int i = 0; i < 10; i++) { g_sim.fail = 4; run(100); }
    type(0x04);
    run(50);
    expect("in +04 -04 ");
}

/* Descriptors of random bytes, some with their lengths made plausible. The
 * sanitizers watch; and it must always come back for a good keyboard. */
HXTEST(random_descriptors_do_no_harm) {
    static uint8_t config[65535], device[18];
    uint32_t r = 12345;
    const uint8_t *good_config, *good_device;
    int ready = 0;
    for (int round = 0; round < 4000; round++) {
        start();
        good_config = g_sim.config;
        good_device = g_sim.device;
        memcpy(config, good_config, 59);
        memcpy(device, good_device, 18);
        if (round % 4 == 0)
            for (unsigned i = 9; i < 600; i++) { r = r * 1664525u + 1013904223u; config[i] = (uint8_t)(r >> 24); }
        for (int k = 0; k < 1 + round % 4; k++) {
            r = r * 1664525u + 1013904223u;
            uint8_t v = (uint8_t)(r >> 24);
            if ((r >> 8) % 5 == 0) device[(r >> 12) % 18] = v;
            else config[(r >> 12) % 59] = v;
        }
        if (round % 4 == 0) { config[2] = (uint8_t)(r >> 16); config[3] = (uint8_t)(r >> 8 & 3); }
        /* Exactly as long as it says. */
        unsigned total = config[2] | (unsigned)config[3] << 8;
        uint8_t *copy = malloc(total < 9 ? 9 : total);
        HXREQUIRE(copy != NULL);
        memcpy(copy, config, total < 9 ? 9 : total);
        g_sim.config = copy;
        g_sim.device = device;
        usb_sim_plug(&g_sim, true);
        type(0x04);
        run(800);
        ready += g_host.state == USB_READY;
        g_sim.config = good_config;
        g_sim.device = good_device;
        usb_sim_plug(&g_sim, false);
        usb_sim_plug(&g_sim, true);
        run(300);
        g_log[0] = 0;
        type(0x05);
        run(50);
        HXREQUIRE_EQ_STR("+05 -05 ", g_log);
        free(copy);
    }
    HXCHECK(ready > 500 && ready < 3900);
}

HXTESTS_MAIN()
