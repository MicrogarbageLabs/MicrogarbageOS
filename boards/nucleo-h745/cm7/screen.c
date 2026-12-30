/* ============================================================
 *  screen.c — see screen.h. Public domain (CC0). No warranty.
 * ============================================================ */
#include "screen.h"
#include "vmhost.h"
#include "vm/vm_host_gfx.h"
#include "vm/vm_host_input.h"

enum { BUFFER = GFX_BYTES(320, 240, GFX_8BIT) };
#define AXI __attribute__((section(".axibss"), aligned(32)))
static uint8_t g_pixels[2][BUFFER] AXI;
static uint8_t g_letters[8 * 1024] AXI;    /* grey ones, kept */
static GfxGlyphs g_glyphs;

Display screen_display;
Input   screen_input;

static bool g_open;

void *screen_spare(uint32_t *bytes) {
    *bytes = sizeof g_pixels;
    return g_open ? NULL : g_pixels;
}

bool screen_open(const DisplayInfo *info, const DisplayBackend *backend, void *ctx,
                 const InputLayout *layout) {
    static bool installed;
    VmSystem *sys = vmhost_system();
    g_open = true;                         /* even if this fails: screen_close follows */
    vmhost_code_home();
    if (!sys || info->width < 16 || info->height < 16 || info->width > 2048 || info->height > 2048 ||
        (info->format != GFX_1BIT && info->format != GFX_8BIT) ||
        GFX_BYTES(info->width, info->height, info->format) > BUFFER ||
        !display_init(&screen_display, info, backend, ctx, g_pixels[0], g_pixels[1])) return false;
    if (info->grey) {
        gfx_glyphs_init(&g_glyphs, g_letters, sizeof g_letters);
        screen_display.surface.glyphs = &g_glyphs;
    }
    input_init(&screen_input, layout);
    if (!installed) {
        if (!vm_host_install_gfx(sys, NULL) || !vm_host_install_input(sys, NULL)) return false;
        installed = true;
    }
    vm_pre_lock(VM_LOCK_SCREEN);
    vm_host_gfx_set_display(&screen_display);
    vm_host_input_set(&screen_input);
    vm_pre_unlock(VM_LOCK_SCREEN);
    return true;
}

void screen_close(void) {
    g_open = false;
    vm_pre_lock(VM_LOCK_SCREEN);
    vm_host_gfx_set_display(NULL);
    vm_host_input_set(NULL);
    vm_pre_unlock(VM_LOCK_SCREEN);
}
