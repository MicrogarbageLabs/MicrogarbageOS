/* ============================================================
 *  serial.c — see serial.h. Public domain (CC0). No warranty.
 * ============================================================ */

#ifdef _WIN32
#include <windows.h>
#else
#define _DEFAULT_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#endif

#include "serial.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char g_error[200];
const char *serial_error(void) { return g_error; }

#ifdef _WIN32

struct Serial { HANDLE port; };

static Serial *failed(const char *what) {
    snprintf(g_error, sizeof g_error, "%s (Windows error %lu)", what, (unsigned long)GetLastError());
    return NULL;
}

Serial *serial_open(const char *port) {
    char path[80];
    DCB  dcb = { .DCBlength = sizeof dcb };
    /* A read returns at once with what there is, or waits 2 ms for a byte. */
    COMMTIMEOUTS t = { MAXDWORD, MAXDWORD, 2, 0, 1000 };
    snprintf(path, sizeof path, "\\\\.\\%s", port);
    HANDLE h = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return failed(GetLastError() == ERROR_ACCESS_DENIED ? "another program has it" : "it can't be opened");
    dcb.BaudRate = 115200;                 /* USB takes no notice */
    dcb.ByteSize = 8;
    dcb.fBinary = TRUE;
    dcb.fDtrControl = DTR_CONTROL_ENABLE;
    dcb.fRtsControl = RTS_CONTROL_ENABLE;
    if (!SetCommState(h, &dcb) || !SetCommTimeouts(h, &t)) {
        failed("it can't be set up");
        CloseHandle(h);
        return NULL;
    }
    PurgeComm(h, PURGE_RXCLEAR);
    Serial *s = malloc(sizeof *s);
    if (!s) { CloseHandle(h); return failed("no memory"); }
    s->port = h;
    return s;
}

int serial_read(Serial *s, void *buf, size_t max) {
    DWORD n = 0;
    return ReadFile(s->port, buf, (DWORD)max, &n, NULL) ? (int)n : -1;
}

bool serial_write(Serial *s, const void *data, size_t bytes) {
    DWORD n = 0;
    return WriteFile(s->port, data, (DWORD)bytes, &n, NULL) && n == bytes;
}

void serial_close(Serial *s) {
    if (!s) return;
    EscapeCommFunction(s->port, CLRDTR);
    CloseHandle(s->port);
    free(s);
}

bool serial_find(char *port, size_t size) { (void)port; (void)size; return false; }

#else

struct Serial { int fd; };

Serial *serial_open(const char *port) {
    struct termios t;
    int fd = open(port, O_RDWR | O_NOCTTY | O_CLOEXEC);
    if (fd < 0 || ioctl(fd, TIOCEXCL) != 0 || tcgetattr(fd, &t) != 0) {
        snprintf(g_error, sizeof g_error, "%s", errno == EBUSY ? "another program has it" : strerror(errno));
        if (fd >= 0) close(fd);
        return NULL;
    }
    t.c_iflag = 0;
    t.c_oflag = 0;
    t.c_lflag = 0;
    t.c_cflag = CS8 | CREAD | CLOCAL | HUPCL;      /* closing it says so to the board (DTR) */
    t.c_cc[VMIN] = 0;
    t.c_cc[VTIME] = 0;
    cfsetspeed(&t, B115200);                       /* USB takes no notice */
    Serial *s = malloc(sizeof *s);
    if (!s || tcsetattr(fd, TCSAFLUSH, &t) != 0) {
        snprintf(g_error, sizeof g_error, "it can't be set up");
        free(s);
        close(fd);
        return NULL;
    }
    s->fd = fd;
    return s;
}

int serial_read(Serial *s, void *buf, size_t max) {
    struct pollfd p = { .fd = s->fd, .events = POLLIN };
    int r = poll(&p, 1, 2);
    if (r == 0 || (r < 0 && errno == EINTR)) return 0;
    if (r < 0 || !(p.revents & POLLIN)) return -1;
    ssize_t n = read(s->fd, buf, max);
    return n > 0 ? (int)n : n < 0 && (errno == EINTR || errno == EAGAIN) ? 0 : -1;
}

bool serial_write(Serial *s, const void *data, size_t bytes) {
    const char *p = data;
    while (bytes) {
        ssize_t n = write(s->fd, p, bytes);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        p += n;
        bytes -= (size_t)n;
    }
    return true;
}

void serial_close(Serial *s) {
    if (!s) return;
    close(s->fd);
    free(s);
}

/* udev names the ports after what's on them. A board may have several: the
 * screen goes on its first, whose name comes first too (...-if00). */
bool serial_find(char *port, size_t size) {
    static const char k_dir[] = "/dev/serial/by-id";
    DIR           *d = opendir(k_dir);
    struct dirent *e;
    char           first[256] = "";
    while (d && (e = readdir(d)) != NULL) {
        if (strncmp(e->d_name, "usb-Microgarbage_OS_", 20) != 0) continue;
        if (!*first || strcmp(e->d_name, first) < 0) snprintf(first, sizeof first, "%s", e->d_name);
    }
    if (d) closedir(d);
    return *first && (size_t)snprintf(port, size, "%s/%s", k_dir, first) < size;
}

#endif
