"""Matchmaking information and opt-in invitations for the multiplayer setup screen."""
from datetime import datetime
import tkinter as tk
import webbrowser
from tkinter import ttk
from stragglers_i18n import translator
from stragglers_ui import open_link

from factions_community_presence import DEFAULT, PLAYLISTS, PresenceMonitor, notify

LFG = 'https://discord.com/channels/1572236973781942345/1572238926461014147'
INVITE = 'https://stragglers.online/discord'


BACKGROUND = '#17201a'
TEXT = '#ede9db'
MUTED = '#bdc8bd'
ACCENT = '#c6d58a'
WARNING = '#ffbe83'


def elapsed(seconds, tr):
    if seconds is None:
        return tr('Time unknown')
    if seconds < 60:
        return tr('{count}s ago', count=seconds)
    if seconds < 3600:
        return tr('{count} min ago', count=seconds // 60)
    return tr('{count} h ago', count=seconds // 3600)


READY_HELP = (
    'Nothing is posted to Discord. You start the game and search yourself.\n\n'
    'For 15 min, others see a Ready count without your name. If someone else is ready, both can get '
    'a quiet alert. You also get search alerts for Supply Raid · No Parties.'
)
SEARCH_HELP = (
    'Get quiet alerts on this PC for new searches in any playlist for one hour. Alerts pause in game.\n\n'
    'No Discord posts. Your choice is saved here. Ready has its own alerts.'
)


class ControlHelp(tk.Label):
    """A separate, non-toggling help target. Keep the hint inside the launcher."""

    def __init__(self, control, message):
        super().__init__(control.master, text='ⓘ', bg=BACKGROUND, fg=ACCENT, cursor='hand2',
                         font=('Segoe UI Symbol', 11), padx=3, pady=0, borderwidth=0)
        self.control = control
        self.message = message
        self.pending = self.tip = None
        for target in (control, self):
            target.bind('<Enter>', self.schedule, add='+')
            for event in ('<Leave>', '<Unmap>', '<Destroy>', '<FocusOut>'):
                target.bind(event, self.hide, add='+')
        self.bind('<Button-1>', self.show)
        control.bind('<ButtonPress>', self.hide, add='+')
        control.bind('<F1>', self.show, add='+')
        control.bind('<Escape>', self.dismiss, add='+')

    def schedule(self, event):
        self.hide()
        self.pending = self.after(400, self.show)

    def show(self, event=None):
        self.hide()
        if not self.winfo_ismapped() or not self.control.winfo_ismapped():
            return
        window = self.winfo_toplevel()
        width = min(window.winfo_width() - 16, int(window.winfo_fpixels('3.8i')))
        self.tip = tk.Label(window, text=self.message, justify='left', wraplength=max(80, width - 30),
                            font=('Segoe UI', 10), fg=TEXT, bg='#232f27', padx=12, pady=9,
                            highlightthickness=1, highlightbackground=ACCENT)
        # Place relative to the owning window, including on a secondary monitor.
        height = self.tip.winfo_reqheight()
        right = self.winfo_rootx() - window.winfo_rootx() + self.winfo_width()
        top = self.control.winfo_rooty() - window.winfo_rooty()
        y = top + self.control.winfo_height() + 5
        if y + height > window.winfo_height() - 6:
            y = top - height - 5
        self.tip.place(x=max(8, min(right, window.winfo_width()-8) - width), y=max(6, y), width=width)
        self.tip.lift()
        return 'break'

    def hide(self, event=None):
        if self.pending is not None:
            self.after_cancel(self.pending)
            self.pending = None
        if self.tip is not None:
            self.tip.destroy()
            self.tip = None

    def dismiss(self, event):
        if self.tip is not None or self.pending is not None:
            self.hide()
            return 'break'


class PresencePanel(tk.Frame):
    """One monitor per setup window, shared by the summary and the roster."""

    def __init__(self, parent, *, auto_watch=True, save_alerts=None):
        super().__init__(parent, bg=BACKGROUND, padx=14, pady=7)
        self.tr = tr = translator(parent)
        self.monitor = PresenceMonitor(tr=tr)
        self.auto_watch = auto_watch
        self.save_alerts = save_alerts
        self.stats = None
        self.credential = None
        self.details = None
        self.roster = ''
        self.columnconfigure(0, weight=1)
        self.summary = tk.Label(self, width=1, anchor="w", justify="left", bg=BACKGROUND, fg=TEXT, font=('Segoe UI', 11, 'bold'))
        self.summary.grid(row=0, column=0, sticky='ew')
        self.playlist = tk.Label(self, width=1, anchor="w", justify="left", bg=BACKGROUND, fg=ACCENT, font=('Segoe UI', 10, 'bold'))
        self.playlist.grid(row=1, column=0, sticky='ew', pady=(3,0))
        # Wrap long translations to the free space beside the alert controls.
        for label in (self.summary, self.playlist):
            label.bind('<Configure>', lambda event: event.widget.configure(wraplength=max(80, event.width - 4)))
        bottom = tk.Frame(self, bg=BACKGROUND)
        bottom.grid(row=2, column=0, sticky='ew', padx=(0, 12))
        bottom.columnconfigure(0, weight=1)
        self.preview = tk.Label(bottom, bg=BACKGROUND, fg=TEXT, anchor='w', width=1)
        self.preview.grid(row=0, column=0, sticky='ew', padx=(0,8))
        self.stamp = tk.Label(bottom, bg=BACKGROUND, fg=MUTED)
        self.stamp.grid(row=0, column=1, sticky='e')
        links = tk.Frame(self, bg=BACKGROUND)
        links.grid(row=0, column=1, columnspan=2, sticky='e')
        self.discord = ttk.Button(links, text=tr('Find players on Discord ↗'), command=lambda: webbrowser.open(LFG))
        self.discord.grid(row=0, column=0, padx=(0, 6))
        self.join = ttk.Button(links, text=tr('Join Discord ↗'), command=lambda: open_link(self, INVITE))
        self.show_button = ttk.Button(links, text=tr('Community'), command=self.show_details)
        self.show_button.grid(row=0, column=1, sticky='e')
        self.watching = tk.BooleanVar(self)
        self.watch_button = tk.Checkbutton(
            self, bg=BACKGROUND, fg=TEXT, selectcolor='#49603a', disabledforeground='#a0aaa1',
            activebackground=BACKGROUND, activeforeground=ACCENT, highlightbackground=BACKGROUND,
            highlightcolor=ACCENT, variable=self.watching, command=self.toggle_watch)
        self.watch_button.grid(row=2, column=1, sticky='e')
        self.watch_help = ControlHelp(self.watch_button, tr(SEARCH_HELP))
        self.watch_help.grid(row=2, column=2)
        self.ready_var = tk.BooleanVar(self)
        self.ready_button = tk.Checkbutton(
            self, bg=BACKGROUND, fg=ACCENT, selectcolor='#49603a', activebackground=BACKGROUND,
            activeforeground=TEXT, highlightbackground=BACKGROUND, highlightcolor=ACCENT,
            variable=self.ready_var, command=self.toggle_ready)
        self.ready_button.grid(row=1, column=1, sticky='e')
        self.ready_help = ControlHelp(self.ready_button, tr(READY_HELP))
        self.ready_help.grid(row=1, column=2)
        self.render({'status': 'signed_out'})
        self.timer = self.after(1000, self.poll)
        self.bind('<Destroy>', self.close, add='+')

    def close(self, event):
        if event.widget is self:
            self.after_cancel(self.timer)
            self.monitor.close()

    def set_credential(self, credential):
        if self.credential is credential:
            return
        old_key = self.monitor.key
        self.credential = credential
        self.refresh()
        if (credential and self.auto_watch and self.monitor.key and self.monitor.key != old_key
                and self.monitor.status != 'unauthorized'):
            # One timer per sign-in, never extended by the regular refresh loop.
            self.monitor.watch(True)

    def toggle_watch(self):
        self.auto_watch = self.watching.get()
        self.monitor.watch(self.auto_watch)
        if self.save_alerts:
            self.save_alerts(self.auto_watch)
        self.refresh()

    def poll(self):
        self.timer = self.after(1000, self.poll)
        if self.credential:
            self.refresh()

    def refresh(self):
        # Presence is best effort. A failed refresh must never stop the main
        # launcher's sign-in, health or process monitoring loop.
        try:
            view = self.monitor.tick(self.credential)
        except Exception:
            view = {'status': 'unavailable' if self.credential else 'signed_out'}
        self.render(view)
        if view.get('alert') and view['status'] == 'live':
            try:
                notify(view['alert'], self.winfo_toplevel(), tr=self.tr)
            except (RuntimeError, OSError, tk.TclError):
                pass

    def toggle_ready(self):
        self.monitor.ready(self.ready_var.get())
        self.refresh()

    def render(self, view):
        tr = self.tr
        status = view['status']
        has_data = status in ('live', 'stale')
        stale = status == 'stale'
        ready = view.get('ready_remaining', 0)
        others = view.get('ready_others')
        supported = others is not None and not view.get('connected')
        community = view.get('community')
        self.stats = dict(community or {}, online=view['online']) if status == 'live' else None
        launchers = view.get('launcher_others')
        quiet = has_data and not view['online']
        solo = status == 'live' and view['connected'] and view['online'] == 1
        if has_data:
            rooms = view['rooms']
            counts = [tr('{count} connected', count=view['online'])]
            if view['searching']:
                counts.append(tr('{count} searched recently', count=view['searching']))
            if rooms:
                counts.append(tr('1 public room') if len(rooms) == 1 else tr('{count} public rooms', count=len(rooms)))
            elif not view['rooms_fresh']:
                counts.append(tr('Rooms unknown'))
            summary = '  ·  '.join(counts)
            playlist = (tr('Try') if view['recommended_live'] else tr('Default')) + '    ' + tr(view['recommendation'])
            age = elapsed(view['age'], tr)
            stamp = tr('Last update {age}', age=age) if stale else tr('Updated {age}', age=age)
            preview = view['players'][0] if view['players'] else tr('Check back soon or turn on alerts.')
            recent = view.get('recent_age')
            history = ''
            if recent is not None:
                history = tr('Last search {age}', age=elapsed(recent, tr))
                if view['recent_mode']:
                    history += '  ·  ' + tr(view['recent_mode'])
            if stale:
                summary = tr('Last known   ·   {count} connected', count=view['online'])
                playlist = tr('Updates delayed. Player counts may have changed.')
                preview = tr('Checking again automatically…')
            elif ready or (others and not view['recommended_live'] and not view['connected']):
                playlist = tr('Search in Factions    {mode}', mode=tr(PLAYLISTS[DEFAULT]))
                if others:
                    summary = (tr('1 other player is ready') if others == 1 else tr('{count} other players are ready', count=others))
                    preview = tr('Use Connect and launch to join the search.')
                elif view['ready_confirmed']:
                    summary = tr('You’re ready  ·  Waiting for a partner')
                    preview = tr('Keep this window open for a desktop alert.')
                else:
                    summary = tr('Sharing your availability…')
                    preview = tr('Waiting for the next update.')
            elif solo:
                summary = tr('You’re the only one online right now')
            elif quiet:
                summary = tr('Start a game together')
                if launchers:
                    summary = (tr('1 other launcher seen') if launchers == 1 else tr('{count} other launchers seen', count=launchers))
                playlist = tr('Meet here    {mode}', mode=tr(PLAYLISTS[DEFAULT]))
                preview = history or (tr('Share Ready to find a partner.') if supported else tr('Find a partner on Discord.'))
            if stale:
                parts = [tr('LAST KNOWN ACTIVITY'), tr('Updates delayed. These players may have left.')]
            else:
                parts = [tr('CONNECTED NOW')]
                if solo:
                    parts.append(tr('Looks like you’re the only one online right now.'))
                elif not view['connected']:
                    parts.append(tr('You’re signed in. Enter Factions to appear online.'))
            parts.extend(view['players'])
            if not stale:
                parts.append(tr('Online now counts game connections. Searches and rooms show Factions activity.'))
                if launchers is not None:
                    if launchers:
                        launcher_line = (tr('1 other launcher seen in the last 65s') if launchers == 1 else
                                         tr('{count} other launchers seen in the last 65s', count=launchers))
                    else:
                        launcher_line = tr('No other launchers seen in the last 65s')
                    if others:
                        launcher_line += '  ·  ' + tr('{count} ready for {mode}', count=others, mode=tr(PLAYLISTS[DEFAULT]))
                    parts.append(launcher_line + ('  ·  ' + tr('Not counted online') if launchers else ''))
                elif others:
                    parts.append(tr('{count} ready for {mode}', count=others, mode=tr(PLAYLISTS[DEFAULT])))
            parts.extend(['', tr('PUBLIC ROOMS') if not stale else tr('LAST KNOWN PUBLIC ROOMS')])
            if rooms:
                parts.extend(rooms)
            elif not view['rooms_fresh']:
                parts.append(tr('Waiting for a fresh room list. Checking again automatically…'))
            else:
                parts.append(tr('No public rooms were listed.') if stale else tr('No public rooms open right now.'))
            parts.extend(['', tr('RECENT PUBLIC ROOMS')])
            if stale or not community:
                parts.append(tr('Room history is unavailable. Checking again automatically…'))
            elif not community['rooms']:
                parts.append(tr('No shared public rooms recorded in the past 7 days.'))
            else:
                parts.append(tr('Last seen in your local time  ·  Past 7 days'))
                for room in community['rooms']:
                    when = datetime.fromtimestamp(room['last_observed']).strftime('%d %b  %H:%M')
                    parts.append(when + '    ·    ' + tr('Peak {count}', count=room['peak']) +
                                 ('    ·    ' + tr('Observation gap') if room['observation_gap'] else ''))
                    parts.append(', '.join(room['participants']))
            if not stale:
                parts.extend(['', tr('FIND A GAME'), playlist])
                if ready:
                    parts.append(tr('You’re ready. Keep this window open.') if view['ready_confirmed']
                                 else tr('Waiting for Ready confirmation…'))
                if history:
                    parts.append(history + '  ·  ' + tr('May have ended'))
            if not stale and others is not None:
                parts.extend(['', tr('HOW READY WORKS'), tr('Ready shares a count without names for Supply Raid · No Parties.'),
                              tr('It enables local alerts for 15 minutes. Launch and search in Factions yourself.'),
                              tr('Changes appear on the next poll. Your signal expires within 65s of the last check.')])
            roster = '\n'.join(parts)
        else:
            summary = tr('Community activity')
            playlist = {
                'signed_out': tr('Enable multiplayer and sign in to see who’s online.'),
                'unauthorized': tr('Sign in again to view players and rooms.'),
                'loading': tr('Checking for players…'),
                'unavailable': tr('Player information is unavailable.'),
            }[status]
            preview = tr('You can still launch while activity is unavailable.') if status == 'unavailable' else ''
            stamp = ''
            roster = ''
        self.ready_var.set(ready > 0)
        if (status == 'live' and supported and view['recommendation'] == PLAYLISTS[DEFAULT]) or ready:
            text = tr('Share Ready · 15 min + alerts')
            if ready:
                label = tr('Ready') if view.get('ready_confirmed') else tr('Unconfirmed')
                text = tr('{label} · {count} min left', label=label, count=(ready+59)//60)
            self.ready_button.configure(text=text)
            self.ready_button.grid()
            self.ready_help.grid()
        else:
            self.ready_button.grid_remove()
            self.ready_help.grid_remove()
        if (quiet or solo) and not stale:
            self.discord.grid()
        else:
            self.discord.grid_remove()
        deadline = view.get('discord_join_by') if status == 'live' else None
        if deadline or status == 'unauthorized':
            self.discord.grid_remove()
            self.join.grid(row=0, column=0, padx=(0, 6))
            if deadline:
                playlist = tr('Join Discord and accept the rules by {date} to keep playing.',
                              date=datetime.fromtimestamp(deadline).strftime('%Y-%m-%d %H:%M'))
        else:
            self.join.grid_remove()
        self.summary.configure(text=summary, fg=MUTED if stale else TEXT)
        self.playlist.configure(text=playlist, fg=WARNING if stale or status == 'unauthorized' else ACCENT)
        self.preview.configure(text=preview)
        self.stamp.configure(text=stamp)
        self.show_button.configure(state='normal' if has_data else 'disabled')
        seconds = view.get('watch_remaining', 0)
        self.watching.set(seconds > 0)
        self.watch_button.configure(
            text=(tr('Search alerts · {count} min left', count=(seconds+59)//60) if seconds else
                  tr('All search alerts · 1 h')),
            state='disabled' if status in ('signed_out', 'unauthorized') else 'normal')
        if self.details and self.details.winfo_exists():
            if not has_data:
                self.details.destroy()
            else:
                self.update_stats()
                if self.ready_button.winfo_manager():
                    self.detail_ready.configure(text=tr('Ready · 15 min') if not ready else tr('{label} · {count} min left', label=tr('Ready'), count=(ready+59)//60))
                    if not self.detail_ready.winfo_manager():
                        self.detail_ready.pack(side='left', padx=(10, 0))
                        self.detail_help.pack(side='left')
                else:
                    self.detail_ready.pack_forget()
                    self.detail_help.pack_forget()
                self.detail_stamp.configure(text=(tr('Updates delayed') + '   ·   ' if stale else '') + stamp,
                                            fg=WARNING if stale else MUTED)
                if self.roster != roster:
                    self.write_roster(roster)
        self.roster = roster

    def show_details(self):
        tr = self.tr
        if self.details and self.details.winfo_exists():
            self.details.lift()
            return
        if not self.roster:
            return
        window = self.details = tk.Toplevel(self)
        window.title(tr('Stragglers — Community'))
        window.transient(self.winfo_toplevel())
        height = min(705, max(370, window.winfo_screenheight() - 120))
        window.geometry(f'720x{height}')
        window.minsize(520, 370)
        window.configure(bg=BACKGROUND)
        window.bind('<Escape>', lambda _: window.destroy())
        header = tk.Frame(window, bg=BACKGROUND)
        header.pack(fill='x', padx=18, pady=12)
        tk.Label(header, text=tr('Community'), bg=BACKGROUND, fg=TEXT,
                 font=('Segoe UI', 15, 'bold')).pack(side='left')
        self.detail_stamp = tk.Label(header, bg=BACKGROUND)
        self.detail_stamp.pack(side='right')
        self.cards = tk.Frame(window, bg='#465247')
        self.numbers = {}
        for col, (key, title) in enumerate((('registered', 'Registered players'), ('online', 'Online now'),
                                            ('searched_1h', 'Searched in the last hour'),
                                            ('active_24h', 'Active in 24 hours'))):
            self.cards.columnconfigure(col, weight=1, uniform='stat')
            box = tk.Frame(self.cards, bg='#1d2a21', pady=7)
            box.grid(row=0, column=col, sticky='nsew', padx=(int(col > 0), 0))
            self.numbers[key] = tk.Label(box, bg='#1d2a21', fg=ACCENT, font=('Segoe UI', 18, 'bold'))
            self.numbers[key].pack()
            label = tk.Label(box, text=tr(title), bg='#1d2a21', fg=MUTED, font=('Segoe UI', 10), wraplength=150)
            label.pack()
            box.bind('<Configure>', lambda event, label=label: label.configure(wraplength=max(80, event.width-10)))
        self.footer = tk.Frame(window, bg=BACKGROUND)
        self.footer.pack(side='bottom', fill='x', padx=16, pady=12)
        ttk.Button(self.footer, text=tr('Find players on Discord ↗'), command=self.discord.invoke).pack(side='left')
        ttk.Button(self.footer, text=tr('Close'), command=window.destroy).pack(side='right')
        self.detail_ready = tk.Checkbutton(self.footer, variable=self.ready_var, command=self.toggle_ready,
                                           bg=BACKGROUND, fg=ACCENT, selectcolor='#49603a',
                                           activebackground=BACKGROUND, activeforeground=TEXT,
                                           highlightbackground=BACKGROUND)
        self.detail_help = ControlHelp(self.detail_ready, tr(READY_HELP))
        bar = ttk.Scrollbar(window)
        bar.pack(side='right', fill='y')
        self.body = tk.Text(window, bg='#232f27', fg=TEXT, wrap='word', font=('Segoe UI', 11),
                            borderwidth=0, padx=16, pady=12, spacing3=5, yscrollcommand=bar.set)
        self.body.tag_configure('title', foreground=ACCENT, font=('Segoe UI', 10, 'bold'))
        bar.configure(command=self.body.yview)
        self.body.pack(expand=True, fill='both')
        self.write_roster(self.roster)
        self.refresh()

    def update_stats(self):
        if not self.stats:
            self.cards.pack_forget()
            for number in self.numbers.values():
                number.configure(text='')
            return
        if not self.cards.winfo_manager():
            self.cards.pack(before=self.footer, fill='x', padx=16, pady=(0, 12))
        for key, number in self.numbers.items():
            number.configure(text=str(self.stats.get(key, '—')))

    def write_roster(self, roster):
        start = self.body.yview()[0]
        self.body.configure(state='normal')
        self.body.delete('1.0', 'end')
        headings = {self.tr(key) for key in ('FIND A GAME', 'PUBLIC ROOMS', 'CONNECTED NOW', 'LAST KNOWN PUBLIC ROOMS',
                                             'LAST KNOWN ACTIVITY', 'RECENT PUBLIC ROOMS', 'HOW READY WORKS')}
        for line in roster.splitlines():
            heading = line in headings
            self.body.insert('end', line + '\n', 'title' if heading else ())
        self.body.configure(state='disabled')
        self.body.yview_moveto(start)
# Stragglers Online changes on 2026-12-15, 2026-12-20, 2026-12-21, 2026-12-23. See CHANGES.md.
