/* ============================================================
 *  pre_mutex.h — the mutex of the preemptive build
 *
 *  A pthread mutex on Linux and Windows. On a Cortex-M it is
 *  presched_cortexm.c's: a task that waits is asleep, and the
 *  owner runs at the priority of the highest that waits for it
 *  until it lets go. Not for interrupt handlers.
 *
 *  Recursive: its owner may take it again, and gives it back as
 *  many times.
 *
 *  Public domain (CC0). No warranty.
 * ============================================================ */
#ifndef PRE_MUTEX_H
#define PRE_MUTEX_H

#include <stdint.h>

/* The scheduler runs on the bare processor: presched_cortexm.c. */
#if defined(__ARM_ARCH_7EM__) && !defined(__linux__)
#  define PRESCHED_CORTEXM 1
#else
#  define PRESCHED_CORTEXM 0
#endif

#if PRESCHED_CORTEXM

typedef struct { volatile int16_t owner; volatile uint16_t depth; } PreMutex;   /* owner: a task's id + 1 */
#define PRE_MUTEX_INIT { 0, 0 }
static inline void pre_mutex_init(PreMutex *m) { m->owner = 0; m->depth = 0; }
void pre_mutex_lock(PreMutex *m);
void pre_mutex_unlock(PreMutex *m);

#else

#include <pthread.h>
typedef pthread_mutex_t PreMutex;
#define PRE_MUTEX_INIT PTHREAD_MUTEX_INITIALIZER   /* this one isn't recursive */
void pre_mutex_init(PreMutex *m);
static inline void pre_mutex_lock(PreMutex *m)   { pthread_mutex_lock(m); }
static inline void pre_mutex_unlock(PreMutex *m) { pthread_mutex_unlock(m); }

#endif

#endif /* PRE_MUTEX_H */
