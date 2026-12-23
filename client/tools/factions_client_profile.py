"""Client profile validation and local file writes. No server account store."""
import os
from pathlib import Path
import re
import tempfile

MAX_PROFILE = 4 * 1024 * 1024


class ProfileError(ValueError):
    def __init__(self, message, status=409):
        super().__init__(message)
        self.status = status


def player_name(name):
    if not isinstance(name, str) or not re.fullmatch(r'[A-Za-z0-9_-]{1,16}', name):
        raise ProfileError('Player name must be 1–16 ASCII letters, digits, underscores or dashes', 400)
    return name


def credentials(player, secret):
    if not isinstance(player, str) or not re.fullmatch(r'[a-f0-9]{32}', player):
        raise ProfileError('Invalid account credential', 401)
    if not isinstance(secret, str) or not re.fullmatch(r'[a-f0-9]{64}', secret):
        raise ProfileError('Invalid account credential', 401)


def atomic_file(path, data):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    fd, name = tempfile.mkstemp(prefix='.' + path.name, dir=path.parent)
    try:
        with os.fdopen(fd, 'wb') as f:
            f.write(data); f.flush(); os.fsync(f.fileno())
        os.replace(name, path)
    finally:
        if os.path.exists(name): os.unlink(name)
# Stragglers Online changes on 2026-12-20. See CHANGES.md.
