// Host primitives behind the guest address space (rt.c, vm.c). PS4 fork:
// macOS and Linux keep mmap/mprotect exactly as before; on the PS4 the space
// is a reserved virtual range backed by direct memory (runtime/ps4/vm_orbis.c,
// research.md R3), since anonymous mmap there draws on the small flexible
// memory budget.
#ifndef RT_VM_HOST_H
#define RT_VM_HOST_H
#include <stddef.h>
#include <sys/mman.h>
#include <sys/types.h>

#if defined(RT_PLATFORM_PS4) && RT_PLATFORM_PS4
void *rt_vm_reserve(size_t size);                       // NULL on failure, inaccessible
int rt_vm_release(void *p, size_t size);
int rt_vm_protect(void *p, size_t size, int protection); // PROT_READ/PROT_WRITE (host pages)
int rt_vm_discard(void *p, size_t size);                 // back to inaccessible
// Fixed mapping at p: fd < 0 is fresh zeroed memory, else a private copy of
// the file range (no shared file mappings on the console).
int rt_vm_map(void *p, size_t size, int protection, int shared, int fd, off_t offset);
int rt_vm_advise(void *p, size_t size, int advice);
#else
static inline void *rt_vm_reserve(size_t size) {
    void *p = mmap(NULL, size, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0);
    return p == MAP_FAILED ? NULL : p;
}
static inline int rt_vm_release(void *p, size_t size) { return munmap(p, size); }
static inline int rt_vm_protect(void *p, size_t size, int protection) { return mprotect(p, size, protection); }
static inline int rt_vm_discard(void *p, size_t size) {
    return mmap(p, size, PROT_NONE, MAP_FIXED | MAP_PRIVATE | MAP_ANON, -1, 0) == MAP_FAILED ? -1 : 0;
}
static inline int rt_vm_map(void *p, size_t size, int protection, int shared, int fd, off_t offset) {
    int flags = MAP_FIXED | (shared ? MAP_SHARED : MAP_PRIVATE) | (fd < 0 ? MAP_ANON : 0);
    return mmap(p, size, protection, flags, fd < 0 ? -1 : fd, fd < 0 ? 0 : offset) == MAP_FAILED ? -1 : 0;
}
static inline int rt_vm_advise(void *p, size_t size, int advice) { return madvise(p, size, advice); }
#endif

#endif
