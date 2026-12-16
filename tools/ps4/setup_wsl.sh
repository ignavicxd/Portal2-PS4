#!/usr/bin/env bash
# PS4 fork: sets up WSL Ubuntu 24.04 for this repository (task T005).
#
#   1. host packages for the Linux x86-64 test host (task T003): clang 18, SDL2,
#      FreeType, Fontconfig, OpenAL, GL, meson, ninja, fonts;
#   2. clang 21 + lld 21 from apt.llvm.org (the PS4 cross compiler);
#   3. the OpenOrbis toolchain from PacBrew in /opt/pacbrew/ps4/openorbis;
#   4. DolphinPS4's toolchain scripts (GPL-2.0), cloned at a pinned commit next
#      to the build tree and used from there (never copied into this repository),
#      which build libc++ 21 for the PS4 target into $P2_PS4_BUILD/sysroot.
#
# Usage: tools/ps4/setup_wsl.sh [--no-host] [--no-sysroot] [--overlay-only]
# --overlay-only: only the patched libc headers (libc-overlay), enough to compile the game files
# (the PC installer's build); no libc++, which only the eboot needs.
# Environment: P2_PS4_BUILD (default ~/portal2ps4-build): sysroot, sources and
# build trees of the PS4 side. Run as root or with sudo available.
set -euo pipefail

DOLPHIN_REPO=https://github.com/iHaiDeeZ/DolphinPS4
DOLPHIN_COMMIT=879b3e57f3d3180bcb5f2234db3903688b28cd7d   # 2026-10-25
PACBREW_SERVER=https://pacman.mydedibox.fr/pacbrew/packages/
CLANG_VER=21

P2_PS4_BUILD="${P2_PS4_BUILD:-$HOME/portal2ps4-build}"
host=1 sysroot=1 overlay_only=0
for arg in "$@"; do
    case "$arg" in
        --no-host) host=0 ;;
        --no-sysroot) sysroot=0 ;;
        --overlay-only) overlay_only=1 ;;
        -h|--help) sed -n '2,17p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "unknown option: $arg" >&2; exit 2 ;;
    esac
done

SUDO=""
[ "$(id -u)" -eq 0 ] || SUDO=sudo
step() { printf '\n==> %s\n' "$*"; }

. /etc/os-release
[ "${VERSION_CODENAME:-}" = noble ] || echo "warning: tested on Ubuntu 24.04 (noble), this is ${PRETTY_NAME:-unknown}" >&2

if [ "$host" = 1 ]; then
    step "Host packages (Linux x86-64 test host)"
    $SUDO apt-get update
    $SUDO apt-get install -y --no-install-recommends \
        build-essential clang lld llvm python3 python3-pip python3-venv python3-mako python3-yaml \
        git curl ca-certificates gnupg xz-utils pkg-config cmake ninja-build meson glslang-tools \
        libsdl2-dev libfreetype-dev libfontconfig-dev libopenal-dev \
        libgl-dev libegl-dev libgles-dev mesa-common-dev \
        fonts-dejavu-core fonts-liberation \
        pacman-package-manager makepkg libarchive-tools autoconf libtool nasm
fi

step "clang $CLANG_VER + lld $CLANG_VER (apt.llvm.org)"
if ! command -v "clang-$CLANG_VER" >/dev/null 2>&1; then
    $SUDO install -d -m 0755 /etc/apt/keyrings
    curl -fsSL https://apt.llvm.org/llvm-snapshot.gpg.key | $SUDO gpg --dearmor --yes -o /etc/apt/keyrings/apt.llvm.org.gpg
    echo "deb [signed-by=/etc/apt/keyrings/apt.llvm.org.gpg] http://apt.llvm.org/${VERSION_CODENAME}/ llvm-toolchain-${VERSION_CODENAME}-$CLANG_VER main" |
        $SUDO tee /etc/apt/sources.list.d/llvm-$CLANG_VER.list >/dev/null
    $SUDO apt-get update
    $SUDO apt-get install -y --no-install-recommends "clang-$CLANG_VER" "lld-$CLANG_VER" "llvm-$CLANG_VER"
fi
"clang-$CLANG_VER" --version | head -1

step "OpenOrbis toolchain (PacBrew)"
if [ ! -d /opt/pacbrew/ps4/openorbis ]; then
    if ! grep -q '^\[pacbrew\]' /etc/pacman.conf; then
        printf '\n[pacbrew]\nSigLevel = Optional TrustAll\nServer = %s\n' "$PACBREW_SERVER" | $SUDO tee -a /etc/pacman.conf >/dev/null
    fi
    $SUDO pacman -Sy --noconfirm
    $SUDO pacman -S --noconfirm --needed ps4-openorbis ps4-openorbis-portlibs
fi
ls -d /opt/pacbrew/ps4/openorbis

if [ "$sysroot" = 1 ]; then
    step "DolphinPS4 toolchain scripts @ ${DOLPHIN_COMMIT:0:10} (reference checkout, GPL-2.0)"
    ref="$P2_PS4_BUILD/ref/DolphinPS4"
    if [ ! -d "$ref/.git" ]; then
        mkdir -p "$(dirname "$ref")"
        git clone --filter=blob:none "$DOLPHIN_REPO" "$ref"
    fi
    git -C "$ref" fetch --quiet origin "$DOLPHIN_COMMIT" 2>/dev/null || true
    git -C "$ref" -c advice.detachedHead=false checkout --quiet "$DOLPHIN_COMMIT"

    if [ "$overlay_only" = 1 ]; then
        step "libc headers overlay into $P2_PS4_BUILD/sysroot/libc-overlay"
        PSB="$P2_PS4_BUILD" CLANG_VER="$CLANG_VER" bash "$ref/toolchain/prepare-sysroot.sh"
    else
    step "libc++ 21 for x86_64-pc-freebsd12-elf into $P2_PS4_BUILD/sysroot"
    if [ ! -f "$P2_PS4_BUILD/sysroot/lib/libc++.a" ]; then
        PSB="$P2_PS4_BUILD" CLANG_VER="$CLANG_VER" "$ref/toolchain/build-libcxx.sh"
    fi
    ls -la "$P2_PS4_BUILD/sysroot/lib"
    fi
fi

step "Done"
cat <<EOF
OpenOrbis:  /opt/pacbrew/ps4/openorbis
PS4 build:  $P2_PS4_BUILD   (sysroot/, ref/DolphinPS4, src/, build/)
Compiler:   clang-$CLANG_VER --target=x86_64-pc-freebsd12-elf (flags: ref/DolphinPS4/toolchain/env.sh)
EOF
