"""Authenticated game launcher with live peer discovery and backend TCP tunnels."""
import argparse
import http.client
import json
import os
from pathlib import Path

from stragglers_paths import data_root
import secrets
import hashlib
import socket
import ssl
import subprocess
import sys
import threading
import time
from urllib.parse import urlsplit

from factions_bridge import SERVICES, TunnelReports, bridge, lan_address
from factions_client_profile import MAX_PROFILE, atomic_file, credentials, player_name
from factions_profile_bridge import ProfileBridge, receive
from factions_perf_trace import start_trace, timed
from factions_voice import environment as voice_environment

ROOT = Path(__file__).resolve().parent.parent
MAX_DISCOVERY_RESPONSE = 32 * 1024
PORTS = (7420, 7412, 7413, 7414)


def normalize_server_url(value):
    value = value.strip()
    return (value if '://' in value else 'https://' + value).rstrip('/') if value else ''


class EndpointError(RuntimeError):
    def __init__(self, message, status):
        super().__init__(message); self.status = status


def account_file(url, name, root=ROOT):
    origin = normalize_server_url(url).lower()
    return data_root(root) / 'analysis/factions-accounts' / hashlib.sha256(origin.encode()).hexdigest()[:24] / (player_name(name).lower()+'.json')


def local_account(url, name, root=ROOT):
    url = normalize_server_url(url)
    path = account_file(url, name, root)
    if path.exists():
        data = json.loads(path.read_text())
        credentials(data['player_id'], data['secret'])
        if data['name'] != name or data['server_url'].rstrip('/').lower() != url.rstrip('/').lower():
            raise ValueError('Account file does not match this server/name')
        return data
    data = {'version': 1, 'server_url': url.rstrip('/'), 'name': player_name(name),
            'player_id': secrets.token_hex(16), 'secret': secrets.token_hex(32)}
    atomic_file(path, json.dumps(data, indent=2).encode())
    return data


class Endpoint:
    def __init__(self, url, key, trace=None):
        self.url = urlsplit(normalize_server_url(url))
        if (self.url.scheme not in ("http", "https") or not self.url.hostname or
                self.url.username or self.url.password or self.url.path not in ("", "/") or
                self.url.query or self.url.fragment):
            raise ValueError("Server URL must be an http(s) origin, e.g. http://192.168.1.2:7430")
        if key and (len(key) < 32 or any(c in key for c in "\r\n")):
            raise ValueError("Enter the server's invitation key")
        self.key = key
        self.identity = None
        self.client_session = None
        self.trace = trace
        self._tls_context = None
        if self.url.scheme == 'https':
            context = ssl.create_default_context()
            # Match the packaged HTTPSConnection defaults before sharing with workers.
            context.set_alpn_protocols(['http/1.1'])
            if context.post_handshake_auth is not None:
                context.post_handshake_auth = True
            self._tls_context = context

    def headers(self):
        headers = {'Authorization': 'Bearer ' + self.key} if self.key else {}
        if self.client_session: headers['X-Client-Session'] = self.client_session
        if self.identity:
            headers.update({'X-Player-Id': self.identity['player_id'], 'X-Player-Key': self.identity['secret']})
            if self.identity.get('auth_type') == 'discord-device':
                headers['X-Player-Auth'] = 'discord-device'
        return headers

    def connection(self):
        if self.identity and self.identity.get('auth_type') == 'discord-device' and self.url.scheme != 'https':
            raise ValueError('Discord launcher credentials require HTTPS.')
        # Plain HTTP is an explicit private-LAN test mode. HTTPS uses normal CA verification.
        if self.url.scheme == "http":
            addresses = socket.getaddrinfo(self.url.hostname, self.url.port or 80, socket.AF_INET)
            if not addresses or not all(lan_address(item[4][0]) for item in addresses):
                raise ValueError("Plain HTTP is restricted to private LAN servers")
            return http.client.HTTPConnection(self.url.hostname, self.url.port, timeout=10)
        return http.client.HTTPSConnection(self.url.hostname, self.url.port, timeout=10, context=self._tls_context)

    def request(self, path, data=None, *, heartbeat=False):
        return timed(self.trace, 'heartbeat' if heartbeat else 'request', self._request, path, data)

    def _request(self, path, data):
        conn = self.connection()
        try:
            conn.request("GET" if data is None else "POST", path, None if data is None else json.dumps(data),
                         {**self.headers(), "Content-Type": "application/json"})
            response = conn.getresponse()
            raw = response.read(MAX_DISCOVERY_RESPONSE + 1)
            if len(raw) > MAX_DISCOVERY_RESPONSE: raise RuntimeError("Oversized discovery response")
            result = json.loads(raw)
            if response.status != 200: raise EndpointError(result.get("error", str(response.status)), response.status)
            return result
        finally: conn.close()

    def profile_get(self):
        return timed(self.trace, 'profile_get', self._profile_get)

    def _profile_get(self):
        conn = self.connection()
        try:
            conn.request('GET', '/v1/profile', headers=self.headers())
            response = conn.getresponse(); body = response.read(MAX_PROFILE+1)
            if len(body)>MAX_PROFILE: raise RuntimeError('Oversized profile response')
            if response.status != 200: raise EndpointError('Unable to load profile', response.status)
            revision = int(response.getheader('X-Profile-Revision', '-1'))
            if revision < 0: raise RuntimeError('Server did not supply a profile revision')
            return revision, body
        finally: conn.close()

    def profile_put(self, revision, body):
        return timed(self.trace, 'profile_put', self._profile_put, revision, body)

    def _profile_put(self, revision, body):
        conn = self.connection()
        try:
            conn.request('PUT', '/v1/profile', body,
                         {**self.headers(), 'Content-Type': 'application/octet-stream', 'X-Profile-Revision': str(revision)})
            response = conn.getresponse(); raw = response.read(8193)
            if len(raw)>8192: raise RuntimeError('Oversized save response')
            result = json.loads(raw)
            if response.status != 200: raise EndpointError(result.get('error', 'Profile save failed'), response.status)
            return result['revision']
        finally: conn.close()

    def tunnel(self, name):
        return timed(self.trace, 'tunnel', self._tunnel, name)

    def _tunnel(self, name):
        conn = self.connection()
        try:
            conn.connect()
            conn.request("CONNECT", "/v1/tunnel/" + name, headers=self.headers())
            # HTTPConnection.getresponse treats an unframed response as connection-close.
            # A successful CONNECT instead changes this socket into a byte stream.
            response = http.client.HTTPResponse(conn.sock, method="CONNECT")
            response.begin()
            if response.status != 200:
                raise EndpointError(f"Tunnel refused ({response.status})", response.status)
            sock = conn.sock
            if sock is None: raise RuntimeError("Server closed the tunnel")
            # No tunnel payload exists until the game sends its hello, so no buffered bytes are lost.
            conn.sock = None
            response.close()
            return sock
        finally: conn.close()


class Proxies:
    def __init__(self, endpoint):
        self.endpoint, self.stop = endpoint, threading.Event()
        self.reports = TunnelReports()
        self.listeners, self.connections, self.threads = [], set(), []
        self.lock = threading.Lock()

    def start(self, ports=PORTS):
        try:
            for name, port in zip(SERVICES, ports):
                listener = socket.socket()
                self.listeners.append(listener)
                if os.name == "nt": listener.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
                listener.bind(("127.0.0.1", port)); listener.listen(16); listener.settimeout(.5)
                thread = threading.Thread(target=self.accept, args=(listener, name), daemon=True)
                self.threads.append(thread); thread.start()
        except BaseException:
            self.close(); raise

    def accept(self, listener, name):
        while not self.stop.is_set():
            try: client, _ = listener.accept()
            except socket.timeout: continue
            except OSError: break
            threading.Thread(target=self.forward, args=(client, name), daemon=True).start()

    def forward(self, client, name):
        remote = None
        with self.lock: self.connections.add(client)
        started = time.monotonic()
        try:
            remote = self.endpoint.tunnel(name)
            with self.lock: self.connections.add(remote)
            bridge(client, remote, self.stop, service=name, reports=self.reports)
        except (OSError, RuntimeError, ValueError, http.client.HTTPException) as exc:
            if not self.stop.is_set():
                self.reports.record(name, 'server' if remote is None else 'local',
                                    'connect' if remote is None else 'bridge', exc,
                                    started, (None, None), time.monotonic())
        finally:
            with self.lock:
                self.connections.discard(client); self.connections.discard(remote)
            client.close()
            if remote: remote.close()

    def close(self):
        self.stop.set()
        for listener in self.listeners: listener.close()
        with self.lock:
            for conn in self.connections:
                try: conn.shutdown(socket.SHUT_RDWR)
                except OSError: pass
                conn.close()
        for thread in self.threads: thread.join(timeout=2)


def validate_dynamic_manifest(manifest):
    """Validate the local routing boundary before writing it for the runtime."""
    import re
    if manifest.get('version') != 2 or manifest.get('mode') != 'dynamic-relay':
        raise ValueError('This client needs a version 0.3 multiplayer server.')
    def identity(row):
        slot = row.get('slot')
        if type(slot) is not int or not 1 <= slot <= 32 or row.get('address') != f'127.0.0.{slot+1}':
            raise ValueError('Invalid relay loopback endpoint')
        if not isinstance(row.get('name'), str) or not re.fullmatch(r'[A-Za-z0-9_-]{1,16}', row['name']):
            raise ValueError('Invalid peer name')
        if not isinstance(row.get('session'), str) or not re.fullmatch(r'[a-f0-9]{32}', row['session']):
            raise ValueError('Invalid peer session')
    identity(manifest)
    if type(manifest.get('minimum_players')) is not int or manifest['minimum_players'] not in (2, 4, 6):
        raise ValueError('Unsupported matchmaking minimum')
    peers = manifest.get('peers')
    if not isinstance(peers, list) or len(peers) > 31:
        raise ValueError('Invalid peer roster')
    slots, names, allocations = {manifest['slot']}, {manifest['name'].casefold()}, set()
    for peer in peers:
        if not isinstance(peer, dict): raise ValueError('Invalid peer roster')
        identity(peer)
        for key in ('token', 'allocation'):
            if not isinstance(peer.get(key), str) or not re.fullmatch(r'[a-f0-9]{32}', peer[key]):
                raise ValueError('Invalid peer route')
        if peer['slot'] in slots or peer['name'].casefold() in names or peer['allocation'] in allocations:
            raise ValueError('Duplicate peer route')
        slots.add(peer['slot']); names.add(peer['name'].casefold()); allocations.add(peer['allocation'])
    return peers


def write_peer_roster(path, manifest):
    peers = validate_dynamic_manifest(manifest)
    # Runtime fails closed after missed heartbeats; no permanent stale peer list.
    lines = [f'TLP2 {int(time.time())+30}']
    lines.extend(f"{p['name']} {p['address']} {p['token']}" for p in peers)
    atomic_file(Path(path), ('\n'.join(lines)+'\n').encode('ascii'))


# Development switches that change the running game or its input. Players' matches never take them from
# outside; the test scripts add theirs after saved_game_environment, in their own code.
DEVELOPMENT_SWITCHES = ('GOW3_POKE', 'GOW3_TIME_SCALE', 'GOW3_EXEC_WATCH', 'GOW3_EXEC_WATCH_FILE', 'GOW3_PAD_REPLAY',
                        'TLOU_LAB_START')


def saved_game_environment():
    """Use the regular launcher's settings without opening another UI."""
    from run_game import launcher_module
    launcher = launcher_module()
    launcher.settle_upscaler()
    switches = launcher.read_switches()
    env = launcher.game_env(switches, overrides=launcher.read_overrides(),
                            folders=launcher.read_folders(), multiplayer=True)
    for switch in DEVELOPMENT_SWITCHES:
        env.pop(switch, None)
    env.setdefault('GOW3_CONFIG', str(launcher.INI))
    # The end of a frame no longer waits for two results the match does not need: steadier frames.
    # At a held FPS limit it waits again by itself (gow3_late_results.h): late results only add delay there.
    # Multiplayer only, until single player is checked. GOW3_LATE_RESULTS=0 is the way back.
    env.setdefault('GOW3_LATE_RESULTS', '1')
    if switches['profile']:
        Path(launcher.PROFILE_ENV['GOW3_DUMP_DIR']).mkdir(parents=True, exist_ok=True)
    return env


def client_env(manifest, roster_path=None, base=None):
    if manifest.get('version') == 2:
        validate_dynamic_manifest(manifest)
        if roster_path is None: raise ValueError('Dynamic matchmaking requires a peer roster')
        env = dict(os.environ if base is None else base)
        for key in ('GOW3_LOCAL_PEER_REMOTE', 'GOW3_LOCAL_PEER_TOKEN', 'GOW3_LOCAL_PEER_LAN'):
            env.pop(key, None)
        env.update(GOW3_NET_ENABLE='1', GOW3_LOCAL_PEER_SELF=manifest['name']+'@'+manifest['address'],
                   GOW3_LOCAL_PEER_ROSTER=str(Path(roster_path).resolve()), GOW3_NET_IP=manifest['address'],
                   GOW3_PIPELINE_BINARIES='0')
        return env
    relay_mode = manifest.get('mode') == 'two-player-relay'
    if manifest.get("version") != 1 or manifest.get("mode") not in ("two-player-private-lan", 'two-player-relay'):
        raise ValueError("Unsupported server protocol")
    import re
    for key in ("name", "peer_name"):
        if not re.fullmatch(r"[A-Za-z0-9_-]{1,16}", manifest[key]): raise ValueError("Invalid peer name")
    for key in ("address", "peer_address"):
        if relay_mode:
            if manifest[key] not in ('127.0.0.2', '127.0.0.3'): raise ValueError('Invalid relay loopback endpoint')
        elif not lan_address(manifest[key]) or manifest[key].startswith("127."):
            raise ValueError("Use this server's LAN address, not localhost, on both PCs")
    if manifest["address"] == manifest["peer_address"]: raise ValueError("Peers must be on different PCs")
    if not re.fullmatch(r"[a-f0-9]{32}", manifest["peer_token"]): raise ValueError("Invalid session token")
    env = dict(os.environ if base is None else base)
    env.pop('GOW3_LOCAL_PEER_ROSTER', None)
    env.update(GOW3_LOCAL_PEER_LAN="1", GOW3_NET_ENABLE="1",
               GOW3_LOCAL_PEER_SELF=manifest["name"]+"@"+manifest["address"],
               GOW3_LOCAL_PEER_REMOTE=manifest["peer_name"]+"@"+manifest["peer_address"],
               GOW3_LOCAL_PEER_TOKEN=manifest["peer_token"], GOW3_NET_IP=manifest["address"],
               GOW3_PIPELINE_BINARIES="0")
    return env


def start_game_helper(command, env):
    # Windows CREATE_NO_WINDOW does not reliably propagate redirected Python
    # standard handles implicitly. Keep even pre-log preparation failures in
    # the parent client.log, which is included in exported support packages.
    return subprocess.Popen(command, cwd=ROOT, env=env, stdout=sys.stdout,
                            stderr=subprocess.STDOUT,
                            creationflags=subprocess.CREATE_NO_WINDOW if os.name == 'nt' else 0)


def session_changed(original, current):
    """A running game's fixed peer binding cannot adopt a new discovery lease."""
    if original.get('version') == 2:
        # Other players may enter, leave, or restart. Only our own lease is fixed.
        if any(original.get(k) != current.get(k) for k in ('version', 'mode', 'slot', 'name', 'address', 'session', 'minimum_players', 'matches_count')):
            return True
        return original.get('relay') != current.get('relay')
    keys = ('version', 'slot', 'mode', 'name', 'address', 'peer_name', 'peer_address', 'peer_token')
    if any(original.get(key) != current.get(key) for key in keys): return True
    if 'peer_session' in original and original.get('peer_session') != current.get('peer_session'): return True
    if original.get('mode') == 'two-player-relay':
        before, after = original.get('relay', {}), current.get('relay', {})
        if not isinstance(after, dict): return True
        if any(before.get(key) != after.get(key) for key in ('version', 'host', 'port', 'allocation', 'send_key', 'receive_key')):
            return True
    return False


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--config", type=Path, required=True)
    parser.add_argument("--check", action="store_true", help="Test relay and backend tunnels without launching")
    parser.add_argument('--run-dir', type=Path, help='Launcher-owned diagnostic run directory')
    parser.add_argument('--helper-trace', action='store_true', help='Record local, bounded helper timing for this run')
    args = parser.parse_args()
    if args.helper_trace and not args.run_dir:
        parser.error('--helper-trace requires --run-dir')
    from factions_client_settings import ClientSettings
    settings = ClientSettings()
    config = settings.load() if args.config.resolve() == settings.path.resolve() else json.loads(args.config.read_text())
    config['server_url'] = normalize_server_url(config['server_url'])
    if config.get("experimental_multiplayer") is not True:
        raise SystemExit("The multiplayer beta is disabled")
    trace = start_trace(args.run_dir) if args.helper_trace else None
    try:
        return run_session(args, settings, config, trace)
    finally:
        if trace is not None: trace.close()


def run_session(args, settings, config, trace):
    from factions_storage import check_storage
    storage = check_storage(config['game'], config['update'], media=False)
    if 'roots' not in storage: raise ValueError(storage['detail'])
    game, update = (Path(storage['roots'][key]) for key in ('game','update'))
    modern = config.get('auth_mode') == 'discord'
    slot = 0 if modern else int(config['slot'])
    if not modern and slot not in (1, 2): raise ValueError('Legacy player slot must be 1 or 2')
    endpoint = Endpoint(config['server_url'], '' if modern else config.get('invite_key', '').strip(), trace)
    if modern:
        endpoint.identity = settings.credential(config['server_url'])
        if not endpoint.identity: raise ValueError('Sign in with Discord in the launcher first.')
        account = endpoint.request('/v1/me')
        name = player_name(account['name'])
        if account['player_id'] != endpoint.identity['player_id']:
            raise ValueError('The server returned a different player identity.')
    else:
        if not endpoint.key: raise ValueError('Legacy play requires an invitation key.')
        name = player_name(config.get('player_name') or f'Factions{slot}')
        endpoint.identity = local_account(config['server_url'], name)
        account = endpoint.request('/v1/account', {'name': name})
    profile = (settings.folder / 'game-profiles' if modern else data_root(ROOT) / 'analysis/factions-lan') / account['player_id']
    profile.mkdir(parents=True, exist_ok=True)
    # New session ID on every launch: relay keys/nonces must never survive a client restart.
    registration = {"slot": slot, "client": secrets.token_hex(16)}
    if modern:
        registration['client_protocol'] = 2
        registration['supported_minimum_players'] = [2, 4, 6]
        registration['uncounted_matches'] = True   # needed for a private lobby
        endpoint.client_session = registration['client']
    roster_path = profile / ('peers-' + registration['client'] + '.txt')
    stopped = threading.Event(); process = None; profile_bridge = None; relay_client = None; party = None
    heartbeat_thread = None
    roster_lock = threading.Lock()
    telemetry_file = settings.folder / 'factions-telemetry.json' if modern else data_root(ROOT) / 'analysis/factions-telemetry.json'
    server_sample = None
    private_lobby = False
    phase = 'connecting' if modern else 'waiting-for-peer'
    def publish_telemetry():
        local = relay_client.telemetry() if relay_client else {'mode': 'direct-lan' if phase == 'running' else 'pending', 'status': phase}
        report = {'version': 1, 'updated_at': time.time(), 'pid': os.getpid(), 'player': name,
                  'server': endpoint.url.geturl(), 'phase': phase, 'local': local, 'server_sample': server_sample}
        if private_lobby: report['private_lobby'] = True   # the launcher says that these matches do not count
        try: timed(trace, 'telemetry_write', atomic_file, telemetry_file, json.dumps(report, allow_nan=False).encode())
        except OSError: pass  # Diagnostics must never interrupt a match or profile save.
    def telemetry_loop():
        while not stopped.wait(1): publish_telemetry()
    publish_telemetry()
    telemetry_thread = threading.Thread(target=telemetry_loop, daemon=True)
    telemetry_thread.start()
    proxies = Proxies(endpoint)
    try:
        print('Connecting to the server. The game can start with no other players online.' if modern else
              'Connecting to the server. Waiting for the other player...', flush=True)
        deadline = time.monotonic()+600
        while True:
            manifest = endpoint.request("/v1/register", registration)
            if modern:
                validate_dynamic_manifest(manifest)
                if manifest['name'] != name or manifest['session'] != registration['client']:
                    raise ValueError('The server returned a different player session.')
                registration['slot'] = manifest['slot']
                timed(trace, 'roster_write', write_peer_roster, roster_path, manifest)
                break
            if manifest["peer_address"]: break
            if time.monotonic() > deadline: raise RuntimeError("Other PC did not join within ten minutes")
            time.sleep(2)
        env = client_env(manifest, roster_path if modern else None, base=saved_game_environment())
        env.pop('TLOU_PRIVATE_MATCHES', None)
        if modern and manifest.get('matches_count') is False:   # said only for a start in a private lobby
            private_lobby = True
            env['TLOU_PRIVATE_MATCHES'] = '1'
            print('Private lobby: these matches do not count. Rank, supplies, clan and leaderboard stay as they are.', flush=True)
        # Public name/logo only; the optional worker starts with the native game.
        env['STRAGGLERS_DISCORD_PRESENCE'] = '1' if config.get('discord_presence', True) is True else '0'
        env.update(voice_environment(config))
        profile_bridge = ProfileBridge(endpoint, account)
        env.update(profile_bridge.environment())
        env.pop('GOW3_PARTY_FILE', None)
        if modern and not args.check:
            from factions_party import PartyLink
            party = PartyLink(endpoint, registration['client'], settings.folder)
            env.update(party.environment())
        def heartbeat():
            nonlocal server_sample
            while not stopped.wait(5):
                try:
                    body = dict(registration)
                    if relay_client: body['telemetry'] = relay_client.telemetry()
                    reply = endpoint.request("/v1/register", body, heartbeat=True)
                    if stopped.is_set(): return
                    if modern and session_changed(manifest, reply):
                        print('Your server connection lease changed. Closing this game; reconnect from the launcher.', flush=True)
                        stopped.set()
                        return
                    if modern:
                        peers = validate_dynamic_manifest(reply)
                        with roster_lock:
                            if stopped.is_set(): return
                            relay_client.update_peers(peers)
                            timed(trace, 'roster_write', write_peer_roster, roster_path, reply)
                    sample = reply.get('telemetry')
                    if sample: sample['received_at'] = time.time()
                    server_sample = sample
                except EndpointError as exc:
                    if modern and exc.status in (401, 403, 409, 426):
                        print('Launcher sign-in or connection slot is no longer valid. Closing this game client; reconnect from the launcher (sign in again if needed).', flush=True)
                        stopped.set()
                        return
                    print(f'Discovery heartbeat: {exc}', flush=True)
                except Exception as exc: print(f"Discovery heartbeat: {exc}", flush=True)
        if manifest['mode'] in ('two-player-relay', 'dynamic-relay'):
            phase = 'connecting-relay'
            from factions_relay_client import RelayClient
            relay_client = (RelayClient(manifest['relay'], manifest['address'], peers=manifest['peers'], trace=trace) if modern else
                            RelayClient(manifest['relay'], manifest['address'], manifest['peer_address'], trace=trace))
            relay_client.start()
        heartbeat_thread = threading.Thread(target=heartbeat, daemon=True)
        heartbeat_thread.start()
        phase = 'running'
        proxies.start()
        print(f"Connected as {manifest['name']}. Peer discovery stays active while the game runs." if modern else
              f"{manifest['name']} at {manifest['address']} -> {manifest['peer_name']} at {manifest['peer_address']}", flush=True)
        if args.check:
            with socket.create_connection(("127.0.0.1", PORTS[1]), 5) as sock:
                sock.sendall(b"get-location Factions1\n")
                if receive(sock, 18) != b"0.000000 0.000000\n":
                    raise ConnectionError("Unexpected location service reply")
            print("LAN discovery and backend tunnel passed.", flush=True)
            return 0
        capture = args.run_dir or ((settings.folder / 'runs' if modern else data_root(ROOT) / 'analysis/factions-lan-runs') / str(time.time_ns()))
        command = [sys.executable, str(ROOT / "tools/tlou_factions_run.py"),
                   f"--online-id={manifest['name']}", "--game", str(game), "--update", str(update),
                   "--profile", str(profile), "--capture-dir", str(capture), "--seconds", '0' if modern else '3600']
        if args.run_dir:
            command.append('--launcher-owned-run-dir')
            if trace is not None: command.append('--helper-trace')
        minimum = manifest['minimum_players'] if modern else 2
        command.extend(['--minimum-players', str(minimum)])
        from factions_client_settings import high_ping_enabled
        if high_ping_enabled(config):
            command.append('--allow-high-ping')
        print('High-ping matchmaking: ' + ('enabled (peer RTT below 400 ms at widest stage)' if
              high_ping_enabled(config) else 'disabled (original search policy)'), flush=True)
        print(f'Starting game. Enter Factions and choose a playlist. Matches need {minimum} players.', flush=True)
        if stopped.is_set(): raise RuntimeError('Launcher sign-in ended before the game could start.')
        process = start_game_helper(command, env)
        if party: party.start()
        while not stopped.is_set():
            try:
                result = process.wait(timeout=1)
                print(f'Game preparation/runtime exited with code {result}.', flush=True)
                return result
            except subprocess.TimeoutExpired: pass
        return 1  # finally terminates only this launcher-owned game tree.
    finally:
        stopped.set()
        if modern:
            with roster_lock:
                try: atomic_file(roster_path, b'TLP2 0\n')
                except OSError: pass
        if party: party.close()
        if heartbeat_thread: heartbeat_thread.join(12)
        telemetry_thread.join(2)
        if process and process.poll() is None:
            if os.name=="nt":
                subprocess.run(["taskkill","/PID",str(process.pid),"/T","/F"], capture_output=True,
                               creationflags=subprocess.CREATE_NO_WINDOW)
            else: process.terminate()
            process.wait()
        proxies.close()
        if profile_bridge: profile_bridge.close()
        if relay_client: relay_client.close()
        phase = 'stopped'
        publish_telemetry()
        try: endpoint.request("/v1/release", registration)
        except Exception: pass


if __name__ == "__main__":
    try: sys.exit(main())
    except KeyboardInterrupt: sys.exit(130)
# Stragglers Online changes on 2026-11-16, 2026-11-17, 2026-11-18, 2026-11-20, 2026-11-22, 2026-12-20, 2026-12-21, 2026-12-23, 2026-12-26, 2026-12-27, 2026-12-28, 2026-12-29. See CHANGES.md.
