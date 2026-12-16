# Offline menus: hides every online option of Portal 2's menus and keeps the local ones.
# Writes edited copies of the game's own menu files into <pak dir> (packed into
# update/pak02_dir.vpk by build_mods.py). None of the game's files is modified.
#   python -I offline_menus.py GAME_DIR <pak dir>
#
# What changes (the game runs as the PC build, so the [!$GAMECONSOLE] entries are the
# ones on screen):
#   main menu  (portal2_dlc2 mainmenu_new.res, the file client.so loads): "Community test
#              chambers" (Steam Workshop and the chamber editor, which needs the
#              vbsp/vvis/vrad programs the PS4 cannot start) and the store button are
#              hidden. Single player, Co-op, Options, Extras and Quit stay. Co-op itself
#              starts split screen directly: runtime/ps4/coop_menu.c (native override).
#   co-op      (portal2 startcoopgame.res, only reached with P2_NATIVE_COOP_SPLITSCREEN=0
#              and not on the PC's "Standard" path): "Play online" hidden.
#   extras     (portal2_dlc2 scripts/extras.txt): the comic entry (opens a web page) is
#              removed; videos and the e1912 map stay.
#
# A hidden button is not removed (the menu code looks buttons up by name): it becomes
# invisible, disabled, off screen, with no command, and the visible buttons' up/down
# navigation skips it. A hidden button that still got the focus does nothing and its
# up/down lead back to a visible button. The co-op dialog's hidden "Play online" runs the
# split screen command, in case the dialog code focuses it first.
#
# Not covered: the pause menus (ingamemainmenu*.res, "Leaderboards" in challenge mode).
# Their newest copies live in update/pak01_dir.vpk, and the file system searches
# update/pak01 before our update/pak02 (filesystem_stdio AddVPKFile appends each
# pakNN_dir.vpk in order).
import os, re, sys
here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, here)
import vpk

LINE = re.compile(r'^(\s*)"([^"]*)"(?:\s+"([^"]*)")?\s*(\[[^\]]*\])?\s*(//.*)?$')

class Block:
    def __init__(self, name, start):
        self.name, self.start, self.end = name, start, None   # start: name line, end: '}' line
        self.children, self.keys = [], []                     # keys: (line index, key)

def parse(lines):
    """KeyValues tree of a .res file (one token pair per line, as Valve writes them)."""
    root, stack, pending = Block('', -1), [], None
    stack.append(root)
    for i, raw in enumerate(lines):
        s = raw.split('//')[0].strip() if not raw.strip().startswith('"') else raw.strip()
        if s == '{':
            if pending is None: raise ValueError('line %d: { without a name' % (i + 1))
            stack[-1].children.append(pending); stack.append(pending); pending = None
        elif s == '}':
            stack.pop().end = i
        elif s.startswith('"'):
            m = LINE.match(raw)
            if not m: raise ValueError('line %d: cannot parse %r' % (i + 1, raw))
            if m.group(3) is None: pending = Block(m.group(2), i)
            else: stack[-1].keys.append((i, m.group(2)))
    if len(stack) != 1 or pending is not None: raise ValueError('unbalanced braces')
    return root

def find(block, *path):
    for name in path:
        hits = [c for c in block.children if c.name.lower() == name.lower()]
        if len(hits) != 1: raise KeyError('%s: %d matches' % ('/'.join(path), len(hits)))
        block = hits[0]
    return block

class ResFile:
    def __init__(self, text):
        self.lines = text.replace('\r\n', '\n').split('\n')
    def set(self, path, key, value):
        """Every line of `key` directly in the block (all [$condition] variants) becomes one
        unconditional line with `value`; added after the opening brace when missing."""
        b = find(parse(self.lines), *path)
        hits = [i for i, k in b.keys if k.lower() == key.lower()]
        indent = re.match(r'\s*', self.lines[b.start]).group(0) + '\t'
        new = '%s"%s"\t\t"%s"' % (indent, key, value)
        if hits:
            self.lines[hits[0]] = new
            for i in reversed(hits[1:]): del self.lines[i]
        else:
            self.lines.insert(b.start + 2, new)
    def hide(self, path, nav, command=''):
        """Invisible, disabled, off screen; also inside its ?condition sub-blocks."""
        for k, v in (('xpos', '-2000'), ('ypos', '-2000'), ('visible', '0'), ('enabled', '0'),
                     ('navUp', nav), ('navDown', nav), ('command', command),
                     ('tooltiptext', ''), ('disabled_tooltiptext', '')):
            b = find(parse(self.lines), *path)
            if k in ('tooltiptext', 'disabled_tooltiptext') and not any(x.lower() == k.lower() for _, x in b.keys):
                continue
            self.set(path, k, v)
        for sub in find(parse(self.lines), *path).children:
            for k in ('visible', 'enabled'):
                if any(x.lower() == k for _, x in find(parse(self.lines), *path, sub.name).keys):
                    self.set(list(path) + [sub.name], k, '0')
    def delete(self, path):
        b = find(parse(self.lines), *path)
        del self.lines[b.start:b.end + 1]
    def text(self):
        parse(self.lines)   # still well formed
        return '\n'.join(self.lines).replace('\n', '\r\n')

def read_vpk(game, folder, name):
    out = os.path.join(os.environ.get('TEMP', '/tmp'), 'p2_offline_menus.tmp')
    if not vpk.extract(os.path.join(game, folder, 'pak01_dir.vpk'), name, out):
        raise FileNotFoundError('%s not in %s/pak01_dir.vpk' % (name, folder))
    data = open(out, 'rb').read().decode('utf-8'); os.unlink(out)
    return data

def write(pak, name, text):
    path = os.path.join(pak, name)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    open(path, 'wb').write(text.encode('utf-8'))
    print('offline menus:', name)

def main_menu(game):
    # client.so loads Resource/UI/BaseModUI/mainmenu_new.res (portal2_dlc2; mainmenu.res is
    # unused). PC layout: Solo 198, Co-op 228, Community 258, Options 288, Extras 318,
    # Quit 348, store bitmap 378. Community and store hidden, the rest moves up one row.
    r = ResFile(read_vpk(game, 'portal2_dlc2', 'resource/ui/basemodui/mainmenu_new.res'))
    M = 'Resource/UI/MainMenu.res'
    for name in ('BtnCommunity', 'BtnEconUI'):
        r.hide([M, name], 'BtnPlaySolo')
    r.set([M, 'BtnPlaySolo'], 'navUp', 'BtnQuit')
    r.set([M, 'BtnCoOp'], 'navDown', 'BtnOptions')
    r.set([M, 'BtnOptions'], 'navUp', 'BtnCoOp')
    r.set([M, 'BtnQuit'], 'navDown', 'BtnPlaySolo')
    for name, y in (('BtnOptions', 258), ('BtnExtras', 288), ('BtnQuit', 318)):
        r.set([M, name], 'ypos', str(y))
    return r.text()

def coop_menu(game):
    r = ResFile(read_vpk(game, 'portal2', 'resource/ui/basemodui/startcoopgame.res'))
    S = 'Resource/UI/StartCoopGame.res'
    r.hide([S, 'BtnPlayOnline'], 'BtnPlaySplitscreen', command='BtnPlaySplitscreen')
    r.set([S, 'BtnPlayOnline'], 'labelText', '#Portal2UI_PlaySplitscreen')
    r.set([S, 'BtnPlaySplitscreen'], 'ypos', '25')
    r.set([S, 'BtnPlaySplitscreen'], 'navUp', 'BtnPlaySplitscreen')
    r.set([S, 'BtnPlaySplitscreen'], 'navDown', 'BtnPlaySplitscreen')
    return r.text()

def extras(game):
    path = os.path.join(game, 'portal2_dlc2', 'scripts', 'extras.txt')
    r = ResFile(open(path, 'rb').read().decode('utf-8'))
    r.delete(['Extras', 'comic'])
    return r.text()

if __name__ == '__main__':
    game, pak = sys.argv[1], sys.argv[2]
    write(pak, 'resource/ui/basemodui/mainmenu_new.res', main_menu(game))
    write(pak, 'resource/ui/basemodui/startcoopgame.res', coop_menu(game))
    write(pak, 'scripts/extras.txt', extras(game))
