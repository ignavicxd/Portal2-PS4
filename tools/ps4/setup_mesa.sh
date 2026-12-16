#!/usr/bin/env bash
# PS4 fork (tasks T021/T031): Mesa's RADV for the PS4 GPU, from DolphinPS4's
# port (reference checkout, never copied here), plus DolphinPS4's Vulkan probe
# (a triangle on screen through VideoOut) to check the GPU path on the console.
#
#   tools/ps4/setup_mesa.sh [probe]
#
# Puts in $P2_PS4_BUILD: src/mesa (26.0.8 + patches/mesa-ps4.patch, a git repo:
# build-mesa.sh reads its commit), src/libdrm (headers only), mesa-venv (meson,
# mako, pyyaml), host-tools/bin/glslangValidator, build/mesa (static RADV).
# ~/dolphinps4-build points at $P2_PS4_BUILD so DolphinPS4's scripts find it.
set -euo pipefail
P2_PS4_BUILD="${P2_PS4_BUILD:-$HOME/portal2ps4-build}"
REF="$P2_PS4_BUILD/ref/DolphinPS4"
MESA_VERSION=26.0.8
LIBDRM_VERSION=2.4.125
export PS4_BUILD_ROOT="$P2_PS4_BUILD" PSB="$P2_PS4_BUILD"
step() { printf '\n==> %s\n' "$*"; }

[ -d "$REF/.git" ] || { echo "missing $REF: run tools/ps4/setup_wsl.sh" >&2; exit 1; }
if [ ! -e "$HOME/dolphinps4-build" ]; then ln -s "$P2_PS4_BUILD" "$HOME/dolphinps4-build"; fi
mkdir -p "$P2_PS4_BUILD/src" "$P2_PS4_BUILD/host-tools/bin"

if [ ! -d "$P2_PS4_BUILD/src/mesa/.git" ]; then
    step "Mesa $MESA_VERSION + DolphinPS4's mesa-ps4.patch"
    rm -rf "$P2_PS4_BUILD/src/mesa"
    archive="$P2_PS4_BUILD/src/mesa-$MESA_VERSION.tar.xz"
    [ -s "$archive" ] || curl -fL -o "$archive" "https://archive.mesa3d.org/mesa-$MESA_VERSION.tar.xz"
    rm -rf "$P2_PS4_BUILD/src/mesa-$MESA_VERSION"
    # The build tree may sit on a Windows disk under WSL (drvfs), which refuses
    # these relative symlinks; none of them is used by the RADV build (CI,
    # docs, .clang-format, an Android-only header).
    tar -xJf "$archive" -C "$P2_PS4_BUILD/src" --exclude='*/.clang-format' \
        --exclude="mesa-$MESA_VERSION/.gitlab-ci/bin" --exclude="mesa-$MESA_VERSION/.gitlab-ci/docs" \
        --exclude="mesa-$MESA_VERSION/bin/ci/pipeline_message.py" \
        --exclude="mesa-$MESA_VERSION/src/compiler/isaspec/README.rst" \
        --exclude="mesa-$MESA_VERSION/include/android_stub/sync/sync.h"
    mv "$P2_PS4_BUILD/src/mesa-$MESA_VERSION" "$P2_PS4_BUILD/src/mesa"
    git -C "$P2_PS4_BUILD/src/mesa" init -q
    git -C "$P2_PS4_BUILD/src/mesa" -c core.autocrlf=false add -A
    git -C "$P2_PS4_BUILD/src/mesa" -c user.name=p2 -c user.email=p2@localhost commit -qm "mesa $MESA_VERSION"
    git -C "$P2_PS4_BUILD/src/mesa" apply --whitespace=nowarn "$REF/patches/mesa-ps4.patch"
fi

if [ ! -d "$P2_PS4_BUILD/src/libdrm" ]; then
    step "libdrm $LIBDRM_VERSION headers"
    # Headers only: its tests carry symlinks a drvfs build tree refuses.
    rm -rf "$P2_PS4_BUILD/src/libdrm-$LIBDRM_VERSION"
    curl -fL "https://dri.freedesktop.org/libdrm/libdrm-$LIBDRM_VERSION.tar.xz" | tar -xJ -C "$P2_PS4_BUILD/src" \
        --exclude='*/.clang-format' --exclude='*/.editorconfig' \
        --exclude="libdrm-$LIBDRM_VERSION/tests" --exclude="libdrm-$LIBDRM_VERSION/intel/tests"
    mv "$P2_PS4_BUILD/src/libdrm-$LIBDRM_VERSION" "$P2_PS4_BUILD/src/libdrm"
fi

if [ ! -x "$P2_PS4_BUILD/mesa-venv/bin/meson" ]; then
    step "meson, mako, pyyaml (venv)"
    # A venv needs a lib64 symlink, which drvfs refuses: the venv lives in the
    # WSL file system, and build-mesa.sh's $ROOT/mesa-venv/bin holds launchers.
    venv="$HOME/.local/share/portal2ps4/mesa-venv"
    [ -x "$venv/bin/meson" ] || { python3 -m venv "$venv" && "$venv/bin/pip" install -q meson mako pyyaml packaging; }
    mkdir -p "$P2_PS4_BUILD/mesa-venv/bin"
    for tool in meson python3 python; do
        printf '#!/bin/sh\nexec "%s/bin/%s" "$@"\n' "$venv" "$tool" > "$P2_PS4_BUILD/mesa-venv/bin/$tool"
        chmod +x "$P2_PS4_BUILD/mesa-venv/bin/$tool"
    done
fi
# No symlinks on drvfs: a launcher script.
printf '#!/bin/sh\nexec "%s" "$@"\n' "$(command -v glslangValidator)" > "$P2_PS4_BUILD/host-tools/bin/glslangValidator"
chmod +x "$P2_PS4_BUILD/host-tools/bin/glslangValidator"

step "RADV for the PS4 (static)"
"$REF/scripts/build-mesa.sh" setup
ls -la "$P2_PS4_BUILD/build/mesa/src/amd/vulkan/libvulkan_radeon.a"

if [ "${1:-}" = probe ]; then
    step "DolphinPS4 Vulkan probe (triangle through VideoOut)"
    "$REF/scripts/build-vk-probe.sh"
fi
