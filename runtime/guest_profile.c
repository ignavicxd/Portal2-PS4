// Guest profiler without signals (P2_GUEST_PROFILE=<path>): a sampler thread
// reads the guest CPU of every guest thread every millisecond. The generated
// code stores the callee in c->eip before each call and the return address
// when it returns, so c->eip names the guest function running now (or the
// import it is inside of), to within the last call or return.
// Every 5 s, per thread: share of samples spent blocked (outside the guest
// lock in a blocking native call: futex, condition, sleep, file I/O), module
// breakdown and top entries, appended to <path>; totals of the main thread
// since the start go to <path>.total.
// P2_GUEST_PROFILE_DELAY=<s> waits before sampling.
// Reads are racy on purpose (diagnostic only): CPU records of finished threads
// are never freed while the profiler runs (threads.c), and only the stack
// range of a thread is read.
#include "rt.h"
#include "modules.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

void rt_guest_profile_start(CPU *main_cpu, uint32_t stack_low, uint32_t stack_high);
int rt_guest_profile_enabled(void);
void rt_guest_profile_thread(CPU *cpu, uint32_t stack_low, uint32_t stack_high);
void rt_guest_profile_name(const char *name);
void rt_guest_profile_blocked(int blocked);
int rt_guest_profile_state(int state);
extern _Atomic int rt_main_outside_gate;   // scheduler.c

#define SLOTS 4096u
#define THREADS 64
typedef struct { uint32_t eip, caller; uint32_t count; } Slot;
typedef struct {
    volatile CPU *cpu;
    uint32_t low, high, tid;
    char name[32];
    _Atomic int blocked;
    uint64_t samples, blocked_samples, lock_samples, d3d9_lock_samples, dropped;
    Slot table[SLOTS];
    Slot waits[512];   // where the runtime-lock waits happen (eip = the import)
} Track;
static Track *tracks[THREADS];
static _Atomic unsigned track_count;
static _Thread_local Track *mine;
static Slot totals[32768];
// Every running sample of every thread, by eip only, since the start: <path>.hot
// ("eip count" per line, largest first), for tools/ps4/hot_order.py (link order
// of the generated functions).
#define HOT_SLOTS 262144u
static Slot hot[HOT_SLOTS];
static uint64_t hot_dropped;
static uint64_t total_samples, total_blocked;
static const char *output;
static int enabled = -1;

int rt_guest_profile_enabled(void) {
    if (enabled < 0) { const char *e = getenv("P2_GUEST_PROFILE"); enabled = e && *e; }
    return enabled;
}

static void add(Slot *table, uint32_t size, uint32_t eip, uint32_t caller, uint64_t *dropped) {
    uint32_t h = ((eip * 2654435761u) ^ (caller * 40503u)) & (size - 1);
    for (unsigned probe = 0; probe < 64; ++probe, h = (h + 1) & (size - 1)) {
        if (table[h].count && table[h].eip == eip && table[h].caller == caller) { ++table[h].count; return; }
        if (!table[h].count) { table[h] = (Slot){eip, caller, 1}; return; }
    }
    ++*dropped;
}

static int by_count(const void *a, const void *b) {
    uint32_t x = ((const Slot *)a)->count, y = ((const Slot *)b)->count;
    return x < y ? 1 : x > y ? -1 : 0;
}

static void location(char *text, size_t size, uint32_t address) {
    const GuestModule *best = NULL;
    for (size_t i = 0; i < rt_module_count; ++i)
        if (rt_modules[i].base <= address && (!best || rt_modules[i].base > best->base)) best = &rt_modules[i];
    const char *import = address ? rt_import_name(address) : NULL;
    const char *dynamic = address >= RT_DYNAMIC_IMPORT_BASE ? rt_dynamic_import_name(address) : NULL;
    if (import) snprintf(text, size, "import:%s", import);
    else if (dynamic) snprintf(text, size, "dyn:%s", dynamic);
    else if (best) snprintf(text, size, "%s+0x%x", best->name, address - best->base);
    else snprintf(text, size, "0x%x", address);
}

static void write_top(FILE *out, const Slot *table, uint32_t size, uint64_t samples, unsigned limit, int callers) {
    static Slot sorted[32768];
    size_t n = 0;
    for (uint32_t i = 0; i < size; ++i) if (table[i].count) sorted[n++] = table[i];
    qsort(sorted, n, sizeof(*sorted), by_count);
    for (size_t k = 0; k < n && k < limit; ++k) {
        char here[160], from[160];
        location(here, sizeof(here), sorted[k].eip);
        if (callers) location(from, sizeof(from), sorted[k].caller);
        fprintf(out, "%6u %5.2f%% %s%s%s\n", sorted[k].count, 100.0 * sorted[k].count / (double)(samples ? samples : 1),
                here, callers ? " <- " : "", callers ? from : "");
    }
}

// Every sample of a table summed by module (imports apart: libc/runtime imports,
// Direct3D 9 methods, other bridged functions), largest first.
static void write_modules(FILE *out, const Slot *table, uint32_t size, uint64_t samples) {
    enum { GROUPS = 64, IMPORTS = 61, D3D9 = 62, DYNAMIC = 63 };
    uint64_t sums[GROUPS] = {0};
    for (uint32_t i = 0; i < size; ++i) {
        if (!table[i].count) continue;
        uint32_t address = table[i].eip;
        const char *dynamic = address >= RT_DYNAMIC_IMPORT_BASE ? rt_dynamic_import_name(address) : NULL;
        int group = -1;
        if (dynamic) group = strncmp(dynamic, "IDirect3D", 9) ? DYNAMIC : D3D9;
        else if (address >= 0xf0000000u) group = IMPORTS;
        else for (size_t m = 0; m < rt_module_count && m < IMPORTS; ++m)
            if (rt_modules[m].base <= address && (group < 0 || rt_modules[m].base > rt_modules[group].base)) group = (int)m;
        if (group >= 0) sums[group] += table[i].count;
    }
    fprintf(out, "  modules:");
    for (int shown = 0; shown < 12; ++shown) {
        int best = -1;
        for (int g = 0; g < GROUPS; ++g) if (sums[g] && (best < 0 || sums[g] > sums[best])) best = g;
        if (best < 0) break;
        const char *name = best == IMPORTS ? "imports" : best == D3D9 ? "d3d9" : best == DYNAMIC ? "bridged" : rt_modules[best].name;
        fprintf(out, " %s=%.1f%%", name, 100.0 * (double)sums[best] / (double)(samples ? samples : 1));
        sums[best] = 0;
    }
    fputc(10, out);   // newline
}

static void dump(double seconds) {
    FILE *out = fopen(output, "a");
    if (out) {
        fprintf(out, "== interval ending at %.1f s\n", seconds);
        unsigned count = atomic_load(&track_count);
        for (unsigned i = 0; i < count; ++i) {
            Track *t = tracks[i];
            if (!t || !t->samples) continue;
            uint64_t busy = t->samples - t->blocked_samples - t->lock_samples - t->d3d9_lock_samples;
            double n = (double)t->samples;
            fprintf(out, "thread %u %s: %llu samples, running %.1f%%, blocked %.1f%%, waiting runtime lock %.1f%%, "
                    "waiting d3d9 lock %.1f%%\n", t->tid, t->name[0] ? t->name : "?", (unsigned long long)t->samples,
                    100.0 * (double)busy / n, 100.0 * (double)t->blocked_samples / n, 100.0 * (double)t->lock_samples / n,
                    100.0 * (double)t->d3d9_lock_samples / n);
            if (t->lock_samples * 50 >= t->samples) {   // at least 2% waiting for the runtime lock
                fprintf(out, "  runtime lock waits:");
                fputc(10, out);
                write_top(out, t->waits, 512, t->samples, 8, 0);
            }
            memset(t->waits, 0, sizeof(t->waits));
            if (busy * 10 >= t->samples) {   // threads busy at least 10% of the time
                write_modules(out, t->table, SLOTS, t->samples);
                write_top(out, t->table, SLOTS, t->samples, i == 0 ? 40 : 20, i == 0);
            }
            memset(t->table, 0, sizeof(t->table));
            t->samples = t->blocked_samples = t->lock_samples = t->d3d9_lock_samples = 0;
        }
        fclose(out);
    }
    char path[1024], temporary[1040];
    snprintf(path, sizeof(path), "%s.total", output);
    snprintf(temporary, sizeof(temporary), "%s.tmp", path);
    if ((out = fopen(temporary, "w"))) {
        fprintf(out, "modules:");
        for (size_t i = 0; i < rt_module_count; ++i) fprintf(out, " %s=0x%x", rt_modules[i].name, rt_modules[i].base);
        fprintf(out, "\n== main thread totals at %.1f s: samples %llu blocked %llu\n", seconds,
                (unsigned long long)total_samples, (unsigned long long)total_blocked);
        write_modules(out, totals, 32768, total_samples);
        write_top(out, totals, 32768, total_samples, 400, 1);
        fclose(out);
        rename(temporary, path);
    }
    snprintf(path, sizeof(path), "%s.hot", output);
    snprintf(temporary, sizeof(temporary), "%s.tmp", path);
    if ((out = fopen(temporary, "w"))) {
        static Slot sorted[HOT_SLOTS];
        size_t n = 0;
        for (uint32_t i = 0; i < HOT_SLOTS; ++i) if (hot[i].count) sorted[n++] = hot[i];
        qsort(sorted, n, sizeof(*sorted), by_count);
        fprintf(out, "# eip count (dropped %llu)\n", (unsigned long long)hot_dropped);
        for (size_t k = 0; k < n; ++k) fprintf(out, "%x %u\n", sorted[k].eip, sorted[k].count);
        fclose(out);
        rename(temporary, path);
    }
}

static double now_seconds(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

static void *sampler(void *unused) {
    (void)unused;
    const char *delay = getenv("P2_GUEST_PROFILE_DELAY");
    if (delay && atoi(delay) > 0) {
        struct timespec wait = {atoi(delay), 0};
        nanosleep(&wait, NULL);
    }
    double start = now_seconds(), next = start + 5.0;
    struct timespec period = {0, 1000000};
    uint64_t total_dropped = 0;
    for (;;) {
        nanosleep(&period, NULL);
        unsigned count = atomic_load(&track_count);
        for (unsigned i = 0; i < count; ++i) {
            Track *t = tracks[i];
            if (!t) continue;
            uint32_t eip = t->cpu->eip, ebp = t->cpu->ebp, caller = 0;
            if (ebp >= t->low && ebp <= t->high - 8) caller = R32(ebp + 4);   // no ebp + 8: wraps at 0xfffffff8
            int blocked = atomic_load_explicit(&t->blocked, memory_order_relaxed);
            if (blocked == 4) continue;   // finished thread
            ++t->samples;
            if (blocked == 1) ++t->blocked_samples;
            else if (blocked == 2) { ++t->lock_samples; add(t->waits, 512, eip, 0, &t->dropped); }
            else if (blocked == 3) ++t->d3d9_lock_samples;
            else { add(t->table, SLOTS, eip, caller, &t->dropped); add(hot, HOT_SLOTS, eip, 0, &hot_dropped); }
            if (i == 0) {
                ++total_samples;
                if (blocked == 1) ++total_blocked;
                else add(totals, 32768, eip, caller, &total_dropped);
            }
        }
        double t = now_seconds();
        if (t >= next) { dump(t - start); next = t + 5.0; }
    }
    return NULL;
}

static void track(CPU *cpu, uint32_t low, uint32_t high, const char *name) {
    Track *t = calloc(1, sizeof(*t));
    if (!t) return;
    t->cpu = cpu; t->low = low; t->high = high; t->tid = cpu->tid;
    if (name) snprintf(t->name, sizeof(t->name), "%s", name);
    unsigned i = atomic_fetch_add(&track_count, 1);
    if (i >= THREADS) { free(t); return; }
    tracks[i] = t;
    mine = t;
}

// Called by each guest thread when it starts (threads.c), on that thread.
void rt_guest_profile_thread(CPU *cpu, uint32_t stack_low, uint32_t stack_high) {
    if (!rt_guest_profile_enabled() || !output) return;
    track(cpu, stack_low, stack_high, NULL);
}
// pthread_setname_np of the current thread (threads.c).
void rt_guest_profile_name(const char *name) {
    if (mine && name) snprintf(mine->name, sizeof(mine->name), "%s", name);
}
// The current thread enters (1) or leaves (0) a blocking native call (scheduler.c).
void rt_guest_profile_blocked(int blocked) {
    if (mine) atomic_store_explicit(&mine->blocked, blocked, memory_order_relaxed);
}
// Sets the current thread's state (0 running, 1 blocked, 2 waiting for the
// runtime lock, 3 waiting for the Direct3D lock, 4 finished), returns the old one.
int rt_guest_profile_state(int state) {
    return mine ? atomic_exchange_explicit(&mine->blocked, state, memory_order_relaxed) : 0;
}

void rt_guest_profile_start(CPU *main_cpu, uint32_t stack_low, uint32_t stack_high) {
    if (!rt_guest_profile_enabled()) return;
    output = getenv("P2_GUEST_PROFILE");
    FILE *out = fopen(output, "w");
    if (out) { fputs("# p2 guest profile v2: per thread, count share eip [<- caller (ebp+4), main thread only]\n", out); fclose(out); }
    track(main_cpu, stack_low, stack_high, "main");
    pthread_t thread;
    if (!pthread_create(&thread, NULL, sampler, NULL)) pthread_detach(thread);
    fprintf(stderr, "[guest profile] sampling every guest thread every 1 ms into %s\n", output);
}
