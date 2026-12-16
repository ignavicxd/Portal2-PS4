#!/usr/bin/env bash
# PS4 fork: third-party headers the runtime compiles against on Orbis, copied
# from the WSL host into $P2_PS4_BUILD/include-overlay (never into this
# repository). Put it first with -isystem (tools/ps4/env.sh).
#
#   SDL2/   SDL 2.30 public headers (zlib) with PacBrew's PS4 SDL_config.h:
#           runtime/sdl_*.c use event fields newer than PacBrew's SDL 2.0.18;
#           those fields are appended to the 56-byte SDL_Event, so the layout
#           stays compatible with the library.
#   GL/ KHR/  Mesa's OpenGL headers (MIT): runtime/gl.c compiles; on the console
#           the game renders through Vulkan/DXVK and no GL library is loaded.
#   AL/     OpenAL headers (from OpenAL Soft, LGPL), for runtime/openal.c until
#           OpenAL Soft itself is built for the PS4 (task T036).
set -euo pipefail

P2_PS4_BUILD="${P2_PS4_BUILD:-$HOME/portal2ps4-build}"
OPENORBIS="${OPENORBIS:-/opt/pacbrew/ps4/openorbis}"
out="$P2_PS4_BUILD/include-overlay"

need_dir() { [ -d "$1" ] || { echo "missing $1 (tools/ps4/setup_wsl.sh installs it)" >&2; exit 1; }; }
need_dir /usr/include/SDL2
need_dir /usr/include/GL
need_dir /usr/include/AL
need_dir "$OPENORBIS/usr/include/SDL2"

rm -rf "$out.tmp"
mkdir -p "$out.tmp"
cp -a /usr/include/SDL2 "$out.tmp/SDL2"
# Ubuntu's SDL_config.h forwards to a multiarch Linux config; use the PS4 one.
rm -f "$out.tmp/SDL2/SDL_config.h" "$out.tmp/SDL2/_real_SDL_config.h"
cp "$OPENORBIS/usr/include/SDL2/SDL_config.h" "$out.tmp/SDL2/SDL_config.h"
for f in SDL_config_ps4.h SDL_config_orbis.h; do
    [ -f "$OPENORBIS/usr/include/SDL2/$f" ] && cp "$OPENORBIS/usr/include/SDL2/$f" "$out.tmp/SDL2/"
done
mkdir -p "$out.tmp/GL" "$out.tmp/KHR" "$out.tmp/AL"
cp /usr/include/GL/gl.h /usr/include/GL/glext.h "$out.tmp/GL/"
cp /usr/include/KHR/khrplatform.h "$out.tmp/KHR/"
cp /usr/include/AL/al.h /usr/include/AL/alc.h /usr/include/AL/alext.h /usr/include/AL/efx.h "$out.tmp/AL/"
rm -rf "$out"
mv "$out.tmp" "$out"
grep -h 'define SDL_M[AI][JN]OR_VERSION\|define SDL_PATCHLEVEL' "$out/SDL2/SDL_version.h" | awk '{printf "%s ", $3} END {print "<- SDL headers"}'
echo "include overlay: $out"
