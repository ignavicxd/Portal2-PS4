// PS4 fork: clocks from the CPU's time stamp counter (invariant TSC, the
// counter sceKernelReadTsc reads), without a system call per reading.
// The game reads the time constantly (rdtsc in Plat_FloatTime / VPROF / CFastTimer,
// clock_gettime, gettimeofday): runtime/cpu.c rt_rdtsc and the clock_gettime /
// gettimeofday shims (libc.c) take their values here. Both clocks start from
// the system's own readings at the first call, then advance with the TSC.
// rt_ps4_clock_benchmark logs what each source costs on this console.
#include <orbis/libkernel.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <x86intrin.h>

static uint64_t tsc0, monotonic0, realtime0, multiplier;   // ns = ((tsc - tsc0) * multiplier) >> 32
static int ready;
// launch.args env:P2_PS4_TSC_CLOCK=0: the shims and rt_rdtsc use the system clocks again.
int rt_ps4_tsc_clock = 1;

static uint64_t system_ns(clockid_t clock) {
    struct timespec t;
    clock_gettime(clock, &t);
    return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec;
}

static void init(void) {
    uint64_t frequency = sceKernelGetTscFrequency();
    if (!frequency) frequency = 1600000000u;
    multiplier = (uint64_t)(((unsigned __int128)1000000000u << 32) / frequency);
    monotonic0 = system_ns(CLOCK_MONOTONIC);
    realtime0 = system_ns(CLOCK_REALTIME);
    tsc0 = __rdtsc();
    __atomic_store_n(&ready, 1, __ATOMIC_RELEASE);
}

static uint64_t elapsed(void) {
    if (!__atomic_load_n(&ready, __ATOMIC_ACQUIRE)) init();   // first call: startup, one thread
    uint64_t delta = __rdtsc() - tsc0;
    return (uint64_t)(((unsigned __int128)delta * multiplier) >> 32);
}
uint64_t rt_ps4_monotonic_ns(void) { return monotonic0 + elapsed(); }
uint64_t rt_ps4_realtime_ns(void) { uint64_t e = elapsed(); return realtime0 + e; }

// Startup measurement (session log): cost of one reading of each clock.
void rt_ps4_clock_benchmark(void) {
    enum { N = 20000 };
    uint64_t sink = 0, start, end;
    start = __rdtsc(); for (int i = 0; i < N; ++i) sink += system_ns(CLOCK_MONOTONIC); end = __rdtsc();
    double monotonic = (double)(end - start) / N;
    start = __rdtsc(); for (int i = 0; i < N; ++i) sink += sceKernelReadTsc(); end = __rdtsc();
    double kernel_tsc = (double)(end - start) / N;
    start = __rdtsc(); for (int i = 0; i < N; ++i) sink += rt_ps4_monotonic_ns(); end = __rdtsc();
    double fast = (double)(end - start) / N;
    double ghz = (double)sceKernelGetTscFrequency() / 1e9;
    const char *e = getenv("P2_PS4_TSC_CLOCK");
    rt_ps4_tsc_clock = !(e && e[0] == '0');
    printf("[clock] TSC %.3f GHz; one reading: clock_gettime %.0f ns, sceKernelReadTsc %.0f ns, TSC clock %.0f ns (%llu)\n",
           ghz, monotonic / ghz, kernel_tsc / ghz, fast / ghz, (unsigned long long)(sink & 1));
}
