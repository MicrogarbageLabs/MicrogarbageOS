/* ============================================================
 *  presched_cortexm.c — presched.h on a bare Cortex-M4 or M7
 *
 *  A task is a stack and the registers saved on it. SysTick (the
 *  board's handler calls presched_tick) counts time, wakes
 *  sleepers and takes turns among equals; PendSV, the lowest
 *  exception, switches: so a switch happens at any instruction of
 *  a task, native library code included, and never inside an
 *  interrupt handler. A handler that wakes a task of a higher
 *  priority than the running one returns into that task.
 *
 *  Critical sections turn interrupts off (PRIMASK) for a look at
 *  each of the PRESCHED_MAX_TASKS tasks, at most twice.
 *
 *  Tasks have the FPU: the processor saves s0-s15 when they were
 *  used, and PendSV s16-s31.
 *
 *  See docs/scheduler-mcu-port.md.
 *  Public domain (CC0). No warranty.
 * ============================================================ */
#include "vm/pre_mutex.h"

#if PRESCHED_CORTEXM

#include "vm/presched.h"

#include <string.h>

#define REG32(a)      (*(volatile uint32_t *)(a))
#define SCB_ICSR      REG32(0xE000ED04u)
#define ICSR_PENDSV   (1u << 28)
#define SCB_SHPR3     REG32(0xE000ED20u)       /* PendSV [23:16], SysTick [31:24] */
#define DWT_CYCCNT    REG32(0xE0001004u)

enum { FREE = 0, READY, BLOCKED, WAITING };    /* BLOCKED: until woken or its time; WAITING: for a mutex */

typedef struct {
    uint32_t *sp;                              /* first: PendSV's */
    presched_task_fn fn;
    void     *arg;
    uint32_t *stack;                           /* its lowest word */
    uint32_t  words;
    uint8_t   state;
    int8_t    base, prio;                      /* its own priority, and with what it inherits */
    bool      pending_wake, timed, own_stack;
    uint32_t  wake_at;
    PreMutex *waits_for;
    uint64_t  cycles;
} Task;

struct PreSched {
    Task      task[PRESCHED_MAX_TASKS + 1];    /* and the idle one, last */
    int       current;                         /* or -1: not started */
    int       last[PRESCHED_PRIO_LEVELS];      /* whose turn it is among equals */
    uint32_t  turn_over;                       /* a bit for each level: the next one's */
    uint64_t  ticks, switches;
    uint32_t  switched_at;
    uint8_t  *stacks;                          /* presched_use_stacks */
    uint32_t  stack_bytes, stack_count, stacks_used;
};

#define IDLE  PRESCHED_MAX_TASKS
#define PAINT 0xA5A5A5A5u

static PreSched g_s = { .current = -1 };       /* there's one processor */
static uint32_t g_idle_stack[96];
static uint32_t g_boot_stack[32];              /* where the first switch saves what nobody wants */
static volatile uint32_t g_held;               /* presched_hold */
static volatile bool     g_wanted;             /* a switch, meanwhile */
static void (*g_on_held)(uint32_t *r1, uint32_t pc);

static inline uint32_t enter(void) {
    uint32_t m;
    __asm__ volatile("mrs %0, primask\n cpsid i" : "=r"(m) :: "memory");
    return m;
}
static inline void leave(uint32_t m) { __asm__ volatile("msr primask, %0" :: "r"(m) : "memory"); }

static inline bool in_task(void) {
    uint32_t ipsr;
    __asm__ volatile("mrs %0, ipsr" : "=r"(ipsr));
    return !ipsr && g_s.current >= 0;
}

/* With interrupts off, from here down to the switch. */
static void want_switch(void) {
    SCB_ICSR = ICSR_PENDSV;
    __asm__ volatile("dsb\n isb");
}

/* One of the highest priority there is: the one whose turn it is, though a
 * higher one came in between, until a tick or a yield ends it. */
static int pick(void) {
    int top = -1;
    for (int i = 0; i < PRESCHED_MAX_TASKS; i++)
        if (g_s.task[i].state == READY && g_s.task[i].prio > top) top = g_s.task[i].prio;
    if (top < 0) return IDLE;
    int id = g_s.last[top];
    if (!(g_s.turn_over & 1u << top) && g_s.task[id].state == READY && g_s.task[id].prio == top) return id;
    do id = (id + 1) % PRESCHED_MAX_TASKS;
    while (g_s.task[id].state != READY || g_s.task[id].prio != top);
    g_s.turn_over &= ~(1u << top);
    return g_s.last[top] = id;
}

/* A task that became ready: does it go before the running one? */
static void made_ready(const Task *t) {
    if (g_s.current < 0) return;
    const Task *now = &g_s.task[g_s.current];
    if (g_s.current == IDLE || now->state != READY || t->prio > now->prio) want_switch();
}

__attribute__((weak)) void presched_stack_overflow(int id) {
    (void)id;
    __asm__ volatile("cpsid i");
    for (;;) {}
}

/* Called by PendSV with the task's stack pointer; returns the next one's. */
__attribute__((used)) uint32_t *presched_switch(uint32_t *sp);
uint32_t *presched_switch(uint32_t *sp) {
    if (g_held) {                              /* not now: it's told, and presched_release sees to it */
        uint32_t *frame = sp + 9 + (sp[8] & 0x10u ? 0 : 16);     /* r0-r3, r12, lr, pc, xPSR */
        g_wanted = true;
        if (g_on_held) g_on_held(&frame[1], frame[6]);
        return sp;
    }
    uint32_t m = enter(), now = DWT_CYCCNT;
    if (g_s.current >= 0) {
        Task *t = &g_s.task[g_s.current];
        t->sp = sp;
        t->cycles += now - g_s.switched_at;
        if (t->state != FREE && (sp < t->stack || t->stack[0] != PAINT)) presched_stack_overflow(g_s.current);
    }
    int next = pick();
    if (next != g_s.current) g_s.switches++;
    g_s.current = next;
    g_s.switched_at = now;
    sp = g_s.task[next].sp;
    leave(m);
    return sp;
}

__attribute__((naked)) void PendSV_Handler(void);
__attribute__((naked)) void PendSV_Handler(void) {
    __asm__ volatile(
        "mrs     r0, psp\n"
        "isb\n"
        "tst     lr, #0x10\n"                  /* it used the FPU */
        "it      eq\n"
        "vstmdbeq r0!, {s16-s31}\n"
        "stmdb   r0!, {r4-r11, lr}\n"
        "bl      presched_switch\n"
        "ldmia   r0!, {r4-r11, lr}\n"
        "tst     lr, #0x10\n"
        "it      eq\n"
        "vldmiaeq r0!, {s16-s31}\n"
        "msr     psp, r0\n"
        "isb\n"
        "bx      lr\n");
}

/* ---- tasks ---- */

static void finish(void) {
    (void)enter();
    g_s.task[g_s.current].state = FREE;        /* and its stack: nothing here needs it after this */
    g_held = 0;
    want_switch();
    __asm__ volatile("cpsie i\n isb");
    for (;;) {}
}

static void idle(void *arg) { (void)arg; for (;;) __asm__ volatile("wfi"); }

/* As if it had been switched away from at fn's first instruction. */
static void prepare(Task *t, presched_task_fn fn, void *arg) {
    for (uint32_t i = 0; i < t->words; i++) t->stack[i] = PAINT;
    uint32_t *sp = (uint32_t *)((uintptr_t)(t->stack + t->words) & ~(uintptr_t)7);
    *--sp = 1u << 24;                          /* xPSR: Thumb */
    *--sp = (uint32_t)(uintptr_t)fn & ~1u;     /* pc */
    *--sp = (uint32_t)(uintptr_t)finish;       /* lr */
    for (int i = 0; i < 4; i++) *--sp = 0;     /* r12, r3, r2, r1 */
    *--sp = (uint32_t)(uintptr_t)arg;          /* r0 */
    *--sp = 0xFFFFFFFDu;                       /* to a task, on its own stack, no FPU yet */
    for (int i = 0; i < 8; i++) *--sp = 0;     /* r11 to r4 */
    t->sp = sp;
    t->fn = fn;
    t->arg = arg;
}

PreSched *presched_create(unsigned tick_us) {
    (void)tick_us;                             /* the board's SysTick says */
    return &g_s;
}
void presched_destroy(PreSched *s) { (void)s; }

void presched_use_stacks(PreSched *s, void *mem, uint32_t bytes_each, uint32_t count) {
    s->stacks = mem;
    s->stack_bytes = bytes_each & ~7u;
    s->stack_count = count > 32u ? 32u : count;
    s->stacks_used = 0;
}

int presched_add_task_stack(PreSched *s, presched_task_fn fn, void *arg, int priority, void *stack, uint32_t bytes) {
    if (!s || !fn) return -1;
    if (priority < PRESCHED_PRIO_MIN) priority = PRESCHED_PRIO_MIN;
    if (priority > PRESCHED_PRIO_MAX) priority = PRESCHED_PRIO_MAX;
    uint32_t m = enter();
    /* A stack goes back when its task has finished, which it does on that
     * stack: so it's looked for among the finished, here. */
    for (int i = 0; i < PRESCHED_MAX_TASKS; i++) {
        Task *t = &s->task[i];
        if (t->state == FREE && !t->own_stack && t->stack && i != s->current) {
            s->stacks_used &= ~(1u << (uint32_t)(((uint8_t *)t->stack - s->stacks) / s->stack_bytes));
            t->stack = NULL;
        }
    }
    int id = 0;
    while (id < PRESCHED_MAX_TASKS && (s->task[id].state != FREE || id == s->current)) id++;
    uint32_t n = 0;
    if (!stack) while (n < s->stack_count && (s->stacks_used & 1u << n)) n++;
    if (id == PRESCHED_MAX_TASKS || (!stack && n >= s->stack_count)) { leave(m); return -1; }
    Task *t = &s->task[id];
    memset(t, 0, sizeof *t);
    t->state = BLOCKED;                        /* taken, and not to run yet */
    t->own_stack = stack != NULL;
    if (!stack) {
        s->stacks_used |= 1u << n;
        stack = s->stacks + n * s->stack_bytes;
        bytes = s->stack_bytes;
    }
    t->stack = stack;
    t->words = bytes / 4u;
    t->base = t->prio = (int8_t)priority;
    leave(m);
    prepare(t, fn, arg);
    m = enter();
    t->state = READY;
    made_ready(t);
    leave(m);
    return id;
}

int presched_add_task_prio(PreSched *s, presched_task_fn fn, void *arg, int priority) {
    return presched_add_task_stack(s, fn, arg, priority, NULL, 0);
}
int presched_add_task(PreSched *s, presched_task_fn fn, void *arg) {
    return presched_add_task_prio(s, fn, arg, PRESCHED_PRIO_LEVELS / 2);
}

void presched_run(PreSched *s) {
    Task *t = &s->task[IDLE];
    t->stack = g_idle_stack;
    t->words = sizeof g_idle_stack / 4u;
    t->base = t->prio = -1;
    t->own_stack = true;
    prepare(t, idle, NULL);
    t->state = READY;
    SCB_SHPR3 = (SCB_SHPR3 & 0x0000FFFFu) | 0xF0u << 16 | 0xE0u << 24;
    __asm__ volatile("msr psp, %0\n isb" :: "r"(g_boot_stack + sizeof g_boot_stack / 4u));
    s->switched_at = DWT_CYCCNT;
    SCB_ICSR = ICSR_PENDSV;
    for (;;) __asm__ volatile("wfi");          /* what called this isn't a task: it never goes on */
}

void presched_tick(void) {
    PreSched *s = &g_s;
    uint32_t m = enter();
    uint32_t now = (uint32_t)++s->ticks;
    if (s->current >= 0) {
        const Task *cur = &s->task[s->current];
        bool other = false;
        for (int i = 0; i < PRESCHED_MAX_TASKS; i++) {
            Task *t = &s->task[i];
            if (t->state == BLOCKED && t->timed && (int32_t)(now - t->wake_at) >= 0) {
                t->timed = false;
                t->state = READY;
            }
            if (t->state == READY && i != s->current && t->prio >= cur->prio) other = true;
        }
        s->turn_over = ~0u;
        if (other) want_switch();
    }
    leave(m);
}

/* ---- block, wake, sleep ---- */

int presched_self_id(void) { return in_task() ? g_s.current : -1; }

static void park(uint32_t ticks, bool sticky) {
    if (!in_task()) return;
    uint32_t m = enter();
    Task *t = &g_s.task[g_s.current];
    if (sticky && t->pending_wake) {
        t->pending_wake = false;
    } else {
        t->timed = ticks != 0;
        t->wake_at = (uint32_t)g_s.ticks + ticks;
        t->state = BLOCKED;
        want_switch();
    }
    leave(m);
    __asm__ volatile("isb");                   /* switched away from here */
}

void presched_block(PreSched *s)                         { (void)s; park(0, true); }
void presched_sleep(PreSched *s, uint32_t ticks)         { (void)s; if (ticks) park(ticks, false); }
void presched_block_timeout(PreSched *s, uint32_t ticks) { (void)s; if (ticks) park(ticks, true); }

void presched_wake(PreSched *s, int id) {
    if (!s || id < 0 || id >= PRESCHED_MAX_TASKS) return;
    uint32_t m = enter();
    Task *t = &s->task[id];
    if (t->state == BLOCKED) {
        t->state = READY;
        t->timed = false;
        made_ready(t);
    } else {
        t->pending_wake = true;
    }
    leave(m);
}

void presched_yield(PreSched *s) {
    if (!in_task()) return;
    uint32_t m = enter();
    s->turn_over |= 1u << s->task[s->current].prio;
    want_switch();
    leave(m);
    __asm__ volatile("isb");
}

void presched_on_held(void (*fn)(uint32_t *r1, uint32_t pc)) { g_on_held = fn; }
void presched_hold(void) { g_held++; __asm__ volatile("" ::: "memory"); }
void presched_release(void) {
    __asm__ volatile("" ::: "memory");
    uint32_t m = enter();
    if (!--g_held && g_wanted) {
        g_wanted = false;
        want_switch();
    }
    leave(m);
    __asm__ volatile("isb");
}

/* ---- priorities and mutexes ---- */

/* The highest of its own and those that wait for a mutex it has. */
static void set_prio(int id) {
    for (int hops = 0; hops < PRESCHED_MAX_TASKS; hops++) {
        Task *t = &g_s.task[id];
        int8_t p = t->base;
        for (int i = 0; i < PRESCHED_MAX_TASKS; i++) {
            const Task *w = &g_s.task[i];
            if (w->state == WAITING && w->waits_for->owner == id + 1 && w->prio > p) p = w->prio;
        }
        if (p == t->prio) return;
        t->prio = p;
        if (t->state != WAITING) return;
        id = t->waits_for->owner - 1;          /* and on to whom that one waits for */
    }
}

void presched_set_priority(PreSched *s, int id, int priority) {
    if (!s || id < 0 || id >= PRESCHED_MAX_TASKS) return;
    uint32_t m = enter();
    s->task[id].base = (int8_t)priority;
    set_prio(id);
    want_switch();                             /* it may be somebody else's turn */
    leave(m);
}

void pre_mutex_lock(PreMutex *mx) {
    if (!in_task()) return;                    /* before the start: nobody else runs */
    uint32_t m = enter();
    int self = g_s.current;
    if (mx->owner == self + 1) {
        mx->depth++;
    } else if (!mx->owner) {
        mx->owner = (int16_t)(self + 1);
        mx->depth = 1;
    } else {
        Task *t = &g_s.task[self];
        t->waits_for = mx;
        t->state = WAITING;
        set_prio(mx->owner - 1);
        want_switch();
    }
    leave(m);
    __asm__ volatile("isb");                   /* waited here: the mutex is this task's by now */
}

void pre_mutex_unlock(PreMutex *mx) {
    if (!in_task()) return;
    uint32_t m = enter();
    int self = g_s.current;
    if (mx->owner == self + 1 && !--mx->depth) {
        int next = -1;
        for (int i = 1; i <= PRESCHED_MAX_TASKS; i++) {
            int id = (self + i) % PRESCHED_MAX_TASKS;
            const Task *w = &g_s.task[id];
            if (w->state == WAITING && w->waits_for == mx && (next < 0 || w->prio > g_s.task[next].prio)) next = id;
        }
        mx->owner = (int16_t)(next + 1);
        if (next >= 0) {
            Task *w = &g_s.task[next];
            mx->depth = 1;
            w->waits_for = NULL;
            w->state = READY;
            set_prio(next);                    /* those still waiting wait for it now */
            set_prio(self);
            made_ready(w);
        }
    }
    leave(m);
}

/* ---- what they've done ---- */

uint64_t presched_total_ticks(const PreSched *s) {
    uint32_t m = enter();
    uint64_t t = s->ticks;
    leave(m);
    return t;
}
uint64_t presched_switches(const PreSched *s) {
    uint32_t m = enter();
    uint64_t n = s->switches;
    leave(m);
    return n;
}

uint64_t presched_task_cycles(const PreSched *s, int id) {
    if (id < 0 || id > IDLE) return 0;
    uint32_t m = enter();
    uint64_t c = s->task[id].cycles;
    if (id == s->current) c += DWT_CYCCNT - s->switched_at;
    leave(m);
    return c;
}

uint32_t presched_stack_free(const PreSched *s, int id) {
    if (id < 0 || id > IDLE || !s->task[id].stack) return 0;
    const Task *t = &s->task[id];
    uint32_t n = 0;
    while (n < t->words && t->stack[n] == PAINT) n++;
    return n * 4u;
}

#endif /* PRESCHED_CORTEXM */

typedef int presched_cortexm_tu_guard;         /* an empty file isn't C */
