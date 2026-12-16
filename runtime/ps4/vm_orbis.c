// Guest address space on the PS4 (fork PS4, research.md R3, task T024).
//
// rt_init reserves 4 GiB (+ guard) of virtual addresses; anonymous mmap would
// draw on the small flexible memory budget of a homebrew app, so the range is
// a reserved virtual range backed on demand by direct memory, in CHUNK-sized
// blocks, the first time any page in a block becomes accessible. A new block
// starts inaccessible (only the requested pages are opened), so guard pages
// and unmapped holes still fault. Blocks are kept until rt_vm_release: the
// game's heap reuses its address space, and direct memory is not returned
// mid-session.
//
// Built for the console (RT_PLATFORM_PS4) and, for tests/checks_ps4_vm.c, on
// the host against a simulated libkernel (RT_VM_ORBIS_SIMULATION: functions
// prefixed ps4sim_, kernel calls supplied by the test).
#include <pthread.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/types.h>
#include <unistd.h>

#if defined(RT_VM_ORBIS_SIMULATION)
#define VM(name) ps4sim_##name
int32_t sceKernelReserveVirtualRange(void **address, size_t length, int32_t flags, size_t alignment);
int32_t sceKernelAllocateDirectMemory(off_t start, off_t end, size_t length, size_t alignment, int32_t type, off_t *out);
int32_t sceKernelMapDirectMemory(void **address, size_t length, int32_t protection, int32_t flags, off_t start, size_t alignment);
int32_t sceKernelMprotect(const void *address, size_t length, int protection);
int32_t sceKernelMunmap(void *address, size_t length);
int32_t sceKernelReleaseDirectMemory(off_t start, size_t length);
size_t sceKernelGetDirectMemorySize(void);
#else
#include "../vm_host.h"
#include <orbis/libkernel.h>
#define VM(name) name
#endif

#define CHUNK ((size_t)1 << 20)          // direct memory block (alignment and size)
#define KERNEL_MAP_FIXED 0x10           // SCE_KERNEL_MAP_FIXED
#define KERNEL_WB_ONION 0               // SCE_KERNEL_WB_ONION: CPU-cached memory
#define KERNEL_PROT_CPU_RW 0x03         // SCE_KERNEL_PROT_CPU_READ | SCE_KERNEL_PROT_CPU_WRITE

static uint8_t *base;
static size_t reserved, chunks, committed_chunks;
static off_t *backing;                   // direct memory offset of each block, -1 if none

static int kernel_error(int32_t result) { if (result < 0) { errno = ENOMEM; return -1; } return 0; }

static size_t vm_committed_bytes(void) { return committed_chunks * CHUNK; }

// Guest blocks from the top of the largest free block (see allocate_block below).
static off_t zone_lo, cursor;
#if defined(RT_VM_ORBIS_SIMULATION)
static void vm_place_guest_on_top(void) {}
#else
// The host's malloc (runtime/ps4/host_heap.c): its share of the direct memory, and giving back
// its empty regions.
void p2_host_heap_info(size_t *held, size_t *in_use, unsigned *regions, size_t *large, unsigned *large_blocks,
                       size_t *peak, unsigned *grown, unsigned *trims, unsigned *failed);
size_t p2_host_heap_trim(void);
static void vm_start_memory_logger(void);
// Who holds the direct memory before the guest starts (01.61 diagnostic): 4608 MiB total, but
// only a 2560 MiB block is free at startup. Lists the allocated ranges (type) and every mapping
// of direct memory in the process (address, offset, name) once.
static void vm_list_direct_memory(void) {
    struct { off_t start, end; int32_t type; } dm;
    off_t next = 0;
    for (int n = 0; n < 24; ++n) {
        memset(&dm, 0, sizeof dm);
        if (sceKernelDirectMemoryQuery(next, 1, &dm, sizeof dm) < 0 || dm.end <= dm.start) break;
        fprintf(stderr, "[vm] PS4: direct memory in use %#llx-%#llx (%llu MiB), type %d\n",
                (unsigned long long)dm.start, (unsigned long long)dm.end,
                (unsigned long long)((dm.end - dm.start) >> 20), (int)dm.type);
        next = dm.end;
    }
    OrbisKernelVirtualQueryInfo vq;
    const uint8_t *address = NULL;
    for (int n = 0, shown = 0; n < 4096 && shown < 48; ++n) {
        memset(&vq, 0, sizeof vq);
        if (sceKernelVirtualQuery(address, 1, &vq, sizeof vq) < 0) break;
        const uint8_t *start = vq.unk01, *end = vq.unk02;
        if (end <= start || end <= address) break;
        if (vq.isDirectMemory && (size_t)(end - start) >= 8 * CHUNK) {
            ++shown;
            fprintf(stderr, "[vm] PS4: mapping %p-%p (%zu MiB) direct offset %#llx, prot %#x, type %d, '%.32s'\n",
                    (const void *)start, (const void *)end, (size_t)(end - start) >> 20,
                    (unsigned long long)vq.offset, (unsigned)vq.unk04, (int)vq.unk05, vq.name);
        }
        address = end;
    }
}

static void vm_place_guest_on_top(void) {
    vm_list_direct_memory();
    off_t at = 0;
    size_t largest = 0;
    if (sceKernelAvailableDirectMemorySize(0, (off_t)sceKernelGetDirectMemorySize(), CHUNK, (off_t)(uintptr_t)&at,
                                           (size_t)(uintptr_t)&largest) < 0 || largest < 64 * CHUNK) return;
    off_t start = (at + (off_t)CHUNK - 1) & ~(off_t)(CHUNK - 1);
    off_t end = (at + (off_t)largest) & ~(off_t)(CHUNK - 1);
    if (end <= start) return;
    zone_lo = start;
    cursor = end;
    fprintf(stderr, "[vm] PS4: guest memory from the top of the free block %#llx-%#llx (%zu MiB), GPU from the bottom\n",
            (unsigned long long)start, (unsigned long long)end, (size_t)((end - start) >> 20));
}
#endif

void *VM(rt_vm_reserve)(size_t size) {
    size = (size + CHUNK - 1) & ~(CHUNK - 1);
    void *address = NULL;
    if (kernel_error(sceKernelReserveVirtualRange(&address, size, 0, CHUNK))) return NULL;
    backing = malloc(size / CHUNK * sizeof(*backing));
    if (!backing) { sceKernelMunmap(address, size); errno = ENOMEM; return NULL; }
    for (size_t i = 0; i < size / CHUNK; ++i) backing[i] = -1;
    base = address; reserved = size; chunks = size / CHUNK; committed_chunks = 0;
    fprintf(stderr, "[vm] guest space: %zu MiB reserved at %p; direct memory %zu MiB\n",
            size >> 20, address, sceKernelGetDirectMemorySize() >> 20);
    vm_place_guest_on_top();
#if !defined(RT_VM_ORBIS_SIMULATION)
    vm_start_memory_logger();
#endif
    return address;
}

int VM(rt_vm_release)(void *p, size_t size) {
    (void)size;
    if (p != base || !base) { errno = EINVAL; return -1; }
    int result = sceKernelMunmap(base, reserved) < 0 ? -1 : 0;
    for (size_t i = 0; i < chunks; ++i)
        if (backing[i] >= 0) sceKernelReleaseDirectMemory(backing[i], CHUNK);
    free(backing);
    backing = NULL; base = NULL; reserved = chunks = committed_chunks = 0;
    return result;
}

#if !defined(RT_VM_ORBIS_SIMULATION)
// Who holds the direct memory when it runs out: the guest (here), the GPU buffers (Mesa
// GNM winsys, linked in graphics builds only: weak) and the largest block still free.
// (OpenOrbis' libkernel.h declares the two out-parameters as plain off_t/size_t: pointers
// are passed as integers of the same width.)
void ac_ps4_get_stats(uint64_t *submitted, uint64_t *completed, uint64_t *bo_bytes, uint64_t *bo_count)
    __attribute__((weak));
void rt_heap_info_unlocked(uint32_t *arena, uint32_t *used, uint32_t *free_bytes, uint32_t *free_blocks);   // heap.c, no lock
static size_t decommitted_total;
static void vm_report_direct_memory(void) {
    off_t at = 0;
    size_t largest = 0;
    sceKernelAvailableDirectMemorySize(0, (off_t)sceKernelGetDirectMemorySize(), CHUNK, (off_t)(uintptr_t)&at,
                                       (size_t)(uintptr_t)&largest);
    uint64_t submitted = 0, completed = 0, bo_bytes = 0, bo_count = 0;
    if (ac_ps4_get_stats) ac_ps4_get_stats(&submitted, &completed, &bo_bytes, &bo_count);
    fprintf(stderr, "[vm] direct memory: %zu MiB total, guest %zu MiB, GPU buffers %llu MiB (%llu), "
                    "largest free block %zu MiB\n",
            sceKernelGetDirectMemorySize() >> 20, vm_committed_bytes() >> 20, (unsigned long long)(bo_bytes >> 20),
            (unsigned long long)bo_count, largest >> 20);
    uint32_t arena = 0, used = 0, free_bytes = 0, free_blocks = 0;
    rt_heap_info_unlocked(&arena, &used, &free_bytes, &free_blocks);
    fprintf(stderr, "[vm] guest heap: arena %u MiB, in use %u MiB, free %u MiB in %u blocks; "
                    "%zu MiB given back to the system so far\n",
            arena >> 20, used >> 20, free_bytes >> 20, free_blocks, decommitted_total >> 20);
    size_t held, in_use, large, peak;
    unsigned regions, large_blocks, grown, trims, failed;
    p2_host_heap_info(&held, &in_use, &regions, &large, &large_blocks, &peak, &grown, &trims, &failed);
    fprintf(stderr, "[vm] host heap: %zu MiB in %u regions (in use %zu MiB) + %zu MiB in %u large blocks; "
                    "peak %zu MiB, grown %u times, trimmed %u times, %u failed allocations\n",
            held >> 20, regions, in_use >> 20, large >> 20, large_blocks, peak >> 20, grown, trims, failed);
}
// Same report when a GPU allocation fails (ac_ps4_drm.c, patched by tools/ps4/mesa_ps4_extra.py).
void vm_report_direct_memory_public(void);
void vm_report_direct_memory_public(void) { vm_report_direct_memory(); }

// One line every 30 s when a share moved by 16 MiB or more (01.62): who holds the direct
// memory over a whole session, not only when it runs out.
static void *vm_memory_logger(void *unused) {
    (void)unused;
    size_t last[4] = {0};
    for (;;) {
        sleep(30);
        off_t at = 0;
        size_t largest = 0;
        sceKernelAvailableDirectMemorySize(0, (off_t)sceKernelGetDirectMemorySize(), CHUNK, (off_t)(uintptr_t)&at,
                                           (size_t)(uintptr_t)&largest);
        uint64_t submitted = 0, completed = 0, bo_bytes = 0, bo_count = 0;
        if (ac_ps4_get_stats) ac_ps4_get_stats(&submitted, &completed, &bo_bytes, &bo_count);
        size_t held, in_use, large, peak;
        unsigned regions, large_blocks, grown, trims, failed;
        p2_host_heap_info(&held, &in_use, &regions, &large, &large_blocks, &peak, &grown, &trims, &failed);
        size_t now[4] = {vm_committed_bytes(), (size_t)bo_bytes, held + large, largest};
        int moved = 0;
        for (int k = 0; k < 4; ++k) {
            size_t d = now[k] > last[k] ? now[k] - last[k] : last[k] - now[k];
            if (d >= 16 * CHUNK) moved = 1;
        }
        if (!moved) continue;
        memcpy(last, now, sizeof last);
        fprintf(stderr, "[mem] guest %zu MiB, GPU %llu MiB (%llu), host %zu MiB (in use %zu, large %zu), "
                        "largest free block %zu MiB\n",
                now[0] >> 20, (unsigned long long)(bo_bytes >> 20), (unsigned long long)bo_count, now[2] >> 20,
                in_use >> 20, large >> 20, largest >> 20);
    }
    return NULL;
}
static void vm_start_memory_logger(void) {
    pthread_t thread;
    if (!pthread_create(&thread, NULL, vm_memory_logger, NULL)) pthread_detach(thread);
}
#endif

static int in_range(const uint8_t *p, size_t size) {
    return base && p >= base && size <= reserved && (size_t)(p - base) <= reserved - size;
}

// Backs every block touching [p, p + size) with direct memory; new blocks are
// zeroed and left inaccessible.
// commit() changes backing[]: under commit_lock, innermost (it calls nothing that takes
// another lock), so the guest heap can grow (heap.c rt_map) without the guest lock while
// mmap shims hold it (parallel mode, runtime/scheduler.c).
static pthread_mutex_t commit_lock = PTHREAD_MUTEX_INITIALIZER;
static int commit_locked(uint8_t *p, size_t size);
static int commit(uint8_t *p, size_t size) {
    pthread_mutex_lock(&commit_lock);
    int result = commit_locked(p, size);
    pthread_mutex_unlock(&commit_lock);
    return result;
}
// Where guest blocks come from (fork PS4, 2026-11-30). The GPU (Mesa's GNM winsys)
// takes direct memory first-fit from offset 0, in big runs (DXVK chunks up to 256 MiB);
// the guest took its 1 MiB blocks the same way, so both interleaved, and once guest
// blocks were given back (rt_vm_decommit) the free memory was 1 MiB holes: a 128 MiB GPU
// chunk failed with 2.3 of 2.5 GiB in use (largest free block 112 MiB). Guest blocks now
// come from the TOP of the free block found at start, growing down (`cursor`), and given
// back blocks are taken again first (`holes`): GPU at the bottom, guest at the top, the
// free memory between them stays one piece. Anything refused falls back to first-fit.
// zone_lo, cursor: declared above (cursor 0: no zone, simulation or unknown).
static unsigned cursor_misses;
#define HOLES_MAX 4096
static off_t holes[HOLES_MAX];
static size_t hole_count;
static int allocate_exact(off_t at, off_t *physical) {
    return sceKernelAllocateDirectMemory(at, at + (off_t)CHUNK, CHUNK, CHUNK, KERNEL_WB_ONION, physical) >= 0 &&
           *physical == at;
}
static int allocate_block(off_t *physical) {
    while (hole_count)
        if (allocate_exact(holes[--hole_count], physical)) return 0;
    while (cursor >= zone_lo + (off_t)CHUNK && cursor_misses < 32) {
        cursor -= (off_t)CHUNK;
        if (allocate_exact(cursor, physical)) { cursor_misses = 0; return 0; }
        // Taken (the GPU grew up to here): a few more tries, then first-fit only.
        if (++cursor_misses == 32)
            fprintf(stderr, "[vm] PS4: guest blocks reached the GPU's at %#llx (%zu MiB committed): first-fit from now on\n",
                    (unsigned long long)cursor, vm_committed_bytes() >> 20);
    }
    return sceKernelAllocateDirectMemory(0, (off_t)sceKernelGetDirectMemorySize(), CHUNK, CHUNK, KERNEL_WB_ONION,
                                         physical) < 0 ? -1 : 0;
}
static void remember_hole(off_t physical) {
    // Only blocks of the guest's top region: reusing one among the GPU's would mix them again.
    if (cursor && physical >= cursor && hole_count < HOLES_MAX) holes[hole_count++] = physical;
}

// The guest ran out while the GPU side may still hold idle memory (01.60, split screen: guest
// 796 MiB + GPU 1734 MiB = the whole 2560 MiB, after DXVK took a new 256 MiB chunk it kept
// mostly empty). DXVK frees its empty chunks (p2_dxvk_trim, tools/dxvk_ps4_patch.py) and Mesa
// releases them once the GPU is done (ac_ps4_reclaim, tools/ps4/mesa_ps4_extra.py). Both take
// only their own locks (DXVK's allocator, Mesa's device), never commit_lock or the guest's.
#if defined(RT_VM_ORBIS_SIMULATION)
static int reclaim_gpu_idle(void) { return 0; }
#else
void p2_dxvk_trim(void) __attribute__((weak));
uint64_t ac_ps4_reclaim(void) __attribute__((weak));
// 01.62: the host heap's empty regions too (p2_host_heap_trim: its own spin lock only).
static int reclaim_gpu_idle(void) {
    uint64_t host = p2_host_heap_trim(), freed = 0;
    if (p2_dxvk_trim && ac_ps4_reclaim) {
        p2_dxvk_trim();
        freed = ac_ps4_reclaim();
    }
    static unsigned logged;
    if (logged < 32) {
        ++logged;
        fprintf(stderr, "[vm] PS4: guest out of direct memory: %llu MiB of idle GPU memory and %llu MiB of empty "
                        "host heap given back%s\n",
                (unsigned long long)(freed >> 20), (unsigned long long)(host >> 20), freed + host ? ", retrying" : "");
    }
    freed += host;
    return freed != 0;
}
#endif

static int commit_locked(uint8_t *p, size_t size) {
    size_t first = (size_t)(p - base) / CHUNK, last = ((size_t)(p - base) + size - 1) / CHUNK;
    for (size_t i = first; i <= last; ++i) {
        if (backing[i] >= 0) continue;
        off_t physical;
        if (allocate_block(&physical) < 0 && !(reclaim_gpu_idle() && allocate_block(&physical) == 0)) {
            fprintf(stderr, "[vm] out of direct memory after %zu MiB committed\n", vm_committed_bytes() >> 20);
#if !defined(RT_VM_ORBIS_SIMULATION)
            vm_report_direct_memory();
#endif
            errno = ENOMEM;
            return -1;
        }
        void *at = base + i * CHUNK;
        if (sceKernelMapDirectMemory(&at, CHUNK, KERNEL_PROT_CPU_RW, KERNEL_MAP_FIXED, physical, CHUNK) < 0 ||
            at != base + i * CHUNK) {
            sceKernelReleaseDirectMemory(physical, CHUNK);
            fprintf(stderr, "[vm] cannot map direct memory at %p\n", (void *)(base + i * CHUNK));
            errno = ENOMEM;
            return -1;
        }
        memset(at, 0, CHUNK);
        if (sceKernelMprotect(at, CHUNK, 0) < 0) return kernel_error(-1);
        backing[i] = physical;
        ++committed_chunks;
    }
    return 0;
}

// Protection of the committed parts of [p, p + size); uncommitted blocks are
// inaccessible already.
static int protect_committed(uint8_t *p, size_t size, int protection) {
    uint8_t *end = p + size;
    while (p < end) {
        size_t index = (size_t)(p - base) / CHUNK;
        uint8_t *block_end = base + (index + 1) * CHUNK;
        size_t length = (size_t)((block_end < end ? block_end : end) - p);
        if (backing[index] >= 0 && sceKernelMprotect(p, length, protection) < 0) return kernel_error(-1);
        p += length;
    }
    return 0;
}

int VM(rt_vm_protect)(void *address, size_t size, int protection) {
    uint8_t *p = address;
    if (!size) return 0;
    if (!in_range(p, size)) { errno = EINVAL; return -1; }
    protection &= PROT_READ | PROT_WRITE;
    if (!protection) return protect_committed(p, size, 0);
    if (commit(p, size)) return -1;
    return kernel_error(sceKernelMprotect(p, size, protection));
}

int VM(rt_vm_discard)(void *address, size_t size) {
    uint8_t *p = address;
    if (!size) return 0;
    if (!in_range(p, size)) { errno = EINVAL; return -1; }
    // Like a fresh PROT_NONE anonymous mapping: the next mapping sees zeros.
    if (protect_committed(p, size, PROT_READ | PROT_WRITE)) return -1;
    uint8_t *end = p + size;
    for (uint8_t *q = p; q < end;) {
        size_t index = (size_t)(q - base) / CHUNK;
        uint8_t *block_end = base + (index + 1) * CHUNK;
        size_t length = (size_t)((block_end < end ? block_end : end) - q);
        if (backing[index] >= 0) memset(q, 0, length);
        q += length;
    }
    return protect_committed(p, size, 0);
}

int VM(rt_vm_map)(void *address, size_t size, int protection, int shared, int fd, off_t offset) {
    uint8_t *p = address;
    if (!size) return 0;
    if (!in_range(p, size)) { errno = EINVAL; return -1; }
    if (commit(p, size) || kernel_error(sceKernelMprotect(p, size, PROT_READ | PROT_WRITE))) return -1;
    if (fd < 0) {
        memset(p, 0, size);
    } else {
        static int warned;
        if (shared && (protection & PROT_WRITE) && !warned++)
            fprintf(stderr, "[vm] shared writable file mapping: writes stay in memory on the console\n");
        size_t done = 0;
        while (done < size) {
            ssize_t n = pread(fd, p + done, size - done, offset + (off_t)done);
            if (n < 0 && errno == EINTR) continue;
            if (n < 0) return -1;
            if (n == 0) break;
            done += (size_t)n;
        }
        memset(p + done, 0, size - done);   // past the end of the file: zeros, as with mmap
    }
    return kernel_error(sceKernelMprotect(p, size, protection & (PROT_READ | PROT_WRITE)));
}

int VM(rt_vm_advise)(void *address, size_t size, int advice) {
    (void)address; (void)size; (void)advice;
    return 0;   // hints only (MADV_DONTNEED zeroing is done by the caller, vm.c)
}

size_t VM(rt_vm_committed_bytes)(void) { return vm_committed_bytes(); }

// Gives back the direct memory of every block lying entirely inside [p, p + size)
// (the guest heap's large free extents, heap.c): the virtual range stays reserved
// and the block is uncommitted, so the next access through rt_vm_protect/rt_vm_map
// commits a fresh zeroed block. Until now committed memory was only ever kept, and
// the game died "OUT OF MEMORY" after long sessions with ~860 MiB committed of which
// much was free heap. Returns the bytes released; on a kernel refusal it stops for
// the rest of the session (the range is left as it was, or reserved again).
static int decommit_disabled;
#if defined(RT_VM_ORBIS_SIMULATION)
static size_t decommitted_total;
#endif
size_t VM(rt_vm_decommit)(void *address, size_t size) {
    uint8_t *p = address;
    if (decommit_disabled || !size || !in_range(p, size)) return 0;
    size_t first = ((size_t)(p - base) + CHUNK - 1) / CHUNK, end = ((size_t)(p - base) + size) / CHUNK;
    size_t released = 0;
    pthread_mutex_lock(&commit_lock);
    for (size_t i = first; i < end && !decommit_disabled; ++i) {
        if (backing[i] < 0) continue;
        void *at = base + i * CHUNK;
        // Replace the mapping by a reservation in place (MAP_FIXED); if the kernel will
        // not, unmap then reserve the same addresses again.
        void *again = at;
        int32_t r = sceKernelReserveVirtualRange(&again, CHUNK, KERNEL_MAP_FIXED, CHUNK);
        if (r < 0 || again != at) {
            if (sceKernelMunmap(at, CHUNK) < 0) { decommit_disabled = 1; break; }
            again = at;
            r = sceKernelReserveVirtualRange(&again, CHUNK, KERNEL_MAP_FIXED, CHUNK);
            if (r < 0 || again != at) {
                // Unmapped but not reserved again: commit() maps it back with MAP_FIXED
                // later, as long as nothing else took those addresses meanwhile.
                fprintf(stderr, "[vm] PS4: cannot reserve %p again after giving its memory back (%#x)\n", at, r);
                decommit_disabled = 1;
            }
        }
        sceKernelReleaseDirectMemory(backing[i], CHUNK);
        remember_hole(backing[i]);
        backing[i] = -1;
        --committed_chunks;
        released += CHUNK;
    }
    size_t before = decommitted_total;
    decommitted_total += released;
    size_t committed_now = vm_committed_bytes();
    pthread_mutex_unlock(&commit_lock);
    if (decommitted_total >> 26 != before >> 26)   // every 64 MiB
        fprintf(stderr, "[vm] PS4: %zu MiB given back to the system so far, %zu MiB committed now\n",
                decommitted_total >> 20, committed_now >> 20);
    if (decommit_disabled) fprintf(stderr, "[vm] PS4: giving memory back disabled for this session\n");
    return released;
}
size_t VM(rt_vm_decommitted_total)(void) { return decommitted_total; }
