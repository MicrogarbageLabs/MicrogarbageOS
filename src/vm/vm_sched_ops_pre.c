/* ============================================================
 *  vm_sched_ops_pre.c — preemptive backend ops (presched)
 *  Public domain (CC0). No warranty.
 *
 *  Implements the VmSchedOps vtable on top of the preemptive
 *  scheduler (presched.h). Each VM runs in its own presched task
 *  whose body drives vm_step and routes ECALLs through the
 *  system's router IN ITS OWN THREAD — so a blocking handler
 *  (handle_recv) parks that thread via presched_block, and the
 *  woken receiver delivers the message into its own memory. The
 *  cross-VM synchronous write the cooperative backend uses is
 *  dropped here (see handle_send in vm_system.c).
 *
 *  Concurrency safety: send/recv touch the shared mailbox queue
 *  from different task threads, so each mailbox runs a real mutex
 *  locker (vm_pre_mailbox_locker); the slabs and the files have
 *  their own; and a VM's task takes one of a few more for the
 *  calls that share anything else (lock_for).
 *
 *  The whole file compiles to nothing unless the preemptive mode
 *  is selected, so a cooperative build links neither presched nor
 *  pthreads through it.
 * ============================================================ */

#ifndef _GNU_SOURCE
#  define _GNU_SOURCE                    /* pthread_mutexattr_settype */
#endif
#include "config.h"

#if GARBAGE_SCHED_MODE == GARBAGE_SCHED_PREEMPTIVE

#include "vm/vm_pre.h"
#include "vm/vm_system.h"
#include "vm/vm_core.h"
#include "vm/vm_ecall.h"
#include "vm/presched.h"

#include <string.h>

/* How many instructions a VM runs between looks at whether it's to stop. On a
 * Cortex-M no other task runs meanwhile (presched_hold): the blocks' cache and
 * the translations are one for all the VMs, and a task mustn't lose the CPU
 * inside them, where another could throw out the code it's in, or the jump it
 * just looked up. When a switch is wanted, vm_step_break has the slice end at
 * the next block of instructions instead. Elsewhere the VMs have no cache under
 * this scheduler, and the tick preempts them anywhere. */
#define VM_PRE_STEP_BUDGET  50000u

/* ---- what they share ----------------------------------------- */

static PreMutex g_locks[VM_LOCKS];

void vm_pre_lock(VmPreLock which)   { pre_mutex_lock(&g_locks[which]); }
void vm_pre_unlock(VmPreLock which) { pre_mutex_unlock(&g_locks[which]); }

/* The lock a system call runs under, or -1: it touches only its own VM, or it
 * locks what it needs itself. That goes for every call that may block, which
 * would block the others too. */
static int lock_for(uint32_t call) {
    if (call >= SYS_TUI_INIT && call <= SYS_TUI_TILE_DIMS) return VM_LOCK_TUI;
    if (call >= SYS_GFX_OPEN && call <= SYS_INPUT_READ) return VM_LOCK_SCREEN;
    switch (call) {
    case SYS_SEND: case SYS_MAILBOX_INFO: case SYS_WHITELIST_ADD: case SYS_WHITELIST_REMOVE:
    case SYS_SLAB_STATS: case SYS_VM_STATS: case SYS_ALLOC_SIZE: case SYS_RAND:
        return VM_LOCK_SYSTEM;
    default:
        return -1;
    }
}

/* ---- the VM task body ----------------------------------------
 * Runs as a presched task. Drives vm_step; on ECALL routes through
 * the standard handlers (which, under this mode, block/wake on
 * presched). Returns when the guest halts or traps. */

/* What a handler asked for by block_reason, the cooperative way. */
static void wait_as_asked(VmPreCtx *pc, VmCpu *cpu, uint16_t vm_id) {
    VmBlockReason why = cpu->block_reason;
    if (why == BLOCK_YIELDED) {
        presched_yield(pc->sched);
    } else if (why == BLOCK_SLEEP) {
        for (;;) {
            int32_t left = (int32_t)(cpu->block_deadline - (uint32_t)presched_total_ticks(pc->sched));
            if (left <= 0 || pc->stop[vm_id] >= 0) break;
            presched_block_timeout(pc->sched, (uint32_t)left);
        }
        cpu->regs[VM_REG_A0] = 0;
    }
    cpu->block_reason = BLOCK_NONE;
}

static void vm_pre_task_body(void *arg) {
    struct { void *sys; uint16_t vm_id; } *ta = arg;
    VmSystem *sys = (VmSystem *)ta->sys;
    VmPreCtx *pc = (VmPreCtx *)sys->ops.ctx;
    const uint16_t id = ta->vm_id;

    VmCpu *cpu = sys->vms[id];
    if (!cpu) return;

    while (pc->stop[id] < 0) {
        uint32_t steps = 0;
#if PRESCHED_CORTEXM
        vm_step_unbreak();
#endif
        presched_hold();
        VmStepResult r = vm_step_slice(cpu, VM_PRE_STEP_BUDGET, &steps);
        presched_release();
        if (r == VM_STEP_HALTED || r == VM_STEP_TRAPPED) break;
        if (r == VM_STEP_ECALL) {
            int lock = lock_for(cpu->regs[VM_REG_A7]);
            if (lock >= 0) vm_pre_lock((VmPreLock)lock);
            vm_ecall_dispatch(sys->ecall_router, cpu, sys);
            if (lock >= 0) vm_pre_unlock((VmPreLock)lock);
            if (cpu->halted) break;
            if (cpu->block_reason != BLOCK_NONE) wait_as_asked(pc, cpu, id);
        }
        /* VM_STEP_QUANTUM_EXPIRED (or resumed ECALL): keep going;
         * the systick preempts this thread between/within steps. */
    }
    if (pc->stop[id] >= 0) {
        cpu->regs[VM_REG_A0] = (uint32_t)pc->stop[id];
        cpu->trap_cause = TRAP_HALT;
    }
    cpu->halted = true;

    /* Halted. If a parent is in SYS_SPAWN_AND_WAIT on us, wake it so it
     * can reap our exit code. (The parent reads our state then unloads
     * us; we touch nothing after this wake.) The wake is sticky, and the
     * parent also checks our halted flag before it parks, so this is not
     * a lost-wake even if we finished before it parked. */
    for (uint16_t pid = 0; pid < VM_SCHED_MAX_VMS; pid++) {
        VmCpu *p = sys->vms[pid];
        if (p && p->block_reason == BLOCK_ON_CHILD && p->block_child_vm == id) {
            presched_wake(pc->sched, pc->task_for_vm[pid]);
            break;
        }
    }
}

void vm_pre_stop(VmPreCtx *pc, uint16_t vm_id, uint8_t exit_code) {
    if (vm_id >= VM_SCHED_MAX_VMS || !pc->used[vm_id]) return;
    pc->stop[vm_id] = exit_code;
    presched_wake(pc->sched, pc->task_for_vm[vm_id]);
}

bool vm_pre_start(VmPreCtx *pc, uint16_t vm_id) {
    if (vm_id >= VM_SCHED_MAX_VMS || !pc->used[vm_id] || pc->task_for_vm[vm_id] >= 0) return false;
    /* The task may run, and end, before this returns. */
    presched_hold();
    int id = presched_add_task(pc->sched, vm_pre_task_body, &pc->targ[vm_id]);
    if (id >= 0) pc->task_for_vm[vm_id] = id;
    presched_release();
    return id >= 0;
}

/* ---- ops ------------------------------------------------------ */

static uint32_t pre_now(void *ctx) {
    return (uint32_t)presched_total_ticks(((VmPreCtx *)ctx)->sched);
}
static uint32_t pre_ticks_hz(void *ctx) {
    return ((VmPreCtx *)ctx)->ticks_per_second;
}

static int pre_register_vm(void *ctx, VmCpu *cpu) {
    VmPreCtx *pc = (VmPreCtx *)ctx;
    if (!cpu) return -2;
    int id = -1;
    for (int i = 0; i < VM_SCHED_MAX_VMS; i++) {
        if (!pc->used[i]) { id = i; break; }
    }
    if (id < 0) return -1;                 /* no free slot */

    cpu->vm_id = (uint16_t)id;
    pc->targ[id].sys   = pc->sys;
    pc->targ[id].vm_id = (uint16_t)id;
    pc->stop[id]        = -1;
    pc->task_for_vm[id] = -1;              /* once it has a program: vm_pre_start */
    pc->used[id]        = true;
    return id;
}

static void pre_unregister_vm(void *ctx, uint16_t vm_id) {
    VmPreCtx *pc = (VmPreCtx *)ctx;
    /* It has halted, so its task has nothing more to do with it. */
    if (vm_id < VM_SCHED_MAX_VMS) pc->used[vm_id] = false;
}

static bool pre_run(void *ctx, uint64_t max_cycles) {
    (void)max_cycles;   /* presched runs until every task body returns */
    presched_run(((VmPreCtx *)ctx)->sched);
    return true;
}

static VmSchedStepResult pre_step(void *ctx) {
    (void)ctx;
    /* Single-stepping is a cooperative concept; the preemptive
     * backend drives itself. Report "done" so any step-loop ends. */
    return VM_SCHED_ALL_HALTED;
}

static bool pre_wake_mailbox(void *ctx, uint16_t vm_id, int32_t a0_value) {
    VmPreCtx *pc = (VmPreCtx *)ctx;
    (void)a0_value;   /* the woken receiver computes its own a0 */
    if (vm_id >= VM_SCHED_MAX_VMS || !pc->used[vm_id]) return false;
    presched_wake(pc->sched, pc->task_for_vm[vm_id]);
    return true;
}

static bool pre_wake_child(void *ctx, uint16_t vm_id, int32_t a0_value) {
    (void)ctx; (void)vm_id; (void)a0_value;
    /* SYS_SPAWN_AND_WAIT under preemption is a later audit item. */
    return false;
}

static const VmSchedOps pre_ops = {
    .now           = pre_now,
    .ticks_hz      = pre_ticks_hz,
    .register_vm   = pre_register_vm,
    .unregister_vm = pre_unregister_vm,
    .run           = pre_run,
    .step          = pre_step,
    .wake_mailbox  = pre_wake_mailbox,
    .wake_child    = pre_wake_child,
    .ctx           = NULL,
};

const VmSchedOps *vm_sched_ops_preemptive(void) {
    return &pre_ops;
}

#if !PRESCHED_CORTEXM
void pre_mutex_init(PreMutex *m) {
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(m, &a);
    pthread_mutexattr_destroy(&a);
}
#endif

/* ---- mailbox locker (per-mailbox mutex) ----------------------- */

static uintptr_t pre_mtx_lock(void *ctx) {
    pre_mutex_lock((PreMutex *)ctx);
    return 0;
}
static void pre_mtx_unlock(void *ctx, uintptr_t saved) {
    (void)saved;
    pre_mutex_unlock((PreMutex *)ctx);
}

VmMailboxLocker vm_pre_mailbox_locker(VmPreCtx *pc, uint16_t vm_id) {
    VmMailboxLocker lk = { pre_mtx_lock, pre_mtx_unlock, &pc->mtx[vm_id] };
    return lk;
}

/* The SlabLocker has the same lock/unlock/ctx shape as VmMailboxLocker,
 * so the same mutex callbacks back both. */
SlabLocker vm_pre_slab_locker(PreMutex *mtx) {
    SlabLocker lk = { pre_mtx_lock, pre_mtx_unlock, mtx };
    return lk;
}

/* ---- context lifecycle ---------------------------------------- */

bool vm_pre_ctx_init(VmPreCtx *pc, void *sys, unsigned tick_us,
                     uint32_t ticks_hz) {
    memset(pc, 0, sizeof *pc);
    pc->sys              = sys;
    pc->ticks_per_second = ticks_hz;
    pc->sched            = presched_create(tick_us ? tick_us : 1000);
    if (!pc->sched) return false;
    for (int i = 0; i < VM_SCHED_MAX_VMS; i++) {
        pre_mutex_init(&pc->mtx[i]);
    }
    for (int i = 0; i < VM_LOCKS; i++) pre_mutex_init(&g_locks[i]);
#if PRESCHED_CORTEXM
    presched_on_held(vm_step_break);
#endif
    return true;
}

#endif /* GARBAGE_SCHED_MODE == GARBAGE_SCHED_PREEMPTIVE */

/* In the cooperative build everything above is #if'd out, leaving an
 * empty translation unit — which ISO C forbids and the example build's
 * -pedantic -Werror rejects. This keeps the TU non-empty in all modes. */
typedef int vm_sched_ops_pre_tu_guard;
