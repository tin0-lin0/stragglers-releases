"""Per-user launcher settings and Windows user-bound, encrypted credentials."""
import ctypes
from ctypes import wintypes
import hashlib
import json
import os
from pathlib import Path

from stragglers_paths import data_root, managed
import time

from factions_client_profile import atomic_file, credentials, player_name


def high_ping_enabled(config):
    # New and migrated settings default on; only an actual boolean enables it.
    return config.get('allow_high_ping', True) is True


def user_folder():
    if managed():
        return data_root(Path(__file__).resolve().parents[1]) / 'client'
    base = os.environ.get('LOCALAPPDATA')
    if not base:
        base = str(Path.home() / '.local/share')
    return Path(base) / 'Stragglers' / 'client'


def protect_bytes(raw, decrypt=False):
    if os.name != 'nt':
        raise RuntimeError('Protected launcher sign-in currently requires Windows.')
    class Blob(ctypes.Structure):
        _fields_ = [('size', wintypes.DWORD), ('data', ctypes.POINTER(ctypes.c_ubyte))]
    crypt = ctypes.WinDLL('crypt32', use_last_error=True)
    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    buffer = (ctypes.c_ubyte * len(raw)).from_buffer_copy(raw)
    source, destination = Blob(len(raw), buffer), Blob()
    fn = crypt.CryptUnprotectData if decrypt else crypt.CryptProtectData
    fn.restype = wintypes.BOOL
    fn.argtypes = [ctypes.POINTER(Blob), ctypes.c_void_p, ctypes.POINTER(Blob),
                   ctypes.c_void_p, ctypes.c_void_p, wintypes.DWORD, ctypes.POINTER(Blob)]
    kernel.LocalFree.argtypes = [ctypes.c_void_p]
    kernel.LocalFree.restype = ctypes.c_void_p
    if not fn(ctypes.byref(source), None, None, None, None, 1, ctypes.byref(destination)):
        raise RuntimeError('Windows could not unlock this sign-in. Sign in again on this Windows account.')
    try:
        return ctypes.string_at(destination.data, destination.size)
    finally:
        kernel.LocalFree(destination.data)


def canonical_origin(value):
    from urllib.parse import urlsplit
    if not isinstance(value, str): raise ValueError('Server origin must be text.')
    value = value.strip()
    parsed = urlsplit(value if '://' in value else 'https://' + value)
    if (parsed.scheme not in ('http', 'https') or not parsed.hostname or parsed.username or
            parsed.password or parsed.path not in ('', '/') or parsed.query or parsed.fragment):
        raise ValueError('Enter a server origin such as https://mp.stragglers.online')
    port = parsed.port
    host = parsed.hostname.lower()
    if ':' in host: host = '[' + host + ']'
    return parsed.scheme + '://' + host + (':' + str(port) if port and port != (443 if parsed.scheme == 'https' else 80) else '')


def checked_credential(data, server, now=None):
    if not isinstance(data, dict) or data.get('version') != 2 or data.get('auth_type') != 'discord-device':
        raise ValueError('Unsupported launcher sign-in. Sign in again.')
    credentials(data.get('player_id'), data.get('secret'))
    player_name(data.get('name'))
    origin = canonical_origin(server)
    if not origin.startswith('https://'):
        raise ValueError('Discord launcher credentials require HTTPS.')
    if canonical_origin(data.get('server_url', '')) != origin:
        raise ValueError('This sign-in belongs to another multiplayer server.')
    expiry = data.get('expires_at')
    now = time.time() if now is None else now
    if isinstance(expiry, bool) or not isinstance(expiry, (int, float)) or not now < expiry < now + 366 * 86400:
        raise ValueError('Your launcher sign-in has expired. Sign in with Discord again.')
    return data


class ClientSettings:
    # Only these installer-created directories move with a managed library.
    _pkg_dirs = {'game': 'CUSA00552', 'update': 'CUSA00552-patch'}

    def _managed_paths(self, data, *, storing):
        if managed():
            root = data_root(Path(__file__).resolve().parents[1])
            for key, name in self._pkg_dirs.items():
                marker = '{data}/' + name
                value = data.get(key)
                if storing and isinstance(value, str) and Path(value) == root / name:
                    data[key] = marker
                elif not storing and value == marker:
                    data[key] = str(root / name)
        return data

    def __init__(self, folder=None, protector=protect_bytes):
        self.folder = Path(folder) if folder else user_folder()
        self.path = self.folder / 'settings.json'
        self.protector = protector

    def _protected_path(self, kind, server):
        key = hashlib.sha256(canonical_origin(server).encode()).hexdigest()
        return self.folder / kind / (key + '.bin')

    def _load_protected(self, path):
        if not path.exists(): return None
        if path.stat().st_size > 32768: raise ValueError('Saved sign-in is too large.')
        return json.loads(self.protector(path.read_bytes(), decrypt=True))

    def _save_protected(self, path, data):
        atomic_file(path, self.protector(json.dumps(data).encode()))

    def load(self, legacy=None):
        path = self.path if self.path.exists() else Path(legacy) if legacy else None
        if not path or not path.exists(): return {}
        if path.stat().st_size > 16384: raise ValueError('Saved launcher settings are too large.')
        data = json.loads(path.read_text(encoding='utf-8-sig'))
        if not isinstance(data, dict): raise ValueError('Invalid launcher settings.')
        if path != self.path:
            # Never import a guest account or its slot into Discord sign-in.
            data.pop('slot', None)
            data['auth_mode'] = 'discord'
            self.save(data)
        if data.get('server_url'):
            invite = self._load_protected(self._protected_path('invitations', data['server_url']))
            data['invite_key'] = invite.get('invite_key', '') if invite else data.get('invite_key', '')
        return self._managed_paths(data, storing=False)

    def save(self, settings):
        data = dict(settings)
        invitation = data.pop('invite_key', None)
        data.pop('secret', None)
        data.pop('identity', None)
        if data.get('server_url'):
            data['server_url'] = canonical_origin(data['server_url'])
            if invitation is not None:
                self._save_protected(self._protected_path('invitations', data['server_url']), {'invite_key': invitation})
        atomic_file(self.path, json.dumps(self._managed_paths(data, storing=True), indent=2).encode())

    def game_folders(self, resolve_layout=True):
        """Read installation paths without needing to unlock multiplayer credentials."""
        data = self._folder_settings()
        folders = {key: data[key] for key in ('game', 'update')
                   if isinstance(data.get(key), str) and data[key]}
        if resolve_layout:
            from factions_storage import game_folder
            for key, value in folders.items():
                try: folders[key] = str(game_folder(value))
                except (OSError, ValueError): pass
        return folders

    def _folder_settings(self):
        if not self.path.exists(): return {}
        if self.path.stat().st_size > 16384: raise ValueError('Saved launcher settings are too large.')
        data = json.loads(self.path.read_text(encoding='utf-8-sig'))
        if not isinstance(data, dict): raise ValueError('Invalid launcher settings.')
        return self._managed_paths(data, storing=False)

    def managed_inputs(self):
        """Digests of the SDK selections that were saved as folders."""
        saved = self._folder_settings().get('managed_inputs')
        return saved if isinstance(saved, dict) else {}

    def new_inputs(self, choices):
        """Let later manual choices win until the SDK selection changes."""
        data = self._folder_settings()
        previous = self.managed_inputs()
        if not previous:
            return choices
        return {k: v for k, v in choices.items()
                if not data.get(k) or previous.get(k) != hashlib.sha256(v.encode()).hexdigest()}

    def remember_game_folders(self, folders, *, inputs=None):
        """Merge only explicitly changed paths; preserve sign-in/server settings."""
        data = self._folder_settings()
        for key in ('game', 'update'):
            if key not in folders: continue
            value = folders[key]
            if value:
                if not isinstance(value, str): raise ValueError('Invalid game folder.')
                data[key] = str(Path(value).absolute())
            else:
                data.pop(key, None)
        if inputs and managed():
            previous = data.get('managed_inputs')
            saved = previous.copy() if isinstance(previous, dict) else {}
            for key in ('game', 'update'):
                if key in inputs and key in folders:
                    saved[key] = hashlib.sha256(inputs[key].encode()).hexdigest()
            data['managed_inputs'] = saved
        atomic_file(self.path, json.dumps(self._managed_paths(data, storing=True), indent=2).encode())

    def credential(self, server):
        data = self._load_protected(self._protected_path('accounts', server))
        return checked_credential(data, server) if data else None

    def save_credential(self, server, data):
        checked_credential(data, server)
        self._save_protected(self._protected_path('accounts', server), data)

    def forget_credential(self, server):
        self._protected_path('accounts', server).unlink(missing_ok=True)
# Stragglers Online changes on 2026-11-16, 2026-11-20, 2026-11-22, 2026-12-20, 2026-12-21, 2026-12-23, 2026-12-25. See CHANGES.md.
