// Non-Apple stand-in for os_unfair_lock: a small test-and-test-and-set lock
// that yields under contention (the heap lock is almost never contended: the
// guest gate already serialises guest threads).
#pragma once
#include <sched.h>
#include <stdatomic.h>
typedef struct { atomic_int v; } os_unfair_lock;
#define OS_UNFAIR_LOCK_INIT {0}
static inline void os_unfair_lock_lock(os_unfair_lock *l) {
    for (;;) {
        if (!atomic_exchange_explicit(&l->v, 1, memory_order_acquire)) return;
        while (atomic_load_explicit(&l->v, memory_order_relaxed)) sched_yield();
    }
}
static inline int os_unfair_lock_trylock(os_unfair_lock *l) {
    return !atomic_exchange_explicit(&l->v, 1, memory_order_acquire);
}
static inline void os_unfair_lock_unlock(os_unfair_lock *l) { atomic_store_explicit(&l->v, 0, memory_order_release); }
static inline void os_unfair_lock_assert_owner(const os_unfair_lock *l) { (void)l; }
