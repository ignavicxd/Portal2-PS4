// Non-Apple stand-in: glibc and musl declare locale_t, newlocale, uselocale
// and strtod_l in <locale.h> and <stdlib.h>.
#pragma once
#include <locale.h>
#include <stdlib.h>
