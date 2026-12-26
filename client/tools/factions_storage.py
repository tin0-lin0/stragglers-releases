"""Read-only checks of the extracted game roots. No asset tree walk or speed test."""
import ctypes
import json
import ntpath
import os
from pathlib import Path
import re
import stat
import struct
import subprocess
import sys
import time
import unicodedata


class LocationError(ValueError):
    pass


class WrongFolder(LocationError):
    """The location itself is fine, so a closer look can tell the player what to choose instead."""


class MissingGame(WrongFolder):
    pass


NETWORK = 'Network game folders cannot launch. Move the extracted files to a local drive.'
UNVERIFIED = 'Could not verify the game folder location. Reconnect the drive or select a local folder and retry.'
GUID = re.compile(r'\\\\\?\\Volume\{[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12}\}(?=\\|$)', re.I)
FLAGS = getattr(subprocess, 'CREATE_NO_WINDOW', 0)


def windows_path(value):
    """Reject UNC and device namespaces before asking the filesystem about them."""
    value = str(value).replace('/', '\\')
    if value.startswith('\\??\\'):
        value = '\\\\?\\' + value[4:]
    if value.startswith(('\\\\?\\', '\\\\.\\')):
        tail = value[4:]
        if tail.lower().startswith('unc\\'):
            raise LocationError(NETWORK)
        if re.match(r'^[A-Za-z]:\\', tail):
            return tail
        if GUID.match(value):
            return value
        raise LocationError(UNVERIFIED)
    if value.startswith('\\\\'):
        raise LocationError(NETWORK)
    return value


def windows_parts(path):
    # pathlib before 3.12 treats the volume identifier as part of the path.
    value = str(path)
    guid = GUID.match(value)
    drive, tail = (guid.group(), value[guid.end():]) if guid else ntpath.splitdrive(value)
    return drive + '\\', tuple(p for p in tail.split('\\') if p)


def drive_root(path):
    """Check the DOS device too, including SUBST chains and disconnected mappings."""
    kernel = ctypes.windll.kernel32
    root, parts = windows_parts(path)
    if len(root) == 3:
        target = ctypes.create_unicode_buffer(32768)
        if not kernel.QueryDosDeviceW(root[:2], target, len(target)):
            raise LocationError(UNVERIFIED)
        device = target.value
        if device.lower().startswith(('\\device\\mup', '\\device\\lanmanredirector', '\\device\\webdavredirector')):
            raise LocationError(NETWORK)
        if device.startswith('\\??\\'):
            return Path(windows_path(device)).joinpath(*parts)
    kind = kernel.GetDriveTypeW(root)
    if kind == 4:  # DRIVE_REMOTE
        raise LocationError(NETWORK)
    if kind not in (2, 3, 5, 6):  # removable, fixed, optical, RAM disk
        raise LocationError(UNVERIFIED)
    return None


def _wine():
    return os.name == 'nt' and hasattr(ctypes.windll.ntdll, 'wine_get_version')


def _mount_table():
    if _wine():
        try:
            if _wine_path('Z:\\') == b'/':
                with Path('Z:/proc/self/mountinfo').open('rb') as stream:
                    table = stream.read(1024 * 1024)
                if table.endswith(b'\n') and len(table) < 1024 * 1024:
                    return table
        except (OSError, ValueError, AttributeError):
            pass
    return b''


# Linux file systems that live on another computer. Under Proton only these are refused: a disk that
# cannot be identified is allowed with the usual warning, because it is most likely a second disk.
NETWORK_MOUNTS = frozenset(b"""nfs nfs4 cifs smb3 smbfs ncpfs 9p afs ceph davfs glusterfs lustre beegfs orangefs pvfs2 coda
fuse.sshfs fuse.rclone fuse.gvfsd-fuse fuse.kio-fuse fuse.smbnetfs fuse.curlftpfs fuse.davfs fuse.davfs2 fuse.ceph fuse.ceph-fuse
fuse.glusterfs fuse.s3fs fuse.goofys fuse.gcsfuse fuse.juicefs fuse.nfs""".split())


def _network_mount(mount, sysfs):
    fs, source, _ = mount
    if fs in NETWORK_MOUNTS or fs.startswith(b'fuse') and re.match(rb'//|[^/:]+:/', source):   # user@host:/folder
        return True
    if re.match(rb'/dev/(?:nbd|rbd|drbd)[0-9]', source):
        return True
    disk = re.match(rb'/dev/(nvme[0-9]+n[0-9]+)', source)
    try:
        return bool(disk) and (sysfs / 'class/block' / disk[1].decode() / 'device/transport').read_bytes().strip() in (
            b'tcp', b'rdma', b'fc')
    except OSError:
        return False


def _final_path(path):
    """Where an opened folder really is. Wine then knows the Unix path without links, also behind a drive letter."""
    from ctypes import wintypes
    kernel = ctypes.windll.kernel32
    kernel.CreateFileW.restype = wintypes.HANDLE
    handle = kernel.CreateFileW(str(path), 0, 7, None, 3, 0x02000000, None)   # FILE_FLAG_BACKUP_SEMANTICS
    if handle == ctypes.c_void_p(-1).value:
        raise OSError('Folder cannot be opened')
    try:
        name = ctypes.create_unicode_buffer(32768)
        if not 0 < kernel.GetFinalPathNameByHandleW(wintypes.HANDLE(handle), name, len(name), 0) < len(name):
            raise OSError('No final path')
        return name.value
    finally:
        kernel.CloseHandle(wintypes.HANDLE(handle))


def _check_network(path):
    """Without a readable mount table (no Z: drive) there is no telling, so nothing is refused."""
    if not _wine():
        return
    for find in (lambda: path, lambda: _final_path(path)):   # as written, then without Linux links
        try:
            place = _wine_path(find())   # first: opening the folder may mount a share
            mounts = _linux_mounts(place, _mount_table())
        except (OSError, ValueError, AttributeError):
            continue
        if any(_network_mount(mount, Path('Z:/sys')) for mount in mounts):
            raise LocationError(NETWORK)


def _read_link(current, tag):
    try:
        return windows_path(os.readlink(current))
    except OSError as exc:
        # Proton flags a folder on another Linux file system as a junction with no link target:
        # another disk, /run, a link, or a Btrfs subvolume, which is no mount. The network check follows.
        if tag != stat.IO_REPARSE_TAG_MOUNT_POINT or getattr(exc, 'winerror', None) != 4390 or not _wine():
            raise
        return None


def local_path(value):
    """Walk each name surrogate without following it until its destination is checked."""
    if not value:
        raise LocationError('Select an extracted game folder.')
    if os.name != 'nt':
        if str(value).startswith(('\\\\', '//')):
            raise LocationError(NETWORK)
        return Path(value).resolve(strict=True)
    path = Path(os.path.abspath(windows_path(value)))
    for _ in range(64):
        target = drive_root(path)
        if target is not None:
            path = target
            continue
        root, parts = windows_parts(path)
        current = Path(root)
        for i, part in enumerate(parts):
            current /= part
            tag = getattr(current.lstat(), 'st_reparse_tag', 0)
            if tag & 0x20000000:  # IO_REPARSE_TAG_NAME_SURROGATE
                if tag not in (stat.IO_REPARSE_TAG_SYMLINK, stat.IO_REPARSE_TAG_MOUNT_POINT):
                    raise LocationError(UNVERIFIED)
                destination = _read_link(current, tag)
                if destination is None:
                    _check_network(current)   # before a dead server can stop the walk
                    continue
                target = destination if GUID.match(destination) else current.parent / destination
                path = Path(os.path.abspath(target)).joinpath(*parts[i + 1:])
                break
        else:
            _check_network(path)   # again: walking the path may have mounted a share
            return path
    raise LocationError(UNVERIFIED)


def existing(path):
    try:
        return local_path(path)
    except (FileNotFoundError, NotADirectoryError):
        return None


def extracted(value):
    root = local_path(value)
    nested = existing(root / 'uroot')
    return nested if nested and nested.is_dir() else root


def game_folder(value):
    root = extracted(value)
    eboot = existing(root / 'eboot.bin')
    if not eboot or not eboot.is_file():
        raise MissingGame('Select the extracted folder containing eboot.bin.')
    return root


BAD_BASE = 'Choose the US base game (CUSA00552, version 1.00).'
BAD_UPDATE = 'Choose the US 1.11 update (CUSA00552).'
BAD_METADATA = 'Missing or damaged sce_sys/param.sfo. Check the extracted folder.'
BAD_FILES = 'Incomplete game files. Check the extraction and try again.'
SAME_BASE = ('Both fields point to the same folder, the base game 1.00. Keep it as the base game '
             'and choose the separate update 1.11 folder in the update field.')
SAME_UPDATE = ('Both fields point to the same folder, the update 1.11. Keep it as the update '
               'and choose the separate base game 1.00 folder in the base game field.')
SWAPPED = ('The two folders are swapped. Put the base game 1.00 folder in the base game field '
           'and the update 1.11 folder in the update field.')
MERGED = ('The update 1.11 was copied into this base game folder. That can be enough for single player, but multiplayer '
          'needs a separate base game 1.00 folder. Choose that folder in the base game field. '
          'If you do not have one, unpack the base game again into a new, empty folder.')
BASE_IS_UPDATE = 'The base game field points to the update 1.11. Choose the base game 1.00 folder there.'
UPDATE_IS_BASE = 'The update field points to the base game. Choose the separate update 1.11 folder there.'
REGION_BASE = ('The base game folder is from another region or another game. '
               'Choose the US version (CUSA00552) of both the base game 1.00 and the update 1.11.')
REGION_UPDATE = ('The update folder is from another region or another game. '
                 'Choose the US update 1.11 (CUSA00552), which matches the US base game.')
# Added after one of the messages above, or shown alone. Always in this order.
FOUND = {'game': 'The base game is in the subfolder “{folder}”. Choose that subfolder as the base game.',
         'update': 'The update 1.11 is in the subfolder “{folder}”. Choose that subfolder as the update.'}
SEARCH_TIME = 1.5   # seconds since the start of the check, well within its time limit


def copy_metadata(path):
    """Read just the three PS4 string fields used by the launcher, never an archive."""
    with path.open('rb') as stream:
        data = stream.read(65537)
    magic, _, keys, values, count = struct.unpack_from('<4sIIII', data)
    if (magic != b'\0PSF' or count > 512
            or not 20 + count * 16 <= keys <= values <= len(data) <= 65536):
        raise ValueError
    result = {}
    for i in range(count):
        key, fmt, size, capacity, offset = struct.unpack_from('<HHIII', data, 20 + i * 16)
        start = keys + key
        name = data[start:data.index(0, start, values)]
        if name not in (b'TITLE_ID', b'CATEGORY', b'APP_VER'):
            continue
        start = values + offset
        if (fmt != 0x204 or not 1 <= size <= min(capacity, 64) or start + size > len(data)
                or data[start + size - 1] != 0 or name in result):
            raise ValueError
        result[name] = data[start:start + size - 1].decode('ascii')
    return result[b'TITLE_ID'], result[b'CATEGORY'], result[b'APP_VER']


def verify_copy(folder, update=False, allow_merged=False):
    root = Path(folder)
    try:
        meta = local_path(root / 'sce_sys' / 'param.sfo')
        if not meta.is_file():
            raise ValueError
        fields = copy_metadata(meta)
    except LocationError:
        raise
    except (KeyError, OSError, ValueError, struct.error) as exc:
        raise LocationError(BAD_METADATA) from exc
    wanted = ('CUSA00552', 'gp', '01.11') if update else ('CUSA00552', 'gd', '01.00')
    if allow_merged and fields == ('CUSA00552', 'gp', '01.11'):
        # The single-player launcher also accepts a patch merged over the base.
        archive = existing(root / 'patch.psarc')
        if archive and archive.is_file() and archive.stat().st_size:
            wanted = fields
    if fields != wanted:
        raise WrongFolder(BAD_UPDATE if update else BAD_BASE)
    for name in ('eboot.bin', 'patch.psarc' if update else 'data.psarc'):
        item = existing(root / name)
        if not item or not item.is_file() or not item.stat().st_size:
            raise WrongFolder(BAD_FILES)


def suits(folder, role, allow_merged=False):
    """Whether the unchanged checks accept this folder for the role."""
    try:
        verify_copy(folder, role == 'update', allow_merged)
        return True
    except (OSError, ValueError):
        return False


def contents(folder):
    """Name what is in a rejected folder, only to explain the rejection."""
    def present(name):
        item = existing(folder / name)
        return bool(item and item.is_file() and item.stat().st_size)
    try:
        title, category, version = copy_metadata(local_path(folder / 'sce_sys' / 'param.sfo'))
        if title != 'CUSA00552':
            return 'region'
        if (category, version) not in (('gd', '01.00'), ('gp', '01.11')):
            return None
        # An interrupted or partial copy can leave the base game's own metadata in place.
        if present('data.psarc') and present('patch.psarc'):
            return 'merged'
        if category == 'gp' and present('data.psarc'):
            return None   # neither one: the update's archive is missing
        return 'base' if category == 'gd' else 'update'
    except (KeyError, OSError, ValueError, struct.error):
        return None


def linked(path):
    """True for anything that can lead out of its parent folder. Proton may set the attribute without a tag."""
    info = os.lstat(path)
    tag = getattr(info, 'st_reparse_tag', 0)
    return bool(stat.S_ISLNK(info.st_mode) or tag & 0x20000000 or
                getattr(info, 'st_file_attributes', 0) & 0x400 and not tag and _wine())


def mount_of(path, table):
    try:
        return _linux_mount(_wine_path(path), table)
    except (OSError, ValueError, AttributeError):
        return None


def leaves(path, home):
    """True for links and, under Proton, for other mounts, before anything touches them.

    home is the chosen folder's (mount, mount table), or None on Windows.
    """
    return bool(home and mount_of(path, home[1]) != home[0]) or linked(path)


def folders_below(top, home, deadline):
    """Yield (folder, depth) up to two levels down, nearest first. Never enters links or other mounts."""
    level = [top]
    for depth in (1, 2):
        following = []
        for parent in level:
            names = []
            try:
                with os.scandir(parent) as entries:
                    for entry in entries:
                        if time.monotonic() > deadline:
                            return
                        try:
                            if entry.is_dir(follow_symlinks=False) and not leaves(entry.path, home):
                                names.append(entry.name)
                        except (OSError, ValueError):
                            continue
            except OSError:
                continue
            for name in sorted(names, key=str.casefold):
                following.append(parent / name)
                yield parent / name, depth
        level = following


def copy_inside(folder, depth, home):
    """The root of a copy that lies in this folder itself, or None. A nested uroot counts as a level."""
    root = folder / 'uroot'
    if home and mount_of(root, home[1]) not in (None, home[0]):   # None can also mean there is no uroot
        return None
    if os.path.lexists(root):
        if depth == 2 or leaves(root, home):
            return None
    else:
        root = folder
    if not os.path.lexists(root / 'eboot.bin'):
        return None
    for name in ('eboot.bin', 'data.psarc', 'patch.psarc', 'sce_sys', 'sce_sys/param.sfo'):
        if os.path.lexists(root / name) and leaves(root / name, home):
            return None
    return root


def suitable_subfolder(value, role, allow_merged, deadline):
    """The name of a folder inside the chosen one that would pass, or None. Never selects it."""
    try:
        top, table, home = local_path(value), _mount_table(), None
        if table or _wine():
            home = mount_of(top, table), table
            # No telling where a subfolder would lead, or opening one would connect a share.
            if not home[0] or home[0][0] == b'autofs':
                return None
        for folder, depth in folders_below(top, home, deadline):
            if time.monotonic() > deadline:
                break
            try:
                root = copy_inside(folder, depth, home)
            except OSError:
                continue
            name = str(folder.relative_to(top))
            # A mixed folder can pass for one of the two. Never recommend it for multiplayer.
            if (root and suits(root, role, allow_merged) and (allow_merged or contents(root) != 'merged')
                    and len(name) <= 150 and not any(unicodedata.category(c) in ('Cc', 'Cf', 'Cs', 'Zl', 'Zp') for c in name)):
                return name
    except (OSError, ValueError):
        pass
    return None


def explain(request, error, deadline):
    """Turn a rejection into the player's next step. The rejection itself always stands."""
    mode = request['mode']
    allow_merged = mode == 'pick_single'
    chosen = ({'update': request['game']} if mode == 'pick_update' else
              {'game': request['game'], 'update': request['update']} if mode in ('multiplayer', 'defaults') else
              {'game': request['game']})
    roots, holds, fits, searchable = {}, {}, {}, set()
    for role, value in chosen.items():
        roots[role] = None
        try:
            # A rejected folder can come here before its drive was checked, and uroot can be on another one.
            if value and network_bus(volume_name(folder_text(local_path(value)))):
                return NETWORK
            root = game_folder(value) if value else None
            if root and network_bus(volume_name(folder_text(root))):
                return NETWORK
            roots[role] = root
            if value:
                searchable.add(role)
        except MissingGame:
            searchable.add(role)
        except (OSError, ValueError):
            pass
        holds[role] = contents(roots[role]) if roots[role] else None
        fits[role] = bool(roots[role]) and suits(roots[role], role, allow_merged)
    game, update = roots.get('game'), roots.get('update')
    base, patch = holds.get('game'), holds.get('update')
    same = bool(game and update) and os.path.normcase(game) == os.path.normcase(update)
    problem = None
    if game and base == 'region':
        problem = REGION_BASE
    elif same:
        problem = (MERGED if base == 'merged' else SAME_BASE if base == 'base' and fits['game'] else
                   SAME_UPDATE if fits['update'] else BASE_IS_UPDATE if base == 'update' else None)
    elif game and not fits['game']:
        if update and patch != 'merged' and suits(update, 'game') and suits(game, 'update'):
            return SWAPPED
        problem = (BASE_IS_UPDATE if base == 'update' else
                   MERGED if base == 'merged' and not allow_merged else None)
    elif update and not fits['update'] and (game or 'game' not in chosen):
        problem = (REGION_UPDATE if patch == 'region' else
                   UPDATE_IS_BASE if patch in ('base', 'merged') else None)
    found = {}
    for role, value in chosen.items():
        if role in searchable and (not fits[role] or role == 'game' and problem == MERGED):
            name = suitable_subfolder(value, role, allow_merged, deadline)
            if name:
                found[role] = FOUND[role].format(folder=name)
    missing = next((role for role in chosen if not roots[role]), None)
    if not problem and missing not in found:
        problem = str(error)
    return ' '.join(([problem] if problem else []) + list(found.values()))


def update_candidates(game):
    title = game.parent if game.name.lower() == 'uroot' else game
    if GUID.fullmatch(str(title).rstrip('\\')):
        return []
    return [title.with_name(title.name + suffix) for suffix in ('-patch', '-update')] if title.name else []


def folder_text(path):
    value = str(path)
    return value + '\\' if GUID.fullmatch(value) else value


def volume_name(path):
    # Media detection can fail independently of validating a local filesystem path.
    if os.name == 'nt':
        kernel = ctypes.windll.kernel32
        mount, volume = ctypes.create_unicode_buffer(32768), ctypes.create_unicode_buffer(128)
        if kernel.GetVolumePathNameW(str(path), mount, len(mount)) and kernel.GetVolumeNameForVolumeMountPointW(
                mount.value, volume, len(volume)) and GUID.fullmatch(volume.value.rstrip('\\')):
            return volume.value
    return ''


def network_bus(volume):
    """Check the volume's bus even during a location-only launch check (iSCSI).

    Read just the fixed header of STORAGE_DEVICE_DESCRIPTOR, without any
    variable-length device strings. Zero desired access needs no elevation.
    """
    if not volume or os.name != 'nt':
        return False
    from ctypes import wintypes
    kernel = ctypes.windll.kernel32
    kernel.CreateFileW.restype = wintypes.HANDLE
    handle = kernel.CreateFileW(volume.rstrip('\\'), 0, 7, None, 3, 0, None)
    if handle == ctypes.c_void_p(-1).value:
        return False
    try:
        query = struct.pack('<III', 0, 0, 0)  # StorageDeviceProperty, PropertyStandardQuery
        header = ctypes.create_string_buffer(36)
        used = wintypes.DWORD()
        ok = kernel.DeviceIoControl(wintypes.HANDLE(handle), 0x2d1400, query, len(query), header,
                                    len(header), ctypes.byref(used), None)
        return bool(ok and used.value >= 32 and struct.unpack_from('<I', header, 28)[0] == 9)
    finally:
        kernel.CloseHandle(wintypes.HANDLE(handle))


def find_folders(game, update='', mode='multiplayer'):
    """Return normalized roots for this launch, allowing base-only single player."""
    base = game_folder(game)
    roots = {'game': folder_text(base)}
    if mode in ('base', 'pick_game', 'pick_update', 'pick_single') or (mode == 'single' and update == '0'):
        return roots
    if mode == 'multiplayer' and not update:
        raise WrongFolder('Select the extracted update folder.')
    candidates = [Path(update)] if update else update_candidates(base)
    if not update and mode == 'single' and base.name.lower() == 'uroot':
        # probe_tlou first looked beside the effective base, including uroot-patch.
        candidates = [base.with_name(base.name + s) for s in ('-patch', '-update')] + candidates
    for candidate in candidates:
        try:
            patch = game_folder(candidate)
        except (FileNotFoundError, NotADirectoryError, MissingGame):
            if update and mode != 'single':
                raise WrongFolder('The selected update folder is unavailable. Reconnect the drive or select another folder.')
            continue
        marker = None if mode == 'multiplayer' else existing(
            patch / ('patch.psarc' if mode == 'defaults' else 'sce_sys/param.sfo'))
        if mode == 'multiplayer' or (marker and marker.is_file()):
            roots['update'] = folder_text(patch)
            break
    return roots


# The only input is a list of volume GUIDs produced by Windows. Paths are never
# embedded in source or sent to any server. Project only bus and media metadata.
MEDIA_SCRIPT = """
$ErrorActionPreference = 'Stop'
$result = @{}
foreach ($volume in ([Console]::ReadLine() | ConvertFrom-Json)) {
    try {
        $part = @(Get-Volume -Path $volume | Get-Partition)
        if ($part.Count -ne 1) { continue }
        $disk = $part[0] | Get-Disk
        if ([string]$disk.BusType -eq 'iSCSI') { $result[$volume] = 'network'; continue }
        if ([string]$disk.BusType -notin @('USB','SATA','ATA','ATAPI','NVMe','SAS','SCSI','1394','SD','MMC')) { continue }
        $physical = @(Get-PhysicalDisk -DeviceNumber $disk.Number)
        if ($physical.Count -eq 1) { $result[$volume] = [string]$physical[0].MediaType }
    } catch {}
}
ConvertTo-Json -InputObject $result -Compress
"""


def media_types(volumes):
    if os.name != 'nt' or not volumes:
        return {}
    try:
        powershell = Path(os.environ['SystemRoot']) / 'System32/WindowsPowerShell/v1.0/powershell.exe'
        command = [str(powershell), '-NoLogo', '-NoProfile', '-NonInteractive', '-Command', MEDIA_SCRIPT]
        output = subprocess.run(command, input=json.dumps(sorted(volumes)) + '\n', text=True,
                                capture_output=True, timeout=7, check=True, creationflags=FLAGS)
        result = json.loads(output.stdout)
        return result if isinstance(result, dict) else {}
    except (KeyError, OSError, ValueError, subprocess.SubprocessError):
        return {}


def _wine_path(value):
    """Wine allocates the translated filename on the process heap."""
    kernel = ctypes.windll.kernel32
    translate = kernel.wine_get_unix_file_name
    translate.argtypes = [ctypes.c_wchar_p]
    translate.restype = ctypes.c_void_p
    kernel.GetProcessHeap.restype = ctypes.c_void_p
    kernel.HeapFree.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_void_p]
    addr = translate(str(value))
    if not addr:
        raise OSError('No Unix path')
    try:
        return ctypes.string_at(addr)
    finally:
        kernel.HeapFree(kernel.GetProcessHeap(), 0, addr)


def _mount_lines(table):
    """(mount point, (file system, source, device number)) for each line, None for one that makes no sense."""
    for line in table.splitlines():
        before, _, after = line.partition(b' - ')
        fields, fs = before.split(), after.split()
        if len(fields) < 6 or len(fs) < 3:
            yield None
        else:
            mount = re.sub(rb'\\([0-7]{3})', lambda m: bytes([int(m[1], 8)]), fields[4])   # mountinfo octal escaping
            yield mount, (fs[0], fs[1], fields[2])


def _linux_mounts(path, table):
    """All mounts at the deepest mount point above the path. Containers and automounts list one more than once."""
    if not path.startswith(b'/') or b'..' in path.split(b'/'):   # POSIX components as bytes
        return []
    matches = [line for line in _mount_lines(table) if line and
               (path == line[0] or path.startswith(line[0].rstrip(b'/') + b'/'))]
    deepest = max((len(mount) for mount, _ in matches), default=None)
    return [details for mount, details in matches if len(mount) == deepest]


def _linux_mount(path, table):
    """The one mount the path is on, or None when there is no telling."""
    mounts = set(_linux_mounts(path, table))
    return mounts.pop() if len(mounts) == 1 and None not in _mount_lines(table) else None


def _linux_local_disk(mount, sysfs):
    """Positive identification only. Never infer SSD from mount options or Wine's seek penalty."""
    if not mount:
        return None
    fs, source, devno = mount
    if fs not in (b'ext4', b'xfs', b'btrfs'):
        return None
    device = re.fullmatch(rb'/dev/((?:nvme[0-9]+n[0-9]+)(?:p[0-9]+)?|sd[a-z]+[0-9]*)', source)
    if not device:
        return None
    part = device[1].decode('ascii')
    disk = re.fullmatch(r'(nvme[0-9]+n[0-9]+|sd[a-z]+)(?:p?[0-9]+)?', part)[1]
    node = sysfs / 'class' / 'block'
    if fs == b'btrfs':
        # Btrfs mountinfo uses a virtual device number. Only accept a single present member.
        groups = [p for p in (sysfs / 'fs' / 'btrfs').iterdir()
                  if re.fullmatch('[a-fA-F0-9-]{36}', p.name) and
                  part in {d.name for d in (p / 'devices').iterdir()}]
        if len(groups) != 1 or len(list((groups[0] / 'devices').iterdir())) != 1:
            return None
        members = list((groups[0] / 'devinfo').iterdir())
        if len(members) != 1 or (members[0] / 'missing').read_bytes().strip() != b'0':
            return None
    elif (node / part / 'dev').read_bytes().strip() != devno:
        return None
    if part != disk and not (node / part / 'partition').read_bytes().strip().isdigit():
        return None
    dev = node / disk
    if disk.startswith('nvme'):
        if (dev / 'device/transport').read_bytes().strip() != b'pcie':
            return None
    elif (dev / 'device/vendor').read_bytes().strip() != b'ATA':
        return None
    return dev


def _linux_disk_type(mount, sysfs):
    dev = _linux_local_disk(mount, sysfs)
    if dev:
        return {b'0': 'SSD', b'1': 'HDD'}.get((dev / 'queue/rotational').read_bytes().strip())


def wine_media(roots):
    """Optional, per-root hints. One Wine drive letter can span several Linux mounts."""
    hints = {}
    table = _mount_table()
    if not table:
        return hints
    for key, root in roots.items():
        try:
            kind = _linux_disk_type(_linux_mount(_wine_path(root), table), Path('Z:/sys'))
            if kind:
                hints[key] = kind
        except (OSError, ValueError, AttributeError):
            continue
    return hints


def wine_media_worker(python, script, roots):
    """An unavailable or slow optional disk probe must never reject a playable folder."""
    if not _wine():
        return {}
    try:
        output = subprocess.run([str(python), '-I', '-B', str(script), '--wine-media'],
                                input=json.dumps(roots), capture_output=True, text=True,
                                timeout=3, check=True, creationflags=FLAGS)
        hints = json.loads(output.stdout)
        if isinstance(hints, dict) and all(k in roots and v in ('SSD', 'HDD') for k, v in hints.items()):
            return hints
    except (OSError, ValueError, subprocess.SubprocessError):
        pass
    return {}


def storage_report(roots, volumes, media, hints=None):
    notes = []
    state = 'pass'
    for key in roots:
        name = 'Base' if key == 'game' else 'Update'
        kind = media.get(volumes.get(key))
        if not kind and hints:
            kind = hints.get(key)
        if kind == 'network':
            return {'state': 'fail', 'detail': name + ': ' + NETWORK}
        if kind != 'SSD':
            state = 'warn'
        notes.append(name + ': ' + (kind if kind in ('SSD', 'HDD') else 'drive media type unknown'))
    detail = '. '.join(notes) + '.'
    if state == 'warn':
        detail += ' Play is allowed. An SSD is recommended to reduce loading delays.'
    return {'state': state, 'detail': detail, 'roots': roots}


def last_result(output):
    """The helper prints a plain rejection first and a better explanation after it."""
    text = output.decode('utf-8') if isinstance(output, bytes) else output or ''
    return json.loads(text.strip().rpartition('\n')[2])


def check_storage(game, update='', mode='multiplayer', media=True):
    """Run blocking Windows folder queries in a disposable, bounded child process."""
    python = Path(sys.executable)
    if python.name.lower() == 'pythonw.exe':
        python = python.with_name('python.exe')
    request = dict(game=str(game or ''), update=str(update or ''), mode=mode)
    try:
        script = Path(__file__).absolute()
        # Inherit the caller's working directory for relative game and update paths.
        process = subprocess.run([str(python), '-I', '-B', str(script)], input=json.dumps(request),
                                 text=True, capture_output=True, timeout=4, check=True, creationflags=FLAGS)
        result = last_result(process.stdout)
        if not isinstance(result, dict):
            raise ValueError('Invalid folder result')
        if result.get('state') == 'fail':
            return {'state': 'fail', 'detail': result.get('detail') if isinstance(result.get('detail'), str) else UNVERIFIED}
        roots, volumes = result['roots'], result['volumes']
        if (not isinstance(roots, dict) or 'game' not in roots or set(roots) - {'game', 'update'}
                or (mode == 'multiplayer' and 'update' not in roots)
                or not all(isinstance(v, str) and v for v in roots.values())
                or not isinstance(volumes, dict) or volumes.keys() != roots.keys()
                or not all(isinstance(v, str) and (not v or v.endswith('\\') and GUID.fullmatch(v[:-1]))
                           for v in volumes.values())):
            raise ValueError('Invalid folder or volume mapping')
        if not media:
            return result
        types = {} if _wine() else media_types(set(volumes.values()) - {''})
        hints = {}
        if any(not types.get(volume) for volume in volumes.values()):
            hints = wine_media_worker(python, script, roots)
        return storage_report(roots, volumes, types, hints)
    except subprocess.TimeoutExpired as exc:
        try:   # the rejection itself was known, only the closer look took too long
            return {'state': 'fail', 'detail': str(last_result(exc.stdout)['detail'])}
        except (ValueError, KeyError, TypeError):
            pass
        return {'state': 'fail', 'detail': 'Folder check timed out. Reconnect the drive or select a local folder and retry.'}
    except (OSError, ValueError, KeyError, subprocess.SubprocessError):
        return {'state': 'fail', 'detail': UNVERIFIED}


def inspect(request, rejected=lambda result: None):
    deadline = time.monotonic() + SEARCH_TIME
    try:
        roots = find_folders(request['game'], request['update'], request['mode'])
        volumes = {k: volume_name(v) for k, v in roots.items()}
        if any(network_bus(vol) for vol in set(volumes.values())):
            raise LocationError(NETWORK)
        # Keep the original, more permissive single-player boot path (including
        # merged installs). Enforce the multiplayer pair at selection and launch.
        mode = request['mode']
        if mode in ('multiplayer', 'defaults', 'pick_game', 'pick_update', 'pick_single'):
            verify_copy(roots['game'], mode == 'pick_update', mode == 'pick_single')
            if 'update' in roots:
                verify_copy(roots['update'], True)
        return {'roots': roots, 'volumes': volumes}
    except WrongFolder as exc:
        detail = str(exc)
        if request['mode'] not in ('single', 'base'):
            rejected({'state': 'fail', 'detail': detail})
            try:
                detail = explain(request, exc, deadline)
            except Exception:   # whatever goes wrong here, the known reason is still right
                pass
        return {'state': 'fail', 'detail': detail}
    except LocationError as exc:
        return {'state': 'fail', 'detail': str(exc)}
    except (FileNotFoundError, NotADirectoryError):
        return {'state': 'fail', 'detail': 'Extracted game folder missing. Reconnect the drive or choose the folder containing eboot.bin.'}
    except (OSError, ValueError):
        return {'state': 'fail', 'detail': UNVERIFIED}


if __name__ == '__main__':
    request = json.load(sys.stdin)
    if sys.argv[1:] == ['--wine-media']:
        print(json.dumps(wine_media(request)))
    else:
        print(json.dumps(inspect(request, lambda early: print(json.dumps(early), flush=True))))
# Stragglers Online changes on 2026-11-22, 2026-12-15, 2026-12-23, 2026-12-26. See CHANGES.md.
