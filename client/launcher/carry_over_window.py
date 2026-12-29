"""The first start of a new version: take over settings and saves of an earlier one? See tools/carry_over.py."""
import gc
import queue
import threading
import time
import tkinter as tk
from tkinter import filedialog, ttk

import carry_over
from stragglers_i18n import Translator
from stragglers_ui import keep_on_screen, work_area

DARK, LIGHT, ERROR = '#17201a', '#ede9db', '#a32020'


class CarryOver(tk.Tk):
    """.start is True when the launcher should open: after a copy or "Start fresh", not after closing the window."""
    def __init__(self, client, sources, language='en', icon=None):
        super().__init__()
        try:
            self.withdraw()
            self.client, self.sources, self.tr = client, sources, Translator(language)
            self.build(icon)
        except BaseException:
            self.destroy()   # a hidden window left behind would own the launcher's variables and pictures
            raise

    def build(self, icon):
        self.start, self.stop, self.worker, self.closing = False, threading.Event(), None, False
        self.news = queue.SimpleQueue()
        self.title('Stragglers')
        self.resizable(False, False)
        try:
            if icon and icon.is_file():
                self.iconbitmap(default=str(icon))
        except (OSError, tk.TclError):
            pass
        self.protocol('WM_DELETE_WINDOW', self.close)
        self.bind('<Escape>', lambda _: self.close())
        left, top, right, bottom = work_area(self)
        self.wrap = min(round(self.winfo_fpixels('5.1i')), right - left - 100)
        self.heading = tk.Label(self, bg=DARK, fg=LIGHT, font=('Segoe UI', 15, 'bold'), anchor='w', justify='left',
                                padx=20, pady=14, wraplength=self.wrap)
        self.heading.pack(fill='x')
        body = ttk.Frame(self, padding=(20, 16, 20, 16))
        body.pack(fill='both', expand=True)
        self.text = ttk.Label(body, wraplength=self.wrap, justify='left',
                              text=self.tr('They are copied into this new version. The old folder stays as it is.'))
        self.text.pack(anchor='w')
        self.picker = ttk.Combobox(body, state='readonly')
        self.picker.bind('<<ComboboxSelected>>', lambda _: self.show(self.picker.current()))
        self.place = ttk.Label(body, wraplength=self.wrap, justify='left')
        self.place.pack(anchor='w', pady=(12, 0))
        self.error = tk.Label(body, fg=ERROR, wraplength=self.wrap, justify='left', anchor='w',
                              bg=ttk.Style(self).lookup('TFrame', 'background') or self.cget('bg'))
        self.bar = ttk.Progressbar(body, maximum=1)
        self.buttons = ttk.Frame(body)
        self.buttons.pack(side='bottom', fill='x', pady=(18, 0))
        self.yes = self.button(self.tr('Yes, copy them'), self.copy, 'left')
        self.other = self.button(self.tr('Choose another folder…'), self.choose, 'left')
        self.fresh = self.button(self.tr('Start fresh'), self.start_fresh, 'right')
        self.cancel = ttk.Button(self.buttons, text=self.tr('Cancel'), command=self.stop.set)
        self.show(0)
        self.update_idletasks()
        keep_on_screen(self, left + (right - left - self.winfo_reqwidth()) // 2, top + (bottom - top - self.winfo_reqheight()) // 3)
        self.deiconify()

    def button(self, text, command, side):
        button = ttk.Button(self.buttons, text=text, command=command)
        button.pack(side=side, padx=(8, 0) if side == 'right' else (0, 8))
        button.bind('<Return>', lambda _: button.invoke())
        return button

    def show(self, index):
        """One of the found folders. With several there is a list, the last used one first."""
        self.source, tr = self.sources[index], self.tr
        def name(source):
            return source.version or tr('Earlier version')
        self.heading.configure(text=tr('Take over settings and saves from {version}?', version=self.source.version)
                               if self.source.version else tr('Take over settings and saves from an earlier version?'))
        day = time.strftime('%Y-%m-%d', time.localtime(self.source.used))
        self.place.configure(text=tr('Last used: {date}', date=day) + '\n' + str(self.source.folder))
        if len(self.sources) > 1:
            self.picker.configure(values=[f'{name(s)} — {s.folder}' for s in self.sources])
            self.picker.current(index)
            self.picker.selection_clear()
            self.picker.pack(fill='x', pady=(12, 0), before=self.place)

    def tell(self, text=''):
        self.error.configure(text=self.tr(text) if text else '')
        if text:
            self.error.pack(anchor='w', pady=(12, 0))
        else:
            self.error.pack_forget()

    def choose(self):
        self.tell()
        folder = filedialog.askdirectory(parent=self, mustexist=True, initialdir=str(self.source.folder.parent))
        if not folder:
            return
        source = carry_over.chosen(folder, self.client)
        if source is None:
            return self.tell('No settings or saves of an earlier version were found in this folder.')
        self.sources = [source, *(s for s in self.sources if s.folder != source.folder)]
        self.show(0)

    def start_fresh(self):
        try:
            carry_over.start_fresh(self.client)
        except OSError:
            # Neither a copy nor an empty folder is possible here. The launcher opens anyway, and the next start asks again.
            self.fresh.configure(text=self.tr('Open the launcher anyway'), command=self.open_anyway)
            return self.tell('This version cannot write to its own folder. Move it to another place, for example Documents.')
        self.open_anyway()

    def open_anyway(self):
        self.start = True
        self.destroy()

    def copy(self):
        self.tell()
        self.stop.clear()
        for button in (self.yes, self.other, self.fresh):
            button.pack_forget()
        self.picker.configure(state='disabled')
        self.cancel.pack(side='right')
        self.bar.configure(value=0)
        self.bar.pack(fill='x', pady=(12, 0))
        source = self.source
        def work():
            try:
                carry_over.take_over(source, self.client, self.stop.is_set,
                                     lambda done, total: self.news.put(done / total if total else 1))
                self.news.put(None)
            except carry_over.Cancelled:
                self.news.put('')
            except carry_over.NotCopied as error:
                self.news.put(str(error))
            except Exception:
                self.news.put('The files could not be copied. Check that both folders can be opened and try again.')
        self.worker = threading.Thread(target=work)   # not a daemon: it always ends with a whole copy or none
        self.worker.start()
        self.poll()

    def poll(self):
        while True:
            try:
                news = self.news.get_nowait()
            except queue.Empty:
                self.after(50, self.poll)
                return
            if isinstance(news, float) or isinstance(news, int):
                self.bar.configure(value=news)
                continue
            break
        self.worker.join()
        self.worker = None
        if news is None:
            self.start = True   # also when it was closed in the last moment: the copy is there
        if news is None or self.closing:
            self.destroy()
            return
        self.bar.pack_forget()
        self.cancel.pack_forget()
        self.picker.configure(state='readonly')
        self.yes.pack(side='left', padx=(0, 8))
        self.other.pack(side='left', padx=(0, 8))
        self.fresh.pack(side='right', padx=(8, 0))
        self.tell(news)

    def close(self):
        """Nothing is decided, so nothing opens and the next start asks again. A running copy is taken back first."""
        if self.worker:
            self.closing = True
            self.stop.set()
        else:
            self.destroy()


def ask(client, sources, language, icon):
    try:
        window = CarryOver(client, sources, language, icon)
        try:
            window.mainloop()
        finally:
            try:
                window.destroy()
            except tk.TclError:
                pass   # as usual: it closed itself
        return window.start
    finally:
        # Tcl ends the whole program when a thread of the launcher frees this window later: now, on this thread.
        window = None
        gc.collect()


def first_start(client, language, icon=None):
    """Before the launcher's window. False: the player closed the question, or another start in this folder asks it."""
    client = client.resolve()
    with carry_over.locked(client) as free:
        if free is False:
            return False
        if free:
            carry_over.clean(client)
        if free and carry_over.needed(client):
            sources = carry_over.find(client)
            if sources:
                if not ask(client, sources, language(sources[0].folder / carry_over.DATA / 'launcher.json'), icon):
                    return False
    carry_over.note(client)
    return True
# Stragglers Online changes on 2026-12-29. See CHANGES.md.
