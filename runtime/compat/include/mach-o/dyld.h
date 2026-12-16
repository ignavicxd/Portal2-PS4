// Non-Apple stand-in: _NSGetExecutablePath (runtime/compat/host.c).
#pragma once
#include <stdint.h>
int rt_host_executable_path(char *buffer, uint32_t *size);
static inline int _NSGetExecutablePath(char *buffer, uint32_t *size) { return rt_host_executable_path(buffer, size); }
