#!/usr/bin/env python3
"""Portal 2 for PS4: game files installer (Windows or Linux PC -> PS4 with GoldHEN).

Python 3.8+, standard library only. In order:
  1. finds the PS4 on the local network (GoldHEN's FTP server, port 2121);
  2. asks the languages (voices + text: english, french, german, spanish, russian; text only: italian,
     portuguese, polish...) and the language the game starts in (the PS4's own, or a fixed one);
  3. downloads the player's own Portal 2 (Linux build 25240193, pinned depot manifests) with Valve's
     SteamCMD; the Steam password and Steam Guard code are typed into SteamCMD, never into this program;
  4. checks the files (complete VPK archives, version of the Linux binaries);
  5. builds the game files from them in WSL (tools/ps4/player/build_game_files.sh);
  6. uploads the game, the game files and the language choice to the PS4 (resumable), and a package
     lying next to the installer to /data/pkg.

  portal2_ps4_install.py                       asks for everything
  portal2_ps4_install.py --ps4 192.168.1.50 --steam-user NAME --languages spanish,italian --game-language auto
  portal2_ps4_install.py --local DIR           a Portal 2 folder already laid out like /data/portal2/game
"""
import argparse
import ftplib
import hashlib
import io
import json
import locale
import os
import platform
import re
import shutil
import socket
import ssl
import struct
import subprocess
import sys
import time
import urllib.request
from concurrent.futures import ThreadPoolExecutor

APP_ID = 620
FTP_PORT = 2121
REMOTE_ROOT = '/data/portal2'
REMOTE_GAME = REMOTE_ROOT + '/game'
REMOTE_PKG_DIR = '/data/pkg'
REMOTE_APP = REMOTE_ROOT + '/app'   # game files built on this PC (runtime/ps4/session.c ps4_game_files)
# Source code the game files are built from: the release's tag (set by .github/workflows/ps4-installer.yml).
REPO = 'ignavicxd/Portal2-PS4'
VERSION = 'dev'
WSL_DISTRO = 'Ubuntu-24.04'
WSL_WORK = '/root/portal2ps4-player'
NEED_GB = 15          # 621 (12.7 GB) + 661 + room for one voice language

# Valve's SteamCMD downloads.
STEAMCMD_ARCHIVE = {
    'Windows': ('https://steamcdn-a.akamaihd.net/client/installer/steamcmd.zip', 'steamcmd.exe'),
    'Linux': ('https://steamcdn-a.akamaihd.net/client/installer/steamcmd_linux.tar.gz', 'steamcmd.sh'),
}

# The PKG holds Portal 2's Linux binaries recompiled for the PS4 from Steam build 25240193. The data must be
# that build's: Valve's later builds (27196539, 2026-11) changed every depot. download_depot with a manifest id
# fetches exactly that version, whatever Steam's current one is.
#   621: game data (portal2, portal2_dlc1, portal2_dlc2, platform, update, bin)   12.7 GB
#   661: Linux binaries (bin/linux32, portal2/bin/linux32): what the PKG was recompiled from
#   625-628: voices + text of one language (portal2_<lang>, portal2_dlc1_<lang>)  ~750 MB each
# (624 = Windows DLLs, 622/623/660 = other systems: not needed.)
BASE_DEPOTS = [(621, '9044256803759256265'), (661, '8940703274703023246')]
VOICE_DEPOTS = {'french': (625, '1128685895801277145'), 'german': (626, '6439173920052159773'),
                'spanish': (627, '4705364648410025995'), 'russian': (628, '1134745004760172192')}
# Folders of the game install that go to the console (others: Windows/Mac files, SDK, soundtrack).
BASE_FOLDERS = ['bin', 'platform', 'portal2', 'portal2_dlc1', 'portal2_dlc2', 'update']
# portal2/bin/linux32/client.so of build 25240193 (depot 661 manifest above): the version check.
CLIENT_SO_SHA256 = '9dd3792c3a12eeb9bfa6b6befe6340da20820287c9ac06189755515555fa8143'

# Portal 2's languages (folder suffix): (Spanish name, English name). Voices exist for VOICE_DEPOTS and english;
# the rest ship text only in portal2/resource (subtitles, menus), played with english voices.
LANGUAGES = {
    'english': ('Inglés', 'English'),
    'spanish': ('Español', 'Spanish'),
    'french': ('Francés', 'French'),
    'german': ('Alemán', 'German'),
    'russian': ('Ruso', 'Russian'),
    'latam': ('Español latinoamericano', 'Latin American Spanish'),
    'italian': ('Italiano', 'Italian'),
    'portuguese': ('Portugués', 'Portuguese'),
    'brazilian': ('Portugués de Brasil', 'Brazilian Portuguese'),
    'polish': ('Polaco', 'Polish'),
    'dutch': ('Neerlandés', 'Dutch'),
    'czech': ('Checo', 'Czech'),
    'hungarian': ('Húngaro', 'Hungarian'),
    'romanian': ('Rumano', 'Romanian'),
    'turkish': ('Turco', 'Turkish'),
    'swedish': ('Sueco', 'Swedish'),
    'danish': ('Danés', 'Danish'),
    'norwegian': ('Noruego', 'Norwegian'),
    'finnish': ('Finés', 'Finnish'),
    'ukrainian': ('Ucraniano', 'Ukrainian'),
    'bulgarian': ('Búlgaro', 'Bulgarian'),
    'greek': ('Griego', 'Greek'),
    'japanese': ('Japonés', 'Japanese'),
    'koreana': ('Coreano', 'Korean'),
    'schinese': ('Chino simplificado', 'Simplified Chinese'),
    'tchinese': ('Chino tradicional', 'Traditional Chinese'),
    'thai': ('Tailandés', 'Thai'),
}
# Languages the PS4 can pick by itself from its system language (runtime/ps4/session.c ps4_language);
# the others only as a fixed language.
PS4_SYSTEM_LANGUAGES = {'japanese', 'english', 'french', 'spanish', 'german', 'italian', 'dutch', 'portuguese',
                        'russian', 'koreana', 'tchinese', 'schinese', 'finnish', 'swedish', 'danish', 'norwegian',
                        'polish', 'brazilian', 'turkish', 'czech', 'hungarian', 'romanian', 'thai'}
# A text-only language gets this file in its portal2_<lang> folder: the PS4 picks a system language only when
# that folder has content (session.c has_content).
TEXT_MARKER = 'ps4_text_language.txt'


# ---------------------------------------------------------------- messages (Spanish or English, from the PC's locale)

def _pc_language():
    for v in ('LC_ALL', 'LC_MESSAGES', 'LANG'):
        if os.environ.get(v):
            return os.environ[v].lower()
    try:
        return (locale.getlocale()[0] or '').lower()
    except (ValueError, TypeError):
        return ''


ES = _pc_language().startswith(('es', 'spanish'))


def T(es, en):
    return es if ES else en


# Set by the window front end (launcher.py): no console to type into, a progress callback, prompts answered yes.
GUI = False
AUTO_YES = False
PROGRESS = None          # PROGRESS(fraction 0..1, text) during uploads
STEP = None              # STEP(name) when a phase starts: connect, download, check, upload_game, build, upload_app, finish


def phase(name):
    if STEP:
        STEP(name)


def no_window():
    """Process flags that keep a helper program from opening a console window under the windowed launcher."""
    return {'creationflags': 0x08000000} if GUI and platform.system() == 'Windows' else {}   # CREATE_NO_WINDOW


def run_logged(command):
    """Runs a helper and copies its output, line by line, to say(); returns its exit code."""
    process = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, **no_window())
    for raw in process.stdout:
        line = raw.decode('utf-8', 'replace').rstrip()
        if line:
            say(line)
    return process.wait()


def say(*a):
    print(*a, flush=True)


def ask(prompt, default=None):
    if GUI:
        sys.exit(T('Falta un dato: %s', 'Missing an answer: %s') % prompt)
    s = input('%s%s: ' % (prompt, ' [%s]' % default if default else '')).strip()
    return s or default


def yes(prompt, default=True):
    if GUI or AUTO_YES:
        return True if AUTO_YES else default
    hint = (T('S/n', 'Y/n') if default else T('s/N', 'y/N'))
    s = input('%s [%s]: ' % (prompt, hint)).strip().lower()
    return default if not s else s[0] in 'sy'


def lang_name(code):
    es, en = LANGUAGES.get(code, (code, code))
    return T(es, en)


def has_voices(code):
    return code == 'english' or code in VOICE_DEPOTS


# ---------------------------------------------------------------- SteamCMD

def tls_context():
    """Certificate store for HTTPS downloads; a frozen build may point SSL_CERT_FILE at a file it lacks."""
    context = ssl.create_default_context()
    bundle = os.environ.get('SSL_CERT_FILE')
    if bundle and os.path.isfile(bundle):
        context.load_verify_locations(bundle)
    return context


def steamcmd_path(work, saved=None):
    """Path of a SteamCMD program: one already on this computer if there is one, else Valve's, fetched now."""
    kind = STEAMCMD_ARCHIVE.get(platform.system())
    if not kind:
        sys.exit(T('SteamCMD no está disponible para %s.', 'SteamCMD is not available for %s.') % platform.system())
    url, program = kind
    known = [saved, os.path.join(work, 'steamcmd'), os.path.join(os.path.expanduser('~'), 'SourceEngPS4', 'steamcmd')]
    for folder in filter(None, known):
        if os.path.isfile(os.path.join(folder, program)):
            return os.path.join(folder, program)
    folder = os.path.join(work, 'steamcmd')
    os.makedirs(folder, exist_ok=True)
    archive = os.path.join(folder, url.rsplit('/', 1)[1])
    say(T('Bajando SteamCMD de Valve...', 'Downloading SteamCMD from Valve...'))
    try:
        with urllib.request.urlopen(url, timeout=60, context=tls_context()) as response, open(archive, 'wb') as out:
            shutil.copyfileobj(response, out, 1 << 20)
        shutil.unpack_archive(archive, folder)
    except (OSError, shutil.ReadError) as e:
        sys.exit(T('No se pudo bajar SteamCMD (%s).', 'Could not download SteamCMD (%s).') % e)
    finally:
        if os.path.exists(archive):
            os.remove(archive)
    path = os.path.join(folder, program)
    if program.endswith('.sh'):
        os.chmod(path, 0o755)
    # Its first run only updates SteamCMD itself: do it now, before any login prompt.
    say(T('SteamCMD se actualiza (solo la primera vez)...', 'SteamCMD updates itself (first time only)...'))
    subprocess.call([path, '+quit'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, **no_window())
    return path


def depot_dir(exe, depot):
    """Where download_depot puts a depot: always under SteamCMD's own folder (force_install_dir is ignored)."""
    return os.path.join(os.path.dirname(exe), 'steamapps', 'content', 'app_%d' % APP_ID, 'depot_%d' % depot)


def steamcmd_download(exe, user, depots, what):
    """Runs one SteamCMD session (one login) that downloads every (depot, manifest) of `depots`. The player
    answers SteamCMD's own password and Steam Guard prompts in this same window."""
    command = [exe, '+login', user]
    for depot, manifest in depots:
        command += ['+download_depot', str(APP_ID), str(depot), manifest]
    command.append('+quit')
    say('\n--- %s: SteamCMD ---' % what)
    if GUI:
        say(T('SteamCMD se abre en otra ventana: si pide tu contraseña o el código de Steam Guard, escribilo ahí.',
              'SteamCMD opens in another window: if it asks for your password or Steam Guard code, type it there.'))
    else:
        say(T('Si SteamCMD pide tu contraseña o el código de Steam Guard, escribilo ahí.',
              'If SteamCMD asks for your password or Steam Guard code, type it there.'))
    # Under the windowed launcher SteamCMD gets a console of its own, where the player types.
    own_console = {'creationflags': 0x00000010} if GUI and platform.system() == 'Windows' else {}   # CREATE_NEW_CONSOLE
    for attempt in range(3):
        code = subprocess.call(command, **own_console)
        if code >= 0 and code < 128:   # a crash shows up as a signal or 128+signal: try once more
            return code
        say(T('SteamCMD se cerró de golpe; lo abro otra vez.', 'SteamCMD crashed; starting it again.'))
    return code


# ---------------------------------------------------------------- checks (as the console reads the files)

def vpk_parts(directory_file):
    """(archive index, end offset) of every entry of a VPK directory file (formats 1 and 2)."""
    with open(directory_file, 'rb') as f:
        data = f.read()
    if len(data) < 12:
        raise ValueError('short')
    magic, version, tree_size = struct.unpack_from('<III', data)
    tree = {1: 12, 2: 28}.get(version)
    if magic != 0x55AA1234 or tree is None or tree + tree_size > len(data):
        raise ValueError('bad header')
    limit = tree + tree_size
    position = tree

    def text():
        nonlocal position
        stop = data.find(b'\0', position, limit)
        if stop < 0:
            raise ValueError('bad tree')
        value, position = data[position:stop], stop + 1
        return value
    while text():                  # extension
        while text():              # folder
            while text():          # file name
                if position + 18 > limit:
                    raise ValueError('bad tree')
                _, preload, archive, offset, length, _ = struct.unpack_from('<IHHIIH', data, position)
                position += 18 + preload
                yield archive, offset + length


def vpk_check(base):
    """base: path without "_dir.vpk" (".../portal2/pak01"). -> what is wrong with that archive set, or None."""
    name = '/'.join(base.replace(os.sep, '/').split('/')[-2:])
    if not os.path.isfile(base + '_dir.vpk'):
        return T('falta %s_dir.vpk', 'missing %s_dir.vpk') % name
    needed = {}
    try:
        for archive, end in vpk_parts(base + '_dir.vpk'):
            if archive != 0x7FFF:   # 0x7FFF: data inside the directory file itself
                needed[archive] = max(needed.get(archive, 0), end)
    except ValueError:
        return T('%s_dir.vpk está dañado', '%s_dir.vpk is damaged') % name
    for archive in sorted(needed):
        part = '%s_%03d.vpk' % (base, archive)
        if not os.path.isfile(part):
            return T('falta %s_%03d.vpk', 'missing %s_%03d.vpk') % (name, archive)
        if os.path.getsize(part) < needed[archive]:
            return T('%s_%03d.vpk está incompleto (¿descarga cortada?)', '%s_%03d.vpk is incomplete (download cut?)') \
                % (name, archive)
    return None


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for chunk in iter(lambda: f.read(1 << 20), b''):
            h.update(chunk)
    return h.hexdigest()


def find_in(roots, rel):
    """First root that holds rel (the console sees the union of the roots)."""
    for r in roots:
        if os.path.exists(os.path.join(r, rel)):
            return os.path.join(r, rel)
    return None


def check(base_roots, lang_roots, languages):
    """base_roots: folders laid out like /data/portal2/game (union); lang_roots: {lang: root}. -> problems."""
    bad = []
    client = find_in(base_roots, 'portal2/bin/linux32/client.so')
    if not client:
        bad.append(T('faltan los binarios Linux de Portal 2 (portal2/bin/linux32/client.so)',
                     "Portal 2's Linux binaries are missing (portal2/bin/linux32/client.so)"))
    elif sha256(client) != CLIENT_SO_SHA256:
        bad.append(T('los binarios Linux son de otra versión de Portal 2: el PKG necesita la build 25240193 '
                     '(este instalador la descarga sola si no usás --local)',
                     'the Linux binaries are from another Portal 2 version: the PKG needs build 25240193 '
                     '(the installer downloads it by itself without --local)'))
    for rel in ('bin/linux32/engine.so', 'bin/libMiles.so', 'portal2/gameinfo.txt', 'platform/resource'):
        if not find_in(base_roots, rel):
            bad.append(T('falta %s', 'missing %s') % rel)
    for folder in ('portal2', 'portal2_dlc1', 'portal2_dlc2', 'update'):
        root = find_in(base_roots, folder + '/pak01_dir.vpk')
        w = vpk_check(os.path.join(os.path.dirname(root), 'pak01') if root else
                      os.path.join(base_roots[0], folder, 'pak01'))
        if w:
            bad.append(w)
    for lang in languages:
        if lang in VOICE_DEPOTS:
            root = lang_roots.get(lang)
            for folder in ('portal2_' + lang, 'portal2_dlc1_' + lang):
                w = vpk_check(os.path.join(root or '__missing__', folder, 'pak01'))
                if w:
                    bad.append(w)
        elif lang != 'english' and not find_in(base_roots, 'portal2/resource/portal2_%s.txt' % lang):
            bad.append(T('faltan los textos de %s (portal2/resource/portal2_%s.txt)',
                         'the %s text is missing (portal2/resource/portal2_%s.txt)') % (lang_name(lang), lang))
    return bad


# ---------------------------------------------------------------- finding the PS4

def own_addresses():
    """This computer's IPv4 addresses on private networks."""
    found = set()
    try:
        for info in socket.getaddrinfo(socket.gethostname(), None, socket.AF_INET):
            found.add(info[4][0])
    except OSError:
        pass
    probe = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        probe.connect(('10.255.255.255', 1))   # no packet is sent: only picks the outgoing interface
        found.add(probe.getsockname()[0])
    except OSError:
        pass
    finally:
        probe.close()
    private = re.compile(r'^(10\.|192\.168\.|172\.(1[6-9]|2\d|3[01])\.)')
    return sorted(a for a in found if private.match(a))


def ftp_banner(host, timeout=0.5):
    """First line an FTP server on FTP_PORT says, or None."""
    try:
        with socket.create_connection((host, FTP_PORT), timeout=timeout) as connection:
            connection.settimeout(2)
            return connection.recv(256).decode('latin-1').strip() or None
    except OSError:
        return None


def find_ps4():
    """[(address, banner)] of the FTP servers on port FTP_PORT in this computer's /24 networks."""
    candidates = []
    for address in own_addresses():
        prefix = address.rsplit('.', 1)[0]
        candidates += ['%s.%d' % (prefix, n) for n in range(1, 255) if '%s.%d' % (prefix, n) != address]
    if not candidates:
        return []
    say(T('Buscando la PS4 en la red...', 'Looking for the PS4 on the network...'))
    with ThreadPoolExecutor(64) as pool:
        replies = dict(zip(candidates, pool.map(ftp_banner, candidates)))
    servers = [(a, b) for a, b in replies.items() if b and b.startswith('220')]
    return sorted(servers, key=lambda server: 'goldhen' not in server[1].lower())


def pick_ps4(saved):
    if saved and ftp_banner(saved, 2):
        say(T('PS4: %s', 'PS4: %s') % saved)
        return saved
    while True:
        servers = find_ps4()
        if len(servers) == 1:
            say(T('PS4 encontrada: %s', 'PS4 found: %s') % servers[0][0])
            return servers[0][0]
        for number, (address, banner) in enumerate(servers, 1):
            say('  %d) %s   %s' % (number, address, banner[:60]))
        if not servers:
            say(T('No encontré ninguna PS4. Prendé el FTP de GoldHEN (menú de GoldHEN > Server Settings > FTP) y\n'
                  'revisá que la PC y la PS4 estén en la misma red.',
                  'No PS4 found. Turn on GoldHEN\'s FTP server (GoldHEN menu > Server Settings > FTP) and check\n'
                  'that the PC and the PS4 are on the same network.'))
        answer = (ask(T('Número de la lista o IP de la PS4 (Enter: buscar de nuevo)',
                        'Number from the list or the PS4\'s IP (Enter: search again)')) or '').strip()
        if answer.isdigit() and 1 <= int(answer) <= len(servers):
            return servers[int(answer) - 1][0]
        if re.fullmatch(r'\d{1,3}(\.\d{1,3}){3}', answer):
            return answer


# ---------------------------------------------------------------- remembered answers (never passwords)

def load_settings(work):
    path = os.path.join(work, 'settings.json')
    if not os.path.isfile(path):
        return {}
    try:
        with open(path, encoding='utf-8') as f:
            value = json.load(f)
        return value if isinstance(value, dict) else {}
    except (OSError, ValueError):
        return {}


def save_settings(work, values):
    os.makedirs(work, exist_ok=True)
    with open(os.path.join(work, 'settings.json'), 'w', encoding='utf-8') as f:
        json.dump(values, f, indent=2)


# ---------------------------------------------------------------- languages

def parse_language_list(text):
    out = []
    for w in re.split(r'[\s,]+', text.strip().lower()):
        if not w:
            continue
        if w.isdigit() and 1 <= int(w) <= len(LANGUAGES):
            w = list(LANGUAGES)[int(w) - 1]
        if w not in LANGUAGES:
            return None, w
        if w not in out:
            out.append(w)
    return out, None


def pick_languages(last):
    say('\n' + T('Idiomas de Portal 2:', "Portal 2's languages:"))
    for i, code in enumerate(LANGUAGES, 1):
        if code == 'english':
            kind = T('voces y textos, siempre incluido', 'voices and text, always included')
        elif code in VOICE_DEPOTS:
            kind = T('voces y textos, ~750 MB', 'voices and text, ~750 MB')
        elif code == 'latam':
            kind = T('textos; voces en español si lo elegís también', 'text; spanish voices when spanish is chosen too')
        else:
            kind = T('textos y subtítulos, voces en inglés', 'text and subtitles, english voices')
        say('  %2d. %-28s %s' % (i, lang_name(code), kind))
    default = ','.join(l for l in last.get('languages', []) if l != 'english') or \
        ('spanish' if ES else '')
    while True:
        s = ask(T('¿Qué idiomas además del inglés? Números o nombres separados por coma (vacío = solo inglés)',
                  'Which languages besides english? Numbers or names, comma separated (empty = english only)'),
                default) or ''
        langs, bad = parse_language_list(s)
        if langs is not None:
            return ['english'] + [l for l in langs if l != 'english']
        say(T('No conozco el idioma "%s".', 'Unknown language "%s".') % bad)


def pick_game_language(languages, last):
    say('\n' + T('¿En qué idioma arranca el juego?', 'Which language does the game start in?'))
    say('  0. ' + T('El de la PS4 (Ajustes > Idioma), si está entre los instalados; si no, inglés',
                    "The PS4's own (Settings > Language), when it is installed; english otherwise"))
    for i, code in enumerate(languages, 1):
        say('  %d. %s' % (i, lang_name(code)))
    prev = last.get('game_language', 'auto')
    default = '0' if prev not in languages else str(languages.index(prev) + 1)
    while True:
        c = (ask(T('Número', 'Number'), default) or '0').strip().lower()
        if c in ('0', 'auto'):
            return 'auto'
        if c.isdigit() and 1 <= int(c) <= len(languages):
            return languages[int(c) - 1]
        if c in languages:
            return c


def launch_args_with_language(text, game_language, languages):
    """launch.args with the env:P2_LANGUAGE line set for game_language ('auto' = no line). Every other line
    (comments, the player's own arguments) is kept."""
    lines = [l for l in text.splitlines()
             if not re.match(r'\s*env:P2_(AUDIO_)?LANGUAGE=', l)
             and not l.startswith('# Language (installer)')]
    if not lines:
        lines = ['# Portal 2 PS4: extra game arguments, one per line; env:NAME=value sets a variable']
    if game_language != 'auto':
        lines.append('# Language (installer): remove the next line(s) to follow the PS4 system language')
        lines.append('env:P2_LANGUAGE=' + game_language)
        if game_language == 'latam' and 'spanish' in languages:
            lines.append('env:P2_AUDIO_LANGUAGE=spanish')
    return '\n'.join(lines) + '\n'


# ---------------------------------------------------------------- FTP (GoldHEN accepts any login)

class Console:
    """FTP session with the PS4 that reconnects when the connection drops."""

    def __init__(self, host):
        self.host = host
        self.ftp = None
        self.folders = set()
        self.open()

    def open(self):
        if self.ftp:
            try:
                self.ftp.close()
            except OSError:
                pass
        self.ftp = ftplib.FTP()
        self.ftp.connect(self.host, FTP_PORT, timeout=30)
        self.ftp.login()
        self.ftp.voidcmd('TYPE I')

    def size(self, path):
        try:
            return self.ftp.size(path)
        except ftplib.error_perm:
            return None

    def make_folders(self, folder):
        parts = [p for p in folder.split('/') if p]
        for n in range(1, len(parts) + 1):
            path = '/' + '/'.join(parts[:n])
            if path not in self.folders:
                try:
                    self.ftp.mkd(path)
                except ftplib.error_perm:
                    pass   # exists
                self.folders.add(path)

    def put(self, stream, path):
        self.make_folders(path.rsplit('/', 1)[0])
        self.ftp.storbinary('STOR ' + path, stream, 1 << 20)

    def get(self, path):
        data = io.BytesIO()
        self.ftp.retrbinary('RETR ' + path, data.write)
        return data.getvalue()

    def close(self):
        try:
            self.ftp.quit()
        except (OSError, ftplib.Error):
            pass


def ftp_connect(host):
    return Console(host)


def ftp_read(host, path):
    """Text of a file on the PS4, or None if it is not there."""
    try:
        console = Console(host)
        try:
            return console.get(path).decode('utf-8', 'replace')
        finally:
            console.close()
    except ftplib.error_perm:
        return None


def ftp_write(host, path, data):
    console = Console(host)
    try:
        console.put(io.BytesIO(data), path)
    finally:
        console.close()


def upload(host, uploads, force=False):
    """Sends [(local file, path on the PS4)]. A file already there with the same size is kept (so a cut
    upload resumes), unless force."""
    total = sum(os.path.getsize(local) for local, _ in uploads)
    say(T('\nSubiendo %d archivos (%.2f GB) a la PS4 (%s)...', '\nUploading %d files (%.2f GB) to the PS4 (%s)...')
        % (len(uploads), total / 1e9, host))
    console = Console(host)
    started, done, sent, kept = time.time(), 0, 0, 0
    for index, (local, remote) in enumerate(uploads, 1):
        size = os.path.getsize(local)
        for attempt in range(4):
            try:
                if not force and console.size(remote) == size:
                    kept += 1
                else:
                    with open(local, 'rb') as stream:
                        console.put(stream, remote)
                    sent += size
                break
            except (OSError, EOFError, ftplib.Error) as e:
                if attempt == 3:
                    sys.exit(T('\nFalló la subida de %s (%s). Volvé a abrir el instalador: sigue desde ahí.',
                               '\nUploading %s failed (%s). Run the installer again: it goes on from there.')
                             % (remote, e))
                time.sleep(3)
                console.open()
        done += size
        speed = sent / 1e6 / max(time.time() - started, 0.001)
        if PROGRESS:
            PROGRESS(done / max(total, 1), '%d/%d  %.1f MB/s' % (index, len(uploads), speed))
        else:
            print('\r  %3d%%  %d/%d  %.1f MB/s   ' % (done * 100 // max(total, 1), index, len(uploads), speed),
                  end='', flush=True)
    console.close()
    say(T('\nListo (%d archivos ya estaban en la PS4).', '\nDone (%d files were already on the PS4).') % kept)


def walk_files(local_dir, remote_dir):
    out = []
    for d, _, names in os.walk(local_dir):
        for n in sorted(names):
            if n.lower().endswith(('.tmp', '.bak')):  # left by running the game on a PC (--local)
                continue
            lp = os.path.join(d, n)
            out.append((lp, remote_dir + '/' + os.path.relpath(lp, local_dir).replace(os.sep, '/')))
    return out


# ---------------------------------------------------------------- building the game files (WSL / Linux)

def wsl_path(path):
    path = os.path.abspath(path)
    if platform.system() != 'Windows':
        return path
    return '/mnt/%s/%s' % (path[0].lower(), path[3:].replace('\\', '/'))


def wsl_distros():
    try:
        out = subprocess.run(['wsl.exe', '-l', '-q'], capture_output=True, timeout=60, **no_window()).stdout
    except (OSError, subprocess.SubprocessError):
        return None
    text = out.decode('utf-16-le', 'ignore') if b'\0' in out else out.decode('utf-8', 'ignore')
    return [l.strip().strip('\0') for l in text.splitlines() if l.strip().strip('\0')]


def need_wsl():
    distros = wsl_distros()
    if distros is not None and WSL_DISTRO in distros:
        return
    say(T('\nPara armar los archivos del juego hace falta WSL con %s (Linux dentro de Windows, gratis, de\n'
          'Microsoft). Se instala una sola vez y pide reiniciar la PC.',
          '\nBuilding the game files needs WSL with %s (Linux inside Windows, free, from Microsoft).\n'
          'It is installed once and needs a restart.') % WSL_DISTRO)
    if yes(T('¿Instalarlo ahora? (Windows pide permiso de administrador)',
             'Install it now? (Windows asks for administrator rights)')):
        subprocess.call(['powershell.exe', '-NoProfile', '-Command',
                         'Start-Process wsl.exe -Verb RunAs -Wait -ArgumentList "--install","-d","%s"' % WSL_DISTRO])
    sys.exit(T('\nCuando termine: reiniciá la PC, abrí "Ubuntu 24.04" una vez desde el menú Inicio (te pide un\n'
               'usuario y una contraseña nuevos, los que quieras) y volvé a abrir este instalador.',
               '\nWhen it is done: restart the PC, open "Ubuntu 24.04" once from the Start menu (it asks for a new\n'
               'user name and password, any you like) and run this installer again.'))


def source_dir():
    """This installer's source tree when it runs from a checkout (not the .exe)."""
    if getattr(sys, 'frozen', False):
        return None
    root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
    return root if os.path.isfile(os.path.join(root, 'tools/ps4/player/build_game_files.sh')) else None


def build_game_files(work, game_dirs, out, jobs=None):
    """Builds game.so, prep/, mods/, padspeaker/ into `out` from the player's game. game_dirs: [(local folder,
    name under the game)], merged into one Portal 2 folder for the build (symbolic links, no copy)."""
    windows = platform.system() == 'Windows'
    if platform.system() == 'Darwin':
        sys.exit(T('Armar los archivos del juego necesita Windows (WSL) o Linux; en Mac todavía no se puede.',
                   'Building the game files needs Windows (WSL) or Linux; not possible on a Mac yet.'))
    if windows:
        need_wsl()
    # WSL keeps its files in a virtual disk on the system drive (usually C:): the build grows it by
    # several GB (generated C, objects, compiler). A full system drive breaks WSL and Windows.
    system_drive = (os.environ.get('SystemDrive', 'C:') + '\\') if windows else work
    free = shutil.disk_usage(system_drive).free / 1e9
    if free < 8:
        sys.exit(T('Quedan %.1f GB libres en %s y el armado necesita unos 8 GB ahí (WSL guarda sus archivos en ese\n'
                   'disco). Liberá espacio y volvé a abrir el instalador.',
                   'Only %.1f GB free on %s; the build needs about 8 GB there (WSL keeps its files on that drive).\n'
                   'Free some space and run the installer again.') % (free, system_drive))
    base = WSL_WORK if windows else os.path.join(work, 'build')
    src = source_dir()
    lines = ['set -euo pipefail', 'W=%s' % sh(base), 'mkdir -p "$W"', 'rm -rf "$W/src" "$W/game"',
             'mkdir -p "$W/src" "$W/game"']
    if src:
        lines.append('tar -C %s --exclude=./build --exclude=./.git -cf - . | tar -C "$W/src" -xf -' % sh(wsl_path(src)))
    else:
        ref = 'heads/main' if VERSION == 'dev' else 'tags/' + VERSION
        lines.append('curl -fsSL %s | tar -xz --strip-components=1 -C "$W/src"'
                     % sh('https://github.com/%s/archive/refs/%s.tar.gz' % (REPO, ref)))
        lines.append('echo %s > "$W/src/VERSION"' % sh(VERSION))
    for local, name in game_dirs:
        lines.append('mkdir -p "$W/game/%s" && cp -rs %s/. "$W/game/%s/"' % (name, sh(wsl_path(local)), name))
    lines.append('find "$W/src" -name "*.sh" -exec chmod +x {} + ; chmod +x "$W/src/tools/ps4/hostbin/"*')
    lines.append('%sP2_WORK="$W/work" bash "$W/src/tools/ps4/player/build_game_files.sh" "$W/game" %s'
                 % ('P2_JOBS=%d ' % jobs if jobs else '', sh(wsl_path(out))))
    script = os.path.join(work, 'build_game_files.sh')
    with open(script, 'w', encoding='utf-8', newline='\n') as f:
        f.write('\n'.join(lines) + '\n')
    say(T('\n=== Armando los archivos del juego con tu copia de Portal 2 ===\n'
          'Instala lo necesario y recompila el juego para la PS4: tarda entre 30 minutos y 2 horas, y usa\n'
          'mucha memoria. Podés dejarlo solo. Si se corta, volvé a abrir el instalador.',
          '\n=== Building the game files from your Portal 2 ===\n'
          'Installs what it needs and recompiles the game for the PS4: 30 minutes to 2 hours, and a lot of\n'
          'memory. You can leave it alone. If it stops, run the installer again.'))
    if windows:
        cmd = ['wsl.exe', '-d', WSL_DISTRO, '-u', 'root', '--', 'bash', wsl_path(script)]
    else:
        cmd = (['bash'] if os.geteuid() == 0 else ['sudo', 'bash']) + [script]
    if run_logged(cmd) != 0 or not os.path.isfile(os.path.join(out, 'game.so')):
        sys.exit(T('\nNo se pudieron armar los archivos del juego (mirá el mensaje de arriba). Volvé a abrir el\n'
                   'instalador para reintentar.',
                   '\nThe game files could not be built (see the message above). Run the installer again to retry.'))


def sh(text):
    return "'" + str(text).replace("'", "'\\''") + "'"


def find_pkg(explicit):
    """A Portal 2 PKG given on the command line, or lying next to the installer."""
    if explicit:
        return explicit if os.path.isfile(explicit) else None
    here = os.path.dirname(os.path.abspath(sys.executable if getattr(sys, 'frozen', False) else sys.argv[0]))
    for d in (here, os.getcwd()):
        try:
            for n in sorted(os.listdir(d)):
                if n.lower().endswith('.pkg') and ('prtl' in n.lower() or 'portal' in n.lower()):
                    return os.path.join(d, n)
        except OSError:
            pass
    return None


# ---------------------------------------------------------------- main

def main(argv=None):
    global AUTO_YES
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--ps4', help='PS4 IP address (GoldHEN FTP on port %d)' % FTP_PORT)
    ap.add_argument('--steam-user', help='Steam login name (the password is typed into SteamCMD)')
    ap.add_argument('--languages', help='extra languages, comma separated: ' + ','.join(l for l in LANGUAGES
                                                                                        if l != 'english'))
    ap.add_argument('--game-language', help="'auto' (the PS4's language) or one of the installed languages")
    ap.add_argument('--work', default=os.path.join(os.path.expanduser('~'), 'Portal2PS4Installer'),
                    help='where settings and (if none is found) SteamCMD go (default: %(default)s)')
    ap.add_argument('--steamcmd', help='folder of an existing SteamCMD (its steamapps/content gets the downloads)')
    ap.add_argument('--local', metavar='DIR', help='use this Portal 2 folder (Linux build, laid out like '
                                                   '/data/portal2/game) instead of downloading the base game')
    ap.add_argument('--pkg', help='Portal 2 PKG to upload to %s (default: one next to the installer)' % REMOTE_PKG_DIR)
    ap.add_argument('--check-only', action='store_true', help='download/check, do not upload')
    ap.add_argument('--rebuild', action='store_true', help='build the game files again even if they are up to date')
    ap.add_argument('--jobs', type=int, help='compiler jobs for the game files (default: all cores)')
    ap.add_argument('--yes', action='store_true', help='answer yes to every question (upload the package...)')
    a = ap.parse_args(argv)
    AUTO_YES = AUTO_YES or a.yes

    say(T('Portal 2 para PS4: instalador de los archivos del juego\n',
          'Portal 2 for PS4: game files installer\n'))
    last = load_settings(a.work)

    # Questions first, downloads after: the player can leave it running.
    if a.languages is not None:
        langs, bad = parse_language_list(a.languages)
        if langs is None:
            sys.exit(T('Idioma desconocido: %s', 'Unknown language: %s') % bad)
        languages = ['english'] + [l for l in langs if l != 'english']
    else:
        languages = pick_languages(last)
    if a.game_language:
        game_language = a.game_language.lower()
        if game_language != 'auto' and game_language not in languages:
            sys.exit(T('--game-language tiene que ser auto o uno de: %s', '--game-language must be auto or one of: %s')
                     % ', '.join(languages))
    else:
        game_language = pick_game_language(languages, last)
    unreachable = [l for l in languages if l not in PS4_SYSTEM_LANGUAGES]
    if game_language == 'auto' and unreachable:
        say(T('Ojo: la PS4 no tiene %s como idioma del sistema; para jugar en ese idioma elegilo como idioma fijo.',
              'Note: the PS4 has no %s system language; to play in it, choose it as the fixed language.')
            % ', '.join(lang_name(l) for l in unreachable))

    host = None
    phase('connect')
    if not a.check_only:
        host = a.ps4 or pick_ps4(last.get('ps4'))
        try:
            ftp_connect(host).close()
        except ftplib.all_errors + (OSError,) as e:
            sys.exit(T('No puedo conectarme a la PS4 por FTP (%s). Prendé el FTP de GoldHEN y revisá la IP.',
                       'Cannot reach the PS4 over FTP (%s). Turn on the GoldHEN FTP server and check the IP.') % e)

    local = os.path.abspath(a.local) if a.local else None
    voice_langs = [l for l in languages if l in VOICE_DEPOTS]
    to_download = [] if local else list(BASE_DEPOTS)
    lang_roots = {}
    for l in voice_langs:
        if local and os.path.exists(os.path.join(local, 'portal2_' + l, 'pak01_dir.vpk')):
            lang_roots[l] = local
        else:
            to_download.append(VOICE_DEPOTS[l])
    user = None
    if to_download:
        user = a.steam_user or ask(T('Usuario de Steam (el nombre con que iniciás sesión)', 'Steam login name'),
                                   last.get('steam_user'))
        if not user:
            sys.exit(T('Hace falta el usuario de Steam.', 'A Steam login name is needed.'))
    save_settings(a.work, {**last, 'ps4': host or last.get('ps4'), 'steam_user': user or last.get('steam_user'),
                           'languages': languages, 'game_language': game_language,
                           'steamcmd': a.steamcmd or last.get('steamcmd')})

    base_roots = [local] if local else []
    phase('download')
    if to_download:
        exe = steamcmd_path(a.work, a.steamcmd or last.get('steamcmd'))
        try:
            free = shutil.disk_usage(os.path.dirname(exe)).free / 1e9
            if not local and free < NEED_GB:
                say(T('Ojo: quedan %.0f GB libres donde está SteamCMD (%s) y Portal 2 necesita ~%d GB.',
                      'Warning: %.0f GB free where SteamCMD is (%s); Portal 2 needs ~%d GB.')
                    % (free, os.path.dirname(exe), NEED_GB))
        except OSError:
            pass
        steamcmd_download(exe, user, to_download, 'Portal 2')
        missing = []
        for depot, _ in to_download:
            d = depot_dir(exe, depot)
            if not os.path.isdir(d) or not os.listdir(d):
                missing.append(depot)
        if missing:
            sys.exit(T('\nSteamCMD no descargó los depots %s.\n'
                       '  Si dijo "No subscription": esta cuenta de Steam no tiene Portal 2.\n'
                       '  Si no (red, espacio, Steam Guard): volvé a abrir el instalador, sigue donde quedó.',
                       '\nSteamCMD did not download depots %s.\n'
                       '  If it said "No subscription": this Steam account does not own Portal 2.\n'
                       '  Otherwise (network, disk space, Steam Guard): run the installer again, it continues.')
                     % ', '.join(map(str, missing)))
        if not local:
            base_roots = [depot_dir(exe, d) for d, _ in BASE_DEPOTS]
        for l in voice_langs:
            lang_roots.setdefault(l, depot_dir(exe, VOICE_DEPOTS[l][0]))

    phase('check')
    bad = check(base_roots, lang_roots, languages)
    if bad:
        sys.exit(T('Los archivos no están bien:\n  ', 'The files are not right:\n  ') + '\n  '.join(bad))
    say(T('\nArchivos comprobados: OK.', '\nFiles checked: OK.'))

    if a.check_only:
        say(T('Listo (sin subir nada: --check-only).', 'Done (nothing uploaded: --check-only).'))
        return 0

    phase('upload_game')
    uploads = []
    for root in base_roots:
        for folder in BASE_FOLDERS:
            if os.path.isdir(os.path.join(root, folder)):
                uploads += walk_files(os.path.join(root, folder), REMOTE_GAME + '/' + folder)
    for l in voice_langs:
        for folder in ('portal2_' + l, 'portal2_dlc1_' + l):
            uploads += walk_files(os.path.join(lang_roots[l], folder), REMOTE_GAME + '/' + folder)
    upload(host, uploads)

    # Text-only languages: a small file in portal2_<lang> lets the PS4 pick that system language.
    for l in languages:
        if not has_voices(l):
            ftp_write(host, '%s/portal2_%s/%s' % (REMOTE_GAME, l, TEXT_MARKER),
                      ('Portal 2 PS4: %s text (subtitles, menus) with english voices. Delete this folder to '
                       'stop using it.\n' % l).encode())

    old = ftp_read(host, REMOTE_ROOT + '/launch.args') or ''
    new = launch_args_with_language(old, game_language, languages)
    if new != old:
        ftp_write(host, REMOTE_ROOT + '/launch.args', new.encode('utf-8'))
    say(T('Idioma del juego: %s', 'Game language: %s') %
        (T('el de la PS4', "the PS4's") if game_language == 'auto' else lang_name(game_language)))

    # Game files (game.so, prep/, mods/, padspeaker/): built here from the player's own copy, never shipped.
    phase('build')
    app = os.path.join(a.work, 'app')
    stamp = {'version': VERSION, 'languages': sorted(l for l in languages if l in VOICE_DEPOTS)}
    stamp_path = os.path.join(a.work, 'app-build.json')
    try:
        with open(stamp_path, encoding='utf-8') as f:
            built = json.load(f) == stamp and os.path.isfile(os.path.join(app, 'game.so'))
    except (OSError, ValueError):
        built = False
    if built and not a.rebuild:
        say(T('\nArchivos del juego ya armados (%s).', '\nGame files already built (%s).') % app)
    else:
        game_dirs = [(os.path.join(root, folder), folder) for root in base_roots for folder in BASE_FOLDERS
                     if os.path.isdir(os.path.join(root, folder))]
        game_dirs += [(os.path.join(lang_roots[l], folder), folder) for l in voice_langs
                      for folder in ('portal2_' + l, 'portal2_dlc1_' + l)]
        build_game_files(a.work, game_dirs, app, a.jobs)
        with open(stamp_path, 'w', encoding='utf-8') as f:
            json.dump(stamp, f)
    phase('upload_app')
    files = [(l, r) for l, r in walk_files(app, REMOTE_APP) if not r.endswith('/version.txt')]
    local_version = open(os.path.join(app, 'version.txt'), encoding='utf-8').read() \
        if os.path.isfile(os.path.join(app, 'version.txt')) else ''
    same = (ftp_read(host, REMOTE_APP + '/version.txt') or None) == local_version and not a.rebuild
    upload(host, files, force=not same)
    ftp_write(host, REMOTE_APP + '/version.txt', local_version.encode('utf-8'))

    phase('finish')
    pkg = find_pkg(a.pkg)
    if pkg and yes(T('¿Subir también %s a %s (para instalarlo con GoldHEN)?', 'Also upload %s to %s (to install it '
                     'with GoldHEN)?') % (os.path.basename(pkg), REMOTE_PKG_DIR)):
        upload(host, [(pkg, REMOTE_PKG_DIR + '/' + os.path.basename(pkg))])
        say(T('En la PS4: Ajustes > Ajustes de depuración > Juego > Package Installer > %s',
              'On the PS4: Settings > Debug Settings > Game > Package Installer > %s') % os.path.basename(pkg))

    say(T('\nListo. Abrí Portal 2 en la PS4.', '\nDone. Start Portal 2 on the PS4.'))
    return 0


def run():
    if not sys.stdout.isatty():
        try:
            sys.stdout.reconfigure(encoding='utf-8', errors='replace')
        except (AttributeError, ValueError):
            pass
    try:
        result = main()
    except KeyboardInterrupt:
        result = T('\nInstalador cortado. Abrilo de nuevo para seguir.', '\nInstaller stopped. Run it again to go on.')
    except SystemExit as stop:
        result = stop.code
    if isinstance(result, str):
        print(result, flush=True)
        result = 1
    if getattr(sys, 'frozen', False):   # the .exe has its own window: keep it open to show the result
        try:
            input(T('\nEnter para salir.', '\nPress Enter to exit.'))
        except EOFError:
            pass
    sys.exit(result or 0)


if __name__ == '__main__':
    run()
