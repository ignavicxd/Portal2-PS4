# Portal 2 for PS4

[Español](README.es.md)

Native port of Portal 2 for PS4 consoles running GoldHEN. The Linux version of the game is recompiled for
the PS4 CPU and rendered with DXVK and Mesa RADV.

No game files are included. You need to own Portal 2 on Steam: the installer downloads it and builds the
PS4 files on your PC.

## Status

Early release, tested on a single console: a base PS4 (not Pro) on firmware 12.50 with GoldHEN. Pro, Slim
and other firmwares haven't been tried.

Single player and split-screen co-op work. It uses Portal 2 build 25240193 from Steam.

| | FPS |
|---|---|
| Menus | 60 |
| Chapter 2, light areas | 57-59 |
| Heavy scenes | 38-46 |
| Split-screen co-op | 15-25 |

1080p with VSync, measured with the in-game counter.

## Features

- DualShock 4 with PlayStation button prompts, rumble, and sound through the controller speaker (PotatOS,
  portal gun).
- Split-screen co-op straight from the main menu.
- 5.1 audio.
- Voice and text in English, Spanish, French, German and Russian, subtitles in 22 other languages. The game
  follows the PS4 system language unless you pick one in the installer.
- Online-only menu options removed.
- Multithreaded, PGO-optimized build. Memory tuned so co-op doesn't run out.
- FPS counter, off with `+cl_showfps 0` in `launch.args`.

## Requirements

- PS4 with GoldHEN and its FTP server enabled
- Windows 10/11 PC (Linux works too) on the same network, 16 GB RAM, about 15 GB free plus 8 GB on C: for WSL
- Portal 2 on Steam

## Installing

![Installer](docs/installer.png)

1. Download `Portal2-PS4.pkg` and `Portal2-PS4-Installer-Windows.exe` from Releases into the same folder.
2. Run the installer. It finds the PS4, downloads the game with SteamCMD (you type your Steam password in
   the SteamCMD window), sets up WSL if needed and builds the game files. The first build takes 30 minutes
   to 2 hours.
3. On the PS4, install the package from Debug Settings > Game > Package Installer and launch Portal 2 PS4.

Run the installer again to add languages or to update.

## Files on the console

```
/data/portal2/game          Portal 2
/data/portal2/app           files built by the installer
/data/portal2/user          saves and settings
/data/portal2/logs          logs
/data/portal2/launch.args   extra launch options, one per line
```

When reporting a bug, attach `logs/session-1.log`.

## Known issues

- Nothing online: friends, online co-op, workshop, achievements, cloud saves.
- Co-op challenge mode isn't in the menu.
- Co-op runs at 15-25 fps.
- No Mac installer.

## Building

In WSL Ubuntu 24.04:

```sh
tools/ps4/setup_wsl.sh
tools/ps4/setup_mesa.sh
tools/build_dxvk.sh ps4
tools/ps4/build_create_fself.sh
python3 tools/ps4/build_ps4.py --clean --release --flexible-mb 0 --graphics
P2_PKG_CLEAN=1 tools/ps4/make_pkg.sh 01.00
```

The installer builds the game files with `tools/ps4/player/build_game_files.sh`.

## Credits

Based on [source-recomp](https://github.com/kanapitsas/source-recomp). GPL-3.0, third-party licenses in
`THIRD_PARTY.md`. Portal 2 is © Valve. Not affiliated with Valve or Sony.
