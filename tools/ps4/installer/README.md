# PC installer

`launcher.py` is the window (released as `Portal2-PS4-Installer-Windows.exe`); `portal2_ps4_install.py` does the
work and also runs from a terminal (Python 3.8+, standard library only). Built by
`.github/workflows/ps4-installer.yml`. Steps:

1. finds the PS4 (GoldHEN FTP, port 2121);
2. asks the languages and the game's start language;
3. downloads Portal 2 build 25240193 with SteamCMD (`download_depot` with pinned manifests:
   621 data, 661 Linux binaries, 625-628 French/German/Spanish/Russian voices);
4. checks the files (whole VPKs, `client.so` SHA-256);
5. builds the game files in WSL (`tools/ps4/player/build_game_files.sh`) from the source of the same
   release;
6. uploads the game to `/data/portal2/game`, the game files to `/data/portal2/app`, the language choice
   to `/data/portal2/launch.args`, and a `.pkg` lying next to it to `/data/pkg`.

Options: `--ps4 IP --steam-user NAME --languages spanish,italian --game-language auto|<language>
--local DIR --steamcmd DIR --pkg FILE --check-only --rebuild --jobs N`.
