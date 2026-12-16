// Host heap of the PS4 eboot (runtime/ps4/host_heap.c) against a simulated libkernel and
// Sony mspace: it grows region by region with what is used (not a fixed 2 GiB), large blocks
// get their own mapping and give it back when freed, trim releases empty regions (never the
// first), alignment / realloc / usable size behave, running out fails with ENOMEM and works
// again after a trim, and many threads allocating, freeing and trimming at once keep every
// block intact and the accounts balanced.
//
// Part of abi-smoke (RT_CHECK). Standalone, e.g. with sanitizers:
//   cc -DHOST_HEAP_STANDALONE -O1 -g -fsanitize=address,undefined tests/checks_ps4_host_heap.c -lpthread
#define HOST_HEAP_SIMULATION 1
#include "../runtime/ps4/host_heap.c"
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>

#if defined(HOST_HEAP_STANDALONE)
typedef void (*hh_check_fn)(void);
static hh_check_fn hh_checks[16];
static const char *hh_names[16];
static int hh_count;
#define RT_CHECK(fn)                                                                                     \
    static void fn(void);                                                                                \
    __attribute__((constructor)) static void hh_register_##fn(void) { hh_names[hh_count] = #fn; hh_checks[hh_count++] = fn; } \
    static void fn(void)
#else
#include "checks.h"
#endif

// ---- simulated libkernel: a direct memory budget, lazily backed mappings ----
static pthread_mutex_t sim_lock = PTHREAD_MUTEX_INITIALIZER;
static size_t sim_limit = (size_t)4608 << 20, sim_used;
static int64_t sim_next;
size_t sceKernelGetDirectMemorySize(void) { return (size_t)4608 << 20; }
int sceKernelAllocateDirectMemory(int64_t start, int64_t end, size_t length, size_t alignment, int type, int64_t *out) {
    (void)start; (void)end; (void)alignment; (void)type;
    pthread_mutex_lock(&sim_lock);
    int r = -1;
    if (sim_used + length <= sim_limit) {
        sim_used += length;
        *out = sim_next;
        sim_next += (int64_t)length;
        r = 0;
    }
    pthread_mutex_unlock(&sim_lock);
    return r;
}
int sceKernelReleaseDirectMemory(int64_t start, size_t length) {
    (void)start;
    pthread_mutex_lock(&sim_lock);
    assert(sim_used >= length);
    sim_used -= length;
    pthread_mutex_unlock(&sim_lock);
    return 0;
}
int sceKernelMapDirectMemory(void **address, size_t length, int protection, int flags, int64_t start, size_t alignment) {
    (void)protection; (void)flags; (void)start;
    assert(*address == NULL && length % alignment == 0);
    // Over-map and trim so the mapping is aligned as the kernel's would be.
    uint8_t *p = mmap(NULL, length + alignment, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);
    if (p == MAP_FAILED) return -1;
    uintptr_t aligned = ((uintptr_t)p + alignment - 1) & ~(uintptr_t)(alignment - 1);
    if (aligned > (uintptr_t)p) munmap(p, aligned - (uintptr_t)p);
    munmap((void *)(aligned + length), (uintptr_t)p + alignment - aligned);
    *address = (void *)aligned;
    return 0;
}
int sceKernelMunmap(void *address, size_t length) { return munmap(address, length); }

// ---- simulated mspace: first-fit list inside the region, with a lock ----
typedef struct SimBlock { size_t offset, size; struct SimBlock *next; } SimBlock;
typedef struct {
    pthread_mutex_t lock;
    uint8_t *base;
    size_t capacity, in_use;
    SimBlock *blocks;   // allocated blocks, sorted by offset
} SimMspace;
static int sim_mspaces;
SceLibcMspace sceLibcMspaceCreate(const char *name, void *base, size_t capacity, unsigned int flags) {
    (void)name; (void)flags;
    SimMspace *m = calloc(1, sizeof(*m));
    pthread_mutex_init(&m->lock, NULL);
    m->base = base;
    m->capacity = capacity - 4096;   // its own bookkeeping
    __atomic_add_fetch(&sim_mspaces, 1, __ATOMIC_RELAXED);
    return m;
}
int sceLibcMspaceDestroy(SceLibcMspace msp) {
    SimMspace *m = msp;
    assert(!m->blocks && !m->in_use);   // trim must only release empty regions
    pthread_mutex_destroy(&m->lock);
    free(m);
    __atomic_sub_fetch(&sim_mspaces, 1, __ATOMIC_RELAXED);
    return 0;
}
void *sceLibcMspaceMalloc(SceLibcMspace msp, size_t size) {
    SimMspace *m = msp;
    size = (size + 15) & ~(size_t)15;
    pthread_mutex_lock(&m->lock);
    size_t at = 0;
    SimBlock **link = &m->blocks;
    while (*link && (*link)->offset < at + size) {
        at = (*link)->offset + (*link)->size;
        link = &(*link)->next;
    }
    void *p = NULL;
    if (at + size <= m->capacity) {
        SimBlock *b = malloc(sizeof(*b));
        b->offset = at;
        b->size = size;
        b->next = *link;
        *link = b;
        m->in_use += size;
        p = m->base + at;
    }
    pthread_mutex_unlock(&m->lock);
    return p;
}
int sceLibcMspaceFree(SceLibcMspace msp, void *ptr) {
    SimMspace *m = msp;
    pthread_mutex_lock(&m->lock);
    size_t offset = (size_t)((uint8_t *)ptr - m->base);
    SimBlock **link = &m->blocks;
    while (*link && (*link)->offset != offset) link = &(*link)->next;
    assert(*link);   // freeing something this mspace never gave out
    SimBlock *b = *link;
    *link = b->next;
    m->in_use -= b->size;
    free(b);
    pthread_mutex_unlock(&m->lock);
    return 0;
}
int sceLibcMspaceMallocStatsFast(SceLibcMspace msp, HostMallocStats *stats) {
    SimMspace *m = msp;
    assert(stats->size == sizeof(*stats) && stats->version == 1);
    pthread_mutex_lock(&m->lock);
    stats->current_in_use = m->in_use;
    pthread_mutex_unlock(&m->lock);
    return 0;
}

typedef struct {
    size_t held, in_use, large, peak;
    unsigned regions, large_blocks, grown, trims, failed;
} Info;
static Info info(void) {
    Info i;
    hhsim_p2_host_heap_info(&i.held, &i.in_use, &i.regions, &i.large, &i.large_blocks, &i.peak, &i.grown, &i.trims,
                            &i.failed);
    return i;
}
static void accounts_balance(void) {
    Info i = info();
    pthread_mutex_lock(&sim_lock);
    size_t used = sim_used;
    pthread_mutex_unlock(&sim_lock);
    assert(used == i.held + i.large);
    assert(__atomic_load_n(&sim_mspaces, __ATOMIC_RELAXED) == (int)i.regions);
}

RT_CHECK(ps4_host_heap_grows_with_use) {
    void *p = hhsim_malloc(100);
    assert(p && ((uintptr_t)p & 15) == 0 && hhsim_malloc_usable_size(p) == 100);
    Info i = info();
    assert(i.regions == 1 && i.held == FIRST_REGION && i.large == 0);   // not 2 GiB up front
    // 300 MiB in 1 MiB blocks: the first region, then 64 MiB ones.
    enum { N = 300 };
    void *blocks[N];
    for (int k = 0; k < N; ++k) {
        blocks[k] = hhsim_malloc(MB - 64);
        assert(blocks[k]);
        memset(blocks[k], k, MB - 64);
    }
    i = info();
    assert(i.regions >= 4 && i.held >= 300 * MB && i.held <= 300 * MB + FIRST_REGION + GROW_REGION);
    assert(i.in_use >= 300 * (MB - 64));
    accounts_balance();
    for (int k = 0; k < N; ++k) {
        assert(((uint8_t *)blocks[k])[MB - 65] == (uint8_t)k);
        hhsim_free(blocks[k]);
    }
    size_t freed = hhsim_p2_host_heap_trim();
    i = info();
    assert(freed > 0 && i.regions == 1 && i.held == FIRST_REGION);   // the first region stays
    accounts_balance();
    hhsim_free(p);
    assert(hhsim_p2_host_heap_trim() == 0);
}

RT_CHECK(ps4_host_heap_large_blocks_own_mapping) {
    Info before = info();
    uint8_t *p = hhsim_malloc(20 * MB);
    assert(p && ((uintptr_t)p & 15) == 0);
    memset(p, 0x5a, 20 * MB);
    Info i = info();
    assert(i.large_blocks == before.large_blocks + 1 && i.large >= 20 * MB && i.large <= 22 * MB);
    assert(i.held == before.held);
    accounts_balance();
    uint8_t *q = hhsim_realloc(p, 30 * MB);
    assert(q && q[20 * MB - 1] == 0x5a && q[0] == 0x5a);
    hhsim_free(q);
    i = info();
    assert(i.large_blocks == before.large_blocks && i.large == before.large);
    accounts_balance();
    void *aligned = hhsim_memalign(4 * MB, 9 * MB);   // large and aligned
    assert(aligned && ((uintptr_t)aligned & (4 * MB - 1)) == 0);
    memset(aligned, 1, 9 * MB);
    hhsim_free(aligned);
    accounts_balance();
}

RT_CHECK(ps4_host_heap_alignment_realloc_calloc) {
    for (size_t alignment = 16; alignment <= 65536; alignment *= 2) {
        void *p = NULL;
        assert(hhsim_posix_memalign(&p, alignment, 1000) == 0 && p && ((uintptr_t)p & (alignment - 1)) == 0);
        memset(p, 7, 1000);
        hhsim_free(p);
    }
    void *bad = NULL;
    assert(hhsim_posix_memalign(&bad, 24, 10) == EINVAL);
    assert(!hhsim_memalign(48, 10) && errno == EINVAL);
    uint8_t *c = hhsim_calloc(1000, 1000);
    for (int k = 0; k < 1000 * 1000; k += 997) assert(c[k] == 0);
    uint8_t *r = hhsim_realloc(c, 600 * 1000);   // shrinks in place (more than half)
    assert(r == c && hhsim_malloc_usable_size(r) == 600 * 1000);
    r = hhsim_realloc(r, 10);                     // copies
    assert(r && hhsim_malloc_usable_size(r) == 10 && r[9] == 0);
    assert(!hhsim_realloc(r, 0));
    assert(!hhsim_calloc(SIZE_MAX / 2, 4) && errno == ENOMEM);
    void *zero = hhsim_malloc(0);
    assert(zero);
    hhsim_free(zero);
    hhsim_free(NULL);
    accounts_balance();
}

RT_CHECK(ps4_host_heap_out_of_memory_then_trim) {
    Info start = info();
    pthread_mutex_lock(&sim_lock);
    size_t saved = sim_limit;
    sim_limit = sim_used + 200 * MB;   // room for three 64 MiB regions
    pthread_mutex_unlock(&sim_lock);
    void *blocks[400];
    int n = 0;
    while (n < 400 && (blocks[n] = hhsim_malloc(MB))) ++n;
    assert(n > 100 && n < 400 && errno == ENOMEM);
    assert(!hhsim_malloc(10 * MB));   // no room for a large block either
    Info full = info();
    assert(full.failed > start.failed);
    for (int k = 0; k < n; ++k) hhsim_free(blocks[k]);
    // A large block needs memory the empty regions hold: malloc trims them itself.
    void *big = hhsim_malloc(150 * MB);
    assert(big);
    Info i = info();
    assert(i.trims > full.trims && i.held < full.held);
    hhsim_free(big);
    accounts_balance();
    pthread_mutex_lock(&sim_lock);
    sim_limit = saved;
    pthread_mutex_unlock(&sim_lock);
}

// ---- many threads: malloc / free / realloc / memalign / trim at once ----
#define THREADS 8
#define SLOTS 256
static int stop_trimming;
static void *trimmer(void *unused) {
    (void)unused;
    while (!__atomic_load_n(&stop_trimming, __ATOMIC_RELAXED)) {
        hhsim_p2_host_heap_trim();
        Info i = info();
        (void)i;
        sched_yield();
    }
    return NULL;
}
static void *worker(void *seed_pointer) {
    unsigned seed = (unsigned)(uintptr_t)seed_pointer, thread_tag = seed;
    uint8_t *slot[SLOTS] = {0};
    size_t size[SLOTS] = {0};
    for (int round = 0; round < 40000; ++round) {
        int k = rand_r(&seed) % SLOTS;
        uint8_t tag = (uint8_t)(k * 31 + thread_tag);
        if (slot[k]) {
            for (size_t b = 0; b < size[k]; b += 509) assert(slot[k][b] == tag);
            assert(slot[k][size[k] - 1] == tag);
            if (rand_r(&seed) % 4 == 0) {
                size_t grown = 1 + rand_r(&seed) % 70000;
                uint8_t *q = hhsim_realloc(slot[k], grown);
                assert(q);
                for (size_t b = 0; b < (grown < size[k] ? grown : size[k]); b += 509) assert(q[b] == tag);
                memset(q, tag, grown);
                slot[k] = q;
                size[k] = grown;
                continue;
            }
            hhsim_free(slot[k]);
            slot[k] = NULL;
            continue;
        }
        int kind = rand_r(&seed) % 100;
        size_t n = kind < 2 ? (8 + rand_r(&seed) % 8) * MB : kind < 10 ? 1 + rand_r(&seed) % (2 * MB)
                                                                       : 1 + rand_r(&seed) % 4096;
        uint8_t *p = kind == 50 ? hhsim_memalign(4096, n) : hhsim_malloc(n);
        assert(p);
        if (kind == 50) assert(((uintptr_t)p & 4095) == 0);
        memset(p, tag, n);
        slot[k] = p;
        size[k] = n;
    }
    for (int k = 0; k < SLOTS; ++k) hhsim_free(slot[k]);
    return NULL;
}
RT_CHECK(ps4_host_heap_threads_and_trim) {
    pthread_t threads[THREADS], trim_thread;
    __atomic_store_n(&stop_trimming, 0, __ATOMIC_RELAXED);
    assert(!pthread_create(&trim_thread, NULL, trimmer, NULL));
    for (int t = 0; t < THREADS; ++t) assert(!pthread_create(&threads[t], NULL, worker, (void *)(uintptr_t)(t * 7919 + 1)));
    for (int t = 0; t < THREADS; ++t) pthread_join(threads[t], NULL);
    __atomic_store_n(&stop_trimming, 1, __ATOMIC_RELAXED);
    pthread_join(trim_thread, NULL);
    hhsim_p2_host_heap_trim();
    Info i = info();
    assert(i.large_blocks == 0 && i.large == 0 && i.regions == 1 && i.in_use == 0);
    for (uint32_t r = 0; r < region_count; ++r) {
        int64_t live = __atomic_load_n(&regions[r].live, __ATOMIC_RELAXED);
        assert(live == 0 || live == TOMB);   // no block and no allocation left behind
    }
    accounts_balance();
    printf("host heap: %u regions grown, %u trims, peak %zu MiB\n", i.grown, i.trims, i.peak >> 20);
}

#if defined(HOST_HEAP_STANDALONE)
int main(void) {
    for (int k = 0; k < hh_count; ++k) {
        hh_checks[k]();
        printf("PASS %s\n", hh_names[k]);
    }
    return 0;
}
#endif
