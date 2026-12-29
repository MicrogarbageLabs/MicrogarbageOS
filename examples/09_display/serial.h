/* ============================================================
 *  serial.h — a serial port on Linux or Windows, as bytes
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#ifndef SERIAL_H
#define SERIAL_H

#include <stdbool.h>
#include <stddef.h>

typedef struct Serial Serial;

/* "/dev/ttyACM0", or "COM5". NULL: it can't be opened, or something else has
 * it; serial_error says why. */
Serial *serial_open(const char *port);
const char *serial_error(void);
/* What has come: waits a millisecond or two if nothing has, and returns 0
 * then, or -1 if the port is gone. */
int serial_read(Serial *s, void *buf, size_t max);
bool serial_write(Serial *s, const void *data, size_t bytes);
void serial_close(Serial *s);

/* The board's port, if one is plugged in and it can be told: true. */
bool serial_find(char *port, size_t size);

#endif /* SERIAL_H */
