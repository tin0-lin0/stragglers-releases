"""One window at Connect and launch: what a player must accept, can choose or should hear about.

A new feature needs one entry in PAGES and its texts in locales/welcome.json. Raise a page's version
only when players who already saw it should see it again. The client's own version plays no part.
"""
from dataclasses import dataclass, replace
import time
import tkinter as tk
from tkinter import messagebox, ttk
from typing import Callable
import webbrowser

from factions_voice import DEFAULT, Microphones, choice, microphone_on, not_connected, preferences
from stragglers_i18n import translator
from stragglers_ui import ScrollArea, keep_on_screen, window_frame, work_area

MUST, CHOICE, NEWS = 'must', 'choice', 'news'   # also their order
MOST = 3   # pages at one start. What must be accepted is always shown.
SEEN, CLOSED = 'seen_introductions', 'closed_introductions'   # {page id: version} in settings.json
FAIR_PLAY = 'fair-play'
# Bump only when the agreement changes materially. It keeps its own setting from 0.6.5.
FAIR_PLAY_VERSION = 1
RULES_URL = 'https://discord.com/channels/1572236973781942345/1582414623544447059/1584174659509944433'
UNSAVED = (OSError, ValueError, RuntimeError)
PAUSE = .5   # seconds in which a new page ignores its buttons: the second half of a double click
LISTENING = 30   # a forgotten window must not keep the microphone open
DARK, LIGHT, LEVEL, LOUD, ERROR = '#17201a', '#ede9db', '#c6d58a', '#d98a5a', '#a32020'


@dataclass(frozen=True)
class Page:
    id: str
    version: int
    kind: str
    title: str
    text: tuple = ()
    content: type = None   # draws the page. None: only the text and "Got it"
    known: Callable = lambda config: False   # this player found the feature without the page


def fair_play_accepted(config):
    version = config.get('fair_play_accepted_version')
    return type(version) is int and version == FAIR_PLAY_VERSION


def reached(config, key, page):
    """Whatever a damaged file or a newer client left there must not stop the start."""
    saved = config.get(key)
    version = saved.get(page.id) if isinstance(saved, dict) else None
    return type(version) is int and version >= page.version


def seen(config, page):
    return fair_play_accepted(config) if page.id == FAIR_PLAY else reached(config, SEEN, page)


def found(config, page):
    """The player uses the feature and never saw any version of its page. A raised version is still shown."""
    return page.known(config) and not reached(config, SEEN, replace(page, version=0))


def noted(config, key, *pages):
    """The setting that remembers these pages. Entries of a newer client stay."""
    saved = config.get(key)
    return {key: (saved if isinstance(saved, dict) else {}) | {page.id: page.version for page in pages}}


def newcomer(config):
    """Nobody plays without the agreement, so without one this is a first start. No news then."""
    return type(config.get('fair_play_accepted_version')) is not int


def pending(config, pages):
    """The pages for this start: first what must be accepted, then choices, then news."""
    order = (MUST, CHOICE, NEWS)
    left = sorted((page for page in pages if not seen(config, page) and not found(config, page)
                   and not (page.kind == NEWS and newcomer(config))), key=lambda page: order.index(page.kind))
    musts = sum(page.kind == MUST for page in left)
    return left[:max(MOST, musts)]


def finished(config, page, pages):
    """The settings that say this page is done."""
    if page.id != FAIR_PLAY:
        return noted(config, SEEN, page)
    accepted = {'fair_play_accepted_version': page.version}
    news = [page for page in pages if page.kind == NEWS]
    return accepted | noted(config, SEEN, *news) if news and newcomer(config) else accepted


def closed(config, page):
    """A closed choice comes back once. News were there to be read."""
    if page.kind == CHOICE and not reached(config, CLOSED, page):
        return noted(config, CLOSED, page)
    return noted(config, SEEN, page)


class FairPlay:
    def __init__(self, window):
        self.window, tr = window, window.tr
        self.pledge = tk.BooleanVar(window, False)
        ttk.Separator(window.body).pack(fill='x')
        self.checkbox = ttk.Checkbutton(window.body, variable=self.pledge, command=self.update_agree,
                                        text=tr('I’m here to have fun, and I want everyone else to have fun too.'))
        self.checkbox.pack(anchor='w', pady=(14, 0))
        self.rules = window.button(tr('Read the full rules'), self.open_rules, 'left')
        self.agree = window.button(tr('I agree'), self.accept, 'right')
        self.agree.configure(state='disabled')
        self.back = window.button(tr('Back'), window.close, 'right')
        # No default action or focus jump when the checkbox is toggled.
        self.checkbox.bind('<Return>', window.invoke_focused)
        self.first = self.checkbox

    def open_rules(self):
        try:
            if webbrowser.open(RULES_URL):
                return
        except (OSError, webbrowser.Error):
            pass
        tr = self.window.tr
        messagebox.showinfo(tr('Stragglers — Rules'), tr('Open #rules in the Stragglers Online Discord.'), parent=self.window)

    def update_agree(self):
        self.agree.configure(state='normal' if self.pledge.get() else 'disabled')

    def accept(self):
        if self.pledge.get():
            self.window.done()


class Voice:
    """Two buttons. The microphone is opened only after the first, and saved only with Done."""
    first = None   # no button has the focus, so Enter or a controller's confirm does nothing here

    def __init__(self, window):
        self.window, self.tr = window, window.tr
        self.microphones, self.timer, self.until, self.shown = window.microphones, None, 0, 0.0
        self.microphone = preferences(window.config)['microphone']   # a yes must not replace an earlier choice
        self.choices, self.names = [DEFAULT], None
        self.ask()

    def ask(self):
        self.stop()
        window, tr = self.window, self.tr
        window.clear()
        self.use = tk.Button(window.part, text=tr('Use my microphone'), command=window.guarded(self.choose),
                             font=('Segoe UI', 13, 'bold'), padx=26, pady=10, bg=LEVEL, fg=DARK,
                             activebackground='#d6e4a5', activeforeground=DARK, borderwidth=3, relief='raised',
                             highlightthickness=2, highlightbackground='#727b62', highlightcolor='#36583e',
                             cursor='hand2', takefocus=True)
        self.use.pack(anchor='w', pady=(4, 10))
        self.use.bind('<Return>', window.invoke_focused)
        self.listen = ttk.Button(window.part, text=tr('Just listen'), command=window.guarded(self.only_listen))
        self.listen.pack(anchor='w')
        self.listen.bind('<Return>', window.invoke_focused)
        ttk.Label(window.part, text=tr('You can change this later in the Voice chat tab.'), wraplength=window.wrap,
                  justify='left').pack(anchor='w', pady=(14, 0))

    def only_listen(self):
        self.window.done(choice(False))

    def choose(self):
        window, tr = self.window, self.tr
        window.clear()
        ttk.Label(window.part, text=tr('In the lobby everyone hears you. In a match only your team does.'),
                  wraplength=window.wrap, justify='left').pack(anchor='w', pady=(0, 12))
        row = ttk.Frame(window.part)
        row.pack(fill='x')
        ttk.Label(row, text=tr('Microphone')).pack(side='left', padx=(0, 10))
        self.picker = ttk.Combobox(row, state='readonly')
        self.picker.pack(side='left', fill='x', expand=True)
        self.picker.bind('<<ComboboxSelected>>', lambda _: self.pick())
        self.meter = tk.Canvas(window.part, width=260, height=16, bg=DARK, highlightthickness=0)
        self.meter.pack(anchor='w', pady=(12, 0))
        self.bar = self.meter.create_rectangle(0, 0, 0, 16, fill=LEVEL, width=0)
        self.hint = ttk.Label(window.part, wraplength=window.wrap, justify='left')
        self.hint.pack(anchor='w', pady=(6, 0))
        self.finish = window.button(tr('Done'), self.save, 'right')
        self.back = window.button(tr('Back'), self.return_to_buttons, 'right')
        self.again = window.button(tr('Test microphone'), self.open, 'left')   # only while no test runs
        self.open()
        window.settle()

    def return_to_buttons(self):
        self.ask()
        self.window.settle()

    def pick(self):
        self.picker.selection_clear()
        self.microphone = self.choices[self.picker.current()]
        self.open()

    def list_microphones(self):
        self.names = self.microphones.names()   # None: cannot be asked, so nothing is called missing
        self.choices = [DEFAULT, *(self.names or [])]
        labels = [self.tr('Default input device'), *(self.names or [])]
        if self.microphone not in self.choices:
            self.choices.append(self.microphone)
            labels.append(self.microphone if self.names is None else self.tr('{name} (not connected)', name=self.microphone))
        self.picker.configure(values=labels)
        self.picker.current(self.choices.index(self.microphone))

    def open(self):
        self.stop()
        self.list_microphones()   # one may have been plugged in or out meanwhile
        self.shown = 0.0
        self.meter.coords(self.bar, 0, 0, 0, 16)
        opened = self.microphones.start(self.microphone)
        missing = not_connected(self.microphones, self.microphone, self.names)
        self.hint.configure(text=self.tr('Speak normally. The bar should move clearly. Nothing is saved or sent.') if opened else
                            self.tr('This microphone is not connected. Nobody hears you until it is back.') if missing else
                            self.tr('The microphone could not be opened. Check it in the Windows sound and privacy settings.'))
        if not opened:
            self.again.pack(side='left')
        else:
            self.again.pack_forget()
            self.until = time.monotonic() + LISTENING
            self.poll()

    def poll(self):
        self.timer = None
        if time.monotonic() > self.until:
            self.stop()
            self.meter.coords(self.bar, 0, 0, 0, 16)
            self.hint.configure(text='')
            self.again.pack(side='left')
            return
        level = self.microphones.level()
        if level is not None:
            self.shown = max(level, self.shown - .06)
        self.meter.coords(self.bar, 0, 0, round(260 * self.shown), 16)
        self.meter.itemconfigure(self.bar, fill=LOUD if self.shown > .95 else LEVEL)
        self.timer = self.window.after(50, self.poll)

    def save(self):
        self.stop()
        if not self.window.done(choice(True, self.microphone)):
            self.open()

    def stop(self):
        if self.timer is not None:
            self.window.after_cancel(self.timer)
            self.timer = None
        self.microphones.stop()


PAGES = (
    Page(FAIR_PLAY, FAIR_PLAY_VERSION, MUST, 'We missed Factions too.', (
        'We’ve kept the original weapon balance and left the game’s glitches unpatched.',
        'Play to win, give newcomers room to learn and keep the banter friendly. '
        'Cheating, griefing or deliberately exploiting glitches will get you banned. '
        'It ruins the game for everyone else.',
        'Accidents happen. Being good at the game is fine. You don’t have to play badly '
        'on purpose. Just remember that the rookie on the other team is here to have fun, too.',
        'Now get out there, Straggler! Your clan is starving…'), FairPlay),
    Page('voice', 1, CHOICE, 'Voice chat is here',
         ('You now hear players who use their microphone. You can mute anyone in the pause menu.',), Voice, microphone_on),
)


class Welcome(tk.Toplevel):
    def __init__(self, parent, settings, todo, *, config=None, pages=PAGES, microphones=None):
        super().__init__(parent)
        self.tr = translator(parent)
        self.withdraw()
        self.transient(parent)
        self.resizable(False, False)
        self.settings, self.todo, self.pages, self.config = settings, todo, pages, config or {}
        self.microphones = microphones or Microphones()
        self.at, self.ready, self.result, self.content = 0, 0, False, None
        self.protocol('WM_DELETE_WINDOW', self.close)
        self.bind('<Escape>', lambda _: self.close())
        self.bind('<Destroy>', lambda event: event.widget is self and self.release())
        left, _, right, _ = work_area(parent)
        self.wrap = min(round(self.winfo_fpixels('5.1i')), right - left - 100)
        background = ttk.Style(self).lookup('TFrame', 'background') or self.cget('bg')
        head = tk.Frame(self, bg=DARK, padx=20, pady=14)
        head.pack(fill='x')
        self.count = tk.Label(head, bg=DARK, fg='#b9c4b7', font=('Segoe UI', 10))
        self.count.pack(side='right', anchor='n', padx=(12, 0))
        self.heading = tk.Label(head, bg=DARK, fg=LIGHT, font=('Segoe UI', 15, 'bold'), anchor='w', justify='left')
        self.heading.pack(side='left', fill='x', expand=True)
        self.foot = ttk.Frame(self, padding=(20, 10, 20, 16))
        self.foot.pack(side='bottom', fill='x')
        self.error = tk.Label(self.foot, bg=background, fg=ERROR, wraplength=self.wrap, justify='left', anchor='w')
        self.buttons = ttk.Frame(self.foot)
        self.buttons.pack(side='bottom', fill='x')
        self.middle = tk.Frame(self, bg=background)
        self.middle.pack(fill='both', expand=True)
        self.area = ScrollArea(self.middle, background, self.wrap + 44)
        self.area.fill()
        self.show_page()

    @property
    def page(self):
        return self.todo[self.at]

    def show_page(self):
        tr, page = self.tr, self.page
        for child in self.area.body.winfo_children():
            child.destroy()
        self.body = ttk.Frame(self.area.body, padding=(20, 16, 24, 6))
        self.body.pack(fill='both', expand=True)
        self.title(tr('Stragglers — Fair play') if page.id == FAIR_PLAY else 'Stragglers — ' + tr(page.title))
        self.heading.configure(text=tr(page.title), wraplength=self.wrap - 70)
        self.count.configure(text=tr('{page} of {count}', page=self.at + 1, count=len(self.todo)) if len(self.todo) > 1 else '')
        for text in page.text:
            ttk.Label(self.body, text=tr(text), wraplength=self.wrap, justify='left').pack(anchor='w', pady=(0, 12))
        self.part = ttk.Frame(self.body)
        self.part.pack(fill='x')
        self.clear()
        self.content = page.content(self) if page.content else None
        if not page.content:
            self.got_it = self.button(tr('Got it'), self.done, 'right')
        self.settle()

    def clear(self):
        """Empty the changing part of a page and the row of buttons."""
        self.error.pack_forget()
        for child in (*self.part.winfo_children(), *self.buttons.winfo_children()):
            child.destroy()
        self.buttons.configure(height=1)   # an emptied frame would keep its size

    def button(self, text, command, side):
        button = ttk.Button(self.buttons, text=text, command=self.guarded(command))
        button.pack(side=side, padx=(8, 0) if side == 'right' else (0, 8))
        button.bind('<Return>', self.invoke_focused)
        return button

    def guarded(self, command):
        return lambda: time.monotonic() >= self.ready and command()

    @staticmethod
    def invoke_focused(event):
        event.widget.invoke()
        return 'break'

    def settle(self):
        """Size and place the window for what it shows now, and let nobody press the next button by accident."""
        self.ready = time.monotonic() + PAUSE
        self.update_idletasks()
        left, top, right, bottom = work_area(self.master)
        frame_x, frame_y = window_frame()
        needed = self.heading.master.winfo_reqheight() + self.area.body.winfo_reqheight() + self.foot.winfo_reqheight()
        width = min(max(self.wrap + 44, self.foot.winfo_reqwidth()), right - left - frame_x)
        height = min(needed, bottom - top - frame_y)
        parent = self.master
        keep_on_screen(self, parent.winfo_rootx() + (parent.winfo_width() - width) // 2,
                       parent.winfo_rooty() + (parent.winfo_height() - height) // 2, width, height)
        self.area.canvas.yview_moveto(0)
        first = getattr(self.content, 'first', None)
        (first or self).focus_set()

    def store(self, change):
        """Merge into what is saved now. False, with the reason on screen, when that fails."""
        try:
            config = self.settings.load()
            config.update(change(config))
            self.settings.save(config)
            return True
        except UNSAVED:
            self.error.configure(text=self.tr('This setting could not be saved. Nothing was changed.'))
            self.error.pack(fill='x', pady=(0, 10))
            self.settle()
            return False

    def done(self, choices=None):
        page = self.page
        if not self.store(lambda config: finished(config, page, self.pages) | (choices or {})):
            return False
        if self.at + 1 < len(self.todo):
            self.at += 1
            self.show_page()
        else:
            self.leave(True)
        return True

    def close(self):
        """Closing never accepts or turns anything on. Only what must be accepted stops the start."""
        page = self.page
        if page.kind == MUST:
            self.leave(False)
        elif self.store(lambda config: closed(config, page)):
            self.leave(True)
        else:
            messagebox.showerror(self.title(), self.error.cget('text'), parent=self)
            self.leave(False)

    def leave(self, result):
        self.result = result
        self.destroy()

    def release(self):
        if self.content is not None and hasattr(self.content, 'stop'):
            self.content.stop()
        self.microphones.close()

    def show(self):
        self.deiconify()
        self.settle()
        self.grab_set()
        self.wait_window()
        return self.result


def introduce(parent, settings, pages=PAGES, **options):
    """Show what this player has not seen. True: go on with the start."""
    config = settings.load()
    known = [page for page in pages if found(config, page)]
    if known:   # turning the feature off later must not bring its page back
        try:
            config.update(noted(config, SEEN, *known))
            settings.save(config)
        except UNSAVED:
            pass   # nothing is lost, the next start tries again
    todo = pending(config, pages)
    return not todo or Welcome(parent, settings, todo, config=config, pages=pages, **options).show()
# Stragglers Online changes on 2026-12-26. See CHANGES.md.
