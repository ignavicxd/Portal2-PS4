// Host heap of the PS4 eboot (fork PS4, 01.62): malloc and friends for everything native
// (Mesa, DXVK, SDL, the runtime, libc++'s operator new), replacing DolphinPS4's
// ps4_malloc.c (libdolphinps4_rt.a, no longer linked: tools/ps4/link.sh).
//
// Why: ps4_malloc.c took min(largest free block - 2560 MiB, 2048 MiB) of direct memory on
// the first malloc and kept all of it for the host heap, used or not. With the app's 4608 MiB
// that was a fixed 2 GiB (01.61 startup diagnostic: direct memory 0-0x80000000 mapped at
// 0x200000000 by `heap` of ps4_malloc.c), so the guest and the GPU shared the 2560 MiB left
// and split screen ran out of memory (guest 782 + GPU 1750 MiB) with half of the console's
// memory reserved and mostly idle.
//
// Now the host heap grows with what it really uses, from the same direct memory pool:
// - small blocks: Sony mspaces (sceLibcMspace*, as before) in regions of direct memory, the
//   first one FIRST_REGION, then GROW_REGION each (bigger if one request needs it);
// - blocks of LARGE or more: a mapping of their own, released as soon as they are freed;
// - p2_host_heap_trim(): releases every region (but the first) with no live block; called
//   when the guest (runtime/ps4/vm_orbis.c) or the GPU (Mesa's GNM winsys, patched by
//   tools/ps4/mesa_ps4_extra.py) cannot get direct memory.
//
// Every block carries a 16-byte header (where the mspace block starts; requested size, region
// index, large flag) so aligned allocations, realloc and malloc_usable_size work as before.
//
// Regions are found without a lock: a region's `live` counts its blocks (and allocations in
// progress). malloc increments it before using the region and backs off if it was negative;
// trim turns 0 into TOMB under the lock, so a region is never released while someone uses it.
// A released slot is reused by adding -TOMB, which keeps the increments of threads that are
// still backing off. The lock (a spin lock: pthread mutexes may allocate) only guards creating
// and releasing regions; nothing else is taken while it is held.
//
// Built for the console, and on the host for tests/checks_ps4_host_heap.c
// (HOST_HEAP_SIMULATION: functions prefixed hhsim_, kernel and mspace calls from the test).
#include <errno.h>
#include <sched.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#if defined(HOST_HEAP_SIMULATION)
#define HH(name) hhsim_##name
#else
#define HH(name) name
#endif

typedef void *SceLibcMspace;
typedef struct {
    uint16_t size;
    uint16_t version;
    uint32_t reserved;
    size_t max_system;
    size_t current_system;
    size_t max_in_use;
    size_t current_in_use;
} HostMallocStats;
SceLibcMspace sceLibcMspaceCreate(const char *name, void *base, size_t capacity, unsigned int flags);
int sceLibcMspaceDestroy(SceLibcMspace msp);
void *sceLibcMspaceMalloc(SceLibcMspace msp, size_t size);
int sceLibcMspaceFree(SceLibcMspace msp, void *ptr);
int sceLibcMspaceMallocStatsFast(SceLibcMspace msp, HostMallocStats *stats);
size_t sceKernelGetDirectMemorySize(void);
int sceKernelAllocateDirectMemory(int64_t start, int64_t end, size_t length, size_t alignment, int type, int64_t *out);
int sceKernelMapDirectMemory(void **address, size_t length, int protection, int flags, int64_t start, size_t alignment);
int sceKernelMunmap(void *address, size_t length);
int sceKernelReleaseDirectMemory(int64_t start, size_t length);

#define MB ((size_t)1 << 20)
#define DIRECT_ALIGN (2 * MB)
#define FIRST_REGION (128 * MB)
#define GROW_REGION (64 * MB)
#define LARGE (8 * MB)
#define MSPACE_SLACK MB                 // the mspace's own bookkeeping inside a region
#define MAX_REGIONS 128
#define TOMB (INT64_MIN / 2)
enum { PROT_CPU_RW = 0x03, TYPE_WB_ONION = 0 };

typedef struct {
    int64_t live;                       // blocks + allocations in progress; < 0: released
    SceLibcMspace mspace;
    uint8_t *base;
    size_t size;
    int64_t physical;
} Region;
static Region regions[MAX_REGIONS];
static uint32_t region_count;           // slots ever published
static uint32_t hot;                    // region that served last
static int lock_word;

// Statistics (relaxed counters, for the memory report).
static size_t region_bytes, region_peak, large_bytes, large_count, large_peak;
static unsigned grow_count, trim_count, failures;

typedef struct {
    void *start;                        // what the mspace returned, or the large mapping
    uint64_t info;                      // size | region << 48 | LARGE_BIT
} Header;
_Static_assert(sizeof(Header) == 16, "the header keeps 16-byte alignment");
#define SIZE_MASK (((uint64_t)1 << 48) - 1)
#define LARGE_BIT ((uint64_t)1 << 63)
#define REGION_OF(info) ((uint32_t)(((info) >> 48) & 0x7fff))

// A large mapping starts with this, then the header and the block.
typedef struct {
    size_t length;
    int64_t physical;
} LargeMapping;

static Header *header_of(void *p) { return (Header *)p - 1; }
static size_t round_up(size_t value, size_t to) { return (value + to - 1) & ~(to - 1); }

static void lock(void) {
    while (__atomic_exchange_n(&lock_word, 1, __ATOMIC_ACQUIRE))
        while (__atomic_load_n(&lock_word, __ATOMIC_RELAXED)) sched_yield();
}
static void unlock(void) { __atomic_store_n(&lock_word, 0, __ATOMIC_RELEASE); }

static void add_stat(size_t *counter, size_t value, size_t *peak) {
    size_t now = __atomic_add_fetch(counter, value, __ATOMIC_RELAXED);
    if (peak && now > __atomic_load_n(peak, __ATOMIC_RELAXED)) __atomic_store_n(peak, now, __ATOMIC_RELAXED);
}

// Direct memory mapped read/write; 0 on success.
static int map_direct(size_t length, void **address, int64_t *physical) {
    if (sceKernelAllocateDirectMemory(0, (int64_t)sceKernelGetDirectMemorySize(), length, DIRECT_ALIGN, TYPE_WB_ONION,
                                      physical))
        return -1;
    *address = NULL;
    if (sceKernelMapDirectMemory(address, length, PROT_CPU_RW, 0, *physical, DIRECT_ALIGN)) {
        sceKernelReleaseDirectMemory(*physical, length);
        return -1;
    }
    return 0;
}
static void unmap_direct(void *address, size_t length, int64_t physical) {
    sceKernelMunmap(address, length);
    sceKernelReleaseDirectMemory(physical, length);
}

static size_t trim_locked(void);

// New region of at least `length` bytes (under the lock); its index, or -1.
static int new_region_locked(size_t length) {
    void *address;
    int64_t physical;
    if (map_direct(length, &address, &physical)) {
        // Empty regions of ours may be what is missing.
        if (!trim_locked() || map_direct(length, &address, &physical)) return -1;
    }
    SceLibcMspace mspace = sceLibcMspaceCreate("p2 host heap", address, length, 0);
    if (!mspace) {
        unmap_direct(address, length, physical);
        return -1;
    }
    uint32_t count = __atomic_load_n(&region_count, __ATOMIC_RELAXED), index = count;
    for (uint32_t i = 1; i < count; ++i)
        if (__atomic_load_n(&regions[i].live, __ATOMIC_RELAXED) < 0) { index = i; break; }
    if (index == MAX_REGIONS) {
        sceLibcMspaceDestroy(mspace);
        unmap_direct(address, length, physical);
        return -1;
    }
    Region *r = &regions[index];
    r->mspace = mspace;
    r->base = address;
    r->size = length;
    r->physical = physical;
    if (index == count) __atomic_store_n(&region_count, count + 1, __ATOMIC_RELEASE);   // live is 0
    else __atomic_fetch_add(&r->live, -TOMB, __ATOMIC_RELEASE);                          // revived
    add_stat(&region_bytes, length, &region_peak);
    __atomic_add_fetch(&grow_count, 1, __ATOMIC_RELAXED);
    return (int)index;
}

static size_t trim_locked(void) {
    size_t freed = 0;
    uint32_t count = __atomic_load_n(&region_count, __ATOMIC_ACQUIRE);
    for (uint32_t i = 1; i < count; ++i) {   // the first region stays
        Region *r = &regions[i];
        int64_t empty = 0;
        if (!__atomic_compare_exchange_n(&r->live, &empty, TOMB, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) continue;
        sceLibcMspaceDestroy(r->mspace);
        unmap_direct(r->base, r->size, r->physical);
        freed += r->size;
        __atomic_sub_fetch(&region_bytes, r->size, __ATOMIC_RELAXED);
        r->mspace = NULL;
    }
    if (freed) __atomic_add_fetch(&trim_count, 1, __ATOMIC_RELAXED);
    return freed;
}

size_t HH(p2_host_heap_trim)(void) {
    lock();
    size_t freed = trim_locked();
    unlock();
    return freed;
}

// A block of `n` bytes from region `index`, or NULL.
static void *from_region(uint32_t index, size_t n) {
    Region *r = &regions[index];
    if (__atomic_fetch_add(&r->live, 1, __ATOMIC_ACQUIRE) < 0) {
        __atomic_fetch_sub(&r->live, 1, __ATOMIC_RELAXED);
        return NULL;
    }
    void *p = sceLibcMspaceMalloc(r->mspace, n);
    if (!p) __atomic_fetch_sub(&r->live, 1, __ATOMIC_RELEASE);
    return p;
}

static void *finish(void *start, size_t alignment, size_t size, uint64_t tag, size_t skip) {
    uintptr_t user = ((uintptr_t)start + skip + sizeof(Header) + alignment - 1) & ~(uintptr_t)(alignment - 1);
    Header *h = header_of((void *)user);
    h->start = start;
    h->info = (uint64_t)size | tag;
    return (void *)user;
}

static void *allocate_large(size_t alignment, size_t size, size_t n) {
    size_t length = round_up(n + sizeof(LargeMapping), DIRECT_ALIGN);
    void *address;
    int64_t physical;
    if (map_direct(length, &address, &physical) &&
        (!HH(p2_host_heap_trim)() || map_direct(length, &address, &physical)))
        return NULL;
    LargeMapping *m = address;
    m->length = length;
    m->physical = physical;
    add_stat(&large_bytes, length, &large_peak);
    __atomic_add_fetch(&large_count, 1, __ATOMIC_RELAXED);
    return finish(address, alignment, size, LARGE_BIT, sizeof(LargeMapping));
}

static void *allocate(size_t alignment, size_t size) {
    if (size == 0) size = 1;
    if (alignment < 16) alignment = 16;
    size_t extra = sizeof(Header) + (alignment > 16 ? alignment : 0);
    if (size > SIZE_MASK - extra - DIRECT_ALIGN) goto out_of_memory;
    size_t n = size + extra;
    if (n >= LARGE) {
        void *p = allocate_large(alignment, size, n);
        if (p) return p;
        goto out_of_memory;
    }
    for (;;) {
        uint32_t count = __atomic_load_n(&region_count, __ATOMIC_ACQUIRE);
        uint32_t first = __atomic_load_n(&hot, __ATOMIC_RELAXED);
        for (uint32_t k = 0; k < count; ++k) {
            uint32_t i = (first + k) % count;
            void *p = from_region(i, n);
            if (p) {
                if (i != first) __atomic_store_n(&hot, i, __ATOMIC_RELAXED);
                return finish(p, alignment, size, (uint64_t)i << 48, 0);
            }
        }
        lock();
        int index = -1;
        if (__atomic_load_n(&region_count, __ATOMIC_RELAXED) == count) {   // nobody grew meanwhile
            size_t want = count ? GROW_REGION : FIRST_REGION;
            if (n + MSPACE_SLACK > want) want = round_up(n + MSPACE_SLACK, DIRECT_ALIGN);
            index = new_region_locked(want);
            if (index < 0 && want > round_up(n + MSPACE_SLACK, DIRECT_ALIGN))
                index = new_region_locked(round_up(n + MSPACE_SLACK, DIRECT_ALIGN));
            if (index < 0) {
                unlock();
                goto out_of_memory;
            }
        }
        unlock();
        if (index >= 0) {
            void *p = from_region((uint32_t)index, n);
            if (p) {
                __atomic_store_n(&hot, (uint32_t)index, __ATOMIC_RELAXED);
                return finish(p, alignment, size, (uint64_t)index << 48, 0);
            }
        }
        // Another thread grew the heap or took the new space: look again.
    }
out_of_memory:
    __atomic_add_fetch(&failures, 1, __ATOMIC_RELAXED);
    errno = ENOMEM;
    return NULL;
}

void *HH(malloc)(size_t size) { return allocate(16, size); }

void HH(free)(void *p) {
    if (!p) return;
    Header *h = header_of(p);
    uint64_t info = h->info;
    if (info & LARGE_BIT) {
        LargeMapping *m = h->start;
        size_t length = m->length;
        __atomic_sub_fetch(&large_bytes, length, __ATOMIC_RELAXED);
        __atomic_sub_fetch(&large_count, 1, __ATOMIC_RELAXED);
        unmap_direct(m, length, m->physical);
        return;
    }
    Region *r = &regions[REGION_OF(info)];
    sceLibcMspaceFree(r->mspace, h->start);
    __atomic_fetch_sub(&r->live, 1, __ATOMIC_RELEASE);
}

void *HH(calloc)(size_t count, size_t size) {
    if (size && count > SIZE_MAX / size) {
        errno = ENOMEM;
        return NULL;
    }
    void *p = HH(malloc)(count * size);
    if (p) memset(p, 0, count * size);
    return p;
}

void *HH(realloc)(void *p, size_t size) {
    if (!p) return HH(malloc)(size);
    if (size == 0) {
        HH(free)(p);
        return NULL;
    }
    Header *h = header_of(p);
    size_t old = (size_t)(h->info & SIZE_MASK);
    if (size <= old && size >= old / 2) {
        h->info = (h->info & ~SIZE_MASK) | (uint64_t)size;
        return p;
    }
    void *grown = HH(malloc)(size);
    if (!grown) return NULL;
    memcpy(grown, p, old < size ? old : size);
    HH(free)(p);
    return grown;
}

void *HH(__memalign)(size_t alignment, size_t size) {
    if (!alignment || (alignment & (alignment - 1))) {
        errno = EINVAL;
        return NULL;
    }
    return allocate(alignment, size);
}
void *HH(memalign)(size_t alignment, size_t size) { return HH(__memalign)(alignment, size); }
void *HH(aligned_alloc)(size_t alignment, size_t size) { return HH(__memalign)(alignment, size); }
int HH(posix_memalign)(void **out, size_t alignment, size_t size) {
    if (alignment < sizeof(void *) || (alignment & (alignment - 1))) return EINVAL;
    void *p = allocate(alignment, size);
    if (!p) return ENOMEM;
    *out = p;
    return 0;
}
void *HH(valloc)(size_t size) { return allocate(16 * 1024, size); }
size_t HH(malloc_usable_size)(void *p) { return p ? (size_t)(header_of(p)->info & SIZE_MASK) : 0; }

#if !defined(HOST_HEAP_SIMULATION)
// OpenOrbis' malloc.o (musl's start code calls malloc_init) defines these too: defining
// them here keeps it out of the link.
int malloc_init(void) { return 0; }
int malloc_finalize(void) { return 0; }
int __malloc_replaced;
#endif

// For the memory report (runtime/ps4/vm_orbis.c): direct memory held by the regions and the
// large blocks, bytes in use inside the regions (mspace statistics), peaks and counters.
void HH(p2_host_heap_info)(size_t *held, size_t *in_use, unsigned *regions_out, size_t *large, unsigned *large_blocks,
                           size_t *peak, unsigned *grown, unsigned *trims, unsigned *failed) {
    size_t used = 0;
    unsigned live_regions = 0;
    lock();   // regions are created and released only under it
    uint32_t count = __atomic_load_n(&region_count, __ATOMIC_ACQUIRE);
    for (uint32_t i = 0; i < count; ++i) {
        if (__atomic_load_n(&regions[i].live, __ATOMIC_ACQUIRE) < 0) continue;
        HostMallocStats stats;
        memset(&stats, 0, sizeof(stats));
        stats.size = sizeof(stats);
        stats.version = 1;
        if (!sceLibcMspaceMallocStatsFast(regions[i].mspace, &stats)) used += stats.current_in_use;
        ++live_regions;
    }
    unlock();
    *held = __atomic_load_n(&region_bytes, __ATOMIC_RELAXED);
    *in_use = used;
    *regions_out = live_regions;
    *large = __atomic_load_n(&large_bytes, __ATOMIC_RELAXED);
    *large_blocks = (unsigned)__atomic_load_n(&large_count, __ATOMIC_RELAXED);
    *peak = __atomic_load_n(&region_peak, __ATOMIC_RELAXED) + __atomic_load_n(&large_peak, __ATOMIC_RELAXED);
    *grown = __atomic_load_n(&grow_count, __ATOMIC_RELAXED);
    *trims = __atomic_load_n(&trim_count, __ATOMIC_RELAXED);
    *failed = __atomic_load_n(&failures, __ATOMIC_RELAXED);
}
