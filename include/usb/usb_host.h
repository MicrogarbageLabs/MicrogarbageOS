/* ============================================================
 *  usb_host.h — a small USB host: one device on one port
 *
 *  Notices a device being plugged in, resets it, reads what it is,
 *  gives it an address and a configuration, and hands each of its
 *  interfaces to a class driver that wants it (usb_keyboard.h).
 *  Unplugged, it forgets it all and waits for the next.
 *
 *  The hardware is behind UsbController: a board's driver, or on a
 *  PC the simulated one (usb_sim.h).
 *
 *  Nothing blocks and nothing is allocated. Everything happens in
 *  usb_host_poll, called every millisecond or so from one thread;
 *  only a stage's `status` may be set from elsewhere (an interrupt).
 *  One stage is on the bus at a time.
 *
 *  Not yet: hubs (a keyboard with one inside included), more than
 *  one device, high speed, bulk and isochronous transfers.
 *
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#ifndef USB_HOST_H
#define USB_HOST_H

#include <stdint.h>      /* first: newlib's stdatomic.h needs it */
#include <stdatomic.h>
#include <stdbool.h>

/* ---- the controller's driver ---- */

typedef enum { USB_LOW_SPEED = 0, USB_FULL_SPEED } UsbSpeed;

typedef enum {
    USB_PENDING = 0,
    USB_OK,
    USB_NAK,              /* interrupt IN: the device has nothing to say */
    USB_STALL,            /* the device refuses */
    USB_ERROR             /* no answer, or a broken one, after the retries */
} UsbStatus;

typedef enum { USB_SETUP = 0, USB_IN, USB_OUT } UsbToken;

/* One stage of a transfer: a SETUP packet, or data one way, split into
 * packets by the controller or its driver. */
typedef struct {
    UsbToken  token;
    uint8_t   address, endpoint;
    UsbSpeed  speed;
    bool      interrupt;     /* an interrupt endpoint: report a NAK. On a control
                              * one try again until told to cancel */
    uint8_t   max_packet;
    bool      toggle;        /* DATA1 first; left as the next packet's */
    uint8_t  *data;          /* aligned to 4 */
    uint16_t  length;
    uint16_t  actual;        /* moved; an IN may be short */
    atomic_int status;       /* UsbStatus: set last, when the stage is over */
} UsbStage;

typedef struct {
    bool     connected;
    UsbSpeed speed;          /* once connected */
    uint32_t changes;        /* counts plugging in and out, so a quick swap is seen */
} UsbPort;

typedef struct {
    void (*port)(void *ctx, UsbPort *out);
    /* Drive the bus reset, or stop: then the port is enabled. */
    void (*reset)(void *ctx, bool on);
    /* Begin a stage. It may be over before this returns. */
    void (*start)(void *ctx, UsbStage *s);
    /* Give the stage up; it isn't touched after this returns. */
    void (*cancel)(void *ctx, UsbStage *s);
} UsbController;

/* ---- class drivers ---- */

struct UsbHost;

typedef struct {
    /* An interface descriptor, and `bytes` of descriptors up to the next.
     * True to take it. Nothing may be sent yet. */
    bool (*probe)(void *ctx, struct UsbHost *h, const uint8_t *interface, unsigned bytes);
    /* The device is configured. Only for a driver that took an interface. */
    void (*start)(void *ctx, struct UsbHost *h);
    /* Every poll until it's gone. May be NULL. */
    void (*poll)(void *ctx, struct UsbHost *h, uint32_t now_ms);
    void (*gone)(void *ctx, struct UsbHost *h);
} UsbClass;

/* ---- the host ---- */

typedef enum {
    USB_EMPTY = 0,           /* nothing plugged in */
    USB_SETTLING,            /* plugged in; waiting, resetting */
    USB_READING,             /* finding out what it is */
    USB_READY,               /* configured, its drivers running */
    USB_UNSUPPORTED,         /* no driver wants it: until it's unplugged */
    USB_FAILED               /* it doesn't answer sensibly: until it's unplugged */
} UsbState;

#ifndef USB_CONFIG_MAX
#define USB_CONFIG_MAX   512   /* of a configuration descriptor; the rest isn't looked at */
#endif
#define USB_MAX_CLASSES  4
#define USB_MAX_PIPES    2
#define USB_PIPE_MAX     64

typedef void (*UsbControlDone)(void *ctx, struct UsbHost *h, UsbStatus status, unsigned actual);
typedef void (*UsbPipeData)(void *ctx, struct UsbHost *h, const uint8_t *data, unsigned bytes);

typedef struct {
    bool        open, halted;
    uint8_t     endpoint, max_packet, interval;
    bool        toggle;
    uint8_t     errors;
    uint32_t    next_ms;
    UsbPipeData data;
    void       *ctx;
    _Alignas(4) uint8_t buffer[USB_PIPE_MAX];
} UsbPipe;

typedef struct UsbHost {
    const UsbController *controller;
    void                *controller_ctx;
    struct { const UsbClass *class_; void *ctx; bool bound; } classes[USB_MAX_CLASSES];
    unsigned             class_count;

    UsbState             state;
    unsigned             step;           /* within the state */
    unsigned             tries;
    bool                 asked;          /* USB_READING: waiting for an answer */
    uint32_t             now, until, port_changes;
    UsbSpeed             speed;
    uint8_t              address, max_packet0;
    uint16_t             vendor, product;

    UsbStage             stage;
    int                  on_bus;         /* the stage's owner: -1 none, 0 control, 1.. a pipe */
    uint32_t             stage_since;

    struct {
        bool             active;
        int              part;           /* setup, data, status */
        uint8_t         *data;
        uint16_t         length, actual;
        UsbControlDone   done;
        void            *ctx;
    } control;
    UsbPipe              pipes[USB_MAX_PIPES];

    _Alignas(4) uint8_t  setup[8];
    _Alignas(4) uint8_t  config[USB_CONFIG_MAX];
    uint16_t             config_bytes;
} UsbHost;

void usb_host_init(UsbHost *h, const UsbController *controller, void *ctx);
bool usb_host_add_class(UsbHost *h, const UsbClass *c, void *ctx);
void usb_host_poll(UsbHost *h, uint32_t now_ms);

/* ---- for class drivers ---- */

/* A control transfer on endpoint 0. False while another is going on: try at
 * the next poll. `data` stays the caller's, aligned to 4, until `done`,
 * which isn't called if the device is unplugged first. */
bool usb_host_control(UsbHost *h, uint8_t type, uint8_t request, uint16_t value,
                      uint16_t index, uint8_t *data, uint16_t length,
                      UsbControlDone done, void *ctx);

/* Ask an interrupt IN endpoint for data every `interval` ms, until the device
 * is gone. */
bool usb_host_open_pipe(UsbHost *h, uint8_t endpoint, uint8_t max_packet,
                        uint8_t interval, UsbPipeData data, void *ctx);

#endif /* USB_HOST_H */
