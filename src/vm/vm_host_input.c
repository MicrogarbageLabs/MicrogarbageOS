/* ============================================================
 *  vm_host_input.c — SYS_INPUT_*: key events for guest VMs
 *  See vm/vm_host_input.h. Public domain (CC0). No warranty.
 * ============================================================ */

#include "vm/vm_host_input.h"
#include "vm/vm_ecall.h"

#include <string.h>

#define NO_OWNER UINT16_MAX

static Input   *g_input;
static uint16_t g_owner = NO_OWNER;

static void ret(VmCpu *cpu, int32_t v) { cpu->regs[VM_REG_A0] = (uint32_t)v; }

static bool owns(VmCpu *cpu) {
    if (g_input && g_owner == cpu->vm_id) return true;
    ret(cpu, g_input ? -VM_EBUSY : -VM_ENODEV);
    return false;
}

static void handle_open(VmCpu *cpu, void *system) {
    (void)system;
    if (!g_input) { ret(cpu, -VM_ENODEV); return; }
    if (g_owner != NO_OWNER && g_owner != cpu->vm_id) { ret(cpu, -VM_EBUSY); return; }
    input_restart(g_input);
    g_owner = cpu->vm_id;
    ret(cpu, 0);
}

static void handle_close(VmCpu *cpu, void *system) {
    (void)system;
    if (!owns(cpu)) return;
    g_owner = NO_OWNER;
    ret(cpu, 0);
}

static void handle_read(VmCpu *cpu, void *system) {
    uint32_t addr = cpu->regs[VM_REG_A0], max = cpu->regs[VM_REG_A1], n = 0;
    (void)system;
    if (!owns(cpu)) return;
    if (max > INPUT_QUEUE) max = INPUT_QUEUE;
    if (!max) { ret(cpu, 0); return; }
    /* The whole buffer, before an event is taken out of the queue. */
    uint8_t *out = vm_translate_write(cpu, addr, max * (uint32_t)sizeof(InputEvent));
    if (!out) {
        cpu->trap_cause = TRAP_NONE;
        ret(cpu, -VM_EFAULT);
        return;
    }
    InputEvent e;
    for (; n < max && input_read(g_input, &e); n++) memcpy(out + n * sizeof e, &e, sizeof e);
    ret(cpu, (int32_t)n);
}

bool vm_host_input_in_use(void) { return g_owner != NO_OWNER; }

void vm_host_input_release_for_vm(uint16_t vm_id) {
    if (g_owner == vm_id) g_owner = NO_OWNER;
}

static void unload_hook(uint16_t vm_id, void *userdata) {
    (void)userdata;
    vm_host_input_release_for_vm(vm_id);
}

void vm_host_input_set(Input *input) {
    g_input = input;
    g_owner = NO_OWNER;
}

bool vm_host_install_input(VmSystem *sys, Input *input) {
    static const struct { uint32_t number; VmEcallHandler handler; } k_calls[] = {
        { SYS_INPUT_OPEN,  handle_open  },
        { SYS_INPUT_CLOSE, handle_close },
        { SYS_INPUT_READ,  handle_read  },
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
    vm_host_input_set(input);
    return true;
}
