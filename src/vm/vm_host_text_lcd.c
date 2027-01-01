/* ============================================================
 *  vm_host_text_lcd.c — SYS_LCD_*: a character LCD for guest VMs
 *  See vm/vm_host_text_lcd.h. Public domain (CC0). No warranty.
 * ============================================================ */

#include "vm/vm_host_text_lcd.h"
#include "vm/vm_ecall.h"

#include <string.h>

#define NO_OWNER UINT16_MAX

static TextLcd *g_lcd;
static uint16_t g_owner = NO_OWNER;

static void ret(VmCpu *cpu, int32_t v) { cpu->regs[VM_REG_A0] = (uint32_t)v; }

static bool owns(VmCpu *cpu) {
    if (g_lcd && g_owner == cpu->vm_id) return true;
    ret(cpu, g_lcd ? -VM_EBUSY : -VM_ENODEV);
    return false;
}

static const void *readable(VmCpu *cpu, uint32_t addr, uint32_t bytes) {
    const void *p = vm_translate_read(cpu, addr, bytes);
    if (!p) cpu->trap_cause = TRAP_NONE;
    return p;
}

static void handle_info(VmCpu *cpu, void *system) {
    (void)system;
    if (!g_lcd) { ret(cpu, -VM_ENODEV); return; }
    void *out = vm_translate_write(cpu, cpu->regs[VM_REG_A0], sizeof g_lcd->info);
    if (!out) {
        cpu->trap_cause = TRAP_NONE;
        ret(cpu, -VM_EFAULT);
        return;
    }
    memcpy(out, &g_lcd->info, sizeof g_lcd->info);
    ret(cpu, 0);
}

static void handle_open(VmCpu *cpu, void *system) {
    (void)system;
    if (!g_lcd) { ret(cpu, -VM_ENODEV); return; }
    if (g_owner != NO_OWNER && g_owner != cpu->vm_id) { ret(cpu, -VM_EBUSY); return; }
    text_lcd_reset(g_lcd);
    g_owner = cpu->vm_id;
    ret(cpu, 0);
}

static void handle_close(VmCpu *cpu, void *system) {
    (void)system;
    if (!owns(cpu)) return;
    g_owner = NO_OWNER;
    ret(cpu, 0);
}

static void handle_write(VmCpu *cpu, void *system) {
    uint32_t col = cpu->regs[VM_REG_A0], row = cpu->regs[VM_REG_A1];
    uint32_t addr = cpu->regs[VM_REG_A2], n = cpu->regs[VM_REG_A3];
    (void)system;
    if (!owns(cpu)) return;
    if (row >= g_lcd->info.rows || col >= g_lcd->info.cols || !n) { ret(cpu, 0); return; }
    if (n > g_lcd->info.cols - col) n = g_lcd->info.cols - col;
    const void *text = readable(cpu, addr, n);
    if (!text) { ret(cpu, -VM_EFAULT); return; }
    ret(cpu, (int32_t)text_lcd_write(g_lcd, col, row, text, n));
}

static void handle_glyph(VmCpu *cpu, void *system) {
    uint32_t n = cpu->regs[VM_REG_A0], addr = cpu->regs[VM_REG_A1];
    (void)system;
    if (!owns(cpu)) return;
    if (n >= g_lcd->info.glyphs) { ret(cpu, -VM_EINVAL); return; }
    const void *rows = readable(cpu, addr, g_lcd->info.cell_h);
    if (!rows) { ret(cpu, -VM_EFAULT); return; }
    (void)text_lcd_glyph(g_lcd, n, rows);
    ret(cpu, 0);
}

static void handle_cursor(VmCpu *cpu, void *system) {
    uint32_t cursor = cpu->regs[VM_REG_A2];
    (void)system;
    if (!owns(cpu)) return;
    if (cursor > TEXT_LCD_CURSOR_BLOCK) { ret(cpu, -VM_EINVAL); return; }
    text_lcd_cursor(g_lcd, cpu->regs[VM_REG_A0], cpu->regs[VM_REG_A1], (TextLcdCursor)cursor);
    ret(cpu, 0);
}

static void handle_light(VmCpu *cpu, void *system) {
    (void)system;
    if (!owns(cpu)) return;
    text_lcd_light(g_lcd, cpu->regs[VM_REG_A0] != 0);
    ret(cpu, 0);
}

bool vm_host_text_lcd_in_use(void) { return g_owner != NO_OWNER; }

void vm_host_text_lcd_release_for_vm(uint16_t vm_id) {
    if (g_owner == vm_id) g_owner = NO_OWNER;
}

static void unload_hook(uint16_t vm_id, void *userdata) {
    (void)userdata;
    vm_host_text_lcd_release_for_vm(vm_id);
}

void vm_host_text_lcd_set(TextLcd *lcd) {
    g_lcd = lcd;
    g_owner = NO_OWNER;
}

bool vm_host_install_text_lcd(VmSystem *sys, TextLcd *lcd) {
    static const struct { uint32_t number; VmEcallHandler handler; } k_calls[] = {
        { SYS_LCD_INFO,   handle_info   },
        { SYS_LCD_OPEN,   handle_open   },
        { SYS_LCD_CLOSE,  handle_close  },
        { SYS_LCD_WRITE,  handle_write  },
        { SYS_LCD_GLYPH,  handle_glyph  },
        { SYS_LCD_CURSOR, handle_cursor },
        { SYS_LCD_LIGHT,  handle_light  },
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
    vm_host_text_lcd_set(lcd);
    return true;
}
