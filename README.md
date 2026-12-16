# Portal 2 for PS4

**English** · [Español](README.es.md)

Portal 2 running natively on a jailbroken PS4 (GoldHEN). Not an emulator and not a stream: Valve's Linux
build of the game is recompiled ahead of time for the console's CPU, drawn on the PS4's GPU through DXVK and
Mesa RADV, and played with the DualShock 4.

> **No game files are included.** You need your own copy of Portal 2 on Steam. The package holds only this
> project's code; everything made from the game is built on your own PC by the installer.

## Status

> 🧪 **Early release.** It plays, but it has only been tested on one console. Expect bugs.

| | |
|---|---|
| **Tested on** | PS4, base model (CPU 1.6 GHz, not Pro), firmware **12.50**, **GoldHEN** |
| **Not tested** | PS4 Pro, PS4 Slim, other firmwares (they may work) |
| **Game version** | Portal 2 Steam build 25240193 (the installer downloads exactly this one) |
| **Single player** | Playable: main menu, chapters, saves, loading |
| **Co-op** | Split screen with two DualShock 4 (online co-op: no) |
| **Output** | 1920×1080, VSync on |

Measured performance (in-game FPS counter):

| Where | FPS |
|---|---|
| Menus | 60 |
| Campaign, light scenes (chapter 2) | 57–59 |
| Campaign, heavy scenes | 38–46 |
| Split-screen co-op | 15–25 |

## Features

What this port adds on top of the game, all of it working on the console:

**Running the game**
- Valve's Linux binaries recompiled ahead of time for the PS4's CPU (no emulation at run time), with
  profile-guided optimization and the hot code packed together.
- Rendering through DXVK (Direct3D 9 → Vulkan) and Mesa RADV on the PS4's GPU, 1080p, VSync, frames
  flipped by the GPU.
- Every CPU core used: the game's threads run in parallel, with a separate render thread.
- Memory management made for the console: split-screen co-op no longer runs out of memory.
- Frame-rate counter on screen (`+cl_showfps 0` in `launch.args` hides it).

**DualShock 4**
- PlayStation button glyphs everywhere (Portal 2's own PS3 artwork, with the DualShock 4 OPTIONS and
  touchpad), and the PS3 layout in the controller options.
- Rumble.
- Controller speaker: GLaDOS's lines as PotatOS, the portal gun and the hint sounds come out of the pad.

**Co-op**
- Co-op in the main menu goes straight to split screen with two DualShock 4, each with its own sticks.

**Sound and languages**
- 5.1 surround through the PS4's 8-channel output, Portal 2's MP3 voices.
- Voices and text in English, Spanish, French, German and Russian; text and subtitles in 22 more
  languages with English voices.
- The game starts in the PS4's system language, or in the one you fix in the installer.

**Menus**
- Online-only entries (Steam store, workshop and community test chambers, online co-op, web comic) are
  hidden; the game's own files stay untouched (the changes ship as an extra archive).

**Installer**
- A window that finds the PS4, downloads the exact Portal 2 version with SteamCMD, checks the files,
  builds the game files in WSL and uploads everything; it resumes where it stopped and only redoes what
  changed.

## What you need

- A PS4 with **GoldHEN**, and its **FTP server** turned on (GoldHEN menu → Server Settings → FTP).
- A **Windows 10/11** PC (or Linux) on the same network, with 16 GB of RAM or more, ~15 GB free for the
  game download and ~8 GB free on C: (where WSL keeps its files).
- A Steam account that owns **Portal 2**.

## Install

![The installer](docs/installer.png)

1. From **Releases**, download `Portal2-PS4.pkg` and `Portal2-PS4-Installer-Windows.exe` and put both in
   the same folder.
2. Open the installer and follow its four steps: **PS4** (it finds the console by itself), **Steam** (your
   user name), **Languages** and **Install**. It:
   - downloads Portal 2 with **SteamCMD**, Valve's official tool (SteamCMD opens its own window for your
     password and Steam Guard code; the installer never sees them);
   - installs **WSL** (Ubuntu 24.04) if needed and builds the game files from your copy
     (30 min to 2 h the first time);
   - uploads everything to the PS4 (it resumes if interrupted) and the package to `/data/pkg`.
3. On the PS4: Settings → Debug Settings → Game → Package Installer → install **Portal 2 PS4**.
4. Start **Portal 2 PS4**.

Run the installer again to add a language or after a new release: it only redoes what changed.

## On the console

```
/data/portal2/game          your Portal 2 files
/data/portal2/app           game files built on your PC (game.so, prep, mods, padspeaker)
/data/portal2/user          saves and settings
/data/portal2/logs          session logs (attach session-1.log to bug reports)
/data/portal2/launch.args   extra arguments, one per line (env:NAME=value sets a variable)
```

## Known limits

- No online features: no Steam friends, online co-op, workshop, achievements or cloud saves.
- Co-op challenge mode is not reachable from the menu.
- Split-screen co-op runs at 15–25 fps.
- No Mac installer yet (the game files need Windows with WSL, or Linux).

## Building from source

Everything builds in WSL Ubuntu 24.04:

```sh
tools/ps4/setup_wsl.sh                 # clang 21, OpenOrbis (PacBrew), libc++ for the PS4
tools/ps4/setup_mesa.sh                # Mesa RADV for the PS4 GPU
tools/build_dxvk.sh ps4                # DXVK d3d9
tools/ps4/build_create_fself.sh
python3 tools/ps4/build_ps4.py --clean --release --flexible-mb 0 --graphics   # eboot.bin
P2_PKG_CLEAN=1 tools/ps4/make_pkg.sh 01.00                                    # the package
```

The game files come from `tools/ps4/player/build_game_files.sh GAME_DIR OUT_DIR` (what the installer runs).

## Credits and license

Based on [source-recomp](https://github.com/kanapitsas/source-recomp) (Portal 2 recompiled for macOS and
iOS). GPL-3.0 (see `LICENSE`); third-party code and licenses in `THIRD_PARTY.md`. Portal 2 is © Valve
Corporation; this project is not affiliated with or endorsed by Valve or Sony.
