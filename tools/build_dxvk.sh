#!/usr/bin/env bash
# PS4 fork (task T033): DXVK's d3d9 with the runtime's native Direct3D 9
# contract (native/dxvk/d3d9metal_dxvk.cpp), for runtime/d3d9.c.
#
#   tools/build_dxvk.sh linux     # build/dxvk/libdxvk_d3d9.so (Linux test host, SDL2 WSI)
#
# Then: P2_D3D9METAL=$PWD/build/dxvk/libdxvk_d3d9.so (tools/launch.py, run_game).
# DXVK (zlib licence) is fetched at $DXVK_VERSION into $DXVK_SRC (default
# ~/src/dxvk); the contract file is linked into its d3d9 library and exported.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DXVK_VERSION=v2.7.1
DXVK_SRC="${DXVK_SRC:-$HOME/src/dxvk}"
target="${1:-linux}"

if [ ! -d "$DXVK_SRC/.git" ]; then
    git clone -q --depth 1 --branch "$DXVK_VERSION" --recurse-submodules --shallow-submodules \
        https://github.com/doitsujin/dxvk.git "$DXVK_SRC"
fi
# The contract file and its export (idempotent).
cp "$ROOT/native/dxvk/d3d9metal_dxvk.cpp" "$ROOT/runtime/d3d9/d3d9metal.h" "$DXVK_SRC/src/d3d9/"
grep -q d3d9metal_dxvk.cpp "$DXVK_SRC/src/d3d9/meson.build" ||
    sed -i "s/^  'd3d9_bridge.cpp'$/  'd3d9_bridge.cpp',\n  'd3d9metal_dxvk.cpp'/" "$DXVK_SRC/src/d3d9/meson.build"
grep -q d3d9metal_init "$DXVK_SRC/src/d3d9/d3d9.sym" ||
    sed -i 's/^    Direct3DCreate9;$/    Direct3DCreate9;\n    d3d9metal_init;\n    d3d9metal_Direct3DCreate9;/' "$DXVK_SRC/src/d3d9/d3d9.sym"
grep -q d3d9metal_dxvk.cpp "$DXVK_SRC/src/d3d9/meson.build"

case "$target" in
linux)
    build="$DXVK_SRC/build-linux"
    [ -f "$build/build.ninja" ] || meson setup "$build" "$DXVK_SRC" --buildtype release -Denable_dxgi=false -Denable_d3d8=false \
        -Denable_d3d10=false -Denable_d3d11=false -Dnative_sdl2=enabled -Dnative_glfw=disabled -Dnative_sdl3=disabled
    ninja -C "$build"
    mkdir -p "$ROOT/build/dxvk"
    cp -L "$build/src/d3d9/libdxvk_d3d9.so" "$ROOT/build/dxvk/libdxvk_d3d9.so"
    nm -D "$ROOT/build/dxvk/libdxvk_d3d9.so" | grep d3d9metal_init >/dev/null
    echo "build/dxvk/libdxvk_d3d9.so"
    ;;
ps4)
    # A separate tree adapted by tools/dxvk_ps4_patch.py (PS4 window system,
    # RADV linked in, static d3d9); the Linux tree stays as released.
    : "${P2_PS4_BUILD:?set P2_PS4_BUILD (tools/ps4/env.sh)}"
    tree="${DXVK_PS4_SRC:-$HOME/src/dxvk-ps4}"
    if [ ! -d "$tree" ]; then
        mkdir -p "$tree"
        (cd "$DXVK_SRC" && tar --exclude='./build-*' -cf - .) | (cd "$tree" && tar -xf -)
    fi
    cp "$ROOT/native/dxvk/d3d9metal_dxvk.cpp" "$ROOT/runtime/d3d9/d3d9metal.h" "$tree/src/d3d9/"
    mkdir -p "$tree/src/wsi/ps4"
    cp "$ROOT/native/dxvk/wsi_platform_ps4.cpp" "$tree/src/wsi/ps4/"
    python3 "$ROOT/tools/dxvk_ps4_patch.py" "$tree"
    # Mesa's cross file (tools/ps4/setup_mesa.sh), plus the PS4 switch.
    cross="$P2_PS4_BUILD/dxvk-ps4-cross.ini"
    sed -e "s#'-fPIC',#'-fPIC', '-DP2_DXVK_PS4',#g" "$P2_PS4_BUILD/mesa-ps4-cross.ini" > "$cross"
    sed -i 's/^\[properties\]$/[properties]\np2_ps4 = true/' "$cross"
    build="$tree/build-ps4"
    [ -f "$build/build.ninja" ] || meson setup "$build" "$tree" --cross-file "$cross" --buildtype release -Denable_dxgi=false \
        -Denable_d3d8=false -Denable_d3d10=false -Denable_d3d11=false \
        -Dnative_sdl2=disabled -Dnative_glfw=disabled -Dnative_sdl3=disabled
    # Every library the eboot links (tools/ps4/build_ps4.py DXVK_LIBS): static libraries do not
    # depend on each other, so building only libdxvk_d3d9.a left libdxvk.a stale.
    ninja -C "$build" src/d3d9/libdxvk_d3d9.a src/dxso/libdxso.a src/dxvk/libdxvk.a src/wsi/libwsi.a \
        src/spirv/libspirv.a src/vulkan/libvkcommon.a src/util/libutil.a
    # Every static library the d3d9 one needs (dxvk, dxso, wsi, util, spirv, vkcommon, display info).
    out="$P2_PS4_BUILD/dxvk"
    mkdir -p "$out"
    find "$build" -name '*.a' -exec cp {} "$out/" \;
    ls "$out"
    ;;
*)
    echo "usage: $0 linux|ps4" >&2; exit 2 ;;
esac
