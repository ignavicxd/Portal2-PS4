#!/usr/bin/env bash
# Links a PS4 executable like DolphinPS4's ps4-cc wrapper (lld, PIE, its copy
# of the OpenOrbis linker script, libkernel/libc, its runtime library), but
# with runtime/ps4/crt1.S instead of OpenOrbis' crt1.o, so the process can ask
# for more flexible memory.
#
#   P2_FLEXIBLE_MB=1024 tools/ps4/link.sh objects... -lfoo... -o out.elf
#
# P2_FLEXIBLE_MB: flexible memory to declare (default 0: the system's 448 MiB).
# No libdolphinps4_rt.a: its only member, ps4_malloc.o, kept 2 GiB of direct memory for the
# host heap from the first malloc; runtime/ps4/host_heap.c replaces it (grows with use).
# --apply-dynamic-relocs: pointers in the process parameters also hold their
# link-time value, for a kernel that reads them before relocating the eboot.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
export P2_PS4_BUILD="${P2_PS4_BUILD:-$HOME/portal2ps4-build}"
. "$ROOT/tools/ps4/env.sh"
mb="${P2_FLEXIBLE_MB:-0}"
crt="$P2_PS4_BUILD/obj/crt1-flex$mb.o"
mkdir -p "$P2_PS4_BUILD/obj"
# shellcheck disable=SC2086
"$PS4_CC" $PS4_BASE_FLAGS -DP2_FLEXIBLE_MB="$mb" -c "$ROOT/runtime/ps4/crt1.S" -o "$crt"
# DolphinPS4's linker script keeps only plain .data in .data: musl's
# .data.__libc, .data.__stdout_FILE... became orphan sections after it, and
# create-fself then emitted the data segment twice, which the kernel refuses
# (processSpawn 0x80aa001a, the game's launch failure CE-41839-5). Our copy
# gathers .data.* into .data.
script="$P2_PS4_BUILD/p2-link.x"
sed -e 's/^		\*(\.data)$/		*(.data .data.*)/' -e 's/\*(\.tdata);/*(.tdata .tdata.*);/' -e 's/\*(\.tbss);/*(.tbss .tbss.*);/'     "$P2_PS4_BUILD/ref/DolphinPS4/toolchain/ps4-link.x" > "$script"
grep -q '(.data .data.\*)' "$script" || { echo "link.sh: could not patch the .data rule of ps4-link.x" >&2; exit 1; }
# shellcheck disable=SC2086
exec "$PS4_CC" $PS4_BASE_FLAGS -fuse-ld=lld -nostdlib -Wl,--no-dynamic-linker -Wl,-m,elf_x86_64 -Wl,-pie \
    -Wl,--apply-dynamic-relocs -Wl,--script,"$script" -Wl,--eh-frame-hdr \
    "$crt" "$OPENORBIS/lib/crti.o" \
    -L"$PS4_SYSROOT/lib" -L"$OPENORBIS/usr/lib" -L"$OPENORBIS/lib" \
    "$@" \
    -Wl,--start-group -lkernel -lc -lSceLibcInternal \
    "$OPENORBIS/lib/libclang_rt.builtins-x86_64.a" -Wl,--end-group \
    "$OPENORBIS/lib/crtn.o"
