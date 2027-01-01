/* ============================================================
 *  vm_host_text_lcd.h — a character LCD for guest VMs
 *
 *  Installs the SYS_LCD_* handlers over a TextLcd (gfx/text_lcd.h).
 *  Any guest may ask what the display can do; one at a time has it,
 *  from SYS_LCD_OPEN until it closes it, exits or is killed. The last
 *  text stays up.
 *
 *  The calls only change what should be shown, and never wait for the
 *  display: the host calls text_lcd_poll every few ms, or
 *  vm_host_term_poll, which does.
 *
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#ifndef VM_HOST_TEXT_LCD_H
#define VM_HOST_TEXT_LCD_H

#include "gfx/text_lcd.h"
#include "vm/vm_system.h"

#include <stdbool.h>
#include <stdint.h>

/* The display must outlive the system. NULL: there's none, and the calls say
 * so. */
bool vm_host_install_text_lcd(VmSystem *sys, TextLcd *lcd);

/* Another display, or NULL for none. A guest that has the old one loses it. */
void vm_host_text_lcd_set(TextLcd *lcd);

/* A guest has the display. */
bool vm_host_text_lcd_in_use(void);

/* Called when a VM is unloaded (the install registers it). */
void vm_host_text_lcd_release_for_vm(uint16_t vm_id);

#endif /* VM_HOST_TEXT_LCD_H */
