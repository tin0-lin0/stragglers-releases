"""Settings, controls and campaign saves of an earlier client folder, for a new one that has none yet.

They live in analysis/tlou-user inside the client folder. Each start notes its folder beside the
multiplayer settings, so that the next version finds it. Everything is copied under another name
first and gets its real name in one step: a stopped copy leaves nothing, and nothing that exists is
ever replaced. The old folder is only read. RecompLauncher keeps this data itself.

Before that step three things are certain: the copy is complete, the old folder did not change
meanwhile, and no setting of the copy points into the old folder. Else a player who deletes the old
version loses his saves.
"""
from contextlib import contextmanager
from dataclasses import dataclass
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import time
import uuid

from factions_client_profile import atomic_file
from factions_client_settings import user_folder
from factions_instance import running_conflicts
from factions_storage import LocationError, local_path
from stragglers_paths import managed

DATA = 'analysis/tlou-user'
LAUNCHER = 'launcher/tlou_launcher.pyw'
PACKAGE = 'TLOU-Community'   # the folder in every release ZIP
PART = 'stragglers-copy-'    # and four hex digits: a copy that is not finished
MARK = '.stragglers-copy'    # inside it until the last moment. Without it nothing is ever deleted
MARK_TEXT = b'Unfinished copy of settings and saves, made by the Stragglers launcher. It may be deleted.\n'
KNOWN = 20                   # noted folders
# What the game and the launcher make again by themselves: shader cache, pictures, logs and one-run switches.
MADE_AGAIN = frozenset("""cache captures log temp temp0 probe-pad.txt disabled-optimizations.txt skip.txt readback.trigger
capture.trigger game-icon.ico""".split())
WORTH = ('tlou.ini', 'launcher.json', 'savedata')
LINK = 0x20000000            # IO_REPARSE_TAG_NAME_SURROGATE: junctions and links, not cloud files
SPARE = 64 * 1024 * 1024     # bytes that stay free


class Cancelled(Exception):
    pass


class NotCopied(ValueError):
    """An English text for the window."""


@dataclass(frozen=True)
class Earlier:
    folder: Path     # the client folder
    version: str     # '' when it does not say
    used: float      # when its settings or saves last changed


def notes_path():
    return user_folder() / 'client-folders.json'


def noted():
    try:
        path = notes_path()
        rows = json.loads(path.read_text(encoding='utf-8')) if path.stat().st_size < 65536 else []
    except (OSError, ValueError, RecursionError):
        return []
    return [row for row in rows if isinstance(row, str) and row][:KNOWN] if isinstance(rows, list) else []


def note(client):
    """Remember this client folder, the last used one first. Never stops a start."""
    if managed():
        return
    try:
        client = str(Path(client).resolve())
        others = [row for row in noted() if os.path.normcase(row) != os.path.normcase(client)]
        atomic_file(notes_path(), json.dumps([client, *others][:KNOWN], indent=1).encode())
    except (OSError, ValueError):
        pass


def is_link(status):
    return bool(getattr(status, 'st_reparse_tag', 0) & LINK) or stat.S_ISLNK(status.st_mode)


def version_of(client):
    try:
        path = client / 'release.json'
        version = json.loads(path.read_text(encoding='utf-8')).get('version') if path.stat().st_size < 65536 else ''
    except (OSError, ValueError, AttributeError, RecursionError):
        return ''
    return version if isinstance(version, str) and re.fullmatch(r'[0-9A-Za-z.+-]{1,40}', version) else ''


def earlier(client, own=None):
    """This folder as a source, or None. Network folders and folders without settings and saves are none."""
    try:
        client = local_path(client)
        if own and os.path.normcase(client) == os.path.normcase(local_path(own)):
            return None
        data = client / DATA
        if not (client / LAUNCHER).is_file() or is_link(data.lstat()) or is_link(data.parent.lstat()):
            return None
        used = [changed(data / name) for name in WORTH]
    except (OSError, ValueError):
        return None
    return Earlier(client, version_of(client), max(used)) if max(used) else None


def changed(path):
    """When a file, or the newest file in a folder, last changed. 0 without one."""
    try:
        status = path.lstat()
        if is_link(status):
            return 1.0   # it counts, and copying it says why it cannot be taken over
        if not path.is_dir():
            return status.st_mtime
        return max([changed(child) for child in path.iterdir()], default=0)
    except OSError:
        return 0


def beside(client, deadline):
    """Client folders next to this one, also when each ZIP was extracted into a folder of its own."""
    try:
        client = local_path(client)   # not on a network drive
    except (OSError, ValueError):
        return
    for top in dict.fromkeys((client.parent, client.parent.parent)):
        try:
            with os.scandir(top) as entries:
                for entry in entries:
                    if time.monotonic() > deadline:
                        return
                    try:
                        if not entry.is_dir(follow_symlinks=False) or is_link(entry.stat(follow_symlinks=False)):
                            continue
                    except OSError:
                        continue
                    for folder in (Path(entry.path), Path(entry.path) / PACKAGE):
                        try:
                            if not (folder / LAUNCHER).is_file():
                                continue
                        except OSError:   # one locked folder does not end the search
                            continue
                        yield folder
        except OSError:
            continue


def find(client, seconds=5):
    """Earlier client folders with settings or saves, the last used one first."""
    deadline, found = time.monotonic() + seconds, {}
    for folder in (*noted(), *beside(client, deadline)):
        source = earlier(folder, client)
        if source:
            found.setdefault(os.path.normcase(source.folder), source)
    return sorted(found.values(), key=lambda source: source.used, reverse=True)


def chosen(folder, client):
    """A folder picked by hand: the client folder, the folder around it, or its tlou-user."""
    folder = Path(folder)
    for candidate in (folder, folder / PACKAGE, folder.parent.parent, folder.parent):
        source = earlier(candidate, client)
        if source:
            return source
    return None


def needed(client):
    """A new folder: nothing of its own yet. Whatever is there stays untouched and ends the question."""
    return not managed() and not os.path.lexists(Path(client) / DATA)


@contextmanager
def locked(client):
    """One start at a time cleans and copies in this client folder. Gives False while another one does, None when Windows cannot say."""
    if os.name != 'nt':
        yield True
        return
    import ctypes
    from ctypes import wintypes
    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    kernel.CreateMutexW.argtypes, kernel.CreateMutexW.restype = [ctypes.c_void_p, wintypes.BOOL, wintypes.LPCWSTR], wintypes.HANDLE
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    name = os.path.normcase(os.path.realpath(client))
    handle = kernel.CreateMutexW(None, False, 'Global\\Stragglers.CarryOver.' + hashlib.sha256(name.encode()).hexdigest()[:24])
    error = ctypes.get_last_error()   # 183: ERROR_ALREADY_EXISTS. Windows frees it when the program ends
    try:
        yield (error != 183) if handle else None
    finally:
        if handle:
            kernel.CloseHandle(handle)


def clean(client):
    """Remove copies that a crash or a power cut left unfinished: only with our name and our marker, and only under the lock."""
    try:
        for path in (Path(client) / DATA).parent.glob(PART + '*'):
            mark = path / MARK
            if (re.fullmatch(re.escape(PART) + r'[0-9a-f]{4}', path.name) and not is_link(path.lstat())
                    and mark.is_file() and not is_link(mark.lstat()) and mark.read_bytes() == MARK_TEXT):
                shutil.rmtree(path, ignore_errors=True)
    except OSError:
        pass


def files_in(data, everything=False):
    """{relative path: (size, time)}, a folder with None. A link stops it: its saves would be missing."""
    rows, todo = {}, [Path()]
    while todo:
        folder = todo.pop()
        with os.scandir(data / folder) as entries:
            for entry in entries:
                relative = folder / entry.name
                if not everything and not folder.parts and entry.name.casefold() in MADE_AGAIN:
                    continue
                status = os.lstat(entry.path)   # not entry.stat(): Windows keeps an older size and time there
                if is_link(status):
                    raise NotCopied('The old folder contains a link to another place. Copy its saves by hand.')
                if stat.S_ISDIR(status.st_mode):
                    rows[relative] = None
                    todo.append(relative)
                else:
                    rows[relative] = status.st_size, status.st_mtime_ns
    return rows


def located(value, client):
    """(the part of this path that exists, however it is written, [the rest]), or None on a drive that cannot be asked."""
    path = Path(client) / value   # the launcher takes a relative path from the client folder
    missing = []
    while True:
        try:
            return local_path(path), missing
        except (FileNotFoundError, NotADirectoryError):
            if path.parent == path:
                return None
            missing.insert(0, path.name)
            path = path.parent
        except ValueError:   # a network drive, one that is not connected, or no path at all
            return None


def within(value, client):
    """The place of this path inside the client folder, or None. It need not exist."""
    place = located(value, client)
    if place:
        path, missing = place
        for parent in (path, *path.parents):
            if os.path.samefile(parent, client):
                return path.relative_to(parent).joinpath(*missing)
    return None


def another_client(value, client, new):
    """(client folder, place in it) when this path of `client` lies in a third one, for example an even older version."""
    place = located(value, client)
    if place:
        path, missing = place
        for parent in (path, *path.parents):
            if (parent / LAUNCHER).is_file():
                if new.exists() and os.path.samefile(parent, new):
                    return None
                return parent, path.relative_to(parent).joinpath(*missing)
    return None


def moved(value, client):
    """A saves folder at the place where the client was before somebody moved it."""
    parts = Path(value).parts
    for start in range(1, len(parts)):
        inside = Path(*parts[start:])
        if (client / inside / 'savedata').is_dir():
            return inside
    return None


def settings_for(client, target):
    """(new bytes of launcher.json or None, a saves folder to copy as well or None), so that nothing means the old client."""
    path = client / DATA / 'launcher.json'
    try:
        saved = json.loads(path.read_bytes().decode('utf-8'))
        folders = saved.get('folders')
    except (FileNotFoundError, ValueError, AttributeError, RecursionError):
        folders = None   # the launcher reads such a file as its defaults
    if not isinstance(folders, dict):
        return None, None
    changes, extra, data = {}, None, Path(DATA)
    for key, value in folders.items():
        if not isinstance(value, str) or not value:
            continue
        inside = within(value, client)
        home = client
        if key == 'saves' and inside is None:
            if not os.path.exists(value):
                inside = moved(value, client)
            elif third := another_client(value, client, target.parents[1]):
                home, inside = third
        if inside is None:
            continue
        if key != 'saves':
            changes[key] = None   # the cache is made again; the game folders are in the multiplayer settings, too
        elif inside == data and home == client:
            changes[key] = str(target)
        elif data.is_relative_to(inside) and inside != data:
            raise NotCopied('The old version keeps its saves in the middle of its own files. Copy them by hand.')
        elif home == client and inside.is_relative_to(data) and inside.relative_to(data).parts[0].casefold() not in MADE_AGAIN:
            changes[key] = str(target / inside.relative_to(data))
        elif (home / inside).is_dir():
            extra, name = home / inside, 'saves'
            while os.path.lexists(client / DATA / name):
                name += '-2'
            changes[key] = str(target / name)
        else:
            changes[key] = None   # nothing was ever saved there
    if not changes:
        return None, None
    for key, value in changes.items():
        if value is None:
            del folders[key]
        else:
            folders[key] = value
    return json.dumps(saved, indent=2).encode(), extra


def points_back(part, client):
    """Whether a setting of the copy still means a place in the old client."""
    values = []
    for name in ('launcher.json', 'tlou.ini'):
        try:
            text = (part / name).read_bytes().decode('utf-8', 'replace')
        except FileNotFoundError:
            continue
        values += re.findall(r'(?m)^[^=\r\n]*=[ \t]*(.*?)[ \t\r]*$', text)
        try:
            todo = [json.loads(text)]
        except (ValueError, RecursionError):
            continue
        while todo:
            value = todo.pop()
            if isinstance(value, str):
                values.append(value)
            elif isinstance(value, (dict, list)):
                todo += value.values() if isinstance(value, dict) else value
    return any(os.path.isabs(value.strip('"')) and within(value.strip('"'), client) is not None for value in values)


def copy_file(source, target, expected, cancelled):
    """expected: size and time in the list. The same file must be there before and after."""
    def now(status):
        return status.st_size, status.st_mtime_ns
    with open(source, 'rb') as reader, open(target, 'xb') as writer:
        same = now(os.fstat(reader.fileno())) == expected
        copied = 0
        while same and (block := reader.read(1024 * 1024)):
            if cancelled():
                raise Cancelled
            writer.write(block)
            copied += len(block)
        writer.flush()
        os.fsync(writer.fileno())
    if not same or copied != expected[0] or now(os.lstat(source)) != expected:
        raise NotCopied(CHANGED)
    os.utime(target, ns=(expected[1], expected[1]))   # not "read-only": the game must write here


CHANGED = 'The old folder changed during the copy. Close the old version and try again.'


def old_version_runs():
    try:
        return bool(running_conflicts())
    except (OSError, ValueError, RuntimeError, subprocess.SubprocessError):
        return False   # the start has checked it already, and a change of the files is found anyway


def take_over(source, client, cancelled=lambda: False, progress=lambda done, total: None):
    """Copy the settings and saves of `source` into the new client folder: all of it, or nothing."""
    target = Path(client).resolve() / DATA
    if os.path.lexists(target):
        raise NotCopied('This version already has its own settings. Nothing was changed.')
    if old_version_runs():
        raise NotCopied('Another launcher or the game is still running. Close it and try again.')
    part, longest = target.with_name(PART + uuid.uuid4().hex[:4]), 0
    ours = False
    try:
        old = local_path(source.folder)
        settings, extra = settings_for(old, target)
        def listed():
            """{place in the copy: (file, size and time)} of everything that belongs to it."""
            rows = {name: (old / DATA / name, row) for name, row in files_in(old / DATA).items()}
            if extra:
                name = Path(Path(json.loads(settings)['folders']['saves']).name)
                rows |= {name: (extra, None)} | {name / file: (extra / file, row) for file, row in files_in(extra).items()}
            return rows
        rows = listed()
        longest = max((len(str(part / name)) for name in rows), default=0)
        total = sum(row[0] for _, row in rows.values() if row)
        target.parent.mkdir(parents=True, exist_ok=True)
        if shutil.disk_usage(target.parent).free < total + SPARE:
            raise NotCopied('There is not enough free space for the copy.')
        part.mkdir()
        (part / MARK).write_bytes(MARK_TEXT)
        ours, done, expected = True, 0, {Path(MARK): len(MARK_TEXT)}
        for name, (file, row) in rows.items():
            if cancelled():
                raise Cancelled
            expected[name] = row and row[0]
            if row is None:
                (part / name).mkdir(parents=True)
                continue
            copy_file(file, part / name, row, cancelled)
            if settings is not None and name == Path('launcher.json'):
                (part / name).write_bytes(settings)
                os.utime(part / name, ns=(row[1], row[1]))
                expected[name] = len(settings)
            done += row[0]
            progress(done, total)
        if {name: row and row[0] for name, row in files_in(part, everything=True).items()} != expected:   # exFAT rounds times
            raise NotCopied(FAILED)
        if points_back(part, old):
            raise NotCopied('A setting of the old version still points into its old folder. Copy the settings by hand or start fresh.')
        if listed() != rows:
            raise NotCopied(CHANGED)
        if cancelled():
            raise Cancelled
        for wait in (0, .2, .5, 1, 2):   # a virus scanner may hold a new file for a moment
            time.sleep(wait)
            try:
                (part / MARK).unlink(missing_ok=True)
                os.rename(part, target)   # on Windows this fails when the name exists
                return
            except PermissionError:
                if os.path.lexists(target) or wait == 2:
                    raise
    except LocationError as error:
        raise NotCopied(str(error)) from error
    except OSError as error:
        full = error.errno == 28 or getattr(error, 'winerror', None) in (39, 112)
        raise NotCopied('There is not enough free space for the copy.' if full else
                        'The path of this version is too long. Move it to a folder with a shorter path.' if longest > 255 else FAILED) from error
    finally:
        if ours and os.path.lexists(part):
            shutil.rmtree(part, ignore_errors=True)


FAILED = 'The files could not be copied. Check that both folders can be opened and try again.'


def start_fresh(client):
    """The answer is kept by the empty folder that the game would make anyway."""
    (Path(client) / DATA).mkdir(parents=True, exist_ok=True)
# Stragglers Online changes on 2026-12-29. See CHANGES.md.
