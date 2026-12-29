/* ============================================================
 *  vm_host_input.h — key events for guest VMs
 *
 *  Installs the SYS_INPUT_* handlers over an Input (input/input.h).
 *  One VM at a time gets the events, from SYS_INPUT_OPEN until it
 *  closes it, exits or is killed. What's typed while nobody is
 *  listening is dropped when somebody starts to.
 *
 *  Public domain (CC0). No warranty.
 * ============================================================ */

#ifndef VM_HOST_INPUT_H
#define VM_HOST_INPUT_H

#include "input/input.h"
#include "vm/vm_system.h"

#include <stdbool.h>
#include <stdint.h>

/* The input must outlive the system and belong to the thread that steps it.
 * NULL: the host has none, and SYS_INPUT_OPEN says so. */
bool vm_host_install_input(VmSystem *sys, Input *input);

/* Another input, or NULL for none. A guest that has the old one loses it. */
void vm_host_input_set(Input *input);

/* A guest has the keys. */
bool vm_host_input_in_use(void);

/* Called when a VM is unloaded (the install registers it). */
void vm_host_input_release_for_vm(uint16_t vm_id);

#endif /* VM_HOST_INPUT_H */
