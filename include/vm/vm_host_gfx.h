/* ============================================================
 *  vm_host_gfx.h — a pixel display for guest VMs
 *
 *  Installs the SYS_GFX_* handlers over a Display (gfx/display.h).
 *  Guests send lists of drawing commands (gfx/gfx_list.h); the
 *  native library draws them, and present shows the result.
 *
 *  One VM owns the screen at a time, from SYS_GFX_OPEN until it
 *  closes it, exits or is killed. The last picture stays up.
 *
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#ifndef VM_HOST_GFX_H
#define VM_HOST_GFX_H

#include "gfx/display.h"
#include "vm/vm_system.h"

#include <stdbool.h>
#include <stdint.h>

/* How much one SYS_GFX_DRAW may do before it returns and lets the other VMs
 * run, in GfxSurface's cost: about 8 solid pixels each. The default is
 * between one and two fills of a 320x240 screen; to be set from
 * measurements on a board. */
#ifndef VM_GFX_MAX_COST
#define VM_GFX_MAX_COST 16384u
#endif

/* The display must outlive the system, and be drawn on by nothing else.
 * NULL: there's no screen, and SYS_GFX_OPEN says so. */
bool vm_host_install_gfx(VmSystem *sys, Display *display);

/* Another display, or NULL for none, for a device whose screen comes and
 * goes. A guest that has the old one loses it. */
void vm_host_gfx_set_display(Display *display);

/* A guest has the screen. */
bool vm_host_gfx_in_use(void);

/* Called when a VM is unloaded (the install registers it). Harmless for a VM
 * that didn't have the screen. */
void vm_host_gfx_release_for_vm(uint16_t vm_id);

#endif /* VM_HOST_GFX_H */
