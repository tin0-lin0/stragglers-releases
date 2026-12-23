"""Launcher-only, local alerts and opportunistic community observations.

No game sessions, game sockets, Discord RPC, filesystem cache or helper IPC.
All state except the single worker's return queue belongs to the Tk thread.
"""
from collections import Counter
from email.utils import parsedate_to_datetime
import http.client
import json
import math
import queue
import random
import re
import threading
import time

from factions_client_settings import checked_credential
from factions_client_profile import player_name, ProfileError

SERVER = 'https://mp.stragglers.online'
WEBSITE = 'stragglers.online'
PLAYLISTS = {1: 'Supply Raid · Parties Allowed', 2: 'Supply Raid · No Parties',
             4: 'Survivors · Parties Allowed', 5: 'Survivors · No Parties',
             7: 'Interrogation · Parties Allowed', 8: 'Interrogation · No Parties'}
DEFAULT = 2
MAX_BYTES = 65536
WATCH_SECONDS = 3600
COOLDOWN = 300
READY_SECONDS = 900
RELEASE_VERSION = re.compile(r'(?:0|[1-9][0-9]{0,3})(?:\.(?:0|[1-9][0-9]{0,3})){2}(?:-(?:alpha|beta|rc)\.[1-9][0-9]{0,3})?')


def fetch(credential):
    # Never send a credential to a URL supplied by the server or a redirect.
    checked_credential(credential, SERVER)
    payload = {key: credential[key] for key in ('player_id', 'secret')}
    if 'ready_seconds' in credential:
        payload['ready_seconds'] = credential['ready_seconds']
    body = json.dumps(payload)
    headers = {'Content-Type': 'application/json', 'Accept': 'application/json'}
    version = credential.get('_launcher_version')
    if isinstance(version, str) and RELEASE_VERSION.fullmatch(version):
        headers['X-Stragglers-Launcher-Version'] = version
    connection = http.client.HTTPSConnection(WEBSITE, timeout=3)
    try:
        connection.request('POST', '/api/launcher/presence', body, headers)
        response = connection.getresponse()
        if response.status != 200:
            return response.status, None
        data = response.read(MAX_BYTES + 1)
        if len(data) > MAX_BYTES:
            raise ValueError('Oversized response')
        sample = json.loads(data)
        # Compare observation time against the HTTPS server's own clock. A PC
        # several seconds ahead or behind should still show a fresh snapshot.
        date = response.getheader('Date')
        if isinstance(date, str):
            offset = time.time() - parsedate_to_datetime(date).timestamp()
            # Keep original Unix timestamps for local calendar labels. Compare
            # history against the same server clock even when this PC is skewed.
            sample['_observed_server'] = _timestamp(sample['observed_at'])
            sample['observed_at'] = sample['_observed_server'] + offset
            recent = sample.get('recent')
            if isinstance(recent, dict) and type(recent.get('last_search_at')) in (int, float):
                recent['last_search_at'] += offset
            for row in sample['players']:
                if row['search_at'] is not None:
                    row['search_at'] = _timestamp(row['search_at']) + offset
        return 200, sample
    finally:
        connection.close()


def _playlist(row):
    value = row['playlist']
    if value is not None and (type(value) is not int or value not in PLAYLISTS):
        raise ValueError('Unsupported playlist')
    return value


def _timestamp(value):
    if type(value) not in (int, float) or not math.isfinite(value):
        raise ValueError('Invalid time')
    return value


def _best(votes):
    return max(votes, key=lambda p: (votes[p], p == DEFAULT, -p))


def _community(value, observed):
    """An absent or invalid optional history must never suppress live status."""
    try:
        if not isinstance(value, dict):
            return None
        result = {key: value[key] for key in ('registered', 'active_24h', 'searched_1h')}
        if any(type(n) is not int or not 0 <= n <= 10_000_000 for n in result.values()):
            return None
        rooms = value['rooms']
        if not isinstance(rooms, list) or len(rooms) > 3:
            return None
        result['rooms'] = []
        for room in rooms:
            at = _timestamp(room['last_observed'])
            names, peak, gap = room['participants'], room['peak'], room['observation_gap']
            if (not 0 <= observed - at < 7 * 86400 or type(gap) is not bool
                    or type(peak) is not int or not 2 <= peak <= 8 or not isinstance(names, list)
                    or not peak <= len(names) <= 32 or len(set(names)) != len(names)):
                return None
            result['rooms'].append(dict(last_observed=at, peak=peak, observation_gap=gap,
                                        participants=[player_name(name) for name in names]))
        return result
    except (TypeError, ValueError, KeyError, OverflowError, ProfileError):
        return None


def _english(text, **values):
    return text.format(**values)


def summarize(data, me, now, tr=_english):
    """Validate one atomic observation and separate online from recently searching."""
    observed = _timestamp(data['observed_at'])
    players, rooms, fresh = data['players'], data['rooms'], data['rooms_fresh']
    if (type(data['version']) is not int or data['version'] != 1
            or not -5 <= now - observed <= 25 or type(fresh) is not bool
            or not isinstance(players, list) or len(players) > 512
            or not isinstance(rooms, list) or len(rooms) > 256 or (rooms and not fresh)):
        raise ValueError('Invalid or outdated observation')
    by_name = {}
    for row in players:
        name = player_name(row['name'])
        when, mode = row['search_at'], _playlist(row)
        if name in by_name or (when is not None and not 0 <= observed - _timestamp(when) <= 30):
            raise ValueError('Invalid player observation')
        by_name[name] = (when, mode)

    members, grouped = set(), set()
    room_lines, room_votes = [], Counter()

    def display(name):
        return tr('{name} (you)', name=name) if name == me else name

    for room in rooms:
        names, capacity, mode = room['members'], room['capacity'], _playlist(room)
        if (type(capacity) is not int or not isinstance(names, list)
                or not 1 <= len(names) <= capacity <= 8 or room['leader'] not in names
                or len(set(names)) != len(names) or members.intersection(names)
                or not set(names).issubset(by_name)):
            raise ValueError('Invalid public room')
        members.update(names)
        if len(names) > 1:
            grouped.update(names)
        if mode and me not in names and len(names) < capacity:
            room_votes[mode] += len(names)
        ordered = [room['leader']] + [n for n in names if n != room['leader']]
        label = tr(PLAYLISTS.get(mode, 'Public room'))
        room_lines.append(f"{len(names)}/{capacity}  {label}  ·  " + ', '.join(map(display, ordered)))

    searches, votes, lines, idle = {}, Counter(), [], []
    for name, (when, mode) in sorted(by_name.items(), key=lambda item: item[0] == me):
        # The game cycles through solo rooms while searching. A public room with
        # multiple players takes precedence over a recent search by its members.
        if name not in grouped and when is not None:
            lines.append(display(name) + "  ·  " + tr("Searched recently") + (f"  ·  {tr(PLAYLISTS[mode])}" if mode else ''))
            if name != me:
                searches[name] = mode
                if mode:
                    votes[mode] += 1
        elif name in members:
            idle.append(display(name) + '  ·  ' + tr('In a public room'))
        else:
            idle.append(display(name) + '  ·  ' + tr('Connected'))
    recent_at = recent_mode = None
    recent = data.get('recent')
    if isinstance(recent, dict):
        at = recent.get('last_search_at')
        if type(at) in (int, float) and now - 3600 < at <= observed:
            recent_at = at
            mode = recent.get('playlist')
            recent_mode = PLAYLISTS.get(mode) if type(mode) is int else None
    ready = data.get('ready_others')
    if type(ready) is not int or not 0 <= ready <= 512 or type(data.get('ready_confirmed')) is not bool:
        ready = None
    suggested = votes or room_votes
    launchers = data.get('launcher_others')
    if type(launchers) is not int or not (ready or 0) <= launchers <= 512:
        launchers = None
    community = _community(data.get('community'), data.get('_observed_server', observed))
    deadline = data.get('discord_join_by')
    if type(deadline) is not int or not now < deadline <= now + 31 * 86400:
        deadline = None
    return dict(online=len(players), connected=me in by_name, ready_others=ready,
                discord_join_by=deadline,
                community=community, launcher_others=launchers,
                ready_confirmed=ready is not None and data.get('ready_confirmed') is True,
                recent_at=recent_at, recent_mode=recent_mode, searching=sum(n not in grouped and t is not None
                for n, (t, _) in by_name.items()), players=lines + idle, rooms=room_lines,
                rooms_fresh=fresh, recommendation=PLAYLISTS[_best(suggested) if suggested else DEFAULT],
                recommended_live=bool(suggested), observed_at=observed, others=searches)


def _poll(request, credential, generation, results):
    try:
        status, data = request(credential)
    except Exception:
        # A failed advisory request never affects sign-in or the game.
        status, data = 0, None
    results.put((generation, status, data))


class PresenceMonitor:
    def __init__(self, request=fetch, clock=time.time, monotonic=time.monotonic,
                 interval=lambda: random.uniform(25, 30), *, tr=_english):
        self.tr = tr
        self.request, self.clock, self.monotonic, self.interval = request, clock, monotonic, interval
        self.results = queue.SimpleQueue()
        self.pending = self.closed = False
        self.launcher_version = None
        self.generation = 0
        self._reset(None)

    def _reset(self, key):
        self.key = key
        self.generation += 1
        self.sample = None
        self.status = 'signed_out' if key is None else 'loading'
        self.due = 0
        self.watch_until = self.cooldown = self.ready_until = self.partner_cooldown = 0
        self.cancel_ready = False
        self.had_partner = False
        self.ready_sent = None
        self.previous = set()

    def close(self):
        self.closed = True
        self._reset(None)

    def watch(self, enabled):
        self.watch_until = self.monotonic() + WATCH_SECONDS if enabled and self.key else 0

    def ready(self, enabled):
        # Coalesce changes into the next regular poll. Never bypass rate limits.
        if not enabled:
            self.cancel_ready = True
            self.ready_until = 0
            self.had_partner = False
        elif (self.status == 'live' and self.sample and self.sample['ready_others'] is not None
              and not self.sample['connected']):
            self.cancel_ready = self.had_partner = False
            self.ready_until = self.monotonic() + READY_SECONDS

    def _accept(self, data, name, now, mono):
        sample = summarize(data, name, now, self.tr)
        # The first successful observation is a baseline, not a new search.
        new = set(sample['others']) - self.previous if self.sample else set()
        self.previous = set(sample['others'])
        self.status, self.sample = 'live', sample
        if sample['connected'] or sample['ready_others'] is None:
            self.ready_until = 0
            self.cancel_ready = self.had_partner = False
        elif self.ready_sent == 0 and not sample['ready_confirmed']:
            self.cancel_ready = False
        opted_in = mono < self.ready_until
        partner = bool(sample['ready_others'])
        paired = opted_in and partner and sample['ready_confirmed'] and not self.had_partner
        if not partner:
            self.had_partner = False
        if mono >= self.partner_cooldown and paired:
            self.had_partner = True
            self.partner_cooldown = mono + COOLDOWN
            return self.tr('Another player is ready for {mode}', mode=self.tr(PLAYLISTS[DEFAULT]))
        if sample['connected'] or not new or (mono >= self.watch_until and not opted_in) or mono < self.cooldown or not sample['rooms_fresh']:
            return None
        modes = Counter(sample['others'][n] for n in new if sample['others'][n])
        if mono >= self.watch_until and DEFAULT not in modes:
            return None
        self.cooldown = mono + COOLDOWN
        if not modes:
            return self.tr('Someone just searched for a match.')
        mode = DEFAULT if mono >= self.watch_until else _best(modes)
        return self.tr('Someone searched for {mode}', mode=self.tr(PLAYLISTS[mode]))

    def tick(self, credential):
        now, mono = self.clock(), self.monotonic()
        key, invalid = None, False
        if credential and not self.closed:
            try:
                checked_credential(credential, SERVER, now=now)
                key = (credential['player_id'], credential['secret'], credential['name'])
            except (ValueError, TypeError, ProfileError):
                invalid = True
        if key != self.key:
            self._reset(key)
        alert = None
        if self.pending:
            try:
                generation, status, data = self.results.get_nowait()
            except queue.Empty:
                pass
            else:
                self.pending = False
                if generation == self.generation and key:
                    if status == 429:
                        self.due = max(self.due, mono + 60)
                    if status == 403:
                        # An intermediary can also deny a request. Clear the
                        # protected data immediately and wait for a normal poll.
                        self._reset(key)
                        self.status = 'unavailable'
                        self.due = mono + self.interval()
                    elif status == 401:
                        self._reset(key)
                        self.status = 'unauthorized'
                    else:
                        try:
                            if status != 200:
                                raise ValueError('Unavailable')
                            alert = self._accept(data, key[2], now, mono)
                        except (TypeError, KeyError, ValueError, OverflowError, ProfileError):
                            self.status = 'stale' if self.sample else 'unavailable'
        if key and self.status != 'unauthorized' and not self.pending and mono >= self.due:
            self.due = mono + self.interval()
            try:
                outgoing = dict(credential)
                outgoing.pop('_launcher_version', None)
                if self.launcher_version:
                    outgoing['_launcher_version'] = self.launcher_version
                outgoing.pop('ready_seconds', None)
                self.ready_sent = None
                if self.sample and self.sample['ready_others'] is not None:
                    if mono < self.ready_until:
                        self.ready_sent = min(READY_SECONDS, math.ceil(self.ready_until - mono))
                    elif self.cancel_ready:
                        self.ready_sent = 0
                    if self.ready_sent is not None:
                        outgoing['ready_seconds'] = self.ready_sent
                threading.Thread(target=_poll, args=(self.request, outgoing, self.generation,
                                 self.results), daemon=True, name='community-presence').start()
                self.pending = True
            except RuntimeError:
                self.status = 'stale' if self.sample else 'unavailable'
        sample = self.sample
        age = max(0, int(now - sample['observed_at'])) if sample else None
        if sample and (age > 60 or sample['observed_at'] > now + 5):
            self.status = 'stale'
            if age > 180 or sample['observed_at'] > now + 5:
                self.status, self.sample, sample, age = 'unavailable', None, None, None
                self.ready_until = 0
                self.had_partner = self.cancel_ready = False
        result = dict(online=0, searching=0, players=[], rooms=[], rooms_fresh=False,
                      recommendation='', recommended_live=False, connected=False, ready_others=None,
                      ready_confirmed=False, recent_at=None, recent_mode=None,
                      community=None, launcher_others=None, discord_join_by=None)
        if sample:
            result.update({k: sample[k] for k in result})
        at = result.pop('recent_at')
        result['recent_age'] = max(0, int(now-at)) if at is not None and 0 <= now-at < 3600 else None
        result['ready_remaining'] = max(0, math.ceil(self.ready_until - mono))
        if self.status != 'live':
            result.update(ready_others=None, ready_confirmed=False, launcher_others=None, community=None)
        result.update(status='unauthorized' if invalid else self.status, age=age, alert=alert,
                      watch_remaining=max(0, math.ceil(self.watch_until - mono)))
        return result


def notify(text, parent, *, tr=_english):
    """Short, silent desktop banner. No shell, network, focus grab or tray dependency."""
    import tkinter as tk
    popup = None
    try:
        popup = tk.Toplevel(parent)
        popup.withdraw()
        popup.overrideredirect(True)
        popup.attributes('-topmost', True)
        popup.configure(bg='#17201a', padx=18, pady=12)
        title = tk.Label(popup, text='STRAGGLERS ONLINE                     ×', fg='#c7d989',
                         bg='#17201a', font=('Segoe UI', 11, 'bold'))
        title.pack(anchor='w')
        tk.Label(popup, text=text, bg='#17201a', fg='#faf8ef', wraplength=330,
                 justify='left', font=('Segoe UI', 10)).pack(anchor='w', pady=(4, 0))
        def show_launcher():
            popup.destroy()
            parent.deiconify()
            parent.lift()

        tk.Button(popup, text=tr('Open launcher'), command=show_launcher, bg='#c7d989',
                  fg='#17201a', padx=8, cursor='hand2').pack(anchor='w', pady=(8, 0))
        popup.update_idletasks()
        popup.geometry('-20-72')
        title.bind('<Button-1>', lambda event: popup.destroy())
        popup.after(9000, popup.destroy)
        popup.deiconify()
    except tk.TclError:
        if popup is not None:
            try:
                popup.destroy()
            except tk.TclError:
                pass
# Stragglers Online changes on 2026-12-15, 2026-12-20, 2026-12-21, 2026-12-23. See CHANGES.md.
