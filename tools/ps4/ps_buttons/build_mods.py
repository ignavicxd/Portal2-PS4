# Builds the package's /app0/mods tree (installed into /data/portal2/user at launch by
# runtime/ps4/session.c ps4_install_mods): PlayStation button glyphs as
# update/pak02_dir.vpk, plus the offline menus (offline_menus.py: online options hidden).
# The engine mounts every pakNN_dir.vpk of each search path, and
# update/ is searched first. (01.33 used a portal2_dlc3 folder: the engine made it the
# MOD path and wrote a new, incomplete maps/soundcache/_master.cache there -> no sound.)
# Uses only the user's own game files; none of them is modified.
#   python -I build_mods.py GAME_DIR OUT_DIR
import os, shutil, subprocess, sys, tempfile
here = os.path.dirname(os.path.abspath(__file__))
game, out = sys.argv[1], sys.argv[2]
py = [sys.executable, '-I']
def run(script, *args): subprocess.check_call(py + [os.path.join(here, script), *args])
vpk = os.path.join(game, 'portal2', 'pak01_dir.vpk')
with tempfile.TemporaryDirectory() as t:
    pak = os.path.join(t, 'pak')
    run('vpk.py', 'x', vpk, 'materials/vgui/fonts/buttons_ps3_32.vtf', os.path.join(t, 'ps3.vtf'))
    os.makedirs(os.path.join(pak, 'materials/vgui/fonts'))
    run('make_ps4_buttons.py', os.path.join(t, 'ps3.vtf'), os.path.join(pak, 'materials/vgui/fonts/buttons_32.vtf'), os.path.join(t, 'preview.png'))
    os.makedirs(os.path.join(pak, 'resource/ui/basemodui'))
    for name in ('controlleroptionsbuttons', 'controlleroptionssticks'):
        src = os.path.join(t, name + '.res')
        run('vpk.py', 'x', vpk, 'resource/ui/basemodui/%s.res' % name, src)
        run('ps3_layout.py', src, os.path.join(pak, 'resource/ui/basemodui/%s.res' % name))
    run('offline_menus.py', game, pak)
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(os.path.join(out, 'update'))
    run('make_vpk.py', os.path.join(out, 'update', 'pak02_dir.vpk'), pak)
    shutil.copy(os.path.join(t, 'preview.png'), os.path.join(out, 'preview_buttons.png'))
files = ['update/pak02_dir.vpk']
# 01.33's portal2_dlc3 (and the sound cache the engine wrote into it) is deleted at launch.
stale = ['-portal2_dlc3/maps/soundcache/_master.cache', '-portal2_dlc3/maps/soundcache', '-portal2_dlc3/maps',
         '-portal2_dlc3/pak01_dir.vpk', '-portal2_dlc3/gameinfo.txt', '-portal2_dlc3/steam.inf', '-portal2_dlc3']
lines = ['# copied to /data/portal2/user/<path> at launch (runtime/ps4/session.c); -path = delete'] + files + stale
open(os.path.join(out, 'files.txt'), 'w', newline='\n').write('\n'.join(lines) + '\n')
print('mods:', out, files)
