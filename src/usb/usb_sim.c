/* ============================================================
 *  usb_sim.c — a pretend USB port with a pretend keyboard
 *  See usb/usb_sim.h. Public domain (CC0). No warranty.
 * ============================================================ */

#include "usb/usb_sim.h"

#include <string.h>

enum { ASK_KEY_UP = 0x000, ASK_KEY_DOWN = 0x100, ASK_UNPLUG = 0x200, ASK_PLUG = 0x300 };
enum { EP0_SIZE = 8 };

/* A low-speed keyboard with a second interface, as many full-sized ones
 * have for their media keys. 1209:0002 is one of pid.codes's test IDs. */
static const uint8_t k_device[18] = {
    18, 1, 0x10, 0x01, 0, 0, 0, EP0_SIZE, 0x09, 0x12, 0x02, 0x00, 0x00, 0x01, 0, 0, 0, 1,
};
static const uint8_t k_config[59] = {
    9, 2, 59, 0, 2, 1, 0, 0xA0, 50,
    9, 4, 0, 0, 1, 3, 1, 1, 0,                       /* HID, boot, keyboard */
    9, 0x21, 0x11, 0x01, 0, 1, 0x22, 63, 0,
    7, 5, 0x81, 3, 8, 0, 10,
    9, 4, 1, 0, 1, 3, 0, 0, 0,                       /* HID: media keys */
    9, 0x21, 0x11, 0x01, 0, 1, 0x22, 25, 0,
    7, 5, 0x82, 3, 4, 0, 10,
};

void usb_sim_init(UsbSim *s) {
    memset(s, 0, sizeof *s);
    for (int i = 0; i < USB_SIM_QUEUE; i++) atomic_init(&s->asked[i], 0);
    atomic_init(&s->asked_head, 0);
    atomic_init(&s->asked_tail, 0);
    s->device = k_device;
    s->config = k_config;
}

/* ---- what the other thread asks for ---- */

static bool ask(UsbSim *s, unsigned what) {
    unsigned head = atomic_load(&s->asked_head);
    if (head - atomic_load(&s->asked_tail) == USB_SIM_QUEUE) return false;
    atomic_store(&s->asked[head % USB_SIM_QUEUE], (uint16_t)what);
    atomic_store(&s->asked_head, head + 1u);
    return true;
}

bool usb_sim_plug(UsbSim *s, bool in) { return ask(s, in ? ASK_PLUG : ASK_UNPLUG); }
bool usb_sim_key(UsbSim *s, uint8_t usage, bool down) {
    return ask(s, (down ? ASK_KEY_DOWN : ASK_KEY_UP) | usage);
}

static bool is_held(const UsbSim *s, unsigned usage) {
    return (s->held[usage / 8] >> (usage % 8)) & 1;
}

static void make_report(UsbSim *s) {
    unsigned n = 0;
    memset(s->report, 0, sizeof s->report);
    s->report[0] = s->held[0xE0 / 8];
    for (unsigned u = 4; u < 0xE0; u++) {
        if (!is_held(s, u)) continue;
        if (n < 6) s->report[2 + n] = (uint8_t)u;
        n++;
    }
    if (n > 6) memset(s->report + 2, 1, 6);          /* too many to tell apart */
    s->report_new = true;
}

/* One change to a report, so a key struck between two polls isn't missed. */
static void next_change(UsbSim *s) {
    while (!s->report_new) {
        unsigned tail = atomic_load(&s->asked_tail);
        if (tail == atomic_load(&s->asked_head)) return;
        unsigned what = atomic_load(&s->asked[tail % USB_SIM_QUEUE]), usage = what & 0xFF;
        if (what >= ASK_UNPLUG) return;              /* plugging is the port's business */
        atomic_store(&s->asked_tail, tail + 1u);
        bool down = (what & ASK_KEY_DOWN) != 0;
        if (is_held(s, usage) == down) continue;
        s->held[usage / 8] ^= (uint8_t)(1u << (usage % 8));
        make_report(s);
    }
}

/* ---- the port ---- */

static void set_connected(UsbSim *s, bool in) {
    if (s->connected == in) return;
    s->connected = in;
    s->changes++;
    s->enabled = s->resetting = false;
    s->address = s->configured = 0;
    memset(s->held, 0, sizeof s->held);
    s->report_new = false;
}

static void sim_port(void *ctx, UsbPort *out) {
    UsbSim *s = ctx;
    /* Up to the last plugging in or out; keys before it went with the
     * keyboard. With none plugged in, keys are lost. */
    unsigned head = atomic_load(&s->asked_head), done = atomic_load(&s->asked_tail);
    for (unsigned at = done; at != head; at++) {
        unsigned what = atomic_load(&s->asked[at % USB_SIM_QUEUE]);
        if (what >= ASK_UNPLUG) set_connected(s, what >= ASK_PLUG);
        else if (s->connected) continue;
        done = at + 1u;
    }
    atomic_store(&s->asked_tail, done);
    out->connected = s->connected;
    out->speed = USB_LOW_SPEED;
    out->changes = s->changes;
}

static void sim_reset(void *ctx, bool on) {
    UsbSim *s = ctx;
    if (on) {
        s->enabled = false;
        s->address = s->next_address = s->configured = 0;
        s->boot = 0;
        s->halt = false;
        s->leds = 0;
    } else if (s->resetting && s->connected) {
        s->enabled = true;
    }
    s->resetting = on;
}

/* ---- the keyboard ---- */

static void setup(UsbSim *s, const uint8_t *p) {
    unsigned type = p[0], request = p[1], value = p[2] | (unsigned)p[3] << 8;
    unsigned index = p[4] | (unsigned)p[5] << 8, length = p[6] | (unsigned)p[7] << 8;
    const uint8_t *data = NULL;
    unsigned bytes = 0;
    bool ok = false;
    memset(&s->reply, 0, sizeof s->reply);
    s->reply.in = (type & 0x80) != 0;
    s->reply.request = (uint8_t)request;
    s->next_address = s->address;

    if (type == 0x80 && request == 6) {
        if (value == 0x0100) { data = s->device; bytes = 18; }
        if (value == 0x0200) {
            static const uint8_t junk[9] = { 9, 7, 1, 0, 9, 9, 9, 9, 9 };
            data = s->config;
            bytes = data[2] | (unsigned)data[3] << 8;
            if (s->junk_configs) { s->junk_configs--; data = junk; bytes = sizeof junk; }
        }
        ok = data != NULL;
    } else if (type == 0x00 && request == 5) {
        s->next_address = (uint8_t)value;            /* once the status stage is over */
        ok = value > 0 && value < 128;
    } else if (type == 0x00 && request == 9) {
        ok = value <= 1 && s->address;
        if (ok) { s->configured = (uint8_t)value; s->toggle = false; }
    } else if (type == 0x02 && request == 1 && index == 0x81) {
        s->halt = false;
        s->toggle = false;
        ok = true;
    } else if (type == 0x21 && index == 0 && s->configured && !s->refuse_hid) {
        if (request == 11) { s->boot = value == 0; ok = true; }
        if (request == 10) ok = true;
        if (request == 9) ok = value == 0x0200 && length == 1;
    }
    s->reply.stall = !ok;
    s->reply.data = data;
    s->reply.bytes = bytes < length ? bytes : length;
}

static UsbStatus control(UsbSim *s, UsbStage *t) {
    if (t->token == USB_SETUP) {
        if (t->length != 8 || t->toggle) return USB_ERROR;
        setup(s, t->data);
        t->actual = 8;
        return USB_OK;
    }
    if (s->reply.stall) return USB_STALL;
    if (!t->toggle) return USB_ERROR;                /* data and status both start at DATA1 */
    if (t->length == 0) {                            /* the status stage */
        if (t->token == (s->reply.in ? USB_IN : USB_OUT)) return USB_ERROR;
        s->address = s->next_address;
        return USB_OK;
    }
    if (t->token == USB_IN) {
        if (!s->reply.in || t->max_packet > EP0_SIZE) return USB_ERROR;
        memcpy(t->data, s->reply.data, s->reply.bytes);
        t->actual = (uint16_t)s->reply.bytes;
        return USB_OK;
    }
    if (s->reply.in) return USB_ERROR;
    if (s->reply.request == 9 && t->length == 1) s->leds = t->data[0];
    t->actual = t->length;
    return USB_OK;
}

static UsbStatus interrupt(UsbSim *s, UsbStage *t) {
    if (!s->configured || t->endpoint != 1 || t->token != USB_IN || !t->interrupt) return USB_ERROR;
    if (s->halt) return USB_STALL;
    next_change(s);
    if (!s->report_new) return USB_NAK;
    if (t->toggle != s->toggle) {                    /* the host drops it, taking it for a repeat */
        s->toggle = !s->toggle;
        s->dropped++;
        s->report_new = false;
        return USB_NAK;
    }
    if (s->boot) {
        memcpy(t->data, s->report, 8);
        t->actual = 8;
    } else {                                         /* its own format: a report number first */
        t->data[0] = 1;
        memcpy(t->data + 1, s->report, 7);
        t->actual = 8;
    }
    s->report_new = false;
    s->toggle = t->toggle = !t->toggle;
    return USB_OK;
}

static void sim_start(void *ctx, UsbStage *t) {
    UsbSim   *s = ctx;
    UsbStatus r = USB_ERROR;
    s->stages++;
    if (s->silent) return;
    if (s->fail) s->fail--;
    else if (s->enabled && t->address == s->address && t->speed == USB_LOW_SPEED)
        r = t->endpoint ? interrupt(s, t) : control(s, t);
    atomic_store(&t->status, r);
}

static void sim_cancel(void *ctx, UsbStage *t) {
    UsbSim *s = ctx;
    (void)t;
    s->cancels++;
}

const UsbController usb_sim = { sim_port, sim_reset, sim_start, sim_cancel };
