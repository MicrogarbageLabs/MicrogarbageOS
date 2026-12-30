/* ============================================================
 *  vm/vm_jit.h — the translator, a prototype: on a Cortex-M7 (Thumb-2),
 *  with VM_JIT=1, the interpreter's blocks (src/vm/vm_core.c) are turned
 *  into machine code as they're decoded, and run as that. Its integer
 *  instructions only, for now; anything else, and any access its checks
 *  turn down, goes on in the interpreter, from that instruction.
 *
 *  The host gives it the RAM to put the code in, executable: a TCM is the
 *  fastest, and in cached RAM it does the caches' maintenance itself (the
 *  Nucleo-H745ZI-Q uses both, vmhost.c there). Without a buffer, nothing is
 *  translated.
 *
 *  Public domain (CC0). No warranty.
 * ============================================================ */
#ifndef VM_JIT_H
#define VM_JIT_H

#include <stdint.h>

/* The buffer the translations go in, and its size (of which it uses 128 KB
 * at most); NULL turns it off.
 * Throws away what's there (and the blocks that used it). Not while a VM is
 * inside vm_step: under the preemptive scheduler, between presched_hold and
 * presched_release. */
void vm_jit_set_code_buffer(void *buf, uint32_t size);

/* The translations stay once the buffer is full, and what doesn't fit is
 * interpreted. How many blocks that has happened to: if it grows, what's
 * running doesn't fit. */
uint32_t vm_jit_refused(void);

/* If any were refused since the last call, frees the 4 KB of them that has run
 * the least lately, for those a program has gone on to. For the host to call,
 * once a second or so, and as vm_jit_set_code_buffer not while a VM is inside
 * vm_step. */
void vm_jit_make_room(void);

#endif /* VM_JIT_H */
