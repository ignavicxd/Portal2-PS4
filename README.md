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

- **The real game**: Valve's own code, menus, maps, saves and chapter select.
- **DualShock 4**: PlayStation button glyphs on screen and in the controller options, rumble, and
  GLaDOS's lines as PotatOS, the portal gun and hint sounds through the **controller speaker**.
- **Split-screen co-op**: Co-op in the main menu goes straight to split screen with two DualShock 4.
- **Languages**: voices and text in English, Spanish, French, German and Russian; text and subtitles in
  Italian, Portuguese, Polish, Japanese, Chinese, Korean and more (English voices). The game follows the
  PS4's system language or one you fix.
- **5.1 surround sound** and Miles MP3 voices.
- **Offline menus**: online-only options (Steam store, workshop, online co-op) are hidden.
- **Uses the whole console**: the game's threads spread over the CPU cores, profile-guided optimized build.

## What you need

- A PS4 with **GoldHEN**, and its **FTP server** turned on (GoldHEN menu → Server Settings → FTP).
- A **Windows 10/11** PC (or Linux) on the same network, with 16 GB of RAM or more, ~15 GB free for the
  game download and ~8 GB free on C: (where WSL keeps its files).
- A Steam account that owns **Portal 2**.

## Install

1. From **Releases**, download `Portal2-PS4.pkg` and `Portal2-PS4-Installer-Windows.exe` and put both in
   the same folder.
2. Open the installer. Press **Search** to find the PS4, type your Steam user name, tick your languages and
   press **INSTALL**. It:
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
