"""Use RecompLauncher's persistent data directory only for managed launches."""
import os
from pathlib import Path


def managed():
    return os.environ.get('RECOMPLAUNCHER') == '1' or bool(os.environ.get('RECOMPLAUNCHER_DATA'))


def data_root(install):
    directory = os.environ.get('RECOMPLAUNCHER_DATA')
    if directory:
        path = Path(directory)
        if not path.is_absolute():
            raise ValueError('RECOMPLAUNCHER_DATA must be an absolute path.')
        return path
    return Path(install) / 'recompdata' if managed() else Path(install)
# Stragglers Online changes on 2026-12-20. See CHANGES.md.
