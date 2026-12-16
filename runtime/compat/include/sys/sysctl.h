// Non-Apple stand-in: the runtime only uses sysctlbyname for a few hw.* names
// (runtime/compat/host.c). Orbis has a real sysctl, but the names the runtime
// asks for are Darwin ones, so both hosts use the compat answer.
#pragma once
#include <stddef.h>
int rt_host_sysctlbyname(const char *name, void *old, size_t *oldlen, const void *newp, size_t newlen);
#define sysctlbyname rt_host_sysctlbyname
struct xsw_usage { unsigned long long xsu_total, xsu_avail, xsu_used; unsigned int xsu_pagesize; int xsu_encrypted; };
