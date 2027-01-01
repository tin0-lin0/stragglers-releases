"""Play with friends: connects the launcher's buttons, the game and the server while the game runs.

The game has its own parties. What PSN once carried between friends is the number of the leader's party room. Here the
leader's helper reads it from the game (gow3_pc/src/runtime_party.c) and gets a short code for it from the server. The
friend's helper turns the code into the number and gives it to his game. The rest is the game's own work.

Friends need no code. The game's own friends list and its invitations work through files, too (docs/FRIENDS-FILES.md). The helper
asks the server every few seconds who is online and who invites this player, and carries out what the game or the launcher
asks for. When the server does not know friends, the game never hears of them.

Two small files in the launcher's folder, both only for the running helper:
  party-wish.json     launcher -> helper: {"wish": "open" | "join" | "leave" | "accept" | "decline", "code" or "id": ...}. Deleted when it is read.
  party-status.json   helper -> launcher: {"pid", "updated_at", "state", "code", "members", "problem", "busy", "friends", "invitations", "notice"}

supported: false when the server has no parties at all. The launcher then says so, and the game runs without any of this.

friends: whether friends work in this game. invitations: [{"id", "name"}], the oldest first. notice: why the last invitation did not work.

busy: the game searches, loads, plays or shows a result. The game's party is only touched at the Factions page, so the launcher
locks its buttons. The game client looks again itself before it does anything.

state: 'none', 'opening' and 'joining' (waiting for the game or the server), 'leader', 'guest'."""
import json
import os
from pathlib import Path
import re
import threading
import time

from factions_client_profile import atomic_file

WISH, STATUS = 'party-wish.json', 'party-status.json'
ASK = 3                 # seconds between two questions to the server
ENTER = 25              # seconds for the game to get into the room. It gives up by itself after 15
GONE = 4                # seconds without the party's room until the party counts as left. A short gap can be a slow file
NO_ROOM = '0' * 16
ASK_FRIENDS = 4         # seconds between two questions for friends and invitations
FIRST = 3               # seconds for which the start of the game waits for the first of them, connection included
FORGET = 30             # seconds without an answer until the list in the game is empty
NOTICE = 12             # seconds for which the launcher shows why something did not work
NAME, KEY = re.compile('[A-Za-z0-9_-]{1,16}'), re.compile('[0-9a-f]{1,16}')
STATES = {'searching': 'search', 'match': 'match'}     # the server's word: the game's. Anything else is the menu
INVITATIONS = 'party_invitations'      # in settings.json: false switches them off

# Shown by the launcher in its language, see locales/party.json.
NOT_ENTERED = 'Joining did not work. Ask your friend whether the party is still open, then try again.'
NO_ANSWER = 'The server could not be reached. Please try again.'
ENDED = 'The party has ended.'
NO_PARTIES = 'This server does not support parties yet.'
LATER = 'You can open or join a party when your game is back in the Factions menu.'


def read_json(path):
    try:
        found = json.loads(Path(path).read_text(encoding='utf-8'))
        return found if isinstance(found, dict) else None
    except (OSError, ValueError):
        return None


class PartyLink:
    """One step() about twice a second. Nothing here may disturb the game: every fault ends in a sentence for the launcher."""
    def __init__(self, endpoint, client, folder, clock=time.monotonic):
        self.endpoint, self.client, self.folder, self.clock = endpoint, client, Path(folder), clock
        self.base = self.folder / 'party' / client[:16]
        self.state, self.code, self.members, self.problem = 'none', None, [], None
        self.room = None                 # the party's room, once the server knows it
        self.busy = False
        self.asked = self.since = self.lost = 0
        self.told = None
        self.friends = False             # Whether server and game know friends.
        self.supported = True            # False: this server has no parties. The game then starts as if there were none.
        self.invitations, self.notice = [], None
        self.inviting = []               # Names from the game that wait until the party is open.
        self.friends_asked = self.friends_known = 0
        self.stopped, self.thread = threading.Event(), None

    def environment(self):
        self.base.parent.mkdir(parents=True, exist_ok=True)
        for old in self.base.parent.iterdir():     # of earlier games
            try: old.unlink()
            except OSError: pass
        try: (self.folder / WISH).unlink(missing_ok=True)
        except OSError: pass
        env = {'GOW3_PARTY_FILE': str(self.base)}
        # Before the game starts: with friends it behaves as signed in to its network.
        try: self.show_friends(self.soon(self.ask_friends))
        except Exception as error:
            if self.too_old(error):
                self.supported = False
                return {}
            status = getattr(error, 'status', None)
            self.friends = status is None or status >= 500        # No answer: the list fills as soon as there is one.
        else: self.friends = True
        if self.friends: env['GOW3_FRIENDS'] = '1'
        return env

    # The game
    def game(self):
        """The room the game's party is in, None outside of a party or while the game says nothing. Also notes whether it is busy."""
        try:
            words = dict(part.split('=', 1) for part in self.base.with_name(self.base.name + '.have').read_text('ascii').split())
            self.busy = words.get('place') == 'busy'
            return words['room'] if words['step'] == '7' and words['room'] != NO_ROOM else None
        except (OSError, ValueError, KeyError):
            return None

    def want(self, line):
        """An older wish that the game has not carried out yet is replaced."""
        self.patiently(lambda path: atomic_file(path, (line + '\n').encode('ascii')))

    def beside(self, name):
        return self.base.with_name(self.base.name + '.' + name)

    def write_lines(self, name, lines):
        data = ''.join(line + '\n' for line in lines).encode('ascii')
        path = self.beside(name)
        try:
            if path.read_bytes() == data: return
        except OSError:
            pass
        for attempt in range(20):
            try: return atomic_file(path, data)
            except PermissionError:                 # The game reads it for a moment.
                if attempt == 19: raise
                time.sleep(.02)

    def forget(self):
        self.patiently(lambda path: path.unlink(missing_ok=True))

    def patiently(self, action):
        """The game client holds the file for a moment while it reads it."""
        for attempt in range(20):
            try: return action(self.base.with_name(self.base.name + '.want'))
            except PermissionError:
                if attempt == 19: raise
                time.sleep(.02)

    # The server
    def ask(self, action, **more):
        self.asked = self.clock()
        return self.endpoint.request('/v1/party', dict(client=self.client, action=action, **more))

    @staticmethod
    def too_old(error):
        """The answer of a server from before parties, and nothing else."""
        return getattr(error, 'status', None) == 404 and str(error) == 'Not found'

    @staticmethod
    def soon(question):
        """The answer, if it comes within FIRST seconds. The time limit of a request counts for each of its steps, not for all
        together, so the question gets a thread. An answer that comes later is dropped."""
        found = []
        def ask():
            try: found.append((question(), None))
            except Exception as error: found.append((None, error))
        thread = threading.Thread(target=ask, name='party-first', daemon=True)
        thread.start()
        thread.join(FIRST)
        if not found: raise TimeoutError('No answer in time')
        reply, error = found[0]
        if error: raise error
        return reply

    def see_friends(self):
        self.show_friends(self.ask_friends())

    def ask_friends(self):
        self.friends_asked = self.clock()
        takes = (read_json(self.folder / 'settings.json') or {}).get(INVITATIONS) is not False
        return self.endpoint.request('/v1/party', dict(client=self.client, action='friends', accepts=takes))

    def show_friends(self, reply):
        """Who is online and who invites this player: from the server into the game's files."""
        online = [f"{row['name']} {STATES.get(row.get('state'), 'menu')}" for row in reply['friends'] if NAME.fullmatch(row['name'])]
        self.show_invitations([{'id': row['id'], 'name': row['name']} for row in reply['invitations']
                               if KEY.fullmatch(row['id']) and NAME.fullmatch(row['name'])][:8])
        self.write_lines('friends', online[:100])
        self.friends_known = self.clock()

    def show_invitations(self, found):
        self.invitations = found
        self.write_lines('invites', [f"{row['id']} {row['name']}" for row in found])

    def say(self, error):
        """Why an invitation did not work. The party itself goes on."""
        self.notice = (error if isinstance(error, str) else str(error) if getattr(error, 'status', None) else NO_ANSWER), self.clock()

    def answer(self, action, key):
        """Accept or decline an invitation. The number of the room comes from the server, never from the invitation."""
        if not isinstance(key, str) or not KEY.fullmatch(key):
            return
        if action == 'accept' and self.busy:
            return self.say(LATER)                  # It stays open until it expires.
        try: reply = self.ask(action, id=key)
        except Exception as error:
            if getattr(error, 'status', None) is None: return self.say(error)      # No answer: it can be tried again.
            if action == 'accept': self.say(error)
            reply = None
        self.show_invitations([row for row in self.invitations if row['id'] != key])
        if action == 'accept' and reply:
            self.enter(reply)

    def enter(self, reply):
        """Let into a party by the server. Now the game has to go there."""
        self.problem = self.notice = None
        self.inviting.clear()
        self.take(reply)
        self.state, self.since = 'joining', None    # The clock starts when the game takes the wish.
        self.want('join ' + self.room)

    def asked_by_the_game(self):
        path = self.beside('ask')
        try: words = path.read_text('ascii').split()
        except (OSError, ValueError): words = None
        if words is None and not path.exists():
            return
        try: path.unlink(missing_ok=True)
        except OSError: return                      # Still being written. The next step gets it.
        if not words or len(words) != 2:
            return
        if words[0] == 'invite' and NAME.fullmatch(words[1]):
            if words[1] not in self.inviting: self.inviting.append(words[1])
            if self.state == 'none':
                self.open_party()
        elif words[0] in ('accept', 'decline'):
            self.answer(*words)

    def open_party(self):
        self.state, self.problem, self.since = 'opening', None, self.clock()
        if self.game() is None: self.want('open')   # Else the game has already opened it.

    def invite(self):
        """The party is open, the server knows it: now the friends the player has chosen."""
        while self.inviting and self.state in ('leader', 'guest'):
            try: self.ask('invite', name=self.inviting.pop(0))
            except Exception as error: self.say(error)

    def quit(self, problem=None):
        """Out of the party for the server and here. The game is told only when it is in it."""
        self.forget()
        if self.room and self.game() == self.room:
            self.want('leave')
        if self.state in ('leader', 'guest', 'joining'):
            try: self.ask('leave')
            except Exception: pass         # The server notices by itself when the connection ends.
        self.state, self.code, self.members, self.room, self.problem = 'none', None, [], None, problem
        self.inviting.clear()

    def failed(self, error):
        status = getattr(error, 'status', None)
        self.quit(NO_PARTIES if status == 503 or str(error) == 'Not found' else str(error) if status else NO_ANSWER)

    def take(self, reply):
        self.state, self.code, self.members = reply['state'], reply.get('code'), list(reply.get('members') or [])
        self.room = reply.get('room')

    def wish(self):
        path = self.folder / WISH
        found = read_json(path)
        if found is None:
            return
        try: path.unlink()
        except OSError: return              # Still being written. The next step gets it.
        wish = found.get('wish')
        room = self.game()
        if wish == 'leave':
            if not (self.busy and room and room == self.room):      # Pressed in the moment in which the match began.
                self.quit()
        elif wish == 'open' and self.state == 'none':
            self.open_party()
        elif wish in ('accept', 'decline'):
            self.answer(wish, found.get('id'))
        elif wish == 'join' and isinstance(found.get('code'), str):
            # First the server, then the change: a mistyped code must not cost anybody the party he is in.
            try: reply = self.ask('join', code=found['code'][:40])
            except Exception as error:
                if self.state not in ('leader', 'guest'): self.failed(error)
                return
            self.enter(reply)

    def step(self):
        if not self.supported: return self.tell()
        room = self.game()                          # Also notes whether it is busy, before anything is carried out.
        self.wish()
        if self.friends: self.asked_by_the_game()
        now, room = self.clock(), self.game()
        if self.state == 'opening' and room:
            try: self.take(self.ask('open', room=room))
            except Exception as error: self.failed(error)
        elif self.state == 'joining' and self.room:
            waiting = self.base.with_name(self.base.name + '.want').exists()     # The game is not at the Factions page yet.
            if room == self.room:
                self.state, self.lost = 'guest', 0
            elif waiting:
                self.since = None
            elif self.since is None:
                self.since = now
            elif now - self.since > ENTER:
                self.quit(NOT_ENTERED)
        elif self.state in ('leader', 'guest'):
            if room == self.room:
                self.lost = 0
            else:
                self.lost = self.lost or now
                if now - self.lost > GONE:          # Also when the last guest has left: the game then ends the leader's party.
                    self.room = None
                    self.quit(ENDED)
        if self.state in ('leader', 'guest') or self.state == 'joining' and self.room:
            if now - self.asked >= ASK:
                try: reply = self.ask('status')
                except Exception: reply = None              # A gap in the connection does not end a party.
                if reply and reply.get('state') == 'none':  # The leader has left: his party is over.
                    self.room, self.state = None, 'none'
                    self.quit(ENDED)
                elif reply:
                    self.code, self.members = reply.get('code'), list(reply.get('members') or [])
        self.invite()
        if self.friends and now - self.friends_asked >= ASK_FRIENDS:
            try: self.see_friends()
            except Exception as error:
                if self.too_old(error) and self.state == 'none':       # Its first answer only came too late.
                    self.supported = False
                if now - self.friends_known > FORGET:
                    self.write_lines('friends', [])
                    self.show_invitations([])
        if self.notice and self.clock() - self.notice[1] > NOTICE:
            self.notice = None
        self.tell()

    def tell(self, ended=False):
        notice = self.notice and self.notice[0]
        now = (self.supported, self.state, self.code, tuple(self.members), self.problem, self.busy, notice, tuple(row['id'] for row in self.invitations))
        if not ended and self.told and self.told[0] == now and self.clock() - self.told[1] < 2:
            return
        atomic_file(self.folder / STATUS, json.dumps({'version': 1, 'pid': os.getpid(), 'updated_at': 0 if ended else time.time(),
            'state': self.state, 'code': self.code, 'members': self.members, 'problem': self.problem, 'busy': self.busy,
            'supported': self.supported, 'friends': self.friends, 'invitations': self.invitations, 'notice': notice}).encode())
        self.told = now, self.clock()

    def run(self):
        while not self.stopped.wait(.4):
            try: self.step()
            except Exception as error: print(f'Party: {type(error).__name__} {error}', flush=True)

    def start(self):
        self.thread = threading.Thread(target=self.run, name='party', daemon=True)
        self.thread.start()

    def close(self):
        self.stopped.set()
        if self.thread: self.thread.join(12)
        self.state, self.invitations, self.notice = 'none', [], None
        for name in ('friends', 'invites', 'ask'):
            try: self.beside(name).unlink(missing_ok=True)
            except OSError: pass
        try: self.tell(ended=True)
        except OSError: pass
# Stragglers Online changes on 2026-12-29. See CHANGES.md.
