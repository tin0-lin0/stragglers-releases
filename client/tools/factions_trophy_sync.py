"""Send the game's saved Factions trophies to the player's own Stragglers profile.

Only reads trophy00.txt, never writes it. One request at a time on a worker thread;
all other state belongs to the window's thread. A failure never affects sign-in or play.
"""
import http.client
import json
from pathlib import Path
import queue
import threading
import time

from factions_client_profile import ProfileError
from factions_client_settings import checked_credential
from factions_community_presence import SERVER, WEBSITE
from factions_trophies import BY_ID, LATEST, read_unlocks

RETRY = 300
MISSING = 3600  # the website does not know trophies (yet)
MAX_BYTES = 8192


def trophy_file(folder, player):
    return Path(folder) / 'game-profiles' / player / 'trophy' / 'trophy00.txt'


def send(credential, report):
    """report: {trophy: time}, or True/False to turn sharing on or off."""
    checked_credential(credential, SERVER)
    body = {key: credential[key] for key in ('player_id', 'secret')}
    if type(report) is bool:
        body['sharing'] = report
    else:
        body['trophies'] = [list(row) for row in sorted(report.items())]
    connection = http.client.HTTPSConnection(WEBSITE, timeout=5)
    try:
        connection.request('POST', '/api/launcher/trophies', json.dumps(body),
                           {'Content-Type': 'application/json', 'Accept': 'application/json'})
        response = connection.getresponse()
        if response.status != 200:
            return response.status, None
        data = response.read(MAX_BYTES + 1)
        if len(data) > MAX_BYTES:
            raise ValueError('Oversized response')
        return 200, parse(json.loads(data))
    finally:
        connection.close()


def parse(data):
    """(sharing, {trophy: time})"""
    rows, sharing = data['trophies'], data['sharing']
    if data['version'] != 1 or type(sharing) is not bool or not isinstance(rows, list) or len(rows) > 128:
        raise ValueError('Unexpected response')
    result = {}
    for number, when in rows:
        if type(number) is not int or type(when) is not int or not 0 <= when <= LATEST:
            raise ValueError('Unexpected response')
        if number in BY_ID:
            result[number] = when
    return sharing, result


class TrophySync:
    """The website remembers whether a player shares, for all their PCs. A new choice
    stays in `choice` as (player, sharing) until the website confirms it."""

    def __init__(self, folder, *, choice=None, request=send, clock=time.time, monotonic=time.monotonic):
        self.folder, self.request, self.clock, self.monotonic = folder, request, clock, monotonic
        self.choice = tuple(choice) if (isinstance(choice, (list, tuple)) and len(choice) == 2
                                        and isinstance(choice[0], str) and type(choice[1]) is bool) else None
        self.results = queue.SimpleQueue()
        self.pending = False
        self.generation = 0
        self._reset(None)

    def _reset(self, key):
        self.key = key
        self.generation += 1
        self.known = self.sharing = None  # the website's answer; None until there is one
        self.failed = self.rejected = False
        self.due = 0

    def set_sharing(self, sharing):
        if self.key:
            self.choice = (self.key[0], sharing)
            self._reset(self.key)

    def _work(self, generation, credential, report):
        try:
            status, data = self.request(credential, report)
        except Exception:
            status, data = 0, None
        self.results.put((generation, report, status, data))

    def _collect(self):
        try:
            generation, report, status, data = self.results.get_nowait()
        except queue.Empty:
            return
        self.pending = False
        if generation != self.generation:
            return
        self.failed, self.rejected = status != 200, status == 401
        if status != 200:
            self.due = self.monotonic() + (MISSING if status == 404 else RETRY)
            return
        self.sharing, self.known = data
        if type(report) is bool:
            self.choice = None
            if report:
                self.known = None  # shared again: send the list next

    def tick(self, credential):
        """{'status', 'sharing', 'unlocked': {trophy: time}, 'choice': not confirmed yet}."""
        key = None
        if credential:
            try:
                checked_credential(credential, SERVER, now=self.clock())
                key = (credential['player_id'], credential['secret'])
            except (ValueError, TypeError, ProfileError):
                pass
        if key != self.key:
            self._reset(key)
        self._collect()
        if not key:
            return dict(status='signed_out', sharing=True, unlocked={}, choice=self.choice)
        local = read_unlocks(trophy_file(self.folder, key[0]))
        chosen = self.choice[1] if self.choice and self.choice[0] == key[0] else None
        wanted = (chosen is not None or self.known is None
                  or bool(self.sharing and local.keys() - self.known.keys()))
        if wanted and not self.pending and not self.rejected and self.monotonic() >= self.due:
            self.pending = True
            # Ask for the player's choice first: with sharing off the list never leaves this PC.
            report = chosen if chosen is not None else local if self.sharing else {}
            threading.Thread(target=self._work, daemon=True,
                             args=(self.generation, dict(credential), report)).start()
        sharing = self.sharing is not False if chosen is None else chosen
        if self.failed:
            status = 'rejected' if self.rejected else 'failed'
        elif wanted:
            status = 'sending' if sharing else 'removing'
        else:
            status = 'shared' if sharing else 'local'
        return dict(status=status, sharing=sharing, unlocked={**(self.known or {}), **local}, choice=self.choice)
# Stragglers Online changes on 2026-12-25. See CHANGES.md.
