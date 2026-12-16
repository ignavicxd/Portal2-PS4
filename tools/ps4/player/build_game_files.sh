#!/usr/bin/env bash
# Builds the PS4 game files from the player's own Portal 2, in WSL Ubuntu 24.04 (run as root by the PC
# installer, tools/ps4/installer/portal2_ps4_install.py):
#   game.so      Portal 2's Linux binaries recompiled for the PS4 (tools/lift.py, clang 21)
#   prep/        their load images (tools/gameprep.py)
#   mods/        PlayStation button glyphs and offline menus (tools/ps4/ps_buttons/build_mods.py)
#   padspeaker/  DualShock 4 speaker sounds (tools/ps4/pad_speaker/build_padspeaker.py)
# The installer uploads OUT_DIR to /data/portal2/app; the package itself has none of them.
#
#   tools/ps4/player/build_game_files.sh GAME_DIR OUT_DIR
#
# GAME_DIR: Portal 2 laid out like /data/portal2/game (Linux build 25240193: bin/, portal2/, update/...).
# Environment: P2_WORK (default /root/portal2ps4-player), P2_JOBS (default: all cores).
set -euo pipefail
SRC="$(cd "$(dirname "$0")/../../.." && pwd)"
GAME="$(cd "$1" && pwd)"
OUT="$2"
WORK="${P2_WORK:-/root/portal2ps4-player}"
JOBS="${P2_JOBS:-$(nproc)}"
export P2_PS4_BUILD="$WORK/ps4"
step() { printf '\n==> [%s] %s\n' "$(date +%H:%M:%S)" "$*"; }

[ "$(id -u)" -eq 0 ] || { echo "run as root (wsl -u root)" >&2; exit 2; }
. /etc/os-release
[ "${VERSION_CODENAME:-}" = noble ] || echo "warning: made for Ubuntu 24.04, this is ${PRETTY_NAME:-unknown}" >&2

step "Packages (Ubuntu)"
export DEBIAN_FRONTEND=noninteractive
need=()
for p in python3 python3-pil llvm binutils ffmpeg git curl ca-certificates gnupg pacman-package-manager \
         libarchive-tools; do
    dpkg -s "$p" >/dev/null 2>&1 || need+=("$p")
done
if [ ${#need[@]} -gt 0 ]; then
    apt-get update
    apt-get install -y --no-install-recommends "${need[@]}"
fi

step "clang 21, OpenOrbis headers, libc overlay"
"$SRC/tools/ps4/setup_wsl.sh" --no-host --overlay-only

step "Game: $GAME"
for f in portal2/bin/linux32/client.so bin/linux32/engine.so portal2/pak01_dir.vpk; do
    [ -e "$GAME/$f" ] || { echo "missing $GAME/$f" >&2; exit 3; }
done
mkdir -p "$SRC/config"
cat > "$SRC/config/local.json" <<JSON
{
 "game_root": "$GAME",
 "linux_root": "$GAME",
 "depot_id": 661,
 "user_dir": "$WORK/user"
}
JSON

cd "$SRC"
# The lifter reads LLVM's objdump (Ubuntu's llvm package), as the released build did.
export PATH="$SRC/tools/ps4/hostbin:$PATH"

step "Load images (gameprep)"
python3 tools/gameprep.py --game portal2

step "Translating the game to C (about 10 min)"
python3 tools/build_game.py --generate-only --jobs "$JOBS"

step "Compiling game.so for the PS4 (the long part: 30 min to 2 h)"
P2_PS4_SYMBOL_ORDER="$SRC/tools/ps4/profile/hot-order.txt" \
    python3 tools/ps4/build_ps4.py --game-only --release --jobs "$JOBS" \
    --pgo-use "$SRC/tools/ps4/profile/game.profdata"

step "Button glyphs and offline menus"
python3 -I tools/ps4/ps_buttons/build_mods.py "$GAME" "$WORK/mods"

step "DualShock 4 speaker sounds"
python3 -I tools/ps4/pad_speaker/build_padspeaker.py "$GAME" "$WORK/padspeaker"

step "Output: $OUT"
rm -rf "$OUT.tmp"
mkdir -p "$OUT.tmp"
cp "$P2_PS4_BUILD/out/game.so" "$OUT.tmp/"
cp -r build/game/prep "$OUT.tmp/prep"
cp -r "$WORK/mods" "$OUT.tmp/mods"
cp -r "$WORK/padspeaker" "$OUT.tmp/padspeaker"
git -C "$SRC" describe --tags --always 2>/dev/null > "$OUT.tmp/version.txt" || cat "$SRC/VERSION" > "$OUT.tmp/version.txt" 2>/dev/null || true
rm -rf "$OUT"
mv "$OUT.tmp" "$OUT"
du -sh "$OUT"/*
# The generated C and objects (~2-3 GB) are only needed to build game.so again.
[ "${P2_KEEP_BUILD:-0}" = 1 ] || rm -rf "$SRC/build/game/gen" "$P2_PS4_BUILD/obj"
step "Done"
