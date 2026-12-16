// Host services behind runtime/compat/compat.h for non-Apple builds:
// Linux x86-64 (test host, constitution principle III) and PS4 (Orbis).
#include "compat.h"
#if !defined(__APPLE__)
#include <arpa/inet.h>
#include <ctype.h>
#include <limits.h>
#include <sys/stat.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// ---- main thread ------------------------------------------------------------
static pthread_t main_thread;
static int main_thread_known;
__attribute__((constructor)) static void record_main_thread(void) {
    main_thread = pthread_self();
    main_thread_known = 1;
}
int rt_host_is_main_thread(void) { return main_thread_known && pthread_equal(pthread_self(), main_thread); }

// ---- relative condition wait -------------------------------------------------
int rt_host_cond_timedwait_relative(pthread_cond_t *cond, pthread_mutex_t *mutex, const struct timespec *rel) {
    struct timespec now, deadline;
    clock_gettime(CLOCK_REALTIME, &now);
    deadline.tv_sec = now.tv_sec + rel->tv_sec;
    deadline.tv_nsec = now.tv_nsec + rel->tv_nsec;
    if (deadline.tv_nsec >= 1000000000L) { deadline.tv_sec += 1; deadline.tv_nsec -= 1000000000L; }
    return pthread_cond_timedwait(cond, mutex, &deadline);
}

// ---- randomness ----------------------------------------------------------------
#if RT_PLATFORM_PS4 || !defined(__GLIBC__) || (__GLIBC__ == 2 && __GLIBC_MINOR__ < 36)
#undef arc4random
#undef arc4random_buf
#undef arc4random_uniform
// xoshiro128** seeded from the clock and the address-space layout: the guest
// only uses it for stack canaries, temp names and GUIDs, not cryptography.
static uint32_t state[4];
static pthread_mutex_t random_lock = PTHREAD_MUTEX_INITIALIZER;
static uint32_t rotl(uint32_t x, int k) { return (x << k) | (x >> (32 - k)); }
static uint64_t splitmix(uint64_t *s) {
    uint64_t z = (*s += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
}
static uint32_t next_locked(void) {
    if (!(state[0] | state[1] | state[2] | state[3])) {
        uint64_t seed = clock_gettime_nsec_np(CLOCK_MONOTONIC) ^ (uint64_t)(uintptr_t)&seed ^
                        ((uint64_t)clock_gettime_nsec_np(CLOCK_REALTIME) << 17);
        uint64_t a = splitmix(&seed), b = splitmix(&seed);
        state[0] = (uint32_t)a; state[1] = (uint32_t)(a >> 32); state[2] = (uint32_t)b; state[3] = (uint32_t)(b >> 32) | 1;
    }
    uint32_t result = rotl(state[1] * 5, 7) * 9, t = state[1] << 9;
    state[2] ^= state[0]; state[3] ^= state[1]; state[1] ^= state[2]; state[0] ^= state[3];
    state[2] ^= t; state[3] = rotl(state[3], 11);
    return result;
}
uint32_t rt_host_arc4random(void) {
    pthread_mutex_lock(&random_lock);
    uint32_t v = next_locked();
    pthread_mutex_unlock(&random_lock);
    return v;
}
void rt_host_arc4random_buf(void *buffer, size_t size) {
    uint8_t *out = buffer;
    pthread_mutex_lock(&random_lock);
    while (size) {
        uint32_t v = next_locked();
        size_t n = size < 4 ? size : 4;
        memcpy(out, &v, n); out += n; size -= n;
    }
    pthread_mutex_unlock(&random_lock);
}
uint32_t rt_host_arc4random_uniform(uint32_t bound) {
    if (bound < 2) return 0;
    uint32_t minimum = -bound % bound, v;   // rejection sampling: no modulo bias
    do v = rt_host_arc4random(); while (v < minimum);
    return v % bound;
}
#endif

// ---- memory figures --------------------------------------------------------------
#if RT_PLATFORM_PS4
// A PS4 game application gets about 4.5 GiB of direct memory (research.md R3);
// the guest only reads these for /proc/meminfo-style heuristics.
#define PS4_APP_MEMORY (UINT64_C(4608) << 20)
static uint64_t total_bytes(void) { return PS4_APP_MEMORY; }
uint64_t rt_host_free_bytes(void) { return PS4_APP_MEMORY / 2; }
uint64_t rt_host_resident_bytes(void) { return 0; }
#else
static uint64_t meminfo_kb(const char *key) {
    FILE *f = fopen("/proc/meminfo", "r");
    if (!f) return 0;
    char line[256];
    uint64_t value = 0;
    size_t length = strlen(key);
    while (fgets(line, sizeof(line), f))
        if (!strncmp(line, key, length) && line[length] == ':') { value = strtoull(line + length + 1, NULL, 10); break; }
    fclose(f);
    return value;
}
static uint64_t total_bytes(void) { return meminfo_kb("MemTotal") * 1024; }
uint64_t rt_host_free_bytes(void) { return meminfo_kb("MemAvailable") * 1024; }
uint64_t rt_host_resident_bytes(void) {
    FILE *f = fopen("/proc/self/statm", "r");
    unsigned long long size = 0, resident = 0;
    if (f) { if (fscanf(f, "%llu %llu", &size, &resident) != 2) resident = 0; fclose(f); }
    return (uint64_t)resident * (uint64_t)sysconf(_SC_PAGESIZE);
}
#endif

// ---- sysctlbyname subset ----------------------------------------------------------
static int answer(void *old, size_t *oldlen, const void *value, size_t size) {
    if (!oldlen) { errno = EINVAL; return -1; }
    if (!old) { *oldlen = size; return 0; }
    if (*oldlen < size) {
        // Darwin callers pass int-sized buffers for some hw.* integers.
        if (size == 8 && *oldlen == 4) { uint64_t v; memcpy(&v, value, 8); uint32_t v32 = (uint32_t)v; memcpy(old, &v32, 4); return 0; }
        errno = ENOMEM; return -1;
    }
    memcpy(old, value, size);
    *oldlen = size;
    return 0;
}
int rt_host_sysctlbyname(const char *name, void *old, size_t *oldlen, const void *newp, size_t newlen) {
    (void)newp;
    if (newlen) { errno = EPERM; return -1; }
    if (!strcmp(name, "hw.memsize")) { uint64_t v = total_bytes(); return answer(old, oldlen, &v, sizeof(v)); }
    if (!strcmp(name, "hw.logicalcpu") || !strcmp(name, "hw.ncpu") || !strcmp(name, "hw.activecpu")) {
#if RT_PLATFORM_PS4
        int v = 6;   // cores available to a game application (2 of 8 are reserved by the system)
#else
        int v = (int)sysconf(_SC_NPROCESSORS_ONLN);
        if (v < 1) v = 1;
#endif
        return answer(old, oldlen, &v, sizeof(v));
    }
    if (!strcmp(name, "hw.l2cachesize") || !strcmp(name, "hw.perflevel0.l2cachesize")) {
        uint64_t v = UINT64_C(2) << 20;   // Jaguar: 2 MiB per 4-core module
        return answer(old, oldlen, &v, sizeof(v));
    }
    if (!strcmp(name, "vm.swapusage")) {
        struct { unsigned long long total, avail, used; unsigned int pagesize; int encrypted; } v = {0, 0, 0, 4096, 0};
        return answer(old, oldlen, &v, sizeof(v));
    }
    errno = ENOENT;
    return -1;
}

// ---- executable path ------------------------------------------------------------------
int rt_host_executable_path(char *buffer, uint32_t *size) {
#if RT_PLATFORM_PS4
    const char *path = "/app0/eboot.bin";
    size_t length = strlen(path);
#else
    char path[4096];
    ssize_t n = readlink("/proc/self/exe", path, sizeof(path) - 1);
    if (n < 0) return -1;
    path[n] = 0;
    size_t length = (size_t)n;
#endif
    if (length + 1 > *size) { *size = (uint32_t)(length + 1); return -1; }
    memcpy(buffer, path, length + 1);
    return 0;
}

// ---- readability probe (diagnostics only) -------------------------------------------------
int rt_host_readable(const void *p) {
#if RT_PLATFORM_PS4
    (void)p;
    return 1;   // no cheap probe on Orbis; diagnostics then print the bytes they can
#else
    // write() of one byte from `p` to a pipe fails with EFAULT when unmapped or unreadable.
    int fds[2];
    if (pipe(fds)) return 0;
    int ok = write(fds[1], p, 1) == 1;
    close(fds[0]); close(fds[1]);
    return ok;
#endif
}

// ---- case sensitivity of a directory's volume ------------------------------------------------
// Stand-in for pathconf(_PC_CASE_SENSITIVE) == 0 (macOS only): the same path
// with its letters' case swapped names the same inode. WSL's drvfs (Windows
// disks under /mnt) is insensitive; ext4 and the PS4's /data are not.
int rt_host_path_case_insensitive(const char *path) {
    char swapped[PATH_MAX];
    size_t length = strlen(path);
    if (length >= sizeof(swapped)) return 0;
    int changed = 0;
    for (size_t i = 0; i <= length; ++i) {
        unsigned char ch = (unsigned char)path[i];
        swapped[i] = (char)(isupper(ch) ? tolower(ch) : islower(ch) ? toupper(ch) : ch);
        changed |= swapped[i] != path[i];
    }
    struct stat a, b;
    if (!changed || stat(path, &a) || stat(swapped, &b)) return 0;
    return a.st_dev == b.st_dev && a.st_ino == b.st_ino;
}

// ---- realpath for the console (compat.h maps realpath here on the PS4) -----------------------
// Lexical: makes the path absolute (getcwd), drops "." and empty components,
// resolves ".." against the components before it, then checks the result
// exists, as realpath does. Symbolic links are not followed (none in /data or
// /app0). Built on every host so the Linux tests exercise it.
char *rt_host_realpath(const char *path, char *resolved) {
    char joined[PATH_MAX * 2], out[PATH_MAX];
    if (!path || !*path) { errno = path ? ENOENT : EINVAL; return NULL; }
    if (path[0] == '/') {
        if (snprintf(joined, sizeof(joined), "%s", path) >= (int)sizeof(joined)) { errno = ENAMETOOLONG; return NULL; }
    } else {
        char cwd[PATH_MAX];
        if (!getcwd(cwd, sizeof(cwd))) return NULL;
        if (snprintf(joined, sizeof(joined), "%s/%s", cwd, path) >= (int)sizeof(joined)) { errno = ENAMETOOLONG; return NULL; }
    }
    size_t length = 0;
    out[0] = 0;
    for (char *save = NULL, *part = strtok_r(joined, "/", &save); part; part = strtok_r(NULL, "/", &save)) {
        if (!strcmp(part, ".")) continue;
        if (!strcmp(part, "..")) {
            while (length && out[length - 1] != '/') --length;
            if (length) --length;   // the slash before the dropped component
            out[length] = 0;
            continue;
        }
        size_t add = strlen(part);
        if (length + 1 + add >= sizeof(out)) { errno = ENAMETOOLONG; return NULL; }
        out[length++] = '/';
        memcpy(out + length, part, add + 1);
        length += add;
    }
    if (!length) { out[0] = '/'; out[1] = 0; }
    struct stat st;
    if (stat(out, &st)) return NULL;   // errno from stat, as realpath
    if (!resolved) return strdup(out);
    memcpy(resolved, out, strlen(out) + 1);
    return resolved;
}

#if defined(RT_PLATFORM_PS4) && RT_PLATFORM_PS4
// ---- working directory on the console (compat.h maps getcwd/chdir here) ----------------------
// OpenOrbis' getcwd fails on the console; chdir works. The directory is kept
// here, absolute and normalised, starting from the app's root.
#undef getcwd
#undef chdir
static char host_cwd[PATH_MAX] = "/app0";
char *rt_host_getcwd(char *buffer, size_t size) {
    size_t length = strlen(host_cwd);
    if (!buffer) {
        if (!size) size = length + 1;
        if (size <= length) { errno = ERANGE; return NULL; }
        buffer = malloc(size);
        if (!buffer) return NULL;
    } else if (size <= length) { errno = size ? ERANGE : EINVAL; return NULL; }
    memcpy(buffer, host_cwd, length + 1);
    return buffer;
}
#undef getaddrinfo
int rt_host_getaddrinfo(const char *node, const char *service, const struct addrinfo *hints, struct addrinfo **result) {
    if (node) {
        unsigned char address[16];
        if (inet_pton(AF_INET, node, address) != 1 && inet_pton(AF_INET6, node, address) != 1)
            return EAI_NONAME;   // a host name: no resolver on the console
    }
    struct addrinfo numeric = hints ? *hints : (struct addrinfo){0};
    numeric.ai_flags |= AI_NUMERICHOST;
    return getaddrinfo(node, service, &numeric, result);
}

int rt_host_chdir(const char *path) {
    char resolved[PATH_MAX];
    if (!rt_host_realpath(path, resolved)) return -1;   // relative paths: against host_cwd
    if (chdir(resolved)) return -1;
    memcpy(host_cwd, resolved, strlen(resolved) + 1);
    return 0;
}
#endif

#endif   // !__APPLE__
