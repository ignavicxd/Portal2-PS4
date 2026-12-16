// Guest lock ("gate"). Two modes:
// - serial (default, Mac/iOS): native threads share one serialized guest CPU.
//   AOT backward branches and calls yield this gate; blocking native
//   operations release it entirely. This keeps ordinary guest loads/stores
//   ordered on ARM and protects registries.
// - parallel (PS4 fork, rt_guest_set_parallel): x86-64 keeps the guest's own
//   memory ordering (TSO), so translated code runs on every thread at once
//   without the lock; the lock only serializes runtime code (shims, registries),
//   taken by run_shim (rt.c) and dropped again when runtime code calls back into
//   translated code (rt_guest_release_all in rt_dispatch). Generated code never
//   yields (rt_guest_waiting stays 0).
#include "rt.h"
#include <pthread.h>
#include <sched.h>
#include <mach/mach_time.h>
#include <stdio.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <time.h>

static pthread_mutex_t gate=PTHREAD_MUTEX_INITIALIZER;
static _Thread_local unsigned depth, ticks;
static int parallel;
// Main thread outside the gate in a blocking native call (guest_profile.c).
_Atomic int rt_main_outside_gate;
// Threads bloqués sur gate : céder seulement s'il y en a. Exporté pour que le
// code généré puisse tester sans appel (déclaration dans rt.h, branche fast-path).
_Atomic unsigned rt_guest_waiting;
// Parallel-mode watchdog: when the lock stays held for over 3 s (a deadlock
// between a shim and guest code, or a shim stuck in a wait), the session log
// says which import holds it (rt_guest_note, set by run_shim in rt.c).
static _Atomic uint64_t held_since;
static const char *_Atomic held_by;
static uint64_t now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec; }
void rt_guest_note(const char *what) { if (parallel) atomic_store_explicit(&held_by, what, memory_order_relaxed); }
static void *watchdog(void *unused) {
    (void)unused;
    const char *reported = NULL; uint64_t reported_since = 0;
    for (;;) {
        struct timespec second = {1, 0};
        nanosleep(&second, NULL);
        uint64_t since = atomic_load_explicit(&held_since, memory_order_relaxed);
        if (!since || now_ns() - since < 3000000000u || since == reported_since) continue;
        const char *who = atomic_load_explicit(&held_by, memory_order_relaxed);
        fprintf(stderr, "[lock] runtime lock held for %.1f s, last import entered: %s%s\n", (double)(now_ns() - since) / 1e9,
                who ? who : "?", who == reported ? " (same as last report)" : "");
        fflush(stderr);
        reported = who; reported_since = since;
    }
    return NULL;
}
int rt_guest_parallel(void) { return parallel; }
void rt_guest_set_parallel(int enabled) {
    parallel = enabled != 0;
    pthread_t thread;
    if (parallel && !pthread_create(&thread, NULL, watchdog, NULL)) pthread_detach(thread);
}
// Diagnostic P2_GATE_TIMING=1 : temps d'attente du verrou par le thread principal.
static uint64_t main_wait_ticks, main_waits, report_last, report_start;
static void gate_report(uint64_t now) {
    static mach_timebase_info_data_t base;
    if(!base.denom)mach_timebase_info(&base);
    if(!report_start){report_start=report_last=now;return;}
    if((now-report_last)*base.numer/base.denom<5000000000ull)return;
    report_last=now;
    double wall=(double)(now-report_start)*base.numer/base.denom/1e9;
    double waited=(double)main_wait_ticks*base.numer/base.denom/1e9;
    fprintf(stderr,"[gate] main thread: %.1f%% of the time waiting for the lock (%llu waits in %.0f s, %s)\n",
            100.0*waited/wall,(unsigned long long)main_waits,wall,parallel?"parallel":"serial");
}
void rt_guest_profile_blocked(int blocked);   // guest_profile.c
int rt_guest_profile_state(int state);
static void taken(void) { if (parallel) atomic_store_explicit(&held_since, now_ns(), memory_order_relaxed); }
static void released(void) { if (parallel) atomic_store_explicit(&held_since, 0, memory_order_relaxed); }
static void acquire(void) {
    if(!pthread_mutex_trylock(&gate)){taken();return;}
    // Lu avant la prise du verrou : atomique, plusieurs threads peuvent y passer en même temps.
    static _Atomic int timing=-1;
    int enabled=atomic_load_explicit(&timing,memory_order_relaxed);
    if(enabled<0){enabled=getenv("P2_GATE_TIMING")!=NULL;atomic_store_explicit(&timing,enabled,memory_order_relaxed);}
    int measure=enabled && pthread_main_np();
    uint64_t start=measure?mach_absolute_time():0;
    if(!parallel)++rt_guest_waiting;
    int state=rt_guest_profile_state(2);   // waiting for the runtime lock (guest_profile.c)
    if(pthread_mutex_lock(&gate))abort();
    rt_guest_profile_state(state);
    if(!parallel)--rt_guest_waiting;
    taken();
    if(measure){uint64_t now=mach_absolute_time();main_wait_ticks+=now-start;++main_waits;gate_report(now);}
}
void rt_guest_enter(void) {
    if(!depth)acquire();
    ++depth;
    rt_guest_poll();
}
void rt_guest_leave(void) {
    if(!depth)abort();
    if(!--depth){released();if(pthread_mutex_unlock(&gate))abort();}
}
unsigned rt_guest_suspend(void) {
    unsigned saved=depth;depth=0;
    rt_guest_profile_blocked(1);
    if(saved && pthread_main_np())rt_main_outside_gate=1;
    if(saved)released();
    if(saved && pthread_mutex_unlock(&gate))abort();
    return saved;
}
void rt_guest_resume(unsigned saved) {
    if(depth)abort();
    rt_guest_profile_blocked(0);
    if(saved)acquire();
    if(saved && rt_main_outside_gate && pthread_main_np())rt_main_outside_gate=0;
    depth=saved;
}
unsigned rt_guest_release_all(void) {
    if(!parallel || !depth)return 0;
    unsigned saved=depth;depth=0;
    released();
    if(pthread_mutex_unlock(&gate))abort();
    return saved;
}
void rt_guest_reacquire(unsigned saved) {
    if(!saved)return;
    if(depth)abort();
    acquire();
    depth=saved;
}
void rt_guest_poll(void) {
    // Test global d'abord : les _Thread_local coûtent un appel _tlv_get_addr sur macOS.
    if(!atomic_load_explicit(&rt_guest_waiting,memory_order_relaxed))return;
    if(parallel || !depth || (++ticks & 1023))return;
    unsigned saved=rt_guest_suspend();
    sched_yield();
    rt_guest_resume(saved);
}
