// Guest address space of the PS4 (runtime/ps4/vm_orbis.c) against a simulated
// libkernel (task T023): reserved range, direct memory committed in 1 MiB
// blocks on first access, new blocks inaccessible outside the requested pages,
// discard zeroes, file mappings are private copies with a zeroed tail, and
// running out of direct memory fails cleanly with ENOMEM.
#define RT_VM_ORBIS_SIMULATION 1
#include "../runtime/ps4/vm_orbis.c"
#include "checks.h"
#include <fcntl.h>
#include <setjmp.h>
#include <signal.h>

// ---- simulated libkernel ----------------------------------------------------
static size_t sim_direct_limit, sim_direct_used, sim_allocations, sim_releases;
int32_t sceKernelReserveVirtualRange(void **address, size_t length, int32_t flags, size_t alignment) {
    (void)flags; (void)alignment;
    void *p = mmap(NULL, length, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (p == MAP_FAILED) return -1;
    *address = p;
    return 0;
}
int32_t sceKernelAllocateDirectMemory(off_t start, off_t end, size_t length, size_t alignment, int32_t type, off_t *out) {
    (void)start; (void)end; (void)alignment; (void)type;
    if (sim_direct_used + length > sim_direct_limit) return -1;
    *out = (off_t)sim_direct_used;
    sim_direct_used += length;
    ++sim_allocations;
    return 0;
}
int32_t sceKernelMapDirectMemory(void **address, size_t length, int32_t protection, int32_t flags, off_t start, size_t alignment) {
    (void)flags; (void)start; (void)alignment;
    void *p = mmap(*address, length, protection & 3, MAP_FIXED | MAP_PRIVATE | MAP_ANON, -1, 0);
    if (p == MAP_FAILED) return -1;
    memset(p, 0xa5, length);   // direct memory is not cleared by the kernel: vm_orbis must zero it
    *address = p;
    return 0;
}
int32_t sceKernelMprotect(const void *address, size_t length, int protection) {
    return mprotect((void *)address, length, protection & 3) ? -1 : 0;
}
int32_t sceKernelMunmap(void *address, size_t length) { return munmap(address, length) ? -1 : 0; }
int32_t sceKernelReleaseDirectMemory(off_t start, size_t length) { (void)start; (void)length; ++sim_releases; return 0; }
size_t sceKernelGetDirectMemorySize(void) { return sim_direct_limit; }

// ---- fault probe ------------------------------------------------------------
static sigjmp_buf probe_jump;
static void probe_handler(int signal) { (void)signal; siglongjmp(probe_jump, 1); }
static int readable(const volatile uint8_t *p) {
    struct sigaction action = {0}, old_segv, old_bus;
    action.sa_handler = probe_handler;
    sigemptyset(&action.sa_mask);
    sigaction(SIGSEGV, &action, &old_segv);
    sigaction(SIGBUS, &action, &old_bus);
    int ok = 0;
    if (!sigsetjmp(probe_jump, 1)) { (void)*p; ok = 1; }
    sigaction(SIGSEGV, &old_segv, NULL);
    sigaction(SIGBUS, &old_bus, NULL);
    return ok;
}

RT_CHECK(ps4_vm_direct_memory_backing) {
    const size_t MiB = (size_t)1 << 20, page = 16384;
    sim_direct_limit = 4 * MiB; sim_direct_used = sim_allocations = sim_releases = 0;

    uint8_t *space = ps4sim_rt_vm_reserve(64 * MiB + 123);   // rounded up to whole blocks
    assert(space && ps4sim_rt_vm_committed_bytes() == 0);
    assert(!readable(space) && !readable(space + 10 * MiB));

    // One page opened in the middle of a block: only that block is backed,
    // zeroed, and the rest of the block stays inaccessible.
    uint8_t *a = space + 10 * MiB + 5 * page;
    assert(ps4sim_rt_vm_protect(a, page, PROT_READ | PROT_WRITE) == 0);
    assert(sim_allocations == 1 && ps4sim_rt_vm_committed_bytes() == MiB);
    assert(a[0] == 0 && a[page - 1] == 0);
    a[0] = 42;
    assert(!readable(a - page) && !readable(a + page));
    assert(ps4sim_rt_vm_protect(a, page, PROT_READ) == 0 && readable(a) && a[0] == 42);

    // A range across a block boundary backs both blocks once.
    uint8_t *b = space + 20 * MiB - page;
    assert(ps4sim_rt_vm_protect(b, 2 * page, PROT_READ | PROT_WRITE) == 0);
    assert(sim_allocations == 3 && ps4sim_rt_vm_committed_bytes() == 3 * MiB);
    b[0] = 1; b[2 * page - 1] = 2;
    assert(ps4sim_rt_vm_protect(b, 2 * page, PROT_READ | PROT_WRITE) == 0 && sim_allocations == 3);

    // Closing pages of an unbacked block allocates nothing.
    assert(ps4sim_rt_vm_protect(space + 40 * MiB, page, 0) == 0 && sim_allocations == 3);

    // Discard: inaccessible, and zeros when opened again (like a fresh mapping).
    assert(ps4sim_rt_vm_discard(a, page) == 0 && !readable(a));
    assert(ps4sim_rt_vm_protect(a, page, PROT_READ) == 0 && a[0] == 0);

    // File mapping: private copy of the range, zeros past the end of the file.
    char path[] = "/tmp/p2-ps4-vm-XXXXXX";
    int fd = mkstemp(path); assert(fd >= 0);
    char text[3 * 16384];
    for (size_t i = 0; i < sizeof(text); ++i) text[i] = (char)('a' + i % 26);
    assert(write(fd, text, sizeof(text)) == (ssize_t)sizeof(text));
    uint8_t *f = space + 30 * MiB;
    assert(ps4sim_rt_vm_map(f, 4 * page, PROT_READ, 0, fd, (off_t)page) == 0);
    assert(f[0] == 'a' + page % 26 && f[2 * page - 1] == (uint8_t)text[3 * page - 1]);
    assert(f[2 * page] == 0 && f[4 * page - 1] == 0);
    close(fd); unlink(path);

    // Anonymous mapping over used memory: zeroed.
    assert(ps4sim_rt_vm_map(b, page, PROT_READ | PROT_WRITE, 0, -1, 0) == 0 && b[0] == 0);

    // Out of direct memory: ENOMEM, nothing half-committed reported.
    assert(sim_allocations == 4);
    errno = 0;
    assert(ps4sim_rt_vm_protect(space + 50 * MiB, page, PROT_READ) == -1 && errno == ENOMEM);
    assert(ps4sim_rt_vm_committed_bytes() == 4 * MiB);

    // Outside the space (64 MiB + 123 rounded up to 65 blocks): EINVAL.
    errno = 0;
    assert(ps4sim_rt_vm_protect(space + 65 * MiB, page, PROT_READ) == -1 && errno == EINVAL);
    assert(ps4sim_rt_vm_protect(space + 65 * MiB - page, 2 * page, PROT_READ) == -1 && errno == EINVAL);

    assert(ps4sim_rt_vm_release(space, 64 * MiB) == 0 && sim_releases == 4);
}
