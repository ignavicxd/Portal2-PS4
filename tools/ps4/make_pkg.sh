#!/usr/bin/env bash
# Stages /app0 and builds the fake-PKG (homebrew, installed with GoldHEN).
# The released package is built with P2_PKG_CLEAN=1 (no file made from the game).
#
#   tools/ps4/make_pkg.sh [version XX.YY]
#
# Stage ($P2_PS4_BUILD/stage = /app0 on the console, contracts/console-layout.md):
#   eboot.bin          tools/ps4/build_ps4.py
#   prep/              layout images (build/game/prep, tools/gameprep.py)
#   fonts/             DejaVu and Liberation (free licences) for runtime/ios/fontconfig_min.c
#   sce_module/        OpenOrbis' libc.prx and libSceFios2.prx (from its samples)
#   sce_sys/icon0.png  tools/ps4/make_icon.py; param.sfo written here
# param.sfo uses plain homebrew values (category gd, no Piglet launch
# parameters): research.md R1 relies on the ~4.5 GiB of direct memory a plain
# homebrew app gets.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
P2_PS4_BUILD="${P2_PS4_BUILD:-$HOME/portal2ps4-build}"
OPENORBIS="${OPENORBIS:-/opt/pacbrew/ps4/openorbis}"
TOOLS="$OPENORBIS/bin/linux"
VERSION="${1:-01.00}"
# Overridable for other packages built the same way (tools/ps4/probe):
# P2_PKG_TITLE_ID, P2_PKG_TITLE, P2_PKG_LABEL, P2_PKG_EBOOT, P2_PKG_MINIMAL=1 (no prep/, fonts/),
# P2_PKG_GAME_SO (game.so of build_ps4.py --split),
# P2_PKG_CLEAN=1: the released package, with no file made from the game (eboot of build_ps4.py
# --clean, fonts, icon): game.so, prep/, mods/ and padspeaker/ are built by the PC installer from the
# player's own Portal 2 and uploaded to /data/portal2/app (runtime/ps4/session.c ps4_game_files).
TITLE_ID="${P2_PKG_TITLE_ID:-PRTL02620}"   # 4 letters + 5 digits, or install fails with CE-32957-6
TITLE="${P2_PKG_TITLE:-Portal 2 PS4}"
CONTENT_ID="IV0000-${TITLE_ID}_00-${P2_PKG_LABEL:-PORTAL2PS4000000}"
MINIMAL="${P2_PKG_MINIMAL:-0}"
CLEAN="${P2_PKG_CLEAN:-0}"
[[ "$TITLE_ID" =~ ^[A-Z]{4}[0-9]{5}$ ]] || { echo "TITLE_ID must be 4 letters + 5 digits (CE-32957-6 otherwise)" >&2; exit 1; }
[[ "${CONTENT_ID#*_00-}" =~ ^[A-Z0-9]{16}$ ]] || { echo "content label must be 16 letters or digits" >&2; exit 1; }
GAME_BUILD="${P2_GAME_BUILD:-$ROOT/build/game}"
OUT="$P2_PS4_BUILD/out"
STAGE="$P2_PS4_BUILD/stage-$TITLE_ID"
EBOOT="${P2_PKG_EBOOT:-$OUT/eboot.bin}"
export DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1

[[ "$VERSION" =~ ^[0-9]{2}\.[0-9]{2}$ ]] || { echo "version must look like 01.00" >&2; exit 1; }
[ -f "$EBOOT" ] || { echo "missing $EBOOT: run tools/ps4/build_ps4.py" >&2; exit 1; }
[ "$MINIMAL" = 1 ] || [ "$CLEAN" = 1 ] || [ -f "$GAME_BUILD/prep/layout.json" ] || { echo "missing $GAME_BUILD/prep: run tools/gameprep.py" >&2; exit 1; }

rm -rf "$STAGE"
mkdir -p "$STAGE/sce_sys" "$STAGE/sce_module"
cp "$EBOOT" "$STAGE/eboot.bin"
# build_ps4.py --split: the generated code beside the eboot (runtime/ps4/game_loader.c).
[ "$CLEAN" = 1 ] || [ -z "${P2_PKG_GAME_SO:-}" ] || cp "$P2_PKG_GAME_SO" "$STAGE/game.so"
if [ "$MINIMAL" != 1 ]; then
    mkdir -p "$STAGE/fonts"
    cp /usr/share/fonts/truetype/dejavu/*.ttf /usr/share/fonts/truetype/liberation/*.ttf "$STAGE/fonts/"
fi
if [ "$MINIMAL" != 1 ] && [ "$CLEAN" != 1 ]; then
    cp -r "$GAME_BUILD/prep" "$STAGE/prep"
    # mods/: UI files installed into /data/portal2/user at launch (runtime/ps4/session.c
    # ps4_install_mods), built from the user's game by tools/ps4/ps_buttons/build_mods.py.
    MODS="${P2_PKG_MODS:-$P2_PS4_BUILD/mods}"
    if [ -f "$MODS/files.txt" ]; then
        mkdir -p "$STAGE/mods"
        cp "$MODS/files.txt" "$STAGE/mods/"
        # "-path" lines are deletions done on the console, nothing to stage.
        grep -v '^\s*\(#\|-\|$\)' "$MODS/files.txt" | tr -d '\r' | while read -r f; do
            mkdir -p "$STAGE/mods/$(dirname "$f")"; cp "$MODS/$f" "$STAGE/mods/$f"
        done
    else
        echo "note: no $MODS/files.txt, package without mods (PlayStation glyphs)" >&2
    fi
    # padspeaker/: sounds for the DualShock 4 speaker, read in place by runtime/ps4/pad_speaker.c
    # (tools/ps4/pad_speaker/build_padspeaker.py).
    PADSPEAKER="${P2_PKG_PADSPEAKER:-$P2_PS4_BUILD/padspeaker}"
    if [ -f "$PADSPEAKER/index.txt" ]; then
        cp -r "$PADSPEAKER" "$STAGE/padspeaker"
    else
        echo "note: no $PADSPEAKER/index.txt, package without DualShock 4 speaker sounds" >&2
    fi
fi
cp "$OPENORBIS/samples/piglet/sce_module/"*.prx "$STAGE/sce_module/"
python3 "$ROOT/tools/ps4/make_icon.py" "$STAGE/sce_sys/icon0.png"

SFO="$STAGE/sce_sys/param.sfo"
"$TOOLS/PkgTool.Core" sfo_new "$SFO"
entry() { "$TOOLS/PkgTool.Core" sfo_setentry "$SFO" "$1" --type "$2" --maxsize "$3" --value "$4" >/dev/null; }
entry APP_TYPE Integer 4 1
entry ATTRIBUTE Integer 4 0
entry CATEGORY Utf8 4 gd
entry SYSTEM_VER Integer 4 0
entry APP_VER Utf8 8 "$VERSION"
entry VERSION Utf8 8 "$VERSION"
entry CONTENT_ID Utf8 48 "$CONTENT_ID"
entry DOWNLOAD_DATA_SIZE Integer 4 0
entry TITLE Utf8 128 "$TITLE"
entry TITLE_ID Utf8 12 "$TITLE_ID"

( cd "$STAGE" && "$TOOLS/create-gp4" -out pkg.gp4 --content-id="$CONTENT_ID" --path . ) >/dev/null
( cd "$STAGE" && "$TOOLS/PkgTool.Core" pkg_build pkg.gp4 "$OUT" ) >/dev/null
rm -f "$STAGE/pkg.gp4"
ls -la "$OUT/$CONTENT_ID.pkg"
