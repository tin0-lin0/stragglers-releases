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


class LocationError(ValueError):
    pass


class MissingGame(LocationError):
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


def _check_mount(path, table, *, exact=False, require_disk=False):
    try:
        mount = _linux_mount(_wine_path(path), table, exact=exact)
        if mount and mount[0] in (b'nfs', b'nfs4', b'cifs', b'smb3', b'smbfs',
                                  b'fuse.sshfs', b'9p', b'ceph', b'afs', b'davfs'):
            raise LocationError(NETWORK)
        if require_disk and not _linux_local_disk(mount, Path('Z:/sys')):
            raise LocationError(UNVERIFIED)
    except LocationError:
        raise
    except (OSError, ValueError, AttributeError):
        if require_disk:
            raise LocationError(UNVERIFIED)


def _read_link(current, tag, table):
    try:
        return windows_path(os.readlink(current))
    except OSError as exc:
        # Proton can flag a Linux mount boundary as a junction with no link
        # target. Only accept ERROR_NOT_A_REPARSE_POINT on a proven local mount.
        if (tag != stat.IO_REPARSE_TAG_MOUNT_POINT or getattr(exc, 'winerror', None) != 4390
                or not table or not _wine()):
            raise
        _check_mount(current, table, exact=True, require_disk=True)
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
    table = _mount_table()
    crossed_mount = False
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
                destination = _read_link(current, tag, table)
                if destination is None:
                    crossed_mount = True
                    continue
                target = destination if GUID.match(destination) else current.parent / destination
                path = Path(os.path.abspath(target)).joinpath(*parts[i + 1:])
                break
        else:
            if table:
                _check_mount(path, table, require_disk=crossed_mount)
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
        raise LocationError(BAD_UPDATE if update else BAD_BASE)
    for name in ('eboot.bin', 'patch.psarc' if update else 'data.psarc'):
        item = existing(root / name)
        if not item or not item.is_file() or not item.stat().st_size:
            raise LocationError(BAD_FILES)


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
        raise LocationError('Select the extracted update folder.')
    candidates = [Path(update)] if update else update_candidates(base)
    if not update and mode == 'single' and base.name.lower() == 'uroot':
        # probe_tlou first looked beside the effective base, including uroot-patch.
        candidates = [base.with_name(base.name + s) for s in ('-patch', '-update')] + candidates
    for candidate in candidates:
        try:
            patch = game_folder(candidate)
        except (FileNotFoundError, NotADirectoryError, MissingGame):
            if update and mode != 'single':
                raise LocationError('The selected update folder is unavailable. Reconnect the drive or select another folder.')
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


def _linux_mount(path, table, *, exact=False):
    """Match POSIX components as bytes, with mountinfo octal escaping."""
    if not path.startswith(b'/') or b'..' in path.split(b'/'):
        return None
    matches = []
    for line in table.splitlines():
        before, _, after = line.partition(b' - ')
        fields, fs = before.split(), after.split()
        if len(fields) < 6 or len(fs) < 3:
            return None
        mount = re.sub(rb'\\([0-7]{3})', lambda m: bytes([int(m[1], 8)]), fields[4])
        if path == mount or path.startswith(mount.rstrip(b'/') + b'/'):
            matches.append((len(mount), fs[0], fs[1], fields[2]))
    if not matches:
        return None
    matches.sort(reverse=True)
    if exact and matches[0][0] != len(path):
        return None
    if len(matches) > 1 and matches[0][0] == matches[1][0]:
        return None
    return matches[0][1:]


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
        result = json.loads(process.stdout)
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
    except subprocess.TimeoutExpired:
        return {'state': 'fail', 'detail': 'Folder check timed out. Reconnect the drive or select a local folder and retry.'}
    except (OSError, ValueError, KeyError, subprocess.SubprocessError):
        return {'state': 'fail', 'detail': UNVERIFIED}


def inspect(request):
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
        print(json.dumps(inspect(request)))
# Stragglers Online changes on 2026-11-22, 2026-12-15, 2026-12-23. See CHANGES.md.
