/* ============================================================
 *  vm_host_gfx.c — SYS_GFX_*: a pixel display for guest VMs
 *  See vm/vm_host_gfx.h for the public contract.
 *
 *  Nothing here blocks. While the panel or a copy has the buffer
 *  the calls return -EAGAIN, and the guest's library sleeps a tick
 *  and tries again.
 *
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#include "vm/vm_host_gfx.h"
#include "vm/vm_ecall.h"

#include <string.h>

#define NO_OWNER UINT16_MAX

static Display *g_display;
static uint16_t g_owner = NO_OWNER;

static void ret(VmCpu *cpu, int32_t v) { cpu->regs[VM_REG_A0] = (uint32_t)v; }

/* The caller has the screen, or gets told it hasn't. */
static bool owns(VmCpu *cpu) {
    if (g_display && g_owner == cpu->vm_id) return true;
    ret(cpu, g_display ? -VM_EBUSY : -VM_ENODEV);
    return false;
}

/* A failed translation leaves a trap behind; the guest gets an error code
 * instead. */
static const void *readable(VmCpu *cpu, uint32_t addr, uint32_t bytes) {
    const void *p = vm_translate_read(cpu, addr, bytes);
    if (!p) cpu->trap_cause = TRAP_NONE;
    return p;
}

static const void *resolve(void *ctx, uint32_t addr, uint32_t bytes) {
    return readable(ctx, addr, bytes);
}

static void handle_open(VmCpu *cpu, void *system) {
    (void)system;
    if (!g_display) { ret(cpu, -VM_ENODEV); return; }
    if (g_owner != NO_OWNER && g_owner != cpu->vm_id) { ret(cpu, -VM_EBUSY); return; }

    GfxScreenInfo *out = vm_translate_write(cpu, cpu->regs[VM_REG_A0], sizeof *out);
    if (!out) {
        cpu->trap_cause = TRAP_NONE;
        ret(cpu, -VM_EFAULT);
        return;
    }
    if (!display_reset(g_display)) { ret(cpu, -VM_EAGAIN); return; }

    GfxScreenInfo info = {
        .width   = g_display->info.width,
        .height  = g_display->info.height,
        .format  = g_display->info.format,
        .buffers = g_display->buffer[1] ? 2 : 1,
        .scale   = g_display->info.scale,
        .grey    = g_display->info.grey,
    };
    memcpy(out, &info, sizeof info);
    g_owner = cpu->vm_id;
    ret(cpu, 0);
}

static void handle_close(VmCpu *cpu, void *system) {
    (void)system;
    if (!owns(cpu)) return;
    g_owner = NO_OWNER;
    ret(cpu, 0);
}

static void handle_draw(VmCpu *cpu, void *system) {
    (void)system;
    uint32_t addr = cpu->regs[VM_REG_A0], bytes = cpu->regs[VM_REG_A1], done = 0;
    if (!owns(cpu)) return;
    if (!bytes) { ret(cpu, 0); return; }
    if ((addr & 3u) || bytes > INT32_MAX) { ret(cpu, -VM_EINVAL); return; }
    const void *list = readable(cpu, addr, bytes);
    if (!list) { ret(cpu, -VM_EFAULT); return; }
    GfxSurface *s = display_draw(g_display);
    if (!s) { ret(cpu, -VM_EAGAIN); return; }
    switch (gfx_list_run(s, list, bytes, VM_GFX_MAX_COST, resolve, cpu, &done)) {
    case GFX_LIST_OK:    ret(cpu, (int32_t)done); break;
    case GFX_LIST_FAULT: ret(cpu, -VM_EFAULT); break;
    default:             ret(cpu, -VM_EINVAL); break;
    }
}

static void handle_present(VmCpu *cpu, void *system) {
    (void)system;
    uint32_t flags = cpu->regs[VM_REG_A0];
    if (!owns(cpu)) return;
    if (flags & ~GFX_PRESENT_REDRAW) { ret(cpu, -VM_EINVAL); return; }
    switch (display_present(g_display, flags)) {
    case DISPLAY_OK:   ret(cpu, 0); break;
    case DISPLAY_BUSY: ret(cpu, -VM_EAGAIN); break;
    default:           ret(cpu, -VM_EIO); break;
    }
}

static void handle_palette(VmCpu *cpu, void *system) {
    (void)system;
    uint32_t addr = cpu->regs[VM_REG_A0], first = cpu->regs[VM_REG_A1];
    uint32_t count = cpu->regs[VM_REG_A2], rgb[256];
    if (!owns(cpu)) return;
    if (g_display->info.format != GFX_8BIT || g_display->info.grey || first > 256u || count > 256u - first) {
        ret(cpu, -VM_EINVAL);
        return;
    }
    if (!count) { ret(cpu, 0); return; }
    const void *p = readable(cpu, addr, count * 4u);
    if (!p) { ret(cpu, -VM_EFAULT); return; }
    memcpy(rgb, p, count * 4u);
    (void)display_palette(g_display, rgb, first, count);
    ret(cpu, 0);
}

bool vm_host_gfx_in_use(void) { return g_owner != NO_OWNER; }

void vm_host_gfx_release_for_vm(uint16_t vm_id) {
    if (g_owner == vm_id) g_owner = NO_OWNER;
}

static void unload_hook(uint16_t vm_id, void *userdata) {
    (void)userdata;
    vm_host_gfx_release_for_vm(vm_id);
}

void vm_host_gfx_set_display(Display *display) {
    g_display = display;
    g_owner = NO_OWNER;
}

bool vm_host_install_gfx(VmSystem *sys, Display *display) {
    static const struct { uint32_t number; VmEcallHandler handler; } k_calls[] = {
        { SYS_GFX_OPEN,    handle_open    },
        { SYS_GFX_CLOSE,   handle_close   },
        { SYS_GFX_DRAW,    handle_draw    },
        { SYS_GFX_PRESENT, handle_present },
        { SYS_GFX_PALETTE, handle_palette },
    };
    const unsigned n = sizeof k_calls / sizeof k_calls[0];
    if (!sys || !sys->ecall_router) return false;
    unsigned i = 0;
    while (i < n && vm_ecall_register(sys->ecall_router, k_calls[i].number,
                                      k_calls[i].handler)) i++;
    if (i < n || !vm_system_register_unload_hook(sys, unload_hook, NULL)) {
        while (i--) vm_ecall_unregister(sys->ecall_router, k_calls[i].number);
        return false;
    }
    vm_host_gfx_set_display(display);
    return true;
}
