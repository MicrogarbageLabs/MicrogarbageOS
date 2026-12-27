/* ============================================================
 *  usb_host.c — a small USB host: one device on one port
 *  See usb/usb_host.h for the public contract.
 *
 *  What a device says about itself isn't believed: lengths are
 *  checked against what arrived before they are followed.
 *
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#include "usb/usb_host.h"

#include <string.h>

/* Milliseconds. USB 2.0's figures, or longer where devices are known to
 * need it. */
enum {
    SETTLE_MS       = 100,   /* after plugging in, before the reset (7.1.7.3) */
    RESET_MS        = 50,    /* a root port's reset (7.1.7.5) */
    RECOVER_MS      = 10,    /* after a reset */
    ADDRESS_MS      = 5,     /* after SET_ADDRESS (9.2.6.3 says 2) */
    CONTROL_MS      = 1000,  /* one stage of a control transfer */
    INTERRUPT_MS    = 50,    /* an interrupt endpoint answers at once, if only to NAK */
    TRIES           = 3,
    PIPE_ERRORS     = 5      /* in a row, and the device is reset */
};

enum { DEVICE_ADDRESS = 1 };
enum { GET_DESCRIPTOR = 6, SET_ADDRESS = 5, SET_CONFIGURATION = 9, CLEAR_FEATURE = 1 };
enum { PART_SETUP = 0, PART_DATA, PART_STATUS };

/* The steps of USB_SETTLING and USB_READING, in order. */
enum { SETTLE, RESET, RECOVER };
enum { READ_FIRST_8, GIVE_ADDRESS, ADDRESS_WAIT, READ_DEVICE, READ_CONFIG_HEAD,
       READ_CONFIG, CONFIGURE };

static bool reached(uint32_t now, uint32_t t) { return (int32_t)(now - t) >= 0; }

void usb_host_init(UsbHost *h, const UsbController *controller, void *ctx) {
    memset(h, 0, sizeof *h);
    h->controller = controller;
    h->controller_ctx = ctx;
    h->on_bus = -1;
    atomic_init(&h->stage.status, USB_OK);
    UsbPort p = { 0 };
    controller->port(ctx, &p);
    h->port_changes = p.changes;
}

bool usb_host_add_class(UsbHost *h, const UsbClass *c, void *ctx) {
    if (h->class_count == USB_MAX_CLASSES) return false;
    h->classes[h->class_count].class_ = c;
    h->classes[h->class_count++].ctx = ctx;
    return true;
}

/* ---- the state machine's corners ---- */

/* Nothing on the bus, nobody bound: before a reset, and when it's gone. */
static void let_go(UsbHost *h) {
    if (h->on_bus >= 0) {
        h->controller->cancel(h->controller_ctx, &h->stage);
        h->on_bus = -1;
    }
    h->control.active = false;
    for (unsigned i = 0; i < USB_MAX_PIPES; i++) h->pipes[i].open = false;
    for (unsigned i = 0; i < h->class_count; i++) {
        if (!h->classes[i].bound) continue;
        h->classes[i].bound = false;
        h->classes[i].class_->gone(h->classes[i].ctx, h);
    }
    h->address = 0;
    h->vendor = h->product = 0;
}

static void enter(UsbHost *h, UsbState state, unsigned step, uint32_t wait_ms) {
    h->state = state;
    h->step = step;
    h->until = h->now + wait_ms;
}

/* Something went wrong: reset the device and start again, a few times. */
static void start_over(UsbHost *h) {
    let_go(h);
    if (++h->tries >= TRIES) enter(h, USB_FAILED, 0, 0);
    else                     enter(h, USB_SETTLING, SETTLE, SETTLE_MS);
}

/* ---- control transfers ---- */

bool usb_host_control(UsbHost *h, uint8_t type, uint8_t request, uint16_t value,
                      uint16_t index, uint8_t *data, uint16_t length,
                      UsbControlDone done, void *ctx) {
    if (h->control.active || (length && !data)) return false;
    const uint8_t setup[8] = {
        type, request, (uint8_t)value, (uint8_t)(value >> 8), (uint8_t)index,
        (uint8_t)(index >> 8), (uint8_t)length, (uint8_t)(length >> 8),
    };
    memcpy(h->setup, setup, sizeof setup);
    h->control.active = true;
    h->control.part = PART_SETUP;
    h->control.data = data;
    h->control.length = length;
    h->control.actual = 0;
    h->control.done = done;
    h->control.ctx = ctx;
    return true;
}

static void start_stage(UsbHost *h, int owner, UsbToken token, uint8_t endpoint,
                        uint8_t max_packet, bool toggle, uint8_t *data, uint16_t length) {
    UsbStage *s = &h->stage;
    s->token = token;
    s->address = h->address;
    s->endpoint = endpoint;
    s->speed = h->speed;
    s->interrupt = owner > 0;
    s->max_packet = max_packet;
    s->toggle = toggle;
    s->data = data;
    s->length = length;
    s->actual = 0;
    atomic_store(&s->status, USB_PENDING);
    h->on_bus = owner;
    h->stage_since = h->now;
    h->controller->start(h->controller_ctx, s);
}

static void start_control_stage(UsbHost *h) {
    bool in = (h->setup[0] & 0x80) != 0;
    switch (h->control.part) {
    case PART_SETUP:
        start_stage(h, 0, USB_SETUP, 0, h->max_packet0, false, h->setup, 8);
        break;
    case PART_DATA:
        start_stage(h, 0, in ? USB_IN : USB_OUT, 0, h->max_packet0, true,
                    h->control.data, h->control.length);
        break;
    default:                 /* an empty packet the other way; IN if there was no data */
        start_stage(h, 0, in && h->control.length ? USB_OUT : USB_IN, 0,
                    h->max_packet0, true, h->setup, 0);
        break;
    }
}

static void end_control(UsbHost *h, UsbStatus status) {
    h->control.active = false;
    if (h->control.done) h->control.done(h->control.ctx, h, status, h->control.actual);
}

static void control_stage_over(UsbHost *h, UsbStatus status) {
    if (status != USB_OK) {
        end_control(h, status == USB_NAK ? USB_ERROR : status);
        return;
    }
    if (h->control.part == PART_DATA)
        h->control.actual = h->stage.actual < h->control.length ? h->stage.actual
                                                                : h->control.length;
    if (h->control.part == PART_STATUS) end_control(h, USB_OK);
    else h->control.part = h->control.part == PART_SETUP && h->control.length ? PART_DATA
                                                                              : PART_STATUS;
}

/* ---- interrupt endpoints ---- */

bool usb_host_open_pipe(UsbHost *h, uint8_t endpoint, uint8_t max_packet,
                        uint8_t interval, UsbPipeData data, void *ctx) {
    if (!max_packet || max_packet > USB_PIPE_MAX || !data) return false;
    for (unsigned i = 0; i < USB_MAX_PIPES; i++) {
        UsbPipe *p = &h->pipes[i];
        if (p->open) continue;
        p->open = true;
        p->halted = false;
        p->endpoint = endpoint & 15u;
        p->max_packet = max_packet;
        p->interval = interval ? interval : 1;
        p->toggle = false;
        p->errors = 0;
        p->next_ms = h->now;
        p->data = data;
        p->ctx = ctx;
        return true;
    }
    return false;
}

static void unhalted(void *ctx, UsbHost *h, UsbStatus status, unsigned actual) {
    UsbPipe *p = ctx;
    (void)actual;
    if (status == USB_ERROR) { start_over(h); return; }
    p->halted = false;
    p->toggle = false;                       /* CLEAR_FEATURE starts it at DATA0 */
}

static void pipe_stage_over(UsbHost *h, UsbPipe *p, UsbStatus status) {
    p->next_ms = h->now + p->interval;
    if (status == USB_ERROR) {
        if (++p->errors >= PIPE_ERRORS) start_over(h);
        return;
    }
    if (status == USB_STALL) {
        if (++p->errors >= PIPE_ERRORS) start_over(h);
        else p->halted = true;
        return;
    }
    p->errors = 0;
    if (status != USB_OK) return;
    p->toggle = h->stage.toggle;
    unsigned n = h->stage.actual < p->max_packet ? h->stage.actual : p->max_packet;
    p->data(p->ctx, h, p->buffer, n);
}

/* ---- finding out what it is ---- */

static void read_on(void *ctx, UsbHost *h, UsbStatus status, unsigned actual);

/* Calls each class driver once for every interface it might take. */
static bool offer_interfaces(UsbHost *h) {
    unsigned at = 0;
    bool     taken = false;
    const uint8_t *c = h->config;
    while (at + 2 <= h->config_bytes && c[at] >= 2 && at + c[at] <= h->config_bytes) {
        if (c[at + 1] != 4 || c[at] < 9) { at += c[at]; continue; }
        unsigned end = at + c[at];
        while (end + 2 <= h->config_bytes && c[end] >= 2 &&
               end + c[end] <= h->config_bytes && c[end + 1] != 4) end += c[end];
        if (c[at + 3] == 0) {                /* the default setting only */
            for (unsigned i = 0; i < h->class_count; i++) {
                if (h->classes[i].bound) continue;
                if (!h->classes[i].class_->probe(h->classes[i].ctx, h, c + at, end - at)) continue;
                h->classes[i].bound = true;
                taken = true;
                break;
            }
        }
        at = end;
    }
    return taken;
}

static void ask(UsbHost *h, uint8_t type, uint8_t request, uint16_t value, uint16_t length) {
    h->asked = true;
    usb_host_control(h, type, request, value, 0, length ? h->config : NULL, length, read_on, NULL);
}

static void read_next(UsbHost *h) {
    unsigned want;
    switch (h->step) {
    case READ_FIRST_8:
        /* Only the first 8 bytes: they say how big endpoint 0's packets are,
         * and any size carries 8. */
        h->max_packet0 = 8;
        ask(h, 0x80, GET_DESCRIPTOR, 0x0100, 8);
        break;
    case GIVE_ADDRESS:     ask(h, 0x00, SET_ADDRESS, DEVICE_ADDRESS, 0); break;
    case ADDRESS_WAIT:     if (reached(h->now, h->until)) h->step = READ_DEVICE; break;
    case READ_DEVICE:      ask(h, 0x80, GET_DESCRIPTOR, 0x0100, 18); break;
    case READ_CONFIG_HEAD: ask(h, 0x80, GET_DESCRIPTOR, 0x0200, 9); break;
    case READ_CONFIG:
        want = h->config[2] | (unsigned)h->config[3] << 8;
        ask(h, 0x80, GET_DESCRIPTOR, 0x0200, (uint16_t)(want < USB_CONFIG_MAX ? want : USB_CONFIG_MAX));
        break;
    default:               ask(h, 0x00, SET_CONFIGURATION, h->config[5], 0); break;
    }
}

/* What was asked for has come, or hasn't. */
static void read_on(void *ctx, UsbHost *h, UsbStatus status, unsigned actual) {
    const uint8_t *d = h->config;
    (void)ctx;
    h->asked = false;
    if (status != USB_OK) { start_over(h); return; }
    switch (h->step) {
    case READ_FIRST_8:
        if (actual < 8 || d[1] != 1 || (d[7] != 8 && d[7] != 16 && d[7] != 32 && d[7] != 64)) break;
        h->max_packet0 = d[7];
        h->step = GIVE_ADDRESS;
        return;
    case GIVE_ADDRESS:
        h->address = DEVICE_ADDRESS;
        h->step = ADDRESS_WAIT;
        h->until = h->now + ADDRESS_MS;
        return;
    case READ_DEVICE:
        if (actual < 18 || d[1] != 1 || !d[17]) break;
        h->vendor  = (uint16_t)(d[8] | d[9] << 8);
        h->product = (uint16_t)(d[10] | d[11] << 8);
        h->step = READ_CONFIG_HEAD;
        return;
    case READ_CONFIG_HEAD:
        if (actual < 9 || d[1] != 2 || (d[2] | d[3] << 8) < 9) break;
        h->step = READ_CONFIG;
        return;
    case READ_CONFIG:
        if (actual < 9 || d[1] != 2) break;
        h->config_bytes = (uint16_t)actual;
        if (offer_interfaces(h)) h->step = CONFIGURE;
        else enter(h, USB_UNSUPPORTED, 0, 0);
        return;
    default:                                 /* configured */
        enter(h, USB_READY, 0, 0);
        h->tries = 0;
        for (unsigned i = 0; i < h->class_count; i++)
            if (h->classes[i].bound) h->classes[i].class_->start(h->classes[i].ctx, h);
        return;
    }
    start_over(h);                           /* nonsense */
}

/* ---- the poll ---- */

static void check_port(UsbHost *h) {
    UsbPort p = { 0 };
    h->controller->port(h->controller_ctx, &p);
    if (p.changes != h->port_changes || (!p.connected && h->state != USB_EMPTY)) {
        if (h->state == USB_SETTLING && h->step == RESET)
            h->controller->reset(h->controller_ctx, false);
        h->port_changes = p.changes;
        let_go(h);
        h->state = USB_EMPTY;
    }
    if (h->state == USB_EMPTY && p.connected) {
        h->tries = 0;
        enter(h, USB_SETTLING, SETTLE, SETTLE_MS);
    }
}

static void settle(UsbHost *h) {
    if (!reached(h->now, h->until)) return;
    UsbPort p = { 0 };
    switch (h->step) {
    case SETTLE:
        h->controller->reset(h->controller_ctx, true);
        enter(h, USB_SETTLING, RESET, RESET_MS);
        break;
    case RESET:
        h->controller->reset(h->controller_ctx, false);
        enter(h, USB_SETTLING, RECOVER, RECOVER_MS);
        break;
    default:
        h->controller->port(h->controller_ctx, &p);
        h->speed = p.speed;                  /* known for sure after the reset */
        h->address = 0;
        h->asked = false;
        enter(h, USB_READING, READ_FIRST_8, 0);
        break;
    }
}

/* Whatever is on the bus, if it's over. False: still going. */
static bool finish_stage(UsbHost *h) {
    if (h->on_bus < 0) return true;
    int      owner = h->on_bus;
    int      status = atomic_load(&h->stage.status);
    uint32_t limit = owner ? INTERRUPT_MS : CONTROL_MS;
    if (status == USB_PENDING) {
        if (!reached(h->now, h->stage_since + limit)) return false;
        h->controller->cancel(h->controller_ctx, &h->stage);
        status = USB_ERROR;
    }
    h->on_bus = -1;
    if (owner) pipe_stage_over(h, &h->pipes[owner - 1], (UsbStatus)status);
    else       control_stage_over(h, (UsbStatus)status);
    return true;
}

/* Put something on the bus. False: nothing to do. */
static bool start_something(UsbHost *h) {
    if (h->control.active) { start_control_stage(h); return true; }
    for (unsigned i = 0; i < USB_MAX_PIPES; i++) {
        UsbPipe *p = &h->pipes[i];
        if (!p->open) continue;
        if (p->halted) {
            if (usb_host_control(h, 0x02, CLEAR_FEATURE, 0, 0x80u | p->endpoint, NULL, 0, unhalted, p))
                return true;
        } else if (reached(h->now, p->next_ms)) {
            start_stage(h, (int)i + 1, USB_IN, p->endpoint, p->max_packet, p->toggle,
                        p->buffer, p->max_packet);
            return true;
        }
    }
    return false;
}

void usb_host_poll(UsbHost *h, uint32_t now_ms) {
    h->now = now_ms;
    check_port(h);
    if (h->state == USB_SETTLING) { settle(h); return; }
    /* As far as it goes without waiting; a bound, in case that's for ever. */
    for (int i = 0; i < 16; i++) {
        if (!finish_stage(h)) return;
        if (h->state == USB_READING && !h->asked) read_next(h);
        if (h->state == USB_READY)
            for (unsigned c = 0; c < h->class_count; c++)
                if (h->classes[c].bound && h->classes[c].class_->poll)
                    h->classes[c].class_->poll(h->classes[c].ctx, h, now_ms);
        if (h->state != USB_READING && h->state != USB_READY) return;
        if (!start_something(h)) return;
    }
}
