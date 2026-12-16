#include "rt.h"
#include "vm_host.h"
#include <errno.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

uint8_t rt_vm_permissions[(RT_VM_END - RT_VM_BEGIN) / 4096] __attribute__((aligned(64)));
// shared/writable/dev/ino/offset: shared file mappings, for rt_vm_sync_shared_view (PS4).
typedef struct Mapping {
    uint32_t address, size; int anonymous;
    int shared, writable; uint64_t dev, ino, offset;
    int aliases;   // PS4: extra views served by this mapping (see rt_mmap)
    int fd;        // descriptor of a shared file mapping, until the guest closes it
    struct Mapping *next;
} Mapping;
static Mapping *mappings;
static uint32_t align_up(uint32_t value, uint32_t alignment) { return (value + alignment - 1) & ~(alignment - 1); }
// sysconf à chaque projection coûtait un appel système ; la valeur ne change pas.
uint64_t rt_host_page_size(void) {
    static _Atomic uint64_t cached;
    uint64_t page = atomic_load_explicit(&cached, memory_order_relaxed);
#if defined(RT_PLATFORM_PS4) && RT_PLATFORM_PS4
    // fork PS4 : protections du noyau Orbis par pages de 16 Kio (runtime/ps4/vm_orbis.c)
    if (!page) { page = 16384; atomic_store_explicit(&cached, page, memory_order_relaxed); }
#else
    if (!page) { page = (uint64_t)sysconf(_SC_PAGESIZE); atomic_store_explicit(&cached, page, memory_order_relaxed); }
#endif
    return page;
}
static unsigned page_flags(int protection) {
    // On i386 a writable/executable page is also readable.
    return 8u | (unsigned)protection | (protection ? 1u : 0u);
}
static int update_host_permissions(uint32_t address, uint32_t size, int discard_empty) {
    uint64_t host_page = rt_host_page_size();
    uint64_t lo = address & ~(host_page - 1);
    uint64_t hi = ((uint64_t)address + size + host_page - 1) & ~(host_page - 1);
    for (uint64_t base = lo; base < hi; base += host_page) {
        unsigned protection = 0;
        for (uint64_t p = base; p < base + host_page; p += 4096)
            protection |= rt_vm_permissions[(p - RT_VM_BEGIN) >> 12] & 3;
        if (!protection && discard_empty) {
            int any_mapping = 0;
            for (uint64_t p = base; p < base + host_page; p += 4096)
                any_mapping |= rt_vm_permissions[(p - RT_VM_BEGIN) >> 12] & 8;
            if (!any_mapping) {
                if (rt_vm_discard(M + base, (size_t)host_page)) return -1;
                continue;
            }
        }
        if (rt_vm_protect(M + base, (size_t)host_page, (int)protection)) return -1;
    }
    return 0;
}
#if defined(RT_PLATFORM_PS4) && RT_PLATFORM_PS4
// Fork PS4: unmapped guest memory only went back to inaccessible zeroed pages: its
// direct memory stayed taken (texture lock copies, thread stacks, file mappings), part
// of the ~840 MiB the game held when it died "OUT OF MEMORY" (white loading screen
// frozen on the TV). Every 1 MiB block of [RT_VM_BEGIN, RT_VM_END) touched by the
// unmapped range that no mapping uses any more is given back (vm_orbis.c); the range
// only holds rt_mmap mappings (modules end below RT_VM_BEGIN, the heap is above).
#define GIVE_BACK_BLOCK 0x100000u
size_t rt_vm_decommit(void *address, size_t size);   // runtime/ps4/vm_orbis.c
static void give_back_unmapped(uint32_t address, uint32_t size) {
    uint64_t lo = address & ~(uint64_t)(GIVE_BACK_BLOCK - 1);
    uint64_t hi = ((uint64_t)address + size + GIVE_BACK_BLOCK - 1) & ~(uint64_t)(GIVE_BACK_BLOCK - 1);
    if (lo < RT_VM_BEGIN) lo = RT_VM_BEGIN;
    if (hi > RT_VM_END) hi = RT_VM_END;
    for (uint64_t block = lo; block + GIVE_BACK_BLOCK <= hi; block += GIVE_BACK_BLOCK) {
        int used = 0;
        for (uint64_t p = block; p < block + GIVE_BACK_BLOCK && !used; p += 4096)
            used = rt_vm_permissions[(p - RT_VM_BEGIN) >> 12] & 8;
        if (!used) rt_vm_decommit(M + block, GIVE_BACK_BLOCK);
    }
}
#endif
uint32_t rt_mmap(CPU *c, uint32_t hint, uint32_t length, int protection, uint32_t flags, int fd, uint64_t offset) {
    (void)c;
    uint32_t page = (uint32_t)rt_host_page_size();
    if (!length || length > RT_VM_END - RT_VM_BEGIN || protection & ~7 || offset % page || !(flags & 3)) { errno = EINVAL; return UINT32_MAX; }
    uint32_t size = align_up(length, page), address = RT_VM_BEGIN;
    int fixed = (flags & 0x10) != 0, no_replace = (flags & 0x100000) != 0;
#if defined(RT_PLATFORM_PS4) && RT_PLATFORM_PS4
    // Fork PS4: a file mapping is a copy there (vm_orbis.c reads the file in), so two
    // MAP_SHARED views of one file would not see each other's writes. libMiles loads its
    // .asi plugins (the MP3 decoder of the voices) by writing the image through one view of
    // /tmp/miles_image_XXXXXX and reading/running it through another, and never unmaps
    // them: the second view of the same file range is the first one, with both rights.
    struct stat alias_info;
    if (!fixed && !no_replace && fd >= 0 && (flags & 1) && !(flags & 0x20) && fstat(fd, &alias_info) == 0) {
        for (Mapping *m = mappings; m; m = m->next) {
            // Same open descriptor too: libMiles unlinks its temporary files, and once one is
            // closed its inode is free for the next one (01.28 served a new plugin's views with
            // an old plugin's memory after a change of speaker setup).
            if (!m->shared || m->fd != fd || m->dev != (uint64_t)alias_info.st_dev || m->ino != (uint64_t)alias_info.st_ino ||
                m->offset != offset || m->size < align_up(length, 4096)) continue;
            uint32_t span = align_up(length, 4096);
            for (uint32_t p = m->address; p < m->address + span; p += 4096)
                rt_vm_permissions[(p - RT_VM_BEGIN) >> 12] |= (uint8_t)page_flags(protection);
            if (update_host_permissions(m->address, span, 0)) return UINT32_MAX;
            m->writable |= (protection & 2) != 0;
            ++m->aliases;
            fprintf(stderr, "[vm] PS4: second shared view of a file served by the first, at %#x (%u bytes)\n",
                    m->address, span);
            return m->address;
        }
    }
#endif
    if (fixed || no_replace) {
        if (hint < RT_VM_BEGIN || hint % page || (uint64_t)hint + size > RT_VM_END) { errno = EINVAL; return UINT32_MAX; }
        address = hint;
        if (fixed && rt_munmap(address, size)) return UINT32_MAX;
    }
    Mapping **link = &mappings;
    while (*link) {
        Mapping *m = *link;
        if ((uint64_t)address + size <= m->address) break;
        if (address < (uint64_t)m->address + m->size) {
            if (fixed || no_replace) { errno = EEXIST; return UINT32_MAX; }
            address = align_up(m->address + m->size, page);
        }
        link = &m->next;
    }
    if ((uint64_t)address + size > RT_VM_END) { errno = ENOMEM; return UINT32_MAX; }
    Mapping *m = calloc(1, sizeof(*m));
    if (!m) { errno = ENOMEM; return UINT32_MAX; }
    if (flags & 0x20) { fd = -1; offset = 0; }
    int native_protection = (int)page_flags(protection) & 3;
    if (rt_vm_map(M + address, size, native_protection, flags & 1, fd, (off_t)offset)) { free(m); return UINT32_MAX; }
    m->address = address; m->size = align_up(length, 4096); m->anonymous = (flags & 0x20) != 0;
    struct stat file_info;
    if (fd >= 0 && (flags & 1) && fstat(fd, &file_info) == 0) {
        m->shared = 1; m->writable = (protection & 2) != 0; m->fd = fd;
        m->dev = (uint64_t)file_info.st_dev; m->ino = (uint64_t)file_info.st_ino; m->offset = offset;
    }
    m->next = *link; *link = m;
    memset(rt_vm_permissions + ((address - RT_VM_BEGIN) >> 12), (int)page_flags(protection), align_up(length, 4096) / 4096);
    return address;
}
int rt_munmap(uint32_t address, uint32_t length) {
    if (!length || address < RT_VM_BEGIN || address >= RT_VM_END || address % 4096 || length > RT_VM_END - address) { errno = EINVAL; return -1; }
    uint32_t size = align_up(length, 4096), end = address + size;
    if (end > RT_VM_END) { errno = EINVAL; return -1; }
    // PS4 : une vue partagée servie par une autre (rt_mmap) ne disparaît qu'avec la dernière.
    for (Mapping *m = mappings; m; m = m->next)
        if (m->aliases && m->address == address && size <= m->size) { --m->aliases; return 0; }
    // Une projection coupée en deux (au plus une : elles sont disjointes) a
    // besoin d'une nouvelle entrée : allouée avant de toucher aux droits, pour
    // qu'un échec laisse la table des droits et la liste cohérentes.
    Mapping *tail = NULL;
    for (Mapping *m = mappings; m && !tail; m = m->next)
        if (m->address < address && m->address + m->size > end) {
            tail = calloc(1, sizeof(*tail));
            if (!tail) { errno = ENOMEM; return -1; }
        }
    rt_pe_forget(address, size);   // greffon PE projeté ici : plus reconnu
    memset(rt_vm_permissions + ((address - RT_VM_BEGIN) >> 12), 0, size / 4096);
    if (update_host_permissions(address, size, 1)) { free(tail); return -1; }
#if defined(RT_PLATFORM_PS4) && RT_PLATFORM_PS4
    give_back_unmapped(address, size);
#endif
    Mapping **link = &mappings;
    while (*link) {
        Mapping *m = *link; uint32_t last = m->address + m->size;
        if (last <= address || m->address >= end) { link = &m->next; continue; }
        if (address <= m->address && end >= last) { *link = m->next; free(m); }
        else if (address <= m->address) { m->offset += end - m->address; m->address = end; m->size = last - end; link = &m->next; }
        else if (end >= last) { m->size = address - m->address; link = &m->next; }
        else {
            *tail = *m; tail->offset += end - m->address; tail->address = end; tail->size = last - end;
            m->size = address - m->address; m->next = tail; link = &tail->next;
            tail = NULL;
        }
    }
    free(tail);   // jamais utilisé si la liste a changé entre-temps (impossible sous la porte)
    return 0;
}
int rt_mprotect(uint32_t address, uint32_t length, int protection) {
    uint64_t end = (uint64_t)address + length;
    if (end > (UINT64_C(1) << 32) || address % 4096 || protection & ~7) { errno = EINVAL; return -1; }
    if (!length) return 0;
    if (address >= RT_VM_BEGIN && end <= RT_VM_END) {
        uint32_t size = align_up(length, 4096);
        for (uint32_t p = address; p < address + size; p += 4096)
            if (!(rt_vm_permissions[(p - RT_VM_BEGIN) >> 12] & 8)) { errno = ENOMEM; return -1; }
        memset(rt_vm_permissions + ((address - RT_VM_BEGIN) >> 12), (int)page_flags(protection), size / 4096);
        return update_host_permissions(address, size, 0);
    }
    size_t page = (size_t)rt_host_page_size();
    if (address % page) { errno = EINVAL; return -1; }
    return rt_vm_protect(M + address, length, (int)page_flags(protection) & 3);
}
int rt_madvise(uint32_t address, uint32_t length, int advice) {
    if ((uint64_t)address + length > RT_VM_END || address < RT_VM_BEGIN || address % 4096) { errno = EINVAL; return -1; }
    if (!length) return 0;
    if (advice == 4) {
        uint32_t size = align_up(length, 4096);
        for (uint32_t p = address; p < address + size; p += 4096)
            if (!(rt_vm_permissions[(p - RT_VM_BEGIN) >> 12] & 8)) { errno = ENOMEM; return -1; }
        for (Mapping *m = mappings; m; m = m->next)
            if (address < m->address + m->size && (uint64_t)address + size > m->address && !m->anonymous) {
                errno = ENOTSUP; return -1;
            }
        uint64_t host_page = rt_host_page_size();
        uint64_t lo = address & ~(host_page - 1), hi = ((uint64_t)address + size + host_page - 1) & ~(host_page - 1);
        if (rt_vm_protect(M + lo, (size_t)(hi - lo), PROT_READ | PROT_WRITE)) return -1;
        memset(M + address, 0, size);
        return update_host_permissions(address, size, 0);
    }
    int native;
    switch (advice) {
    case 0: native = MADV_NORMAL; break;
    case 1: native = MADV_RANDOM; break;
    case 2: native = MADV_SEQUENTIAL; break;
    case 3: native = MADV_WILLNEED; break;
    case 8: native = MADV_FREE; break;
    default: errno = EINVAL; return -1;
    }
    return rt_vm_advise(GPTR(address), length, native);
}
// Fork PS4: a file mapping is a copy there (runtime/ps4/vm_orbis.c reads the file in), so two
// MAP_SHARED views of one file are not aliases. libMiles loads its .asi plugins through such a
// pair (written through one view, run from the other, see pe.c): before the translated plugin
// is matched against the view about to run, that view gets the bytes of a writable view of
// the same file range. Elsewhere the views are real aliases and this does nothing.
void rt_vm_sync_shared_view(uint32_t address) {
#if defined(RT_PLATFORM_PS4) && RT_PLATFORM_PS4
    Mapping *target = NULL;
    for (Mapping *m = mappings; m && !target; m = m->next)
        if (m->shared && address - m->address < m->size) target = m;
    if (!target || target->writable) return;
    for (Mapping *m = mappings; m; m = m->next) {
        if (m == target || !m->shared || !m->writable || m->dev != target->dev || m->ino != target->ino) continue;
        uint64_t lo = target->offset > m->offset ? target->offset : m->offset;
        uint64_t hi_target = target->offset + target->size, hi_source = m->offset + m->size;
        uint64_t hi = hi_target < hi_source ? hi_target : hi_source;
        if (lo >= hi) continue;
        uint32_t to = target->address + (uint32_t)(lo - target->offset);
        uint32_t from = m->address + (uint32_t)(lo - m->offset);
        uint64_t host_page = rt_host_page_size();
        uint64_t page_lo = to & ~(host_page - 1), page_hi = ((uint64_t)to + (hi - lo) + host_page - 1) & ~(host_page - 1);
        // The view is read/execute only: open it for the copy, then put its rights back.
        if (rt_vm_protect(M + page_lo, (size_t)(page_hi - page_lo), PROT_READ | PROT_WRITE)) return;
        memcpy(M + to, M + from, (size_t)(hi - lo));
        update_host_permissions((uint32_t)page_lo, (uint32_t)(page_hi - page_lo), 0);
        fprintf(stderr, "[vm] PS4: shared view %#x synced from %#x (%llu bytes)\n", to, from,
                (unsigned long long)(hi - lo));
    }
#else
    (void)address;
#endif
}
// The guest closed `fd`: its file's identity (dev, ino) may now go to a new file, so the
// mappings made through it are no longer views of a file others can share (rt_mmap's PS4
// aliases and rt_vm_sync_shared_view compare that identity).
void rt_vm_file_closed(int fd) {
    for (Mapping *m = mappings; m; m = m->next)
        if (m->shared && m->fd == fd) m->shared = 0;
}
void rt_vm_destroy(void) {
    while (mappings) { Mapping *next = mappings->next; free(mappings); mappings = next; }
    memset(rt_vm_permissions, 0, sizeof(rt_vm_permissions));
}

// Diagnostic : octets invités actuellement projetés par rt_mmap.
uint32_t rt_vm_mapped_bytes(void) {
    uint64_t total = 0;
    for (Mapping *m = mappings; m; m = m->next) total += m->size;
    return total > UINT32_MAX ? UINT32_MAX : (uint32_t)total;
}

// Diagnostic de faute (gestionnaire de signal) : droits de la page invitée.
// Ne lit que le tableau des droits ; la liste des projections peut être en
// cours de modification par le thread fautif.
int rt_vm_describe(uint32_t address, char *out, size_t size) {
    if (address < RT_VM_BEGIN || address >= RT_VM_END) return snprintf(out, size, "  outside the mmap area\n");
    unsigned flags = rt_vm_permissions[(address - RT_VM_BEGIN) >> 12];
    return snprintf(out, size, "  page flags %#x (%s)\n", flags, flags & 8 ? "mapped" : "not mapped");
}
