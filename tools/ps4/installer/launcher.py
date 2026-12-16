#!/usr/bin/env python3
"""Portal 2 for PS4: the installer's window (released as Portal2-PS4-Installer-Windows.exe).

A step-by-step front end for portal2_ps4_install.py, drawn around the package's red ring: welcome, PS4,
Steam, languages, then the installation with each stage ticked off as it finishes. SteamCMD opens its own
console window when it needs the Steam password or Steam Guard code, so this program never sees them.
"""
import os
import queue
import sys
import threading
import tkinter as tk
from tkinter import filedialog, ttk

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import portal2_ps4_install as core  # noqa: E402

T = core.T
BG = '#0e0e0f'          # make_launcher_art.py BACKGROUND
RED = '#e3262f'         # the ring
RED_DARK = '#7a1519'
TEXT = '#ededed'
MUTED = '#8d8d90'
DIM = '#4a4a4e'
LINE = '#232326'
WORK = os.path.join(os.path.expanduser('~'), 'Portal2PS4Installer')
HERE = getattr(sys, '_MEIPASS', os.path.dirname(os.path.abspath(__file__)))
FONT = 'Bahnschrift'    # Windows 10/11; Tk falls back to the default font elsewhere

TESTED = T('Probado en PS4 modelo base · firmware 12.50 · GoldHEN',
           'Tested on a base PS4 · firmware 12.50 · GoldHEN')
STAGES = [('connect', T('Conectar con la PS4', 'Connect to the PS4')),
          ('download', T('Bajar Portal 2 de Steam', 'Download Portal 2 from Steam')),
          ('check', T('Comprobar los archivos', 'Check the files')),
          ('upload_game', T('Subir el juego a la PS4', 'Upload the game to the PS4')),
          ('build', T('Armar los archivos para la PS4', 'Build the PS4 game files')),
          ('upload_app', T('Subir los archivos armados', 'Upload the built files')),
          ('finish', T('Idioma y paquete', 'Language and package'))]
# Shorter names for the language chips.
SHORT = {'latam': T('Español latino', 'Latin Spanish'), 'brazilian': T('Portugués (BR)', 'Portuguese (BR)'),
         'schinese': T('Chino simpl.', 'Chinese (simp.)'), 'tchinese': T('Chino trad.', 'Chinese (trad.)')}


class Output:
    """sys.stdout while the window is open: complete lines go to the event queue."""

    def __init__(self, events):
        self.events = events
        self.pending = ''

    def write(self, text):
        self.pending += text.replace('\r', '\n')
        while '\n' in self.pending:
            line, self.pending = self.pending.split('\n', 1)
            if line.strip():
                self.events.put(('log', line.rstrip()))
        return len(text)

    def flush(self):
        pass

    def isatty(self):
        return False


def label(parent, text='', size=11, color=TEXT, weight='', **kw):
    return tk.Label(parent, text=text, bg=BG, fg=color, font=(FONT, size, weight) if weight else (FONT, size),
                    justify='left', anchor='w', **kw)


def button(parent, text, command, primary=True):
    return tk.Button(parent, text=text, command=command, relief='flat', bd=0, cursor='hand2', padx=22, pady=8,
                     font=(FONT, 12, 'bold') if primary else (FONT, 10),
                     bg=RED if primary else LINE, fg='#ffffff' if primary else TEXT,
                     activebackground='#ff4a52' if primary else '#303034', activeforeground='#ffffff',
                     disabledforeground='#9a6064' if primary else DIM)


class Launcher:
    def __init__(self, root):
        self.root = root
        self.events = queue.Queue()
        sys.stdout = sys.stderr = Output(self.events)   # no console behind the window
        core.GUI = True
        self.settings = core.load_settings(WORK)
        self.ps4 = tk.StringVar(value=self.settings.get('ps4') or '')
        self.steam_user = tk.StringVar(value=self.settings.get('steam_user') or '')
        self.local = tk.StringVar()
        chosen = set(self.settings.get('languages') or ['english', 'spanish' if core.ES else 'english'])
        self.language_vars = {c: tk.BooleanVar(value=c in chosen or c == 'english') for c in core.LANGUAGES}
        self.game_language = self.settings.get('game_language', 'auto')
        self.stage = None

        root.title('Portal 2 PS4')
        root.configure(bg=BG)
        root.geometry('1000x700')
        root.resizable(False, False)
        self.style()
        try:
            self.art = tk.PhotoImage(file=os.path.join(HERE, 'launcher_art.png'))
            tk.Label(root, image=self.art, bg=BG, bd=0).place(x=0, y=0)
        except tk.TclError:
            pass
        self.rail = tk.Frame(root, bg=BG)
        self.rail.place(x=420, y=34)
        self.page = tk.Frame(root, bg=BG)
        self.page.place(x=420, y=96, width=550, height=575)
        self.show_welcome()
        root.after(100, self.poll)

    def style(self):
        s = ttk.Style(self.root)
        s.theme_use('clam')
        s.configure('Red.Horizontal.TProgressbar', troughcolor=LINE, background=RED, bordercolor=LINE,
                    lightcolor=RED, darkcolor=RED, thickness=6)
        s.configure('TCombobox', fieldbackground=LINE, background=LINE, foreground=TEXT, arrowcolor=TEXT,
                    bordercolor=LINE, lightcolor=LINE, darkcolor=LINE)
        s.map('TCombobox', fieldbackground=[('readonly', LINE)], foreground=[('readonly', TEXT)],
              selectbackground=[('readonly', LINE)], selectforeground=[('readonly', TEXT)])
        self.root.option_add('*TCombobox*Listbox.background', LINE)
        self.root.option_add('*TCombobox*Listbox.foreground', TEXT)
        self.root.option_add('*TCombobox*Listbox.selectBackground', RED)

    # ------------------------------------------------------------ frame of every page

    def steps(self, current):
        for child in self.rail.winfo_children():
            child.destroy()
        names = ['PS4', 'Steam', T('Idiomas', 'Languages'), T('Instalar', 'Install')]
        for n, name in enumerate(names, 1):
            color = RED if n == current else (TEXT if n < current else DIM)
            label(self.rail, '%02d  %s' % (n, name.upper()), 10, color, 'bold').pack(side='left', padx=(0, 26))

    def clear(self, step):
        for child in self.page.winfo_children():
            child.destroy()
        self.steps(step)
        return self.page

    def heading(self, page, title, text=None):
        label(page, title, 24, TEXT).pack(anchor='w')
        if text:
            label(page, text, 11, MUTED, wraplength=530).pack(anchor='w', pady=(6, 0))

    def footer(self, page, back=None, next_text=None, next_command=None):
        bar = tk.Frame(page, bg=BG)
        bar.pack(side='bottom', fill='x')
        if back:
            button(bar, T('← Atrás', '← Back'), back, primary=False).pack(side='left')
        if next_command:
            button(bar, next_text, next_command).pack(side='right')
        return bar

    def entry(self, parent, variable, width=24):
        e = tk.Entry(parent, textvariable=variable, width=width, bg=LINE, fg=TEXT, insertbackground=TEXT,
                     relief='flat', font=(FONT, 13), highlightthickness=1, highlightbackground=LINE,
                     highlightcolor=RED)
        e.pack(anchor='w', ipady=6, ipadx=6)
        return e

    # ------------------------------------------------------------ pages

    def show_welcome(self):
        page = self.clear(0)
        label(page, 'PORTAL 2', 40, TEXT, 'bold').pack(anchor='w', pady=(30, 0))
        label(page, T('para PlayStation 4', 'for PlayStation 4'), 16, RED).pack(anchor='w')
        label(page, T('Este programa pasa tu copia de Portal 2 de Steam a una PS4 con GoldHEN: la baja, '
                      'arma lo que la consola necesita y lo sube por la red.',
                      'This program puts your Steam copy of Portal 2 on a PS4 with GoldHEN: it downloads it, '
                      'builds what the console needs and sends it over the network.'),
              12, MUTED, wraplength=500).pack(anchor='w', pady=(26, 0))
        label(page, TESTED, 10, DIM).pack(anchor='w', pady=(18, 0))
        self.footer(page, None, T('Empezar  →', 'Start  →'), self.show_ps4)

    def show_ps4(self):
        page = self.clear(1)
        self.heading(page, T('Tu PS4', 'Your PS4'),
                     T('En la PS4 prendé el FTP de GoldHEN: menú de GoldHEN → Server Settings → FTP. La PC y la '
                       'PS4 tienen que estar en la misma red.',
                       "On the PS4 turn on GoldHEN's FTP: GoldHEN menu → Server Settings → FTP. The PC and the "
                       'PS4 must be on the same network.'))
        box = tk.Frame(page, bg=BG)
        box.pack(anchor='w', pady=(30, 0))
        label(box, T('Dirección IP', 'IP address'), 10, MUTED).pack(anchor='w', pady=(0, 4))
        self.entry(box, self.ps4, 18)
        row = tk.Frame(box, bg=BG)
        row.pack(anchor='w', pady=(12, 0))
        self.search_button = button(row, T('Buscar en la red', 'Search the network'), self.search, primary=False)
        self.search_button.pack(side='left')
        self.ps4_note = label(row, '', 10, MUTED)
        self.ps4_note.pack(side='left', padx=(14, 0))
        self.footer(page, self.show_welcome, T('Siguiente  →', 'Next  →'), self.after_ps4)
        if not self.ps4.get():
            self.search()

    def after_ps4(self):
        if not self.ps4.get().strip():
            self.ps4_note.configure(text=T('Falta la IP de la PS4.', "The PS4's IP is missing."), fg=RED)
            return
        self.show_steam()

    def show_steam(self):
        page = self.clear(2)
        self.heading(page, 'Steam',
                     T('Tu usuario de Steam, el que usás para iniciar sesión. La contraseña y el código de Steam '
                       'Guard se escriben en la ventana de SteamCMD que se abre durante la instalación: este '
                       'programa no los ve.',
                       'Your Steam login name. The password and Steam Guard code go into the SteamCMD window that '
                       'opens during the installation: this program never sees them.'))
        box = tk.Frame(page, bg=BG)
        box.pack(anchor='w', pady=(30, 0))
        label(box, T('Usuario de Steam', 'Steam user'), 10, MUTED).pack(anchor='w', pady=(0, 4))
        self.entry(box, self.steam_user, 26)
        row = tk.Frame(page, bg=BG)
        row.pack(anchor='w', pady=(30, 0))
        button(row, T('Ya tengo Portal 2 bajado…', 'I already have Portal 2…'), self.pick_local, primary=False) \
            .pack(side='left')
        label(page, '', 10, MUTED, textvariable=self.local, wraplength=500).pack(anchor='w', pady=(8, 0))
        self.steam_note = label(page, '', 10, RED)
        self.steam_note.pack(anchor='w', pady=(8, 0))
        self.footer(page, self.show_ps4, T('Siguiente  →', 'Next  →'), self.after_steam)

    def pick_local(self):
        folder = filedialog.askdirectory(title=T('Carpeta de Portal 2 (versión Linux, como /data/portal2/game)',
                                                 'Portal 2 folder (Linux build, laid out like /data/portal2/game)'))
        self.local.set(folder or '')

    def after_steam(self):
        if not self.steam_user.get().strip() and not self.local.get():
            self.steam_note.configure(text=T('Falta tu usuario de Steam.', 'Your Steam user is missing.'))
            return
        self.show_languages()

    def show_languages(self):
        page = self.clear(3)
        self.heading(page, T('Idiomas', 'Languages'))
        for title, voiced in ((T('CON VOCES Y TEXTOS', 'VOICES AND TEXT'), True),
                              (T('SOLO TEXTOS Y SUBTÍTULOS · VOCES EN INGLÉS', 'TEXT AND SUBTITLES · ENGLISH VOICES'),
                               False)):
            label(page, title, 9, MUTED, 'bold').pack(anchor='w', pady=(12, 5))
            grid = tk.Frame(page, bg=BG)
            grid.pack(anchor='w')
            codes = sorted((c for c in core.LANGUAGES if core.has_voices(c) == voiced),
                           key=lambda c: (c != 'english', core.lang_name(c)))
            for n, code in enumerate(codes):
                chip = tk.Checkbutton(grid, text=SHORT.get(code, core.lang_name(code)), variable=self.language_vars[code],
                                      indicatoron=False, relief='flat', bd=0, cursor='hand2',
                                      font=(FONT, 9), width=12, pady=3,
                                      bg=LINE, fg=TEXT, selectcolor=RED_DARK, activebackground='#303034',
                                      activeforeground=TEXT, command=self.languages_changed)
                if code == 'english':
                    chip.configure(state='disabled', disabledforeground=TEXT)
                chip.grid(row=n // 4, column=n % 4, padx=(0, 5), pady=2, sticky='w')
        row = tk.Frame(page, bg=BG)
        row.pack(anchor='w', pady=(14, 0))
        label(row, T('El juego arranca en', 'The game starts in'), 10, MUTED).pack(side='left', padx=(0, 10))
        self.game_language_box = ttk.Combobox(row, state='readonly', width=30, font=(FONT, 10))
        self.game_language_box.pack(side='left')
        self.game_language_box.bind('<<ComboboxSelected>>', lambda e: self.remember_game_language())
        self.languages_changed()
        self.footer(page, self.show_steam, T('Instalar  →', 'Install  →'), self.start_install)

    def languages_changed(self):
        chosen = [c for c in core.LANGUAGES if self.language_vars[c].get()]
        self.game_codes = ['auto'] + chosen
        self.game_language_box['values'] = [T('el idioma de la PS4', "the PS4's language")] + \
            [core.lang_name(c) for c in chosen]
        keep = self.game_language if self.game_language in self.game_codes else 'auto'
        self.game_language_box.current(self.game_codes.index(keep))

    def remember_game_language(self):
        self.game_language = self.game_codes[self.game_language_box.current()]

    # ------------------------------------------------------------ installation

    def start_install(self):
        if hasattr(self, 'game_language_box') and self.game_language_box.winfo_exists():
            self.remember_game_language()
        page = self.clear(4)
        self.heading(page, T('Instalando', 'Installing'))
        self.stage_rows = {}
        rows = tk.Frame(page, bg=BG)
        rows.pack(anchor='w', fill='x', pady=(18, 0))
        for key, name in STAGES:
            row = tk.Frame(rows, bg=BG)
            row.pack(anchor='w', fill='x', pady=3)
            mark = tk.Canvas(row, width=18, height=18, bg=BG, highlightthickness=0)
            mark.pack(side='left')
            text = label(row, name, 12, DIM)
            text.pack(side='left', padx=(10, 0))
            self.stage_rows[key] = (mark, text)
            self.draw_mark(key, 'pending')
        self.bar = ttk.Progressbar(page, style='Red.Horizontal.TProgressbar', mode='indeterminate', length=530)
        self.bar.pack(anchor='w', pady=(22, 0))
        self.bar.start(12)
        self.detail = label(page, '', 10, MUTED, wraplength=530)
        self.detail.pack(anchor='w', pady=(8, 0))
        self.log_box = tk.Text(page, height=7, bg='#141416', fg=MUTED, relief='flat', font=('Consolas', 8),
                               wrap='word', padx=6, pady=4, state='disabled')
        bar = self.footer(page)
        self.details_button = button(bar, T('Ver detalles', 'Show details'), self.toggle_log, primary=False)
        self.details_button.pack(side='left')
        self.stage = None
        argv = ['--ps4', self.ps4.get().strip(), '--work', WORK, '--yes',
                '--languages', ','.join(c for c in core.LANGUAGES if self.language_vars[c].get() and c != 'english'),
                '--game-language', self.game_language]
        if self.steam_user.get().strip():
            argv += ['--steam-user', self.steam_user.get().strip()]
        if self.local.get():
            argv += ['--local', self.local.get()]
        threading.Thread(target=self.run_core, args=(argv,), daemon=True).start()

    def draw_mark(self, key, state):
        mark, text = self.stage_rows[key]
        mark.delete('all')
        if state == 'done':
            mark.create_oval(2, 2, 16, 16, fill=RED, outline=RED)
            mark.create_line(5, 9, 8, 12, 13, 6, fill='#ffffff', width=2)
            text.configure(fg=TEXT)
        elif state == 'current':
            mark.create_oval(2, 2, 16, 16, outline=RED, width=3)
            text.configure(fg=TEXT)
        elif state == 'failed':
            mark.create_oval(2, 2, 16, 16, fill=RED_DARK, outline=RED)
            mark.create_line(6, 6, 12, 12, fill='#ffffff', width=2)
            mark.create_line(12, 6, 6, 12, fill='#ffffff', width=2)
            text.configure(fg=RED)
        else:
            mark.create_oval(4, 4, 14, 14, outline=DIM, width=1)
            text.configure(fg=DIM)

    def enter_stage(self, key):
        keys = [k for k, _ in STAGES]
        for k in keys[:keys.index(key)]:
            self.draw_mark(k, 'done')
        self.stage = key
        self.draw_mark(key, 'current')
        self.bar.stop()
        self.bar.configure(mode='indeterminate')
        self.bar.start(12)
        self.detail.configure(text='', fg=MUTED)

    def toggle_log(self):
        if self.log_box.winfo_ismapped():
            self.log_box.pack_forget()
            self.details_button.configure(text=T('Ver detalles', 'Show details'))
        else:
            self.log_box.pack(anchor='w', fill='x', pady=(10, 0))
            self.details_button.configure(text=T('Ocultar detalles', 'Hide details'))

    def run_core(self, argv):
        core.PROGRESS = lambda fraction, text: self.events.put(('progress', fraction, text))
        core.STEP = lambda name: self.events.put(('stage', name))
        try:
            result = core.main(argv)
        except SystemExit as stop:
            result = stop.code
        except Exception as e:   # shown to the player instead of a silent stop
            result = '%s: %s' % (type(e).__name__, e)
        sys.stdout.write('\n')
        self.events.put(('done', result))

    def poll(self):
        try:
            while True:
                event = self.events.get_nowait()
                if event[0] == 'log':
                    self.add_log(event[1])
                elif event[0] == 'stage':
                    self.enter_stage(event[1])
                elif event[0] == 'progress':
                    if str(self.bar.cget('mode')) != 'determinate':
                        self.bar.stop()
                        self.bar.configure(mode='determinate', maximum=1000)
                    self.bar['value'] = event[1] * 1000
                    self.detail.configure(text='%d%%   %s' % (event[1] * 100, event[2]))
                elif event[0] == 'found':
                    self.found(event[1])
                elif event[0] == 'done':
                    self.finished(event[1])
        except queue.Empty:
            pass
        self.root.after(80, self.poll)

    def add_log(self, line):
        if not getattr(self, 'log_box', None) or not self.log_box.winfo_exists():
            return
        self.log_box.configure(state='normal')
        self.log_box.insert('end', line + '\n')
        self.log_box.see('end')
        self.log_box.configure(state='disabled')
        if self.stage and str(self.bar.cget('mode')) != 'determinate':
            self.detail.configure(text=line.strip('=-> ')[:110])

    def finished(self, result):
        self.bar.stop()
        if result in (None, 0):
            self.show_done()
            return
        if self.stage:
            self.draw_mark(self.stage, 'failed')
        message = result if isinstance(result, str) else T('Falló (código %s).', 'Failed (code %s).') % result
        self.bar.configure(mode='determinate', value=0)
        self.detail.configure(text=message.strip(), fg=RED)
        button(self.details_button.master, T('Reintentar', 'Retry'), self.start_install).pack(side='right')

    def show_done(self):
        page = self.clear(5)
        label(page, T('Listo.', 'Done.'), 36, TEXT, 'bold').pack(anchor='w', pady=(30, 0))
        label(page, T('Portal 2 ya está en tu PS4. Falta instalar el paquete:',
                      'Portal 2 is on your PS4. Now install the package:'), 12, MUTED,
              wraplength=520).pack(anchor='w', pady=(14, 0))
        steps = [T('Ajustes → Ajustes de depuración → Juego → Package Installer.',
                   'Settings → Debug Settings → Game → Package Installer.'),
                 T('Elegí Portal 2 PS4 e instalalo.', 'Pick Portal 2 PS4 and install it.'),
                 T('Abrilo desde la pantalla de inicio.', 'Start it from the home screen.')]
        for n, text in enumerate(steps, 1):
            row = tk.Frame(page, bg=BG)
            row.pack(anchor='w', pady=(14 if n == 1 else 6, 0))
            label(row, '%d' % n, 14, RED, 'bold').pack(side='left', padx=(0, 12))
            label(row, text, 12, TEXT, wraplength=480).pack(side='left')
        label(page, T('Para sumar un idioma o actualizar, abrí este programa otra vez.',
                      'To add a language or update, open this program again.'), 10, DIM,
              wraplength=520).pack(anchor='w', pady=(28, 0))
        self.footer(page, None, T('Cerrar', 'Close'), self.root.destroy)

    # ------------------------------------------------------------ PS4 search

    def search(self):
        self.search_button.configure(state='disabled')
        self.ps4_note.configure(text=T('Buscando…', 'Searching…'), fg=MUTED)
        threading.Thread(target=lambda: self.events.put(('found', core.find_ps4())), daemon=True).start()

    def found(self, servers):
        if not self.search_button.winfo_exists():
            return
        self.search_button.configure(state='normal')
        if servers:
            self.ps4.set(servers[0][0])
            self.ps4_note.configure(text=T('PS4 encontrada', 'PS4 found'), fg=TEXT)
        else:
            self.ps4_note.configure(text=T('No la encontré: ¿está prendido el FTP?', 'Not found: is the FTP on?'),
                                    fg=RED)


def main():
    if sys.platform == 'win32':
        try:
            import ctypes
            ctypes.windll.shcore.SetProcessDpiAwareness(1)   # sharp text on scaled screens
        except (AttributeError, OSError):
            pass
    root = tk.Tk()
    try:
        root.iconphoto(True, tk.PhotoImage(file=os.path.join(HERE, 'launcher_icon.png')))
    except tk.TclError:
        pass
    Launcher(root)
    root.mainloop()


if __name__ == '__main__':
    main()
