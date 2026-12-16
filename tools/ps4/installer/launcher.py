#!/usr/bin/env python3
"""Portal 2 for PS4: the installer's window (released as Portal2-PS4-Installer-Windows.exe).

A front end for portal2_ps4_install.py: the player fills in the PS4, the Steam account and the languages,
presses Install, and follows the steps, the progress bar and the log here. SteamCMD opens its own console
window when it needs the Steam password or Steam Guard code, so this program never sees them.
"""
import os
import queue
import sys
import threading
import tkinter as tk
from tkinter import filedialog, messagebox, ttk

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import portal2_ps4_install as core  # noqa: E402

T = core.T
BG, PANEL, TEXT, MUTED = '#101418', '#1a2027', '#e8edf2', '#8a96a3'
BLUE, ORANGE = '#3fa9f5', '#ff9a2e'
WORK = os.path.join(os.path.expanduser('~'), 'Portal2PS4Installer')
# What the project has been tested on (README.md "Status" has the details).
TESTED_ES = ('Probado en: PS4 modelo base (no Pro), firmware 12.50, GoldHEN.   Rendimiento: menús 60 fps, '
             'campaña 38-59 fps, co-op en pantalla dividida 15-25 fps.')
TESTED_EN = ('Tested on: base PS4 (not Pro), firmware 12.50, GoldHEN.   Performance: menus 60 fps, '
             'campaign 38-59 fps, split-screen co-op 15-25 fps.')


class Output:
    """sys.stdout of the worker thread: lines go to the window's log."""

    def __init__(self, events):
        self.events = events
        self.pending = ''

    def write(self, text):
        self.pending += text.replace('\r', '\n')
        while '\n' in self.pending:
            line, self.pending = self.pending.split('\n', 1)
            if line.strip():
                self.events.put(('log', line))
        return len(text)

    def flush(self):
        pass

    def isatty(self):
        return False


class Launcher:
    def __init__(self, root):
        self.root = root
        self.events = queue.Queue()
        self.busy = False
        # No console behind the window: everything printed goes to the log (also from search threads).
        sys.stdout = sys.stderr = Output(self.events)
        core.GUI = True
        self.settings = core.load_settings(WORK)
        root.title('Portal 2 PS4')
        root.configure(bg=BG)
        root.minsize(820, 700)
        self.style()
        self.build()
        root.after(100, self.poll)

    # ------------------------------------------------------------ look

    def style(self):
        s = ttk.Style(self.root)
        s.theme_use('clam')
        s.configure('.', background=BG, foreground=TEXT, fieldbackground=PANEL, font=('Segoe UI', 10))
        s.configure('Panel.TFrame', background=PANEL)
        s.configure('Panel.TLabel', background=PANEL, foreground=TEXT)
        s.configure('Muted.TLabel', background=PANEL, foreground=MUTED, font=('Segoe UI', 9))
        s.configure('Head.TLabel', background=PANEL, foreground=BLUE, font=('Segoe UI Semibold', 11))
        s.configure('Panel.TCheckbutton', background=PANEL, foreground=TEXT)
        s.map('Panel.TCheckbutton', background=[('active', PANEL)])
        s.configure('Voice.TCheckbutton', background=PANEL, foreground=ORANGE)
        s.map('Voice.TCheckbutton', background=[('active', PANEL)])
        s.configure('TEntry', foreground=TEXT, insertcolor=TEXT)
        s.configure('TCombobox', foreground=TEXT, arrowcolor=TEXT, background='#2a333d')
        s.map('TCombobox', fieldbackground=[('readonly', PANEL)], foreground=[('readonly', TEXT)],
              selectbackground=[('readonly', PANEL)], selectforeground=[('readonly', TEXT)])
        self.root.option_add('*TCombobox*Listbox.background', PANEL)
        self.root.option_add('*TCombobox*Listbox.foreground', TEXT)
        self.root.option_add('*TCombobox*Listbox.selectBackground', BLUE)
        s.configure('Vertical.TScrollbar', background='#2a333d', troughcolor=PANEL, arrowcolor=MUTED, borderwidth=0)
        s.configure('Small.TButton', background='#2a333d', foreground=TEXT, borderwidth=0, padding=(10, 4))
        s.map('Small.TButton', background=[('active', '#36414d'), ('disabled', '#20262d')])
        s.configure('Big.TButton', background=ORANGE, foreground='#101418', font=('Segoe UI Semibold', 13),
                    borderwidth=0, padding=(24, 10))
        s.map('Big.TButton', background=[('active', '#ffb05c'), ('disabled', '#5a4a38')])
        s.configure('Bar.Horizontal.TProgressbar', troughcolor=PANEL, background=BLUE, borderwidth=0, thickness=10)

    def panel(self, parent, title):
        frame = ttk.Frame(parent, style='Panel.TFrame', padding=(14, 10))
        ttk.Label(frame, text=title, style='Head.TLabel').pack(anchor='w', pady=(0, 6))
        return frame

    # ------------------------------------------------------------ layout

    def build(self):
        head = tk.Frame(self.root, bg=BG)
        head.pack(fill='x', padx=20, pady=(18, 8))
        tk.Label(head, text='PORTAL 2', bg=BG, fg=TEXT, font=('Segoe UI Black', 26)).pack(side='left')
        tk.Label(head, text='  para PS4' if core.ES else '  for PS4', bg=BG, fg=ORANGE,
                 font=('Segoe UI Semibold', 16)).pack(side='left', pady=(10, 0))
        tk.Label(head, text=core.VERSION, bg=BG, fg=MUTED, font=('Segoe UI', 9)).pack(side='right', pady=(14, 0))
        tk.Label(self.root, text=T('Instala tu copia de Portal 2 de Steam en una PS4 con GoldHEN.',
                                   'Installs your Steam copy of Portal 2 on a PS4 with GoldHEN.'),
                 bg=BG, fg=MUTED, font=('Segoe UI', 10)).pack(anchor='w', padx=22)
        strip = tk.Frame(self.root, bg=PANEL)
        strip.pack(fill='x', padx=20, pady=(10, 0))
        tk.Label(strip, text=T(TESTED_ES, TESTED_EN), bg=PANEL, fg=TEXT, font=('Segoe UI', 9), justify='left',
                 anchor='w').pack(fill='x', padx=12, pady=6)

        body = tk.Frame(self.root, bg=BG)
        body.pack(fill='both', expand=True, padx=20, pady=10)
        left = tk.Frame(body, bg=BG)
        left.pack(side='left', fill='y')
        right = tk.Frame(body, bg=BG)
        right.pack(side='left', fill='both', expand=True, padx=(12, 0))

        # PS4
        box = self.panel(left, 'PS4')
        box.pack(fill='x', pady=(0, 10))
        row = ttk.Frame(box, style='Panel.TFrame')
        row.pack(fill='x')
        self.ps4 = tk.StringVar(value=self.settings.get('ps4') or '')
        ttk.Entry(row, textvariable=self.ps4, width=18).pack(side='left')
        self.find_button = ttk.Button(row, text=T('Buscar', 'Search'), style='Small.TButton', command=self.search)
        self.find_button.pack(side='left', padx=(8, 0))
        self.ps4_note = ttk.Label(box, text=T('FTP de GoldHEN prendido (puerto 2121)', "GoldHEN's FTP on (port 2121)"),
                                  style='Muted.TLabel')
        self.ps4_note.pack(anchor='w', pady=(6, 0))

        # Steam
        box = self.panel(left, 'Steam')
        box.pack(fill='x', pady=(0, 10))
        ttk.Label(box, text=T('Usuario (la contraseña se escribe en SteamCMD)', 'User (the password goes into SteamCMD)'),
                  style='Muted.TLabel').pack(anchor='w')
        self.steam_user = tk.StringVar(value=self.settings.get('steam_user') or '')
        ttk.Entry(box, textvariable=self.steam_user, width=28).pack(anchor='w', pady=(4, 8))
        self.local = tk.StringVar()
        row = ttk.Frame(box, style='Panel.TFrame')
        row.pack(fill='x')
        ttk.Button(row, text=T('Usar carpeta ya bajada...', 'Use a downloaded folder...'), style='Small.TButton',
                   command=self.pick_local).pack(side='left')
        ttk.Label(box, textvariable=self.local, style='Muted.TLabel', wraplength=250).pack(anchor='w', pady=(4, 0))

        # Game language
        box = self.panel(left, T('Idioma del juego', 'Game language'))
        box.pack(fill='x', pady=(0, 10))
        self.game_language = tk.StringVar()
        self.game_language_box = ttk.Combobox(box, textvariable=self.game_language, state='readonly', width=30)
        self.game_language_box.pack(anchor='w')

        # Languages
        box = self.panel(right, T('Idiomas', 'Languages'))
        box.pack(fill='x')
        ttk.Label(box, text=T('Naranja: voces y textos (~750 MB). Blanco: solo textos y subtítulos, voces en inglés.',
                              'Orange: voices and text (~750 MB). White: text and subtitles only, english voices.'),
                  style='Muted.TLabel', wraplength=620).pack(anchor='w', pady=(0, 6))
        grid = ttk.Frame(box, style='Panel.TFrame')
        grid.pack(fill='x')
        chosen = set(self.settings.get('languages') or ['english', 'spanish' if core.ES else 'english'])
        self.language_vars = {}
        codes = sorted(core.LANGUAGES, key=lambda c: (c != 'english', not core.has_voices(c), core.lang_name(c)))
        for n, code in enumerate(codes):
            var = tk.BooleanVar(value=code in chosen or code == 'english')
            check = ttk.Checkbutton(grid, text=core.lang_name(code), variable=var, command=self.update_game_languages,
                                    style='Voice.TCheckbutton' if core.has_voices(code) else 'Panel.TCheckbutton')
            if code == 'english':
                check.state(['disabled'])
            check.grid(row=n // 3, column=n % 3, sticky='w', padx=(0, 12), pady=1)
            self.language_vars[code] = var
        self.update_game_languages(self.settings.get('game_language', 'auto'))

        # Install, progress, log
        bottom = tk.Frame(self.root, bg=BG)
        bottom.pack(fill='both', expand=True, padx=20, pady=(0, 16))
        row = tk.Frame(bottom, bg=BG)
        row.pack(fill='x')
        self.install_button = ttk.Button(row, text=T('INSTALAR', 'INSTALL'), style='Big.TButton', command=self.install)
        self.install_button.pack(side='left')
        right = tk.Frame(row, bg=BG)
        right.pack(side='left', fill='x', expand=True, padx=(16, 0))
        self.status = tk.StringVar(value=T('Listo para instalar.', 'Ready to install.'))
        tk.Label(right, textvariable=self.status, bg=BG, fg=TEXT, font=('Segoe UI', 10), anchor='w').pack(fill='x')
        self.bar = ttk.Progressbar(right, style='Bar.Horizontal.TProgressbar', mode='determinate', maximum=1000)
        self.bar.pack(fill='x', pady=(6, 0))
        self.log = tk.Text(bottom, height=12, bg=PANEL, fg=MUTED, insertbackground=TEXT, relief='flat',
                           font=('Consolas', 9), wrap='word', padx=8, pady=6)
        scroll = ttk.Scrollbar(bottom, command=self.log.yview)
        self.log.configure(yscrollcommand=scroll.set, state='disabled')
        scroll.pack(side='right', fill='y', pady=(10, 0))
        self.log.pack(fill='both', expand=True, pady=(10, 0))

    # ------------------------------------------------------------ actions

    def chosen_languages(self):
        return [c for c, v in self.language_vars.items() if v.get()]

    def update_game_languages(self, keep=None):
        choices = [('auto', T('El de la PS4 (Ajustes > Idioma)', "The PS4's (Settings > Language)"))]
        choices += [(c, core.lang_name(c)) for c in self.chosen_languages()]
        self.game_language_codes = [c for c, _ in choices]
        self.game_language_box['values'] = [name for _, name in choices]
        current = keep if isinstance(keep, str) else self.selected_game_language()
        index = self.game_language_codes.index(current) if current in self.game_language_codes else 0
        self.game_language_box.current(index)

    def selected_game_language(self):
        index = self.game_language_box.current() if hasattr(self, 'game_language_codes') else -1
        return self.game_language_codes[index] if index >= 0 else 'auto'

    def pick_local(self):
        folder = filedialog.askdirectory(title=T('Carpeta de Portal 2 (versión Linux, como /data/portal2/game)',
                                                 'Portal 2 folder (Linux build, laid out like /data/portal2/game)'))
        self.local.set(folder or '')

    def search(self):
        self.find_button.state(['disabled'])
        self.ps4_note.configure(text=T('Buscando...', 'Searching...'))

        def work():
            found = core.find_ps4()
            self.events.put(('found', found))
        threading.Thread(target=work, daemon=True).start()

    def install(self):
        if self.busy:
            return
        ps4 = self.ps4.get().strip()
        if not ps4:
            messagebox.showinfo('Portal 2 PS4', T('Poné la IP de la PS4 o tocá Buscar.', "Enter the PS4's IP or press Search."))
            return
        if not self.steam_user.get().strip() and not self.local.get():
            messagebox.showinfo('Portal 2 PS4', T('Poné tu usuario de Steam.', 'Enter your Steam user name.'))
            return
        argv = ['--ps4', ps4, '--work', WORK, '--yes',
                '--languages', ','.join(c for c in self.chosen_languages() if c != 'english'),
                '--game-language', self.selected_game_language()]
        if self.steam_user.get().strip():
            argv += ['--steam-user', self.steam_user.get().strip()]
        if self.local.get():
            argv += ['--local', self.local.get()]
        self.busy = True
        self.install_button.state(['disabled'])
        self.bar['value'] = 0
        self.status.set(T('Instalando... (podés dejarlo solo)', 'Installing... (you can leave it alone)'))
        threading.Thread(target=self.run_core, args=(argv,), daemon=True).start()

    def run_core(self, argv):
        out = sys.stdout
        core.GUI = True
        core.PROGRESS = lambda fraction, text: self.events.put(('progress', fraction, text))
        try:
            result = core.main(argv)
        except SystemExit as stop:
            result = stop.code
        except Exception as e:   # shown to the player instead of a silent stop
            result = '%s: %s' % (type(e).__name__, e)
        out.write('\n')
        self.events.put(('done', result))

    # ------------------------------------------------------------ events from the worker thread

    def poll(self):
        try:
            while True:
                event = self.events.get_nowait()
                kind = event[0]
                if kind == 'log':
                    self.add_log(event[1])
                    if event[1].startswith(('===', '---', '==>')):
                        self.status.set(event[1].strip('=-> '))
                elif kind == 'progress':
                    self.bar['value'] = event[1] * 1000
                    self.status.set(T('Subiendo a la PS4: %d%%  ', 'Uploading to the PS4: %d%%  ') % (event[1] * 100)
                                    + event[2])
                elif kind == 'found':
                    self.find_button.state(['!disabled'])
                    if event[1]:
                        self.ps4.set(event[1][0][0])
                        self.ps4_note.configure(text=T('Encontrada: %s', 'Found: %s') % event[1][0][1][:40])
                    else:
                        self.ps4_note.configure(text=T('No encontrada: ¿FTP de GoldHEN prendido?',
                                                       "Not found: is GoldHEN's FTP on?"))
                elif kind == 'done':
                    self.finish(event[1])
        except queue.Empty:
            pass
        self.root.after(100, self.poll)

    def add_log(self, line):
        self.log.configure(state='normal')
        self.log.insert('end', line + '\n')
        self.log.see('end')
        self.log.configure(state='disabled')

    def finish(self, result):
        self.busy = False
        self.install_button.state(['!disabled'])
        if result in (None, 0):
            self.bar['value'] = 1000
            self.status.set(T('¡Listo! Instalá el paquete en la PS4 y abrí Portal 2 PS4.',
                              'Done! Install the package on the PS4 and start Portal 2 PS4.'))
            messagebox.showinfo('Portal 2 PS4', T(
                'Listo.\n\nEn la PS4: Ajustes > Ajustes de depuración > Juego > Package Installer, instalá '
                'Portal 2 PS4 y abrilo.',
                'Done.\n\nOn the PS4: Settings > Debug Settings > Game > Package Installer, install '
                'Portal 2 PS4 and start it.'))
        else:
            message = result if isinstance(result, str) else T('Falló (código %s).', 'Failed (code %s).') % result
            self.add_log(message)
            self.status.set(T('No se pudo terminar: mirá el registro.', 'Could not finish: see the log.'))
            messagebox.showwarning('Portal 2 PS4', message.strip())


def main():
    if sys.platform == 'win32':
        try:
            import ctypes
            ctypes.windll.shcore.SetProcessDpiAwareness(1)   # sharp text on scaled screens
        except (AttributeError, OSError):
            pass
    root = tk.Tk()
    Launcher(root)
    root.mainloop()


if __name__ == '__main__':
    main()
