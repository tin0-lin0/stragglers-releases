"""Discord-backed multiplayer beta for the portable launcher."""
import os
from pathlib import Path
import queue
import subprocess
import sys
import threading
import time
import tkinter as tk
from tkinter import filedialog, messagebox, ttk
import webbrowser

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
from stragglers_paths import managed
from stragglers_i18n import translator
from factions_client_settings import ClientSettings, canonical_origin
from factions_client_log import ClientLog
from factions_storage import check_storage
from stragglers_ui import background_check, current_version


# Independent of the launcher build. Bump only when the agreement changes materially.
FAIR_PLAY_VERSION = 1
RULES_URL = 'https://discord.com/channels/1572236973781942345/1582414623544447059/1584174659509944433'


def fair_play_accepted(preferences):
    version = preferences.get('fair_play_accepted_version')
    return type(version) is int and version == FAIR_PLAY_VERSION


def _work_area(parent):
    """Keep the dialog on the launcher's monitor and clear of its taskbar."""
    if os.name == 'nt':
        import ctypes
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


class FairPlayDialog(tk.Toplevel):
    def __init__(self, parent):
        super().__init__(parent)
        tr = translator(parent)
        self.withdraw()
        self.transient(parent)
        self.title(tr('Stragglers — Fair play'))
        self.resizable(False, False)
        self.accepted = False
        self.pledge = tk.BooleanVar(self, False)
        self.protocol('WM_DELETE_WINDOW', self.destroy)
        self.bind('<Escape>', lambda _: self.destroy())
        width = min(round(self.winfo_fpixels('5.1i')), self.winfo_screenwidth() - 80)
        tk.Label(self, text=tr('We missed Factions too.'), anchor='w', padx=20, pady=14,
                 font=('Segoe UI', 15, 'bold'), bg='#17201a', fg='#ede9db').pack(fill='x')
        body = ttk.Frame(self, padding=(20, 16))
        body.pack(fill='both', expand=True)
        for paragraph in (
            tr('We’ve kept the original weapon balance and left the game’s glitches unpatched.'),
            tr('Play to win, give newcomers room to learn and keep the banter friendly. '
               'Cheating, griefing or deliberately exploiting glitches will get you banned. '
               'It ruins the game for everyone else.'),
            tr('Accidents happen. Being good at the game is fine. You don’t have to play badly '
               'on purpose. Just remember that the rookie on the other team is here to have fun, too.'),
            tr('Now get out there, Straggler! Your clan is starving…'),
        ):
            ttk.Label(body, text=paragraph, wraplength=width, justify='left').pack(
                anchor='w', pady=(0, 12))
        ttk.Separator(body).pack(fill='x')
        self.checkbox = ttk.Checkbutton(body, variable=self.pledge,
            text=tr('I’m here to have fun, and I want everyone else to have fun too.'),
            command=self.update_agree)
        self.checkbox.pack(anchor='w', pady=14)
        buttons = ttk.Frame(body)
        buttons.pack(fill='x')
        self.rules = ttk.Button(buttons, text=tr('Read the full rules'), command=self.open_rules)
        self.rules.pack(side='left')
        self.back = ttk.Button(buttons, text=tr('Back'), command=self.destroy)
        self.agree = ttk.Button(buttons, text=tr('I agree'), command=self.accept, state='disabled')
        self.agree.pack(side='right')
        self.back.pack(side='right', padx=8)
        # No default action or focus jump when the checkbox is toggled.
        for control in (self.checkbox, self.rules, self.back, self.agree):
            control.bind('<Return>', self.invoke_focused)

    @staticmethod
    def invoke_focused(event):
        event.widget.invoke()
        return 'break'

    def open_rules(self):
        try:
            if webbrowser.open(RULES_URL):
                return
        except (OSError, webbrowser.Error):
            pass
        tr = translator(self.master)
        messagebox.showinfo(tr('Stragglers — Rules'), tr('Open #rules in the Stragglers Online Discord.'), parent=self)

    def update_agree(self):
        self.agree.configure(state='normal' if self.pledge.get() else 'disabled')

    def accept(self):
        if self.pledge.get():
            self.accepted = True
            self.destroy()

    def show(self):
        self.update_idletasks()
        parent = self.master
        left, top, right, bottom = _work_area(parent)
        width, height = self.winfo_reqwidth(), self.winfo_reqheight()
        pad = round(self.winfo_fpixels('0.45i'))  # non-client title bar and frame
        x = parent.winfo_rootx() + (parent.winfo_width() - width) // 2
        y = parent.winfo_rooty() + (parent.winfo_height() - height) // 2
        x = max(left, min(x, right - width - pad))
        y = max(top, min(y, bottom - height - pad))
        self.geometry(f'+{x}+{y}')
        self.deiconify()
        self.grab_set()
        self.checkbox.focus_set()
        self.wait_window()
        return self.accepted


def main(smoke=False, parent=None, defaults=None, on_folders_changed=None, before_launch=None):
    settings = ClientSettings()
    log_path = settings.folder / 'client.log'
    root = tk.Toplevel(parent) if parent else tk.Tk()
    tr = translator(parent)
    root._stragglers_tr = tr
    root.title(tr('Stragglers — Multiplayer Beta'))
    # Translated labels wrap sooner with larger Windows text. Grow the window
    # on high-DPI displays while keeping it inside the monitor's work area.
    dpi = root.winfo_fpixels('1i')
    left, top, right, bottom = _work_area(parent or root)
    width = min(max(920, round(dpi * 7.4)), right - left - 24)
    height = min(max(800, round(dpi * 6.5)), bottom - top - round(dpi * .45))
    compact = dpi > 110 or height < 780
    root.geometry(f'{width}x{height}')
    root.minsize(min(width, 900), min(height, 780))
    from stragglers_ui import brand, open_link, ReleaseView
    brand(root)
    releases = getattr(parent, 'stragglers_releases', None) or ReleaseView(root, auto=not smoke)
    releases.header(root, lambda: close())   # defined below
    tabs = ttk.Notebook(root); tabs.pack(fill='both', expand=True)
    panel = ttk.Frame(tabs); tabs.add(panel, text=tr('Multiplayer setup'))
    load_error = None
    try:
        saved = settings.load(None if managed() else ROOT / 'analysis/factions-client.json')
    except (OSError, ValueError, RuntimeError) as exc:
        saved = {}; load_error = tr(str(exc))
    for key, value in (defaults or {}).items():
        if not saved.get(key): saved[key] = value
    enabled = tk.BooleanVar(value=saved.get('experimental_multiplayer', False))
    switches = ttk.Frame(panel)
    switches.pack(fill='x', padx=18, pady=2 if compact else (10,6))
    master = ttk.Checkbutton(switches, text=tr('Enable multiplayer'), variable=enabled)
    master.pack(side='left')
    share_version = tk.BooleanVar(value=saved.get('share_launcher_version') is True)
    version_label = tr('Share launcher version with server while signed in (24 h)')
    ttk.Checkbutton(switches, text=version_label, variable=share_version,
                    command=lambda: change_reporting()).pack(side='right')
    form = ttk.Frame(panel); form.pack(fill='x', padx=18); form.columnconfigure(1, weight=1)
    values = {key: tk.StringVar(value=str(saved.get(key, default))) for key, default in
              [('server_url', 'https://mp.stragglers.online'), ('invite_key', ''), ('player_name', ''), ('game', ''), ('update', '')]}
    fields = [('server_url', tr('Multiplayer server')), ('player_name', tr('Signed-in player')),
              ('game', tr('Extracted base-game folder')), ('update', tr('Extracted 1.11 update folder'))]
    entries = {}; browse_buttons = []
    for row, (key, label) in enumerate(fields):
        ttk.Label(form, text=label).grid(row=row, column=0, sticky='w', pady=1 if compact else 5, padx=(0,10))
        entry = tk.Entry(form, textvariable=values[key], readonlybackground='#e4e6e2',
                         font=('Segoe UI', 10, 'bold') if key == 'player_name' else ('Segoe UI', 10))
        entry.grid(row=row, column=1, sticky='ew'); entries[key] = entry
        if key in ('game', 'update'):
            def browse(k=key):
                selected = filedialog.askdirectory(parent=root)
                if selected: values[k].set(selected)
            button = ttk.Button(form, text=tr('Browse'), command=browse)
            button.grid(row=row, column=2, padx=(6,0)); browse_buttons.append(button)
    from factions_presence_panel import INVITE, PresencePanel
    membership = ttk.Frame(panel)
    membership.pack(fill='x', padx=18, pady=(2 if compact else 6, 0))
    join = ttk.Button(membership, text=tr('Join Discord ↗'), command=lambda: open_link(root, INVITE))
    join.pack(side='left', padx=(0, 10))
    notice = ttk.Label(membership, text=tr('Multiplayer requires membership in our Discord server so we can enforce fair play. Single player needs no sign-in.'),
                       wraplength=max(240, width - join.winfo_reqwidth() - 64))
    notice.pack(side='left', fill='x', expand=True)
    notice.bind('<Configure>', lambda event: notice.configure(wraplength=max(1, event.width)))
    account_status = tk.StringVar()
    account_label = ttk.Label(panel, textvariable=account_status, wraplength=790)
    account_label.pack(anchor='w', padx=18, pady=2 if compact else (8,4))
    account_buttons = ttk.Frame(panel); account_buttons.pack(fill='x', padx=18)
    options = ttk.Frame(panel); options.pack(fill='x', padx=18, pady=(2 if compact else 12,0))
    options.columnconfigure(1, weight=1)
    discord_presence = tk.BooleanVar(value=saved.get('discord_presence', True) is True)
    presence_option = ttk.Checkbutton(options, text=tr('Show my game in Discord (optional)'), variable=discord_presence)
    presence_option.grid(row=0, column=0, sticky='w', pady=2)
    ttk.Label(options, text=tr('Name and logo only. Discord can start later.'), wraplength=480).grid(
        row=0, column=1, sticky='w', padx=(16,0))
    from factions_client_settings import high_ping_enabled
    high_ping = tk.BooleanVar(value=high_ping_enabled(saved))
    high_ping_option = ttk.Checkbutton(options, text=tr('Allow higher-ping matches'), variable=high_ping)
    high_ping_option.grid(row=1, column=0, sticky='w', pady=2)
    ttk.Label(options, text=tr('Recommended for distant matches (up to 400 ms). May add delay.'), wraplength=480).grid(
        row=1, column=1, sticky='w', padx=(16,0))
    overlay_on = tk.BooleanVar(value=saved.get('in_game_overlay', True) is True)
    overlay_option = ttk.Checkbutton(options, text=tr('In-game overlay'), variable=overlay_on,
        command=lambda: save_preference('in_game_overlay', overlay_on.get(), tr('Overlay')))
    overlay_option.grid(row=2, column=0, sticky='w', pady=2)
    from factions_overlay import ENV_KEY, POSITIONS, OverlayPublisher
    position = saved.get('overlay_position')
    if not isinstance(position, str) or position not in POSITIONS:
        position = 'center'
    placement = ttk.Frame(options)
    placement.grid(row=2, column=1, sticky='w', padx=(16,0))
    positions = tuple(POSITIONS)
    labels = (tr('Top left'), tr('Top center'), tr('Top right'))
    picker = ttk.Combobox(placement, state='readonly',
                          width=max(11, max(map(len, labels)) + 1), values=labels)
    picker.current(positions.index(position))
    picker.pack(side='left')
    def overlay_position():
        return positions[picker.current()] if picker.current() >= 0 else 'center'
    picker.bind('<<ComboboxSelected>>',
                lambda _: save_preference('overlay_position', overlay_position(), tr('Overlay position')))
    ttk.Label(placement, text=tr('Online count, relay ping and estimated packet loss.'), wraplength=320).pack(
        side='left', padx=(10,0))
    status = tk.StringVar(value=load_error or tr('Ready'))
    ttk.Label(panel, textvariable=status, wraplength=790).pack(anchor='w', padx=18, pady=2 if compact else (10,6))
    from factions_health_panel import HealthPanel, storage_detail
    health = HealthPanel(tabs, values, ROOT, smoke=smoke, settings=settings, allowed=enabled.get)
    tabs.add(health, text=tr('Connection checks'))
    from factions_telemetry_panel import TelemetryPanel
    telemetry = TelemetryPanel(tabs, ROOT, snapshot_path=settings.folder/'factions-telemetry.json')
    tabs.add(telemetry, text=tr('Live connection'))
    from factions_trophy_panel import TrophyPanel
    trophies = TrophyPanel(tabs, settings.folder, choice=saved.get('trophies_choice'),
                           save=lambda choice: save_preference('trophies_choice', choice, tr('Trophies')))
    tabs.add(trophies, text=tr('Trophies'))
    overlay = OverlayPublisher()
    results = queue.Queue()
    state = {'process': None, 'log': None, 'credential': None, 'cancel': threading.Event(), 'busy': False, 'closed': False, 'last_exit': None, 'auth_action': None}
    from factions_support_panel import SupportPanel
    support = SupportPanel(tabs, settings, ROOT,
                           can_clear=lambda: not state['busy'] and not (state['process'] and state['process'].poll() is None))
    tabs.add(support, text=tr('Troubleshooting'))

    def persist(*, accept_fair_play=False):
        # Merge from disk so subsequent edits and sign-out keep the agreement.
        data = settings.load()
        data.update({k: v.get().strip() for k, v in values.items()})
        if accept_fair_play:
            data['fair_play_accepted_version'] = FAIR_PLAY_VERSION
        data.update(experimental_multiplayer=enabled.get(), auth_mode='discord', discord_presence=discord_presence.get(),
                    share_launcher_version=share_version.get(),
                    allow_high_ping=high_ping.get(), search_alerts=community.auto_watch,
                    in_game_overlay=overlay_on.get(), overlay_position=overlay_position())
        data.pop('player_name', None)
        settings.save(data)
        if on_folders_changed:
            on_folders_changed({k: data[k] for k in ('game', 'update')})

    # A rejected credential may still be locally unexpired. Keep it in the
    # vault until browser approval succeeds or the player explicitly signs out.
    state['rejected'] = None

    def needs_signin(credential):
        return bool(credential and credential == state['rejected'])

    def refresh_account(*_):
        if state['busy']: state['cancel'].set()
        try:
            credential = settings.credential(values['server_url'].get())
            state['credential'] = credential
            values['player_name'].set(credential['name'] if credential else '')
            account_status.set(tr('Signed in as {name}', name=credential['name']) if credential else
                               tr('Confirm the code in your browser before approving Discord sign-in.'))
        except (OSError, ValueError, RuntimeError) as exc:
            state['credential'] = None; values['player_name'].set('')
            account_status.set(tr(str(exc)))
        sync_community()

    def auth_worker(action, server, credential, cancelled):
        try:
            from factions_client_login import sign_in, revoke
            if action == 'signin':
                result = sign_in(server, cancelled, lambda code, website: results.put(('code', code, website)), webbrowser.open)
                if cancelled.is_set():
                    revoke(server, result)
                    return
                settings.save_credential(server, result)
            else:
                revoke(server, credential)
                settings.forget_credential(server)
            results.put(('complete', action, server))
        except Exception as exc:
            results.put(('error', str(exc), None))
        finally:
            results.put(('finished', None, None))

    def begin_auth(action):
        if state['busy']: return
        try:
            if state['process'] and state['process'].poll() is None:
                raise ValueError(tr('Stop this client before changing its sign-in.'))
            server = canonical_origin(values['server_url'].get())
            if not server.startswith('https://'): raise ValueError(tr('Discord sign-in requires an HTTPS multiplayer server.'))
            try: credential = settings.credential(server)
            except (OSError, ValueError, RuntimeError):
                if action != 'signin': raise
                credential = None
            if action == 'signout' and not credential: return
            if action == 'signin' and credential and not needs_signin(credential):
                raise ValueError(tr('Already signed in. Sign out first to change accounts.'))
            persist()
            state['busy'] = True; state['auth_action'] = action; state['cancel'] = threading.Event()
            sync_community()
            signin.configure(state='disabled'); signout.configure(state='disabled')
            cancel.configure(state='normal' if action == 'signin' else 'disabled')
            account_status.set(tr('Opening browser sign-in…') if action == 'signin' else tr('Revoking this launcher’s sign-in…'))
            threading.Thread(target=auth_worker, args=(action, server, credential, state['cancel']), daemon=True).start()
        except Exception as exc:
            messagebox.showerror(tr('Stragglers sign-in'), tr(str(exc)), parent=root)

    signin = ttk.Button(account_buttons, text=tr('Sign in with Discord'), command=lambda: begin_auth('signin')); signin.pack(side='left')
    signout = ttk.Button(account_buttons, text=tr('Sign out this launcher'), command=lambda: begin_auth('signout')); signout.pack(side='left', padx=8)
    cancel = ttk.Button(account_buttons, text=tr('Cancel sign-in'), command=lambda: state['cancel'].set(), state='disabled'); cancel.pack(side='left')

    def stop():
        overlay.close()
        process = state['process']
        if process and process.poll() is None:
            if os.name == 'nt':
                subprocess.run(['taskkill', '/PID', str(process.pid), '/T', '/F'], capture_output=True, creationflags=subprocess.CREATE_NO_WINDOW)
            else: process.terminate()

    def selected():
        return tuple(values[k].get().strip() for k in ('game', 'update'))

    def start(checked=None, paths=None):
        nonlocal log_path
        if state['process'] and state['process'].poll() is None: return
        try:
            if (state['busy'] and checked is None) or support.busy: raise ValueError(tr('Finish sign-in or troubleshooting first.'))
            if not enabled.get(): raise ValueError(tr('Enable multiplayer first.'))
            credential = settings.credential(values['server_url'].get())
            if not credential or needs_signin(credential): raise ValueError(tr('Sign in with Discord first.'))
            if checked is None:
                paths = selected()
                state['busy'] = True
                state['auth_action'] = None
                previous_status = status.get()
                checking = tr('Checking game storage before launch…')
                status.set(checking)
                sync_controls()
                def finish(result):
                    try:
                        if paths == selected() and enabled.get():
                            start(result, paths)
                    finally:
                        state['busy'] = False
                        if not state['closed']:
                            if status.get() == checking: status.set(previous_status)
                            sync_controls()
                background_check(root, lambda: check_storage(*paths), finish)
                return
            if checked.get('state') == 'fail':
                raise ValueError(storage_detail(tr, checked['detail']))
            if checked['state'] == 'warn':
                messagebox.showwarning(tr('Game storage'), storage_detail(tr, checked['detail']), parent=root)
            if paths != selected() or not enabled.get() or state['closed']:
                return
            from factions_instance import ensure_no_game
            ensure_no_game()
            needs_agreement = not fair_play_accepted(settings.load())
            if needs_agreement and not FairPlayDialog(root).show():
                return
            if state['closed'] or paths != selected() or not enabled.get():
                return
            for key, folder in checked['roots'].items():
                if values[key].get() != folder:
                    values[key].set(folder)
            persist(accept_fair_play=needs_agreement)
            if before_launch: before_launch()
            settings.folder.mkdir(parents=True, exist_ok=True)
            if state['log']: state['log'].close()
            run_dir = settings.folder / 'runs' / str(time.time_ns())
            run_dir.mkdir(parents=True, exist_ok=False)
            log_path = run_dir / 'client.log'
            state['log'] = ClientLog(log_path)
            python = Path(sys.executable).with_name('python.exe') if os.name == 'nt' else Path(sys.executable)
            command = [str(python), '-u', str(ROOT/'tools/factions_client.py'), '--config', str(settings.path), '--run-dir', str(run_dir)]
            if support.trace_next_run.get(): command.append('--helper-trace')
            # Only the launched helper and its game should inherit this session.
            env = os.environ.copy()
            env.pop(ENV_KEY, None)
            env.update(overlay.open())
            try:
                state['process'] = state['log'].start(command, cwd=ROOT, env=env)
            except Exception:
                overlay.close()
                raise
            support.trace_next_run.set(False)
            state['last_exit'] = None
            status.set(tr('Connecting and launching. Enter Factions to find a match; nobody else needs to launch first.'))
        except Exception as exc:
            status.set(tr(str(exc)))
            messagebox.showerror(tr('Multiplayer'), tr(str(exc)), parent=root)

    def save_preference(key, value, label):
        # Keep in-progress edits to the other form fields out of this write.
        try:
            latest = settings.load()
            latest[key] = value
            settings.save(latest)
        except (OSError, ValueError, RuntimeError):
            status.set(tr('{label} changed for this session. Could not save that preference.', label=label))

    community = PresencePanel(panel, auto_watch=saved.get('search_alerts', True) is True,
                              save_alerts=lambda value: save_preference('search_alerts', value, tr('Search alerts')))
    def change_reporting():
        community.monitor.launcher_version = current_version() if share_version.get() else None
        save_preference('share_launcher_version', share_version.get(), version_label)

    if share_version.get():
        community.monitor.launcher_version = current_version()
    community.pack(fill='x', padx=18)
    buttons = ttk.Frame(panel); buttons.pack(fill='x', padx=18, pady=4 if compact else 10)
    launch = tk.Button(buttons, text=tr('Connect and launch'), command=start,
                       font=('Segoe UI', 12, 'bold'), padx=22, pady=6 if compact else 12,
                       bg='#c6d58a', fg='#17201a', activebackground='#d6e4a5',
                       activeforeground='#17201a', disabledforeground='#6b7066',
                       relief='raised', overrelief='raised', borderwidth=4, cursor='hand2',
                       highlightthickness=2, highlightbackground='#727b62',
                       highlightcolor='#36583e', takefocus=True)
    launch.pack(side='left')
    launch.bind('<Return>', lambda event: launch.invoke())
    stop_button = ttk.Button(buttons, text=tr('Stop this client'), command=stop); stop_button.pack(side='left', padx=8)
    ttk.Button(buttons, text=tr('Open log'), command=lambda: os.startfile(log_path) if log_path.exists() else None).pack(side='left')
    ttk.Label(buttons, textvariable=health.brief, wraplength=360).pack(side='left', padx=12)
    checks = ttk.Frame(panel); checks.pack(fill='x', padx=18)
    ttk.Button(checks, text=tr('View connection checks'), command=lambda: tabs.select(health)).pack(side='left')
    ttk.Label(checks, textvariable=health.summary, wraplength=640).pack(side='left', padx=(12,0))
    ttk.Label(panel, text=tr('Play uses the encrypted relay. Settings and sign-in survive updates on this PC.'),
              wraplength=790).pack(anchor='w', padx=18, pady=(2 if compact else 10,0))

    def sync_community():
        # Drop the roster immediately on sign-out, server changes and disable.
        available = enabled.get() and not smoke and not (state['busy'] and state['auth_action'])
        community.set_credential(state['credential'] if available else None)
        trophies.set_credential(state['credential'] if available else None)

    def sync_controls():
        running = bool(state['process'] and state['process'].poll() is None)
        active = enabled.get()
        idle = active and not running and not state['busy'] and not support.busy
        cred = state['credential']
        if (cred and community.credential is cred and community.monitor.status == 'unauthorized'
                and not needs_signin(cred)):
            # Only the matching generation's HTTP 401 triggers this path.
            # Timeouts, 403s and stale snapshots never invalidate sign-in.
            state['rejected'] = cred
            values['player_name'].set('')
            account_status.set(tr('Your sign-in ended. Select Sign in with Discord to reconnect.'))
        signed = bool(cred) and not needs_signin(cred)
        if not state['process'] and not state['busy'] and not load_error:
            status.set(tr('Enable multiplayer to get started.') if not active else
                       tr('Join the Stragglers Discord and accept the rules with the account you use to sign in.') if not signed else
                       folder_status[0] if not folders_valid[0] else
                       tr('Ready. Connect and launch, then enter Factions in the game.'))
        def switch(widget, permitted):
            # Preserve Tk's active/pressed feedback while the regular state poll runs.
            if isinstance(widget, tk.Button) and permitted and str(widget.cget('state')) != 'disabled': return
            widget.configure(state='normal' if permitted else 'disabled')
        # Disable all actionable descendants when multiplayer is off; restore individual rules below.
        def descendants(widget):
            for child in widget.winfo_children():
                # Players can read the rules and join before enabling multiplayer.
                if child in (support, community, picker, membership, trophies): continue
                if isinstance(child, (ttk.Button, tk.Button, ttk.Entry, tk.Entry, ttk.Checkbutton)):
                    switch(child, active)
                descendants(child)
        descendants(tabs)
        switch(master, not running and not state['busy'])
        switch(presence_option, idle)
        switch(high_ping_option, idle)
        picker.state(['!disabled'] if active and overlay_on.get() else ['disabled'])
        for key, entry in entries.items():
            if key == 'player_name':
                entry.configure(state='readonly' if active else 'disabled', fg='#157347' if signed else '#555555')
            else: switch(entry, idle)
        for button in browse_buttons: switch(button, idle)
        account_label.configure(foreground='#157347' if signed and not state['busy'] else '#555555',
                                font=('Segoe UI', 10, 'bold') if signed else ('Segoe UI', 10))
        switch(signin, idle and not signed); switch(signout, idle and bool(cred))
        switch(cancel, active and state['busy'] and state['auth_action']=='signin')
        switch(launch, idle and signed and folders_valid[0]); switch(stop_button, running)
        launch.configure(bg='#c6d58a' if idle and signed and folders_valid[0] else '#d1d3ce',
                         cursor='hand2' if idle and signed and folders_valid[0] else 'arrow')
        switch(health.button, active and not health.running)
        for entry in health.entries: switch(entry, idle)
        health.update_brief()
        support.poll()
        sync_community()

    folders_valid = [False]
    folder_status = [tr('Checking game folders…')]
    validation = {'timer': None, 'running': False}
    def validate_folders(*_):
        folders_valid[0] = False
        folder_status[0] = tr('Checking game folders…')
        if validation['timer']:
            root.after_cancel(validation['timer'])
        def begin():
            validation['timer'] = None
            if validation['running']:
                return
            paths = selected()
            validation['running'] = True
            def finish(result):
                validation['running'] = False
                if selected() != paths:
                    validate_folders()
                    return
                folders_valid[0] = 'roots' in result
                folder_status[0] = tr(result.get('detail', ''))
                sync_controls()
            background_check(root, lambda: check_storage(*paths, media=False), finish)
        validation['timer'] = root.after(250, begin)
    for key in ('game','update'): values[key].trace_add('write', validate_folders)
    if not smoke:
        validate_folders()

    def poll():
        if state['closed']: return
        try:
            while True:
                kind, first, second = results.get_nowait()
                if kind == 'code': account_status.set(tr('Confirm code {code} in your browser at {website}. Waiting for approval…', code=first, website=second))
                elif kind == 'complete':
                    state['rejected'] = None
                    refresh_account()
                    status.set(tr('Signed in. You can connect and launch.') if first == 'signin' else tr('This launcher’s credential was revoked. Your website profile is unchanged.'))
                    health.changed()
                elif kind == 'error': account_status.set(tr(first))
                elif kind == 'finished':
                    state['busy'] = False
                    signin.configure(state='normal'); signout.configure(state='normal'); cancel.configure(state='disabled')
        except queue.Empty: pass
        process = state['process']
        report = telemetry.refresh(process.pid if process else None)
        if process and process.poll() is None:
            # PresencePanel clears stats when its snapshot expires or the account changes.
            online = (community.stats or {}).get('online') if community.credential else None
            overlay.update(overlay_on.get(), online, report, process.pid, overlay_position())
        elif process and state['last_exit'] != process.pid:
            overlay.close()
            state['last_exit'] = process.pid
            if state['log']: state['log'].close(); state['log'] = None
            status.set(tr('Client stopped (exit {code}). Open log for details.', code=process.returncode))
        sync_controls()
        root.after(200, poll)

    def close():
        if support.busy:
            messagebox.showinfo(tr('Troubleshooting'), tr('Please wait for the local troubleshooting operation to finish.'), parent=root)
            return
        state['closed'] = True; state['cancel'].set()
        if validation['timer']:
            root.after_cancel(validation['timer'])
        try: persist()
        except (OSError, ValueError, RuntimeError): pass
        health.close(); stop()
        if state['log']: state['log'].close(); state['log'] = None
        root.destroy()

    values['server_url'].trace_add('write', refresh_account)
    refresh_account()
    sync_controls()
    enabled.trace_add('write', lambda *_: sync_controls())
    root.stop_client = stop
    root.troubleshooting_busy = lambda: support.busy
    root.protocol('WM_DELETE_WINDOW', close)
    if smoke:
        root.update_idletasks()
        assert buttons.winfo_y()+buttons.winfo_height() <= panel.winfo_height(), 'Buttons clipped'
        tabs.select(health); root.update()
        assert health.winfo_reqheight() <= health.winfo_height(), 'Health checks clipped'
        tabs.select(telemetry); telemetry.refresh(); root.update()
        assert telemetry.winfo_reqheight() <= telemetry.winfo_height(), 'Live telemetry clipped'
        tabs.select(trophies); root.update()
        assert trophies.winfo_reqheight() <= trophies.winfo_height(), 'Trophies clipped'
        tabs.select(support); root.update()
        assert support.winfo_reqheight() <= support.winfo_height(), 'Troubleshooting clipped'
        health.close(); root.destroy(); return
    poll()
    if parent: return root
    root.mainloop()


if __name__ == '__main__':
    from factions_instance import guard_startup
    if '--smoke-test' in sys.argv or guard_startup(): main('--smoke-test' in sys.argv)
# Stragglers Online changes on 2026-11-16, 2026-11-17, 2026-11-18, 2026-11-20, 2026-11-21, 2026-11-22, 2026-12-15, 2026-12-19, 2026-12-20, 2026-12-21, 2026-12-23, 2026-12-25. See CHANGES.md.
