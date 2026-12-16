#!/usr/bin/env bash
# Syntax-checks every runtime file for a non-Apple host through the Darwin
# compat layer (runtime/compat). Usage: tools/ps4/check_host_syntax.sh [cc flags...]
set -u
cd "$(dirname "$0")/../.."
CC=${CC:-clang}
fail=0
for f in runtime/*.c runtime/compat/*.c src/main.c; do
    out=$("$CC" -std=gnu11 -fsyntax-only -Wall -Wextra -Iruntime/compat/include \
          -include runtime/compat/compat.h -Iruntime "$@" "$f" 2>&1 | grep -E "error:" | head -4)
    if [ -n "$out" ]; then echo "== $f"; echo "$out"; fail=$((fail + 1)); fi
done
echo "files with errors: $fail"
[ "$fail" -eq 0 ]
