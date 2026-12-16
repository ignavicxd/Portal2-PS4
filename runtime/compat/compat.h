// Darwin compatibility for non-Apple hosts (Linux x86-64 test host, PS4/Orbis).
//
// The upstream runtime is written against macOS/iOS. Rather than fork every
// file, non-Apple builds force-include this header (-include
// runtime/compat/compat.h) and put runtime/compat/include first on the include
// path, where small stand-ins for <TargetConditionals.h>, <mach/mach_time.h>,
// <os/lock.h>, <mach-o/dyld.h> and <xlocale.h> live. Spots whose semantics
// really differ (Mach VM queries, /proc emulation) use `#if defined(__APPLE__)`
// guards in the upstream file and call the rt_host_* functions below.
// See specs/001-portal2-ps4-port/plan.md (constitution principle II).
#pragma once
#if !defined(__APPLE__)

#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1
#endif
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

// GNU C modes predefine `linux` as 1 on Linux; the runtime uses it as an
// identifier (rt_paths_init(..., const char *linux, ...)).
#undef linux

// ---- platform identification ------------------------------------------------
#if defined(__ORBIS__) || defined(__PS4__)
#define RT_PLATFORM_PS4 1
#else
#define RT_PLATFORM_PS4 0
#endif
#define RT_PLATFORM_LINUX (!RT_PLATFORM_PS4)
// OpenOrbis' C library is musl: Linux-style headers (no sa_len, Linux statfs,
// statvfs) over the FreeBSD kernel. Upstream files test this, not __linux__.
#if defined(__linux__) || RT_PLATFORM_PS4
#define RT_LINUX_LIBC 1
#else
#define RT_LINUX_LIBC 0
#endif

#if RT_PLATFORM_PS4
// musl maps the LFS64 names to the plain ones with macros under _GNU_SOURCE;
// runtime/libc.c has a struct member named dirent64.
#include <dirent.h>
#undef dirent64
// FreeBSD's struct dirent (OpenOrbis): the inode is d_fileno (musl's reverse
// alias d_fileno -> d_ino would make the two macros cancel out).
#undef d_fileno
#define d_ino d_fileno
// No terminal on the console; FreeBSD's _IOR('t', 104, struct winsize), the
// ioctl simply fails.
#ifndef TIOCGWINSZ
#define TIOCGWINSZ 0x40087468
#endif
// OpenOrbis' realpath fails with ENOSYS on the console (the game's first run:
// "game paths: Function not implemented"). runtime/compat/host.c has a
// lexical one: /data has no symbolic links.
#include <stdlib.h>
char *rt_host_realpath(const char *path, char *resolved);
#define realpath rt_host_realpath
// libkernel's _exit draws SIGSYS from the console (a crash report on every
// exit): runtime/ps4/main_ps4.c leaves through the system service instead.
#include <unistd.h>
_Noreturn void rt_ps4_quit(int status);
#define _exit rt_ps4_quit
// Neither does getcwd work there (the game's launcher.so: "V_MakeAbsolutePath:
// _getcwd failed"): runtime/compat/host.c keeps the working directory itself.
char *rt_host_getcwd(char *buffer, size_t size);
int rt_host_chdir(const char *path);
#define getcwd rt_host_getcwd
#define chdir rt_host_chdir
// No DNS on the console: sceNetGetDnsInfo, which musl's resolver calls, is not
// resolved for this eboot (PRX_NOT_RESOLVED_FUNCTION when the game looked up a
// host name). Only numeric addresses are resolved (runtime/compat/host.c).
#include <netdb.h>
int rt_host_getaddrinfo(const char *node, const char *service, const struct addrinfo *hints, struct addrinfo **result);
#define getaddrinfo rt_host_getaddrinfo
// musl has no *_l numeric conversions: the runtime only passes the C locale.
#include <stdlib.h>
#define strtoll_l(s, e, b, l) ((void)(l), strtoll((s), (e), (b)))
#define strtoull_l(s, e, b, l) ((void)(l), strtoull((s), (e), (b)))
#define strtol_l(s, e, b, l) ((void)(l), strtol((s), (e), (b)))
#define strtoul_l(s, e, b, l) ((void)(l), strtoul((s), (e), (b)))
#define strtod_l(s, e, l) ((void)(l), strtod((s), (e)))
#define strtof_l(s, e, l) ((void)(l), strtof((s), (e)))
#define strtold_l(s, e, l) ((void)(l), strtold((s), (e)))
#endif

// ---- clocks ---------------------------------------------------------------
#ifndef CLOCK_UPTIME_RAW
#define CLOCK_UPTIME_RAW CLOCK_MONOTONIC
#endif
#ifndef CLOCK_MONOTONIC_RAW
#define CLOCK_MONOTONIC_RAW CLOCK_MONOTONIC
#endif
static inline uint64_t clock_gettime_nsec_np(clockid_t clock) {
    struct timespec ts;
    if (clock_gettime(clock, &ts)) return 0;
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

// ---- threads --------------------------------------------------------------
typedef enum { QOS_CLASS_USER_INTERACTIVE = 0x21, QOS_CLASS_USER_INITIATED = 0x19,
               QOS_CLASS_DEFAULT = 0x15, QOS_CLASS_UTILITY = 0x11,
               QOS_CLASS_BACKGROUND = 0x09 } qos_class_t;
static inline int pthread_set_qos_class_self_np(qos_class_t q, int p) { (void)q; (void)p; return 0; }
static inline int pthread_attr_set_qos_class_np(pthread_attr_t *a, qos_class_t q, int p) {
    (void)a; (void)q; (void)p; return 0;
}
// 1 on the thread that called main() (recorded by rt_host_init, or lazily).
int rt_host_is_main_thread(void);
#define pthread_main_np() rt_host_is_main_thread()
// Relative timed wait (macOS extension) built on the absolute CLOCK_REALTIME wait.
int rt_host_cond_timedwait_relative(pthread_cond_t *cond, pthread_mutex_t *mutex, const struct timespec *rel);
#define pthread_cond_timedwait_relative_np rt_host_cond_timedwait_relative

// ---- Darwin-only errno values. libc.c maps host errno -> Linux errno with a
// table; values here never come from the host, they only fill table slots.
#include <errno.h>
#ifndef ENOATTR
#define ENOATTR ENODATA
#endif
#define RT_DARWIN_ONLY_ERRNO(n) (0x7000 + (n))
// System V STREAMS values absent from FreeBSD's errno (OpenOrbis).
#ifndef ENODATA
#define ENODATA RT_DARWIN_ONLY_ERRNO(40)
#endif
#ifndef ENOSR
#define ENOSR RT_DARWIN_ONLY_ERRNO(41)
#endif
#ifndef ENOSTR
#define ENOSTR RT_DARWIN_ONLY_ERRNO(42)
#endif
#ifndef ETIME
#define ETIME RT_DARWIN_ONLY_ERRNO(43)
#endif
#ifndef EPROCLIM
#define EPROCLIM RT_DARWIN_ONLY_ERRNO(1)
#endif
#ifndef EBADEXEC
#define EBADEXEC RT_DARWIN_ONLY_ERRNO(2)
#endif
#ifndef EBADARCH
#define EBADARCH RT_DARWIN_ONLY_ERRNO(3)
#endif
#ifndef EBADMACHO
#define EBADMACHO RT_DARWIN_ONLY_ERRNO(4)
#endif
#ifndef ESHLIBVERS
#define ESHLIBVERS RT_DARWIN_ONLY_ERRNO(5)
#endif
#ifndef EFTYPE
#define EFTYPE RT_DARWIN_ONLY_ERRNO(6)
#endif
#ifndef EAUTH
#define EAUTH RT_DARWIN_ONLY_ERRNO(7)
#endif
#ifndef ENEEDAUTH
#define ENEEDAUTH RT_DARWIN_ONLY_ERRNO(8)
#endif
#ifndef EPWROFF
#define EPWROFF RT_DARWIN_ONLY_ERRNO(9)
#endif
#ifndef EDEVERR
#define EDEVERR RT_DARWIN_ONLY_ERRNO(10)
#endif
#ifndef EBADRPC
#define EBADRPC RT_DARWIN_ONLY_ERRNO(11)
#endif
#ifndef ERPCMISMATCH
#define ERPCMISMATCH RT_DARWIN_ONLY_ERRNO(12)
#endif
#ifndef EPROGUNAVAIL
#define EPROGUNAVAIL RT_DARWIN_ONLY_ERRNO(13)
#endif
#ifndef EPROGMISMATCH
#define EPROGMISMATCH RT_DARWIN_ONLY_ERRNO(14)
#endif
#ifndef EPROCUNAVAIL
#define EPROCUNAVAIL RT_DARWIN_ONLY_ERRNO(15)
#endif
#ifndef ENOPOLICY
#define ENOPOLICY RT_DARWIN_ONLY_ERRNO(16)
#endif
#ifndef EQFULL
#define EQFULL RT_DARWIN_ONLY_ERRNO(17)
#endif

// ---- sockets: Darwin names. Linux's TCP_KEEPIDLE is the same option (Linux
// guest value 4); EAI_BADHINTS does not exist outside Darwin (unique value
// so the switch in net.c keeps distinct cases).
#if !defined(TCP_KEEPALIVE) && RT_LINUX_LIBC
#include <netinet/tcp.h>
#define TCP_KEEPALIVE TCP_KEEPIDLE
#endif
#ifndef EAI_BADHINTS
#define EAI_BADHINTS (-7001)
#endif
#ifndef EAI_PROTOCOL
#define EAI_PROTOCOL (-7002)
#endif

// ---- pathconf: case sensitivity is a Darwin query; elsewhere volumes are
// case-sensitive, and an unknown name makes pathconf fail (not 0 = insensitive).
#ifndef _PC_CASE_SENSITIVE
#define _PC_CASE_SENSITIVE (-1)
#endif

// ---- struct stat field names ----------------------------------------------
#define st_atimespec st_atim
#define st_mtimespec st_mtim
#define st_ctimespec st_ctim

// ---- randomness (glibc >= 2.36 has arc4random; musl/Orbis does not) -------
#if RT_PLATFORM_PS4 || !defined(__GLIBC__) || (__GLIBC__ == 2 && __GLIBC_MINOR__ < 36)
uint32_t rt_host_arc4random(void);
void rt_host_arc4random_buf(void *buffer, size_t size);
uint32_t rt_host_arc4random_uniform(uint32_t bound);
#define arc4random rt_host_arc4random
#define arc4random_buf rt_host_arc4random_buf
#define arc4random_uniform rt_host_arc4random_uniform
#else
#include <stdlib.h>
#endif

// ---- system information (sysctlbyname subset used by the runtime) ---------
// Names: hw.memsize, hw.logicalcpu, hw.ncpu, hw.l2cachesize,
// hw.perflevel0.l2cachesize, vm.swapusage (zeroed). Others: -1/ENOENT.
int rt_host_sysctlbyname(const char *name, void *old, size_t *oldlen, const void *newp, size_t newlen);

// ---- executable path / host memory queries --------------------------------
int rt_host_executable_path(char *buffer, uint32_t *size);
uint64_t rt_host_resident_bytes(void);
uint64_t rt_host_free_bytes(void);
// 1 if host memory at `p` is mapped readable (diagnostics only).
int rt_host_readable(const void *p);
// 1 if `path`'s volume ignores case (stand-in for pathconf(_PC_CASE_SENSITIVE) == 0).
int rt_host_path_case_insensitive(const char *path);

#ifdef __cplusplus
}
#endif

#endif   // !__APPLE__
