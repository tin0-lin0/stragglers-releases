"""Play with friends: open a party, join one with a code or answer an invitation, while the game runs. The work is done by tools/factions_party.py."""
import json
import time
import tkinter as tk
from tkinter import ttk

from factions_client_profile import atomic_file
from factions_party import STATUS, WISH, read_json
from stragglers_i18n import translator

OLD = 10              # seconds until a status nobody renews no longer counts


class PartyPanel(ttk.Frame):
    """`takes`: whether friends may invite this player, `save_takes` keeps a change."""
    def __init__(self, parent, folder, takes=True, save_takes=lambda value: None):
        super().__init__(parent)
        self.tr, self.folder = translator(parent), folder
        self.running, self.read_at, self.shown, self.asked = False, 0, None, None
        self.status = {}
        self.columnconfigure(2, weight=1)
        self.title = ttk.Label(self, text=self.tr('Play with friends'), font=('Segoe UI', 10, 'bold'))
        self.title.grid(row=0, column=0, padx=(0, 12))
        # Outside of a party
        self.outside = ttk.Frame(self)
        self.open = ttk.Button(self.outside, text=self.tr('Open a party'), command=lambda: self.send('open'))
        self.open.pack(side='left')
        ttk.Label(self.outside, text=self.tr('or enter a code:')).pack(side='left', padx=(12, 6))
        self.typed = tk.StringVar()
        self.entry = tk.Entry(self.outside, textvariable=self.typed, width=11, font=('Consolas', 11))
        self.entry.pack(side='left')
        self.entry.bind('<Return>', lambda event: self.join_party())
        self.join = ttk.Button(self.outside, text=self.tr('Join'), command=self.join_party)
        self.join.pack(side='left', padx=(6, 0))
        # In a party, or on the way into one
        self.inside = ttk.Frame(self)
        self.code = tk.StringVar()
        self.code_field = tk.Entry(self.inside, textvariable=self.code, state='readonly', width=11, justify='center',
                                   font=('Consolas', 14, 'bold'), readonlybackground='#e4e6e2')
        self.copy = ttk.Button(self.inside, text=self.tr('Copy code'), command=self.copy_code)
        self.leave = ttk.Button(self.inside, command=lambda: self.send('leave'))
        # Somebody invites this player
        self.invited, self.invitation = ttk.Frame(self), None
        self.accept = ttk.Button(self.invited, text=self.tr('Join'), command=lambda: self.send('accept', id=self.invitation))
        self.accept.pack(side='left')
        self.decline = ttk.Button(self.invited, text=self.tr('Not now'), command=lambda: self.send('decline', id=self.invitation))
        self.decline.pack(side='left', padx=(6, 0))
        self.takes = tk.BooleanVar(self, takes)
        self.switch = ttk.Checkbutton(self, text=self.tr('Allow invitations'), variable=self.takes,
                                      command=lambda: save_takes(self.takes.get()))
        self.switch.grid(row=0, column=3, padx=(10, 0))
        self.hint = tk.StringVar()
        # Beside the buttons, because the page is high enough already. It asks for little and takes what they leave.
        self.line = line = ttk.Label(self, textvariable=self.hint, width=20, wraplength=300)
        self.below = None
        line.bind('<Configure>', lambda event: line.configure(wraplength=max(1, event.width)))
        for part in (self, self.outside, self.inside, self.invited, self.switch):      # whatever changes the room for it
            for event in ('<Configure>', '<Map>', '<Unmap>'): part.bind(event, lambda _: self.place_hint(), add=True)
        self.show()

    def place_hint(self):
        """Beside the buttons, or below them when larger text leaves too little there."""
        shown = [w for w in (self.title, self.outside, self.inside, self.invited, self.switch) if w.winfo_manager()]
        below = 1 < self.winfo_width() < sum(w.winfo_reqwidth() for w in shown) + 34 + self.line.winfo_reqwidth()
        if below != self.below:
            self.below = below
            if below: self.line.grid(row=1, column=0, columnspan=4, sticky='ew', padx=0, pady=(3, 0))
            else: self.line.grid(row=0, column=2, columnspan=1, sticky='ew', padx=(12, 0), pady=0)

    def send(self, wish, **more):
        """The answer comes with the next status. Until then the buttons rest, so that nobody presses twice."""
        if not self.running or self.asked:
            return
        try:
            atomic_file(self.folder / WISH, json.dumps(dict(wish=wish, **more)).encode())
        except OSError:
            self.hint.set(self.tr('The server could not be reached. Please try again.'))
            return
        self.asked = time.monotonic(), self.status.get('updated_at')
        self.show()

    def join_party(self):
        code = self.typed.get().strip()
        if code:
            self.send('join', code=code)
        else:
            self.entry.focus_set()

    def copy_code(self):
        self.clipboard_clear()
        self.clipboard_append(self.code.get())
        self.copy.configure(text=self.tr('Copied'))
        self.after(1500, lambda: self.copy.winfo_exists() and self.copy.configure(text=self.tr('Copy code')))

    def refresh(self, pid):
        """Called with every poll of the window. pid: the running helper, or None."""
        if time.monotonic() - self.read_at < .5 and self.running == bool(pid):
            return
        self.read_at, self.running = time.monotonic(), bool(pid)
        found = read_json(self.folder / STATUS) if pid else None
        fresh = (found and found.get('pid') == pid and isinstance(found.get('updated_at'), (int, float))
                 and abs(time.time() - found['updated_at']) < OLD)
        self.status = found if fresh else {}
        if self.asked and (not pid or self.status.get('updated_at') != self.asked[1] and not (self.folder / WISH).exists()
                           or time.monotonic() - self.asked[0] > OLD):
            self.asked = None
        self.show()

    def show(self):
        state = self.status.get('state') if self.running else None
        members = [name for name in self.status.get('members') or () if isinstance(name, str)]
        names, tr = ', '.join(members), self.tr
        missing = self.running and self.status.get('supported') is False
        busy = self.status.get('busy') is True and state not in ('opening', 'joining')     # those only wait, and can be cancelled
        offers = [row for row in self.status.get('invitations') or () if isinstance(row, dict)] if self.running else []
        offer = offers[0] if offers and state not in ('opening', 'joining') else None      # The oldest. The next one follows.
        self.invitation = offer.get('id') if offer else None
        if offer:
            hint = (tr('{name} invites you to a party. You can join when your game is back in the Factions menu.', name=offer.get('name'))
                    if busy else tr('{name} invites you to a party.', name=offer.get('name')))
        elif missing:
            hint = tr("Inviting friends isn't available yet. Everything else works as usual.")
        elif self.status.get('notice'):
            hint = tr(self.status['notice'])
        elif busy:       # leaving in the middle of a match could count as deserting
            hint = (tr('In the party: {names}. You can leave when your game is back in the Factions menu.', names=names) if members else
                    tr('You can open or join a party when your game is back in the Factions menu.'))
        elif state in ('leader', 'guest') and members:
            hint = (tr('In the party: {names}. Everybody in first, then you start the search or a private match.', names=names)
                    if state == 'leader' else
                    tr('In the party: {names}. {leader} starts the search or a private match, and your game follows.',
                       names=names, leader=members[0]))
        elif state == 'opening':
            hint = tr('Go to Factions in the game. The party opens there by itself.')
        elif state == 'joining':
            hint = tr('Go to Factions in the game. You will join the party there automatically.')
        elif not self.running:
            hint = tr('Start the game with “Connect and launch” first.')
        elif self.status.get('problem'):
            hint = tr(self.status['problem'])
        elif self.status.get('friends'):
            hint = tr('Invite from the FRIENDS list in Factions, or send a code.')
        else:
            hint = tr('Open a party and send the code to your friends, or enter the code of a friend.')
        now = state, hint, self.status.get('code'), self.running, bool(self.asked), busy, self.invitation
        if now == self.shown:
            return
        self.shown = now
        self.hint.set(hint)
        inside = state in ('leader', 'guest', 'opening', 'joining')
        now_shown = self.invited if offer else self.inside if inside else self.outside
        for part in (self.outside, self.inside, self.invited):
            if part is not now_shown: part.grid_remove()
        now_shown.grid(row=0, column=1)
        if now_shown is self.outside: self.switch.grid()
        else: self.switch.grid_remove()          # In a party the names need the room.
        ready = 'normal' if self.running and self.status and not self.asked and not busy and not missing else 'disabled'
        for widget in (self.open, self.entry, self.join, self.leave, self.accept):
            widget.configure(state=ready)
        self.decline.configure(state='disabled' if self.asked else 'normal')     # Also during a match.
        for widget in (self.code_field, self.copy, self.leave):
            widget.pack_forget()
        if state in ('leader', 'guest'):
            self.code.set(self.status.get('code') or '')
            self.code_field.pack(side='left')
            self.copy.pack(side='left', padx=(8, 0))
            self.typed.set('')
        self.leave.configure(text=tr('Leave party') if state in ('leader', 'guest') else tr('Cancel'))
        self.leave.pack(side='left', padx=(8 if state in ('leader', 'guest') else 0, 0))
# Stragglers Online changes on 2026-12-29. See CHANGES.md.
