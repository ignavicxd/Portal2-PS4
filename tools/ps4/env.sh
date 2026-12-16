# PS4 fork: compiler settings for the Orbis build. Source it:
#   . tools/ps4/env.sh
# Needs tools/ps4/setup_wsl.sh (toolchain) and tools/ps4/make_overlay.sh
# (third-party headers). P2_PS4_BUILD: the PS4 build tree.
export P2_PS4_BUILD="${P2_PS4_BUILD:-$HOME/portal2ps4-build}"
export PSB="$P2_PS4_BUILD"
if [ -f "$P2_PS4_BUILD/ref/DolphinPS4/toolchain/env.sh" ]; then
    . "$P2_PS4_BUILD/ref/DolphinPS4/toolchain/env.sh"   # PS4_CC, PS4_BASE_FLAGS, OPENORBIS, PS4_SYSROOT...
else
    # Game files only (the installer's build on the player's PC: no eboot, no libc++): the same
    # compiler settings as DolphinPS4's toolchain/env.sh.
    export OPENORBIS="${OPENORBIS:-/opt/pacbrew/ps4/openorbis}"
    export PS4_SYSROOT="$P2_PS4_BUILD/sysroot"
    export PS4_TARGET="x86_64-pc-freebsd12-elf"
    export CLANG_VER="${CLANG_VER:-21}"
    export PS4_CC="clang-$CLANG_VER"
    export PS4_BASE_FLAGS="--target=$PS4_TARGET -D_GNU_SOURCE -D__PS4__ -D__ORBIS__ -D__OPENORBIS__ -fPIC -funwind-tables \
 --sysroot=$OPENORBIS -isystem $PS4_SYSROOT/libc-overlay -isystem $OPENORBIS/include"
fi

# Header order: our overlay (SDL 2.30, GL, AL), PacBrew's FreeType 2.10 (not
# the 2.5 OpenOrbis ships in include/), then OpenOrbis and its portlibs.
# The console's CPU (AMD Jaguar, as Sony's own compiler targets): SSE4.1/4.2, AVX, BMI1, F16C,
# MOVBE, POPCNT/LZCNT. P2_PS4_ARCH= (empty) builds generic x86-64 again.
export P2_PS4_ARCH="${P2_PS4_ARCH--march=btver2}"
export P2_PS4_INCLUDES="-isystem $P2_PS4_BUILD/include-overlay -isystem $OPENORBIS/usr/include/freetype2"
# Runtime: the Darwin stand-ins of runtime/compat, the iOS minimal fontconfig
# and offline Steam stub (runtime/ios), never the host's libraries.
export P2_PS4_CFLAGS="$P2_PS4_INCLUDES $PS4_BASE_FLAGS -isystem $OPENORBIS/usr/include -std=gnu17 \
 -Iruntime/compat/include -include runtime/compat/compat.h -Iruntime -Iruntime/ios -DRT_STEAM_STUB \
 -Wall -Wextra -Werror -fno-strict-aliasing $P2_PS4_ARCH"
# Generated C (tools/lift.py output): same target, no host headers needed.
# -ffunction-sections: one section per generated function, so the link can put the hot ones
# together (build_ps4.py P2_PS4_SYMBOL_ORDER). -fomit-frame-pointer: one more free register and
# two instructions less per call in translated code (the runtime keeps its frame pointers).
# -DRT_NO_GUEST_POLL: no yield check on calls and back-edges (runtime/rt.h rt_poll).
export P2_PS4_GEN_CFLAGS="$PS4_BASE_FLAGS $P2_PS4_ARCH -ffunction-sections -fomit-frame-pointer -DRT_NO_GUEST_POLL -Iruntime \
 -mllvm -capture-tracking-max-uses-to-explore=100000 -Wall -Wextra -Werror"
# create-fself: our build of OpenOrbis' (tools/ps4/build_create_fself.sh); PacBrew's
# duplicates the data segment of large eboots (the console refuses them).
if [ -x "$P2_PS4_BUILD/host-tools/bin/create-fself" ]; then
    export P2_CREATE_FSELF="$P2_PS4_BUILD/host-tools/bin/create-fself"
else
    export P2_CREATE_FSELF="$OPENORBIS/bin/create-fself"
fi
