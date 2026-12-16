# Builds the package's /app0/padspeaker tree: the sounds that play on the DualShock 4
# speaker instead of the TV (runtime/ps4/pad_speaker.c, hooked into soundemittersystem's
# GetParametersForSoundEx through tools/lift.py NATIVE_OVERRIDES). Uses only the user's
# own game files; none of them is modified.
#
#   python -I build_padspeaker.py GAME_DIR OUT_DIR [ffmpeg]
#
# Output:
#   index.txt                      "<soundscript name>\t<wave>" per sound, lower case
#   <language>/<wave>.pcm          signed 16-bit mono, 24000 Hz (english always, spanish if present)
import os, re, shutil, subprocess, sys, tempfile
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'ps_buttons'))
import vpk  # noqa: E402  (tools/ps4/ps_buttons/vpk.py)

RATE = 24000
# Sounds chosen by the user (2026-11-27): PotatOS (every glados.potatos_* line) and
# "interaction". Loops (PortalPlayer.ObjectUse) are left out: the hook sees a sound
# start, never its stop.
NAMES = ['PortalPlayer.UseDeny', 'PortalPlayer.UseDenyNoGun', 'Instructor.LessonStart',
         'Instructor.ImportantLessonStart', 'Portal.PortalgunActivate',
         # The potato's own electrical noises (01.38: "omite sonidos... como un ruido eléctrico").
         'World.GladosPotatoZap', 'World.GladosPotatoPowerup']
PREFIXES = ['glados.potatos_']
# Sounds on the potato's CHAN_VOICE: in the engine a new one stops the previous one on that
# channel (the zap cuts GLaDOS off mid-word); the runtime does the same (index column 3).
VOICE_CHANNEL = ['glados.potatos_', 'world.gladospotatozap', 'world.gladospotatopowerup']
LANGUAGES = ['english', 'spanish']
# Voice lines come mastered at full scale with low end the small pad speaker cannot move:
# played as they are (01.36) PotatOS was distorted, "medio inentendible". Bass and the top
# above the speaker's range removed, a gentle compressor, peaks limited to -6 dBFS.
VOICE_FILTER = ('highpass=f=300:poles=2,highpass=f=300:poles=2,lowpass=f=7000,'
                'equalizer=f=2500:t=q:w=1:g=3,'
                'acompressor=threshold=0.125:ratio=3:attack=5:release=120:makeup=1,'
                'alimiter=limit=0.5:level=disabled')


def soundscripts(game):
    """{lower name: [waves]} from portal2/scripts/game_sounds*.txt (loose files)."""
    entries = {}
    folder = os.path.join(game, 'portal2', 'scripts')
    for name in sorted(os.listdir(folder)):
        if not (name.startswith('game_sounds') and name.endswith('.txt')):
            continue
        text = open(os.path.join(folder, name), encoding='utf-8', errors='replace').read()
        current, depth = None, 0
        for raw in text.splitlines():
            line = raw.split('//')[0].strip()
            if not line:
                continue
            if depth == 0:
                m = re.match(r'^"([^"]+)"', line)
                if m:
                    current = m.group(1).lower()
                    entries.setdefault(current, [])
            depth += line.count('{') - line.count('}')
            if depth > 0 and current:
                m = re.match(r'^"wave"\s+"([^"]+)"', line)
                if m:
                    entries[current].append(m.group(1))
            if depth == 0 and '}' in line:
                current = None
    return entries


def normalise(wave):
    wave = wave.replace('\\', '/').lstrip('*#@<>^)}$!?&~`+%').lower()
    return wave


def sources(game, language):
    """Search order for sound files: language folders first, then update, DLCs, base game."""
    roots = []
    if language != 'english':
        roots += ['portal2_dlc1_' + language, 'portal2_' + language]
    roots += ['update', 'portal2_dlc2', 'portal2_dlc1', 'portal2']
    found = []
    for root in roots:
        folder = os.path.join(game, root)
        if not os.path.isdir(folder):
            continue
        index = {}
        directory = os.path.join(folder, 'pak01_dir.vpk')
        if os.path.exists(directory):
            for path, *_ in vpk.entries(directory):
                if path.startswith('sound/'):
                    index[path.lower()] = path
        found.append((folder, directory if os.path.exists(directory) else None, index))
    return found


def extract(game_sources, wave, out):
    """Raw bytes of sound/<wave> from the first source that has it, written to out."""
    key = 'sound/' + wave
    for folder, directory, index in game_sources:
        loose = os.path.join(folder, *key.split('/'))
        if os.path.exists(loose):
            shutil.copy(loose, out)
            return folder
        if key in index and vpk.extract(directory, index[key], out):
            return folder
    return None


def main():
    game, out = sys.argv[1], sys.argv[2]
    ffmpeg = sys.argv[3] if len(sys.argv) > 3 else shutil.which('ffmpeg') or 'ffmpeg'
    entries = soundscripts(game)
    wanted = {}
    for name in NAMES:
        if name.lower() not in entries:
            sys.exit(f'soundscript entry {name} not found')
        wanted[name.lower()] = entries[name.lower()]
    for name, waves in entries.items():
        if any(name.startswith(p) for p in PREFIXES):
            wanted[name] = waves
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out)
    lines, totals = [], {}
    with tempfile.TemporaryDirectory() as tmp:
        for language in LANGUAGES:
            if language != 'english' and not os.path.isdir(os.path.join(game, 'portal2_' + language)):
                continue
            game_sources = sources(game, language)
            seconds = 0.0
            for name, waves in sorted(wanted.items()):
                for wave in waves:
                    wave = normalise(wave)
                    src = os.path.join(tmp, 'in.wav')
                    origin = extract(game_sources, wave, src)
                    if not origin:
                        print(f'{language}: {wave} not found, skipped')
                        continue
                    if language != 'english' and os.path.basename(origin) in ('update', 'portal2', 'portal2_dlc1', 'portal2_dlc2'):
                        continue   # same file as english: the runtime falls back to it
                    dst = os.path.join(out, language, *wave.split('/'))[:-4] + '.pcm'
                    os.makedirs(os.path.dirname(dst), exist_ok=True)
                    command = [ffmpeg, '-v', 'error', '-y', '-i', src, '-ac', '1', '-ar', str(RATE)]
                    if wave.startswith('vo/') or wave.startswith('playonce/'):
                        command += ['-af', VOICE_FILTER]
                    subprocess.run(command + ['-f', 's16le', dst], check=True)
                    seconds += os.path.getsize(dst) / 2 / RATE
                    if language == 'english':
                        channel = 'voice' if any(name.startswith(v) for v in VOICE_CHANNEL) else ''
                        lines.append(f'{name}\t{wave}' + (f'\t{channel}' if channel else ''))
            totals[language] = seconds
    open(os.path.join(out, 'index.txt'), 'w', newline='\n').write(
        '# soundscript name <TAB> wave [<TAB> voice: stops the previous voice sound]; sounds played on the DualShock 4 speaker (runtime/ps4/pad_speaker.c)\n'
        + '\n'.join(sorted(set(lines))) + '\n')
    size = sum(os.path.getsize(os.path.join(d, f)) for d, _, fs in os.walk(out) for f in fs)
    print(f'padspeaker: {len(set(lines))} sounds, ' + ', '.join(f'{k} {v:.0f} s' for k, v in totals.items())
          + f', {size / 1e6:.1f} MB in {out}')


if __name__ == '__main__':
    main()
