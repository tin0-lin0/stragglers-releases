"""Factions trophies: what is unlocked, what is missing and how to earn it."""
from pathlib import Path
import time
import tkinter as tk
from tkinter import ttk

from factions_trophies import GROUPS, TROPHIES, condition
from factions_trophy_sync import TrophySync
from stragglers_i18n import translator
from stragglers_ui import BRANDING, open_link

BOARD = 'https://stragglers.online/leaderboards/trophies'
BACKGROUND, TEXT, MUTED, EARNED = '#17201a', '#eef0e8', '#a0aaa1', '#c6d58a'
ICON = 48


class TrophyPanel(ttk.Frame):
    def __init__(self, parent, folder, *, choice=None, save=None, sync=None):
        super().__init__(parent, padding=(18, 14))
        self.tr = tr = translator(parent)
        self.sync = sync or TrophySync(folder, choice=choice)
        self.save, self.credential, self.saved_choice = save, None, self.sync.choice
        self.shown = None
        self.count, self.status = tk.StringVar(self), tk.StringVar(self)
        head = ttk.Frame(self)
        head.pack(fill='x')
        ttk.Label(head, textvariable=self.count, font=('Segoe UI', 15, 'bold')).pack(side='left')
        ttk.Button(head, text=tr('Trophy leaderboard ↗'), command=lambda: open_link(self, BOARD)).pack(side='right')
        self.sharing = tk.BooleanVar(self, value=True)
        self.share_button = ttk.Checkbutton(self, text=tr('Show my trophies to other members on stragglers.online'),
                                            variable=self.sharing, command=self.toggle, state='disabled')
        self.share_button.pack(anchor='w', pady=(8, 0))
        ttk.Label(self, textvariable=self.status, wraplength=790).pack(anchor='w', pady=(2, 10))
        box = tk.Frame(self, bg=BACKGROUND)
        box.pack(fill='both', expand=True)
        self.canvas = tk.Canvas(box, bg=BACKGROUND, highlightthickness=0, height=200, yscrollincrement=20, takefocus=True)
        bar = ttk.Scrollbar(box, command=self.canvas.yview)
        self.canvas.configure(yscrollcommand=bar.set)
        bar.pack(side='right', fill='y')
        self.canvas.pack(side='left', fill='both', expand=True)
        self.list = tk.Frame(self.canvas, bg=BACKGROUND, padx=12, pady=8)
        item = self.canvas.create_window(0, 0, anchor='nw', window=self.list)
        self.list.bind('<Configure>', lambda e: self.canvas.configure(scrollregion=self.canvas.bbox('all')))
        self.canvas.bind('<Configure>', lambda e: self.canvas.itemconfigure(item, width=e.width))
        for key, amount, unit in (('Up', -2, 'units'), ('Down', 2, 'units'), ('Prior', -1, 'pages'), ('Next', 1, 'pages')):
            self.canvas.bind(f'<{key}>', lambda e, a=amount, u=unit: self.canvas.yview_scroll(a, u))
        self.icons = self.load_icons()
        self.rows = {}
        self.build()
        self.scrollable(box)
        self.render(dict(status='signed_out', sharing=True, unlocked={}, choice=self.sync.choice))
        self.timer = self.after(1000, self.poll)
        self.bind('<Destroy>', self.close, add='+')

    def load_icons(self):
        """{trophy: (locked, earned)} cut from one picture. Without it the list has no icons."""
        try:
            sheet = tk.PhotoImage(master=self, file=str(Path(BRANDING) / 'trophies.png'))
        except tk.TclError:
            return {}
        result = {}
        for i, trophy in enumerate(TROPHIES):
            pair = []
            for top in (ICON, 0):
                image = tk.PhotoImage(master=self, width=ICON, height=ICON)
                self.tk.call(image, 'copy', sheet, '-from', i * ICON, top, (i + 1) * ICON, top + ICON)
                pair.append(image)
            result[trophy['id']] = tuple(pair)
        return result

    def build(self):
        tr, line = self.tr, 0
        for column in (0, 1):
            self.list.columnconfigure(column, weight=1, uniform='half')
        for group in GROUPS:
            tk.Label(self.list, text=tr(group), bg=BACKGROUND, fg=EARNED, font=('Segoe UI', 11, 'bold')).grid(
                row=line, column=0, columnspan=2, sticky='w', pady=(10, 4))
            line += 1
            members = [t for t in TROPHIES if t['group'] == group]
            for i, trophy in enumerate(members):
                cell = tk.Frame(self.list, bg=BACKGROUND)
                cell.grid(row=line + i // 2, column=i % 2, sticky='new', padx=(0, 14), pady=6)
                cell.columnconfigure(1, weight=1)
                icon = tk.Label(cell, bg=BACKGROUND)
                icon.grid(row=0, column=0, rowspan=3, sticky='n', padx=(0, 10))
                labels = []
                for row, (text, colour, font) in enumerate((
                        (trophy['name'], TEXT, ('Segoe UI', 10, 'bold')),
                        (condition(trophy, tr), MUTED, ('Segoe UI', 9)), ('', MUTED, ('Segoe UI', 9)))):
                    label = tk.Label(cell, text=text, bg=BACKGROUND, fg=colour, font=font, anchor='w', justify='left', width=1)
                    label.grid(row=row, column=1, sticky='ew')
                    label.bind('<Configure>', lambda e: e.widget.configure(wraplength=max(80, e.width - 4)))
                    labels.append(label)
                self.rows[trophy['id']] = (trophy, icon, labels[0], labels[2])
            line += (len(members) + 1) // 2

    def scrollable(self, widget):
        """Wheel events go to the widget under the pointer, so every row passes them on."""
        widget.bind('<MouseWheel>', lambda e: self.canvas.yview_scroll(-3 if e.delta > 0 else 3, 'units'))
        widget.bind('<Button-4>', lambda e: self.canvas.yview_scroll(-3, 'units'))
        widget.bind('<Button-5>', lambda e: self.canvas.yview_scroll(3, 'units'))
        for child in widget.winfo_children():
            self.scrollable(child)

    def close(self, event):
        if event.widget is self:
            self.after_cancel(self.timer)
            self.credential = None

    def set_credential(self, credential):
        self.credential = credential

    def toggle(self):
        self.sync.set_sharing(self.sharing.get())
        self.refresh()

    def poll(self):
        self.timer = self.after(2000, self.poll)
        self.refresh()

    def refresh(self):
        # Best effort, like the community panel: never stop the launcher's own loop.
        try:
            view = self.sync.tick(self.credential)
        except Exception:
            return
        if view['choice'] != self.saved_choice:
            self.saved_choice = view['choice']
            if self.save:
                # Keep only an opt-out across restarts. An old "share" could undo a newer opt-out from another PC.
                self.save(self.saved_choice if self.saved_choice and not self.saved_choice[1] else None)
        self.render(view)

    def render(self, view):
        if view == self.shown:
            return
        self.shown = view
        tr, unlocked = self.tr, view['unlocked']
        self.sharing.set(view['sharing'])
        self.share_button.configure(state='disabled' if view['status'] in ('signed_out', 'rejected') else 'normal')
        self.count.set(tr('{count} of {total} Factions trophies', count=len(unlocked), total=len(TROPHIES)))
        self.status.set({
            'signed_out': tr('Sign in with Discord on the first tab to see your trophies.'),
            'local': tr('Not shared. Your trophies are shown on this PC only.'),
            'sending': tr('Updating your list on stragglers.online…'),
            'removing': tr('Removing your list from stragglers.online…'),
            'shared': tr('Your list on stragglers.online is up to date.'),
            'rejected': tr('Your sign-in ended. Select Sign in with Discord to reconnect.'),
            'failed': tr('Could not update stragglers.online. Your trophies are safe on this PC. The launcher will try again.'),
        }[view['status']])
        for number, (trophy, icon, name, state) in self.rows.items():
            when = unlocked.get(number)
            if self.icons:
                icon.configure(image=self.icons[number][when is not None])
            name.configure(fg=TEXT if when is not None else MUTED)
            if when is None:
                text = tr('Locked')
            else:
                text = tr('Unlocked {date}', date=time.strftime('%Y-%m-%d', time.localtime(when)))
            state.configure(text=tr(trophy['grade']) + '  ·  ' + text, fg=EARNED if when is not None else MUTED)
# Stragglers Online changes on 2026-12-25. See CHANGES.md.
