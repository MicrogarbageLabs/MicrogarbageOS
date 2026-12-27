/* ============================================================
 *  input.c — key events, from a guest. See input.h.
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#include "input.h"
#include "vm_runtime.h"

static InputEvent g_events[8];
static int        g_next, g_count;     /* g_count is -errno after an error */

int input_open(void) {
    g_next = g_count = 0;
    return (int)_vm_sys0(SYS_INPUT_OPEN);
}

void input_close(void) { _vm_sys0(SYS_INPUT_CLOSE); }

int input_poll(InputEvent *e) {
    if (g_next >= g_count) {
        g_next = 0;
        g_count = (int)_vm_sys2(SYS_INPUT_READ, (uint32_t)(uintptr_t)g_events, 8);
        if (g_count <= 0) return 0;
    }
    *e = g_events[g_next++];
    return 1;
}

int input_wait(InputEvent *e) {
    while (!input_poll(e)) {
        if (g_count < 0) return 0;
        _vm_sys1(SYS_SLEEP_TICKS, 5);
    }
    return 1;
}
