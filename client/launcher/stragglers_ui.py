"""Shared branding and read-only release information. No game-service dependency."""
import ctypes
from datetime import datetime
import http.client
import json
import os
from pathlib import Path
import queue
import re
import subprocess
import threading
import tkinter as tk
from tkinter import messagebox, ttk
from urllib.parse import urlsplit
import webbrowser

from stragglers_paths import managed
from stragglers_i18n import translator

# The runtime's exit code when the game's image in memory is wrong, also after reading it again (gow3_pc/src/probe.c).
GAME_NOT_LOADED = 24
NOT_LOADED_TEXT = 'The game did not load correctly. Please start it again. If this keeps happening, download Stragglers again.'
# The game's executable is not the one the changes for a private lobby were made for (tools/probe_tlou.py).
LOBBY_NOT_POSSIBLE = 25
LOBBY_NOT_POSSIBLE_TEXT = 'This game version cannot play in a private lobby, so the game was not started. Leave the lobby on the website to play publicly.'
PRIVATE_LOBBY_TEXT = "You are in a private lobby. These matches don't count: rank, supplies, clan and leaderboard stay as they are. Leave the lobby on the website to play publicly."
# Beside the runtime's log while the game runs without its red-zone table (tools/probe_tlou.py, gow3_pc/src/probe.c).
UNPROTECTED_FILE = 'red-zone.bin.off'
UNPROTECTED_TEXT = 'The game is running without a crash protection. You can play, but it may crash more often.'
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


def work_area(parent):
    """The part of the window's monitor that no taskbar covers."""
    if os.name == 'nt':
        from ctypes import wintypes

        class MonitorInfo(ctypes.Structure):
            _fields_ = [('size', wintypes.DWORD), ('monitor', wintypes.RECT),
                        ('work', wintypes.RECT), ('flags', wintypes.DWORD)]

        user = ctypes.WinDLL('user32')
        user.MonitorFromWindow.restype = wintypes.HANDLE
        user.MonitorFromWindow.argtypes = (wintypes.HWND, wintypes.DWORD)
        user.GetMonitorInfoW.argtypes = (wintypes.HANDLE, ctypes.POINTER(MonitorInfo))
        monitor = user.MonitorFromWindow(parent.winfo_id(), 2)  # nearest monitor
        info = MonitorInfo(ctypes.sizeof(MonitorInfo))
        if user.GetMonitorInfoW(monitor, ctypes.byref(info)):
            return info.work.left, info.work.top, info.work.right, info.work.bottom
    return 0, 0, parent.winfo_screenwidth(), parent.winfo_screenheight()


def keep_on_screen(window, x, y, width=None, height=None):
    """Place a second window near x, y, moved and if needed shrunk to stay in the usable screen."""
    left, top, right, bottom = work_area(window.master or window)
    frame_x, frame_y = (0, 0) if window.overrideredirect() else window_frame()
    fixed = width is None
    if fixed:
        width, height = window.winfo_reqwidth(), window.winfo_reqheight()
    width, height = min(width, right - left - frame_x), min(height, bottom - top - frame_y)
    x = max(left, min(x, right - width - frame_x))
    y = max(top, min(y, bottom - height - frame_y))
    window.geometry(f'+{x}+{y}' if fixed else f'{width}x{height}+{x}+{y}')


def window_frame():
    """Width and height that Windows adds around a window of fixed size."""
    if os.name != 'nt':
        return 0, 0
    metric = ctypes.windll.user32.GetSystemMetrics
    border = 2 * (metric(7) + metric(92))   # SM_CXFIXEDFRAME, SM_CXPADDEDBORDER
    return border, border + metric(4)       # SM_CYCAPTION


class ScrollArea(tk.Frame):
    """Place controls in .body. It takes their height, up to max_height, and scrolls from there on.

    While everything fits, nothing differs from a plain frame. The scrollbar sits outside the width,
    so the controls keep their places. Wheel, dragging (touch), Page Up/Down and the keyboard focus
    all scroll.
    """
    def __init__(self, parent, background, width):
        super().__init__(parent, bg=background)
        self.width, self.max_height, self.scrolls = width, 1, False
        self.outer = self.timer = self.focused = None
        self.pressed = None   # y of the press and of the view, then whether it became a drag
        self.canvas = tk.Canvas(self, bg=background, highlightthickness=0, yscrollincrement=1)
        self.canvas.place(x=0, y=0, relheight=1)
        self.bar = ttk.Scrollbar(self, orient='vertical', command=self.canvas.yview)
        self.canvas.configure(yscrollcommand=self.bar.set)
        self.body = tk.Frame(self.canvas, bg=background, width=width)
        self.item = self.canvas.create_window(0, 0, window=self.body, anchor='nw', width=width)
        self.body.bind('<Configure>', self.fit)
        self.tag = f'Scroll{self.canvas}'
        for event, action in (('<MouseWheel>', self.wheel), ('<ButtonPress-1>', self.press), ('<B1-Motion>', self.drag),
                              ('<ButtonRelease-1>', self.release), ('<FocusIn>', self.focus_in),
                              ('<FocusOut>', lambda _: self.winfo_toplevel().after_idle(self.focus_out)),
                              ('<Down>', self.open_list), ('<Prior>', lambda e: self.page(e, -1)),
                              ('<Next>', lambda e: self.page(e, 1))):
            self.bind_class(self.tag, event, action)

    def limit(self, x, y, max_height):
        self.max_height = max_height
        self.place(x=x, y=y)
        for child in self.body.winfo_children():
            if child.winfo_class() == 'Checkbutton':   # room for its box and an (i) beside it
                child.configure(wraplength=round(self.width - self.winfo_fpixels('1i') * .55), justify='left')
        self.update_idletasks()
        self.fit()

    def fill(self):
        """Instead of limit: take the whole parent, whatever its size."""
        self.outer = self.width   # until the first resize
        self.place(x=0, y=0, relwidth=1, relheight=1)
        self.master.bind('<Configure>', self.resize, add='+')
        # While all fits, the body keeps the parent's height. Only its controls tell when they need more.
        self.bind_class(self.tag, '<Configure>', self.later)
        self.bind('<Destroy>', lambda _: self.timer and self.after_cancel(self.timer))

    def resize(self, event):
        if event.widget is not self.master:   # a window also hears its children
            return
        self.outer = self.width = event.width
        self.max_height = event.height
        self.fit()

    def later(self, _):
        if self.outer and not self.timer:
            self.timer = self.after_idle(self.fit)

    def fit(self, _=None):
        self.timer = None
        needed = self.body.winfo_reqheight()
        self.scrolls = needed > self.max_height
        gutter = self.bar.winfo_reqwidth() + 4 if self.scrolls else 0
        if self.outer:
            # Once narrower it stays so until the next resize: back and forth would never end.
            if self.scrolls:
                self.width = self.outer - gutter
            self.canvas.itemconfigure(self.item, width=self.width, height=0 if self.scrolls else self.max_height)
        else:
            self.place_configure(width=self.width + gutter, height=min(needed, self.max_height))
        self.canvas.place_configure(width=self.width)
        self.canvas.configure(scrollregion=(0, 0, self.width, needed))
        if self.scrolls:
            self.bar.place(relx=1, y=0, relheight=1, anchor='ne')
        else:
            self.bar.place_forget()
            self.canvas.yview_moveto(0)
        self.join(self.body)

    def join(self, widget):
        tags = widget.bindtags()
        if self.tag not in tags and widget.winfo_class() != 'Text':   # it scrolls itself
            widget.bindtags((self.tag, *tags))   # first: the wheel must not change a setting on its way
        if widget.winfo_class() in ('Frame', 'TFrame'):   # not the lists inside comboboxes
            for child in widget.winfo_children():
                self.join(child)

    def scroll(self, pixels):
        self.canvas.yview_scroll(pixels, 'units')

    def wheel(self, event):
        if self.scrolls:
            if event.widget.winfo_class() == 'Label':
                event.widget.event_generate('<Leave>')   # closes an open tip, its (i) moves away
            self.scroll(round(-event.delta * self.winfo_fpixels('1i') / 240))   # half an inch a notch
            return self.done(event)

    def page(self, event, direction):
        if self.scrolls:
            self.scroll(direction * self.max_height * 3 // 4)
            return self.done(event)

    def done(self, event):
        # The drawn controller also shows the wheel and the keys itself.
        return None if event.widget.winfo_class() == 'Canvas' else 'break'

    def focus_in(self, event):
        # Not for the frames around a control, nor again when the player comes back from another program.
        if event.widget is not self.focused and event.widget.winfo_class() not in ('Frame', 'TFrame'):
            self.focused = event.widget
            self.show(event.widget)

    def focus_out(self):
        try:
            now = self.focus_get()
            if now not in (None, self.focused) and now.winfo_toplevel() is self.winfo_toplevel():
                self.focused = None
        except (KeyError, tk.TclError):   # a combobox's list, or a closed window
            pass

    def press(self, event):
        self.pressed = None
        self.open_list(event)
        if self.scrolls and event.widget.winfo_class() not in ('TCombobox', 'Entry', 'TEntry'):   # dragging selects text
            self.pressed = [event.y_root, self.canvas.canvasy(0), False]

    def open_list(self, event):
        if event.widget.winfo_class() == 'TCombobox':
            self.show(event.widget)   # now: its list opens at once and would not follow
            self.update_idletasks()

    def drag(self, event):
        if self.pressed:
            start, view, moving = self.pressed
            if moving or abs(event.y_root - start) > self.winfo_fpixels('1i') / 10:
                self.pressed[2] = True
                self.scroll(round(view + start - event.y_root - self.canvas.canvasy(0)))
                return 'break'

    def release(self, event):
        moving = self.pressed and self.pressed[2]
        self.pressed = None
        if moving:   # the finger scrolled: no click
            event.widget.event_generate('<Leave>')
            if isinstance(event.widget, ttk.Widget):
                event.widget.state(['!pressed'])
            self.winfo_toplevel().after_idle(self.enter, event.widget)

    def enter(self, widget):
        """Tk ignores clicks on a control the pointer has left, and it is still there."""
        try:
            if self.winfo_containing(*self.winfo_pointerxy()) is widget:
                widget.event_generate('<Enter>')
        except (KeyError, tk.TclError):   # over a combobox's list, or a closed window
            pass

    def show(self, widget):
        if self.scrolls:
            y = widget.winfo_rooty() - self.body.winfo_rooty()
            top, height = self.canvas.canvasy(0), self.max_height
            if y < top:
                self.scroll(round(y - top))
            elif y + widget.winfo_height() > top + height:
                self.scroll(round(min(y - top, y + widget.winfo_height() - top - height)))


def steam_return_command(environ=None):
    """The command that shows Steam's menu of the running game in Game Mode, else None.

    Steam opens web pages over the game there and stays on them. The menu starts with Resume game.
    steam://rungameid returns at once, but seconds later Steam reports "Game already running" on top.
    Steam sets both variables, and only Wine has winebrowser. It is called directly because Wine
    knows no program for steam: links.
    """
    environ = os.environ if environ is None else environ
    if environ.get('SteamGamepadUI') != '1' or not re.fullmatch('[1-9][0-9]{0,19}', environ.get('SteamGameId', '')):
        return None
    browser = Path(environ.get('SystemRoot') or 'C:/windows') / 'system32' / 'winebrowser.exe'
    return [str(browser), 'steam://open/apprunningcontrols'] if browser.is_file() else None


def return_from_steam_browser():
    """Best effort: the STEAM button does the same."""
    command = steam_return_command()
    if command:
        try:
            subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                             stderr=subprocess.DEVNULL,
                             creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
        except (OSError, ValueError):
            pass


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
    width = int(parent.place_info().get('width') or parent.cget('width') or 486) - 2 * parent.winfo_pixels(parent.cget('padx'))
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
        self.caption, self.checked = tk.StringVar(master=root), tk.StringVar(master=root)
        self._caption = 'Updates'
        self.speak()
        self.button = None
        self.download = None
        self.managed = managed()
        if self.managed:
            self._set_status('Updates managed by RecompLauncher')
            self._caption = 'What’s new'
            self.speak()
            return
        root.after(200, self.poll)
        if auto: root.after(1200, self.check)

    def speak(self):
        """Take over the main window's language, also after it changed."""
        self.tr = translator(self.root)
        key, values = self._status
        self.status.set(self.tr(key, **values))
        self.checked.set(self.tr('Last checked: {time}', time=self.last_check) if self.last_check else self.tr('Last checked: never'))
        name = '' if self._caption in ('Update available', 'Up to date') else 'Stragglers '
        self.caption.set(name+self.version+' · '+self.tr(self._caption))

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
            self.speak()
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
                self._caption = 'Update available' if self.update_available else 'Up to date'
                self.speak()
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
# Stragglers Online changes on 2026-11-17, 2026-11-18, 2026-11-22, 2026-12-20, 2026-12-21, 2026-12-23, 2026-12-25, 2026-12-26, 2026-12-27, 2026-12-28. See CHANGES.md.
