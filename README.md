# Portal 2 for PS4

Portal 2 running natively on a jailbroken PS4 (GoldHEN): Valve's Linux build of the game, recompiled for
the console's CPU, drawn with DXVK and Mesa RADV on the PS4's GPU, played with the DualShock 4.

> **No game files are included.** You need your own copy of Portal 2 on Steam. The package only
> holds this project's code; everything made from the game is built on your own PC by the installer.

## What you need

- A PS4 with **GoldHEN**, and its **FTP server** turned on (GoldHEN menu → Server Settings → FTP).
- A **Windows 10/11** PC (or Linux) on the same network, with 16 GB of RAM or more, ~15 GB free for the
  game download and ~8 GB free on C: (where WSL keeps its files).
- A Steam account that owns **Portal 2**.

## Install

1. From **Releases**, download `Portal2-PS4.pkg` and `Portal2-PS4-Installer-Windows.exe`
   (put both in the same folder).
2. Run the installer and answer its questions. It:
   - finds the PS4 on your network;
   - asks which **languages** to install (voices: English, Spanish, French, German, Russian; subtitles
     only: Italian, Portuguese, Polish, and many more) and which one the game starts in (the PS4's own
     language, or a fixed one);
   - downloads Portal 2 with **SteamCMD**, Valve's official tool (you type your password and Steam Guard
     code into SteamCMD; the installer never sees them);
   - installs **WSL** (Ubuntu 24.04) if needed and builds the game files from your copy
     (30 min to 2 h the first time);
   - uploads everything to the PS4 (it resumes if interrupted) and the `.pkg` to `/data/pkg`.
3. On the PS4, install the package: Settings → Debug Settings → Game → Package Installer.
4. Start **Portal 2 PS4**.

Run the installer again to add a language or after a new release: it only redoes what changed.

## On the console

```
/data/portal2/game     your Portal 2 files
/data/portal2/app      game files built on your PC (game.so, prep, mods, padspeaker)
/data/portal2/user     saves and settings
/data/portal2/logs     session logs
/data/portal2/launch.args   extra arguments, one per line (env:NAME=value sets a variable)
```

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
