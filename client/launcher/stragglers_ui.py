"""Shared branding and read-only release information. No game-service dependency."""
import ctypes
from datetime import datetime
import http.client
import json
from pathlib import Path
import queue
import re
import threading
import tkinter as tk
from tkinter import messagebox, ttk
from urllib.parse import urlsplit
import webbrowser

from stragglers_paths import managed
from stragglers_i18n import translator

ROOT = Path(__file__).resolve().parent.parent
BRANDING = Path(__file__).resolve().parent / 'branding'
UPDATE_HOST = 'stragglers.online'
GUIDE_URL = 'https://stragglers.online/guide/getting-started'
TUTORIAL_URL = 'https://youtu.be/9L1Rf_5PMK4'
UPDATE_PATH = '/downloads/client-latest.json'
STARTER_NAME = 'TLOU Stragglers Online Launcher.exe'


def close_button(parent, close):
    """Steam Deck's Game Mode shows no title bar, so every window needs its own way out."""
    return ttk.Button(parent, text=translator(parent)('Close'), command=close)


def open_link(parent, url):
    try:
        if webbrowser.open(url):
            return
    except (OSError, webbrowser.Error):
        pass
    tr = translator(parent)
    messagebox.showinfo('Stragglers Online', tr('Open this address in your browser') + '\n' + url,
                        parent=parent)


def setup_guide_button(parent, background, accent):
    """Keep the upstream Get Started hook and fit both links to its available width."""
    tr = translator(parent)
    links = tk.Frame(parent, bg=background)

    def link(label, url):
        return tk.Button(links, text=label, command=lambda: open_link(parent, url),
                         bg=background, fg=accent, activebackground=background, activeforeground=accent,
                         relief='flat', bd=0, padx=0, pady=0, cursor='hand2',
                         font=('Segoe UI', 10, 'underline'), justify='left', anchor='w')

    guide = link(tr('Getting Started guide ↗ (Discord sign-in)'), GUIDE_URL)
    video = link(tr('Watch setup tutorial ↗'), TUTORIAL_URL)
    gap = 16
    # The launcher places its fixed-width panel before creating the children.
    width = int(parent.place_info().get('width') or 486) - 2 * parent.winfo_pixels(parent.cget('padx'))
    if guide.winfo_reqwidth() + gap + video.winfo_reqwidth() > width:
        for button in (guide, video):
            button.configure(wraplength=max(1, width - 8))
            button.pack(anchor='w')
    else:
        guide.pack(side='left')
        video.pack(side='left', padx=(gap, 0))
    return links


def background_check(window, work, finished):
    """Deliver a worker result on Tk's thread only while its window exists."""
    if not hasattr(window, '_folder_check_timers'):
        window._folder_check_timers = set()
        def cancel(event):
            if event.widget is window:
                for timer in window._folder_check_timers:
                    window.after_cancel(timer)
                window._folder_check_timers.clear()
        window.bind('<Destroy>', cancel, add='+')
    timers = window._folder_check_timers
    result = queue.Queue()
    def run():
        try:
            result.put(work())
        except Exception:
            result.put({'state': 'fail', 'detail': 'Folder check failed. Select a local folder and retry.'})
    def poll():
        nonlocal timer
        timers.discard(timer)
        try:
            value = result.get_nowait()
        except queue.Empty:
            timer = window.after(50, poll)
            timers.add(timer)
            return
        finished(value)
    threading.Thread(target=run, daemon=True).start()
    timer = window.after(50, poll)
    timers.add(timer)


def multiplayer_paths(game, update=None):
    """Shared setup defaults/readiness without importing networking or credentials."""
    base = Path(game)
    if (base/'uroot').is_dir(): base /= 'uroot'
    title = base.parent if base.name.lower() == 'uroot' else base
    candidates = [Path(update)] if update else [title.parent/(title.name+s) for s in ('-patch','-update')]
    roots = [p/'uroot' if (p/'uroot').is_dir() else p for p in candidates]
    chosen = next((p for p in roots if (p/'eboot.bin').is_file() and (p/'patch.psarc').is_file()), roots[0])
    ready = (base/'eboot.bin').is_file() and (chosen/'eboot.bin').is_file() and (chosen/'patch.psarc').is_file()
    return str(base), str(chosen), ready


def version_key(value):
    match = re.fullmatch(r'(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)(?:-([0-9A-Za-z.-]+))?', value)
    if not match: raise ValueError('Invalid release version')
    pre = match[4]
    identifiers = pre.split('.') if pre else []
    if any(not s or (s.isdigit() and len(s)>1 and s.startswith('0')) for s in identifiers):
        raise ValueError('Invalid prerelease version')
    return (*(int(match[i]) for i in (1,2,3)), pre is None,
            tuple((0,int(s)) if s.isdigit() else (1,s) for s in identifiers))


def current_version():
    try:
        value = json.loads((ROOT/'release.json').read_text())['version']
        version_key(value)
        return value
    except (OSError, ValueError, KeyError, TypeError): return 'development'


def validate_release(data):
    if not isinstance(data, dict): raise ValueError('Invalid update response')
    version_key(data['version'])
    url = urlsplit(data['download_url'])
    if (url.scheme != 'https' or url.hostname != UPDATE_HOST or url.port not in (None,443)
            or url.username or url.password or url.query or url.fragment
            or not re.fullmatch(r'/downloads/Stragglers-Client-[0-9A-Za-z.-]+-windows-x64\.zip', url.path)):
        raise ValueError('Invalid download address')
    if not isinstance(data.get('notes'), str) or len(data['notes']) > 16000:
        raise ValueError('Invalid release notes')
    if not isinstance(data.get('developer_note', ''), str) or len(data.get('developer_note', '')) > 2000:
        raise ValueError('Invalid developer note')
    return data


def fetch_release():
    connection = http.client.HTTPSConnection(UPDATE_HOST, timeout=8)
    try:
        connection.request('GET', UPDATE_PATH, headers={'User-Agent':'Stragglers-Update-Check','Cache-Control':'no-cache'})
        response = connection.getresponse()
        if response.status != 200: raise ValueError('Update information unavailable')
        body = response.read(32769)
        if len(body)>32768: raise ValueError('Update response too large')
        return validate_release(json.loads(body))
    finally: connection.close()


def brand(window):
    try:
        ctypes.windll.shell32.SetCurrentProcessExplicitAppUserModelID('Stragglers.Client')
    except AttributeError: pass
    icon = BRANDING/'stragglers.ico'
    if icon.is_file():
        try: window.iconbitmap(default=str(icon))
        except tk.TclError: pass


class ReleaseView:
    def __init__(self, root, auto=True):
        self.root = root
        self.version = current_version()
        self.tr = translator(root)
        self.last_check = None
        self._status = ('Updates not checked yet', {})
        self._headers = []
        self.results = queue.Queue()
        self.busy = False
        self.release = None
        self.update_available = False
        self.window = None
        self.status = tk.StringVar(master=root, value=self.tr('Updates not checked yet'))
        self.caption = tk.StringVar(master=root, value='Stragglers '+self.version+' · '+self.tr('Updates'))
        self.checked = tk.StringVar(master=root, value=self.tr('Last checked: never'))
        self.button = None
        self.download = None
        self.managed = managed()
        if self.managed:
            self._set_status('Updates managed by RecompLauncher')
            self.caption.set('Stragglers '+self.version+' · '+self.tr('What’s new'))
            return
        root.after(200, self.poll)
        if auto: root.after(1200, self.check)

    def _set_status(self, key, **values):
        self._status = key, values
        self.status.set(self.tr(key, **values))
        for label, translate in self._headers:
            label.configure(text=translate(key, **values))

    def header(self, parent, close=None):
        tr = translator(parent)
        frame = tk.Frame(parent, bg='#17201a', padx=18, pady=10)
        frame.pack(fill='x')
        image = BRANDING/'stragglers-64.png'
        if image.is_file():
            self.logo = tk.PhotoImage(file=str(image))
            tk.Label(frame, image=self.logo, bg='#17201a').pack(side='left', padx=(0,14))
        text = tk.Frame(frame, bg='#17201a'); text.pack(side='left')
        tk.Label(text, text='STRAGGLERS', font=('Segoe UI',18,'bold'), fg='#ede9db', bg='#17201a').pack(anchor='w')
        tk.Label(text, text=tr('Community multiplayer · Beta'), fg='#b9c4b7', bg='#17201a').pack(anchor='w')
        if close:
            close_button(frame, close).pack(side='right', anchor='n', padx=(8,0))
        right=tk.Frame(frame,bg='#17201a'); right.pack(side='right')
        ttk.Button(right, text=tr('Version {version}  ·  What’s new', version=self.version), command=lambda: self.show(parent)).pack(anchor='e')
        key, values = self._status
        label = tk.Label(right,text=tr(key, **values),wraplength=330,fg='#b9c4b7',bg='#17201a')
        label.pack(anchor='e',pady=(5,0))
        entry = (label, tr)
        self._headers.append(entry)
        label.bind('<Destroy>', lambda _: self._headers.remove(entry))

    def check(self):
        if self.managed: return
        if self.busy: return
        self.busy = True; self._set_status('Checking for updates…'); self.sync()
        def worker():
            try: self.results.put((fetch_release(), None))
            except Exception: self.results.put((None, 'Could not check for updates. You can keep playing and try again.'))
        threading.Thread(target=worker, daemon=True).start()

    def sync(self):
        if self.managed: return
        if self.window and self.window.winfo_exists():
            self.button.configure(state='disabled' if self.busy else 'normal')
            self.download.configure(state='normal' if self.update_available and not self.busy else 'disabled')

    def poll(self):
        if self.managed: return
        try:
            data, error = self.results.get_nowait()
            self.busy = False
            self.last_check = datetime.now().astimezone().strftime('%Y-%m-%d %H:%M:%S %Z')
            self.checked.set(self.tr('Last checked: {time}', time=self.last_check))
            if error: self._set_status(error)
            else:
                self.release = data
                self.update_available = self.version == 'development' or version_key(data['version']) > version_key(self.version)
                if self.update_available:
                    self._set_status('New version available: {version}', version=data['version'])
                elif version_key(data['version']) == version_key(self.version):
                    self._set_status('You’re up to date.')
                else:
                    self._set_status('You’re running a newer build. No update needed.')
                self.caption.set(self.version+' · '+self.tr('Update available' if self.update_available else 'Up to date'))
                self.render_notes()
            self.sync()
        except queue.Empty: pass
        self.root.after(200, self.poll)

    def render_notes(self):
        if not self.window or not self.window.winfo_exists(): return
        try: notes = (ROOT/'launcher/RELEASE-NOTES.txt').read_text(encoding='utf-8')
        except OSError: notes = self.tr('Release notes are not included in this development copy.')
        if self.release and self.update_available:
            introduction = self.release.get('developer_note', '')
            notes = (self.tr('UPDATE AVAILABLE: {version}', version=self.release['version'])+'\n\n'
                     + (self.tr('DEVELOPER’S NOTE')+'\n'+introduction+'\n\n' if introduction else '')
                     + self.release['notes']+'\n\n'+notes)
        self.notes.configure(state='normal'); self.notes.delete('1.0','end')
        self.notes.insert('1.0',notes); self.notes.configure(state='disabled')

    def show(self, parent=None):
        if self.window and self.window.winfo_exists(): self.window.lift(); return
        self.tr = translator(parent if parent is not None else self.root)
        tr = self.tr
        key, values = self._status
        self.status.set(tr(key, **values))
        self.checked.set(tr('Last checked: {time}', time=self.last_check) if self.last_check else tr('Last checked: never'))
        self.window = tk.Toplevel(self.root); self.window.title(tr('Stragglers · Versions and updates')); brand(self.window)
        self.window.geometry('680x540'); self.window.minsize(550,400)
        self.window.bind('<Escape>', lambda _: self.window.destroy())
        frame=ttk.Frame(self.window,padding=18); frame.pack(fill='both',expand=True)
        close_button(frame, self.window.destroy).pack(side='bottom',anchor='e',pady=(12,0))
        ttk.Label(frame,text=tr('Installed version: {version}', version=self.version),font=('Segoe UI',14,'bold')).pack(anchor='w')
        ttk.Label(frame,textvariable=self.status,wraplength=610).pack(anchor='w',pady=(12,4))
        if not self.managed:
            ttk.Label(frame,textvariable=self.checked).pack(anchor='w')
            buttons=ttk.Frame(frame); buttons.pack(fill='x',pady=12)
            self.button=ttk.Button(buttons,text=tr('Check for updates'),command=self.check); self.button.pack(side='left')
            self.download=ttk.Button(buttons,text=tr('Download update'),command=lambda:webbrowser.open(self.release['download_url']) if self.release and self.update_available and not self.busy else None)
            self.download.pack(side='left',padx=8)
            ttk.Label(frame,text=tr('Download opens in your browser. Close the launcher and game before switching versions.'),wraplength=610).pack(anchor='w',pady=(0,10))
        self.notes=tk.Text(frame,wrap='word',font=('Segoe UI',10),padx=10,pady=10)
        self.notes.pack(fill='both',expand=True)
        self.render_notes(); self.sync()
# Stragglers Online changes on 2026-11-17, 2026-11-18, 2026-11-22, 2026-12-20, 2026-12-21, 2026-12-23, 2026-12-25. See CHANGES.md.
