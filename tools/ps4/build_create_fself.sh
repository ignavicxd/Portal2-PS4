#!/usr/bin/env bash
# PS4 fork: OpenOrbis create-fself from source, at or after 626d440 ("oelf: fix
# PT_GNU_RELRO aligned memory size calculation"). PacBrew's build predates it
# and, depending on the size of .data.rel.ro, emits the data PT_LOAD twice; the
# console then refuses the app (CE-41839-5, processSpawn 0x80aa001a), which is
# what kept the game's eboot from starting. Needs Go (apt install golang-go).
#   tools/ps4/build_create_fself.sh   -> $P2_PS4_BUILD/host-tools/bin/create-fself
set -euo pipefail
P2_PS4_BUILD="${P2_PS4_BUILD:-$HOME/portal2ps4-build}"
SRC="${CREATE_FSELF_SRC:-$HOME/src/create-fself}"
[ -d "$SRC/.git" ] || git clone -q https://github.com/OpenOrbis/create-fself.git "$SRC"
git -C "$SRC" merge-base --is-ancestor 626d440 HEAD
mkdir -p "$P2_PS4_BUILD/host-tools/bin"
(cd "$SRC/cmd/create-fself" && go build -modfile=go-linux.mod -o "$P2_PS4_BUILD/host-tools/bin/create-fself" .)
echo "$P2_PS4_BUILD/host-tools/bin/create-fself"
