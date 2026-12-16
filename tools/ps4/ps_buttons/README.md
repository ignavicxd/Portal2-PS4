# PlayStation button glyphs and offline menus

`build_mods.py GAME_DIR OUT_DIR` makes `update/pak02_dir.vpk` from the player's own game files
(nothing in the game is modified): Portal 2's own PS3 button sheet with START/SELECT redrawn as the
DualShock 4 OPTIONS/touchpad, the PS3 layout of the controller option screens, and menus without
online options (`offline_menus.py`). The eboot copies it to `/data/portal2/user` at launch
(runtime/ps4/session.c `ps4_install_mods`).
