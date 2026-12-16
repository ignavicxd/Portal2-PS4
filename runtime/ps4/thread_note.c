// PS4 fork: with P2_GUEST_PROFILE, a guest thread that names itself
// (pthread_setname_np, runtime/threads.c) logs its CPU affinity mask and the
// core it runs on, to see how the console spreads the game's threads.
#include <orbis/libkernel.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

void rt_ps4_thread_note(const char *name) {
    const char *profile = getenv("P2_GUEST_PROFILE");
    if (!profile || !*profile) return;
    uint64_t mask = 0;
    scePthreadGetaffinity(scePthreadSelf(), &mask);
    printf("[thread] %s: affinity 0x%llx, on core %d\n", name ? name : "?", (unsigned long long)mask,
           (int)sceKernelGetCurrentCpu());
}
