"""Local, bounded support exports and narrowly scoped renderer-cache cleanup.

No network calls. Never archive the client directory, credentials or saves.
"""
from datetime import datetime, timezone
import json
import heapq
import os
from pathlib import Path

from stragglers_paths import data_root
import re
import stat
import zipfile
from factions_perf_trace import TRACE_FILE, TRACE_LIMIT, valid_record

LOG_FILES = ('client.log', 'launcher.log', 'probe/boot.log', TRACE_FILE)
FILE_LIMIT = 4 * 1024 * 1024
RUN_COUNT = 3
CACHE_NAME = re.compile(r'CUSA(?:00552|00557)(?:\.zip|\.gpu-[A-Za-z0-9_-]+)?\Z')


def known_cache_file(relative):
    parts = Path(relative).parts
    if len(parts) == 1:
        # Match the renderer's actual names (vk_pipeline_serialization.cpp),
        # including compute/graphics keys and shader optimization variants.
        # Interrupted atomic writes may leave the corresponding .tmp file.
        return bool(re.fullmatch(r'(?:0x)?[0-9a-fA-F_]+\.(?:spv|meta|key)(?:\.tmp)?', parts[0]) or
                    re.fullmatch(r'[cg]_0x[0-9a-fA-F]{16}\.key(?:\.tmp)?', parts[0]) or
                    re.fullmatch(r'0x[0-9a-fA-F]{16}_[0-9]+(?:_lds4)?(?:_lanes[0-9]+)?(?:_qd2)?\.spv(?:\.tmp)?', parts[0]) or
                    re.fullmatch(r'(?:profile\.bin|warmup-order\.bin|vulkan-pipelines\.bin|shaders\.pack)(?:\.new|\.new\.tmp|\.tmp)?', parts[0]))
    if len(parts) == 2 and parts[0] == 'pipeline-binaries':
        return bool(re.fullmatch(r'(?:0x)?[0-9a-fA-F_]+\.bin', parts[1]) or
                    re.fullmatch(r'binaries\.pack(?:\.new|\.new\.tmp)?', parts[1]))
    return False


def is_link(path):
    info = Path(path).lstat()
    return stat.S_ISLNK(info.st_mode) or bool(getattr(info, 'st_file_attributes', 0) & 0x400)


def safe_file(root, relative):
    """Refuse symlinks/junctions at every component below the selected root."""
    path = Path(root)
    try:
        if is_link(path): return None
        for part in Path(relative).parts:
            if part in ('..', '.', ''): return None
            path /= part
            if is_link(path): return None
        return path if path.is_file() else None
    except OSError:
        return None


def recent_runs(folder):
    root = Path(folder) / 'runs'
    if not root.is_dir() or is_link(root): return []
    def candidates():
        with os.scandir(root) as entries:
            for index, entry in enumerate(entries):
                if index >= 10000:
                    raise ValueError('Too many run folders for an automatic package. Use Open logs folder to select logs manually.')
                p = Path(entry.path)
                if re.fullmatch(r'\d{16,20}', p.name) and not is_link(p) and p.is_dir(): yield p
    return heapq.nlargest(RUN_COUNT, candidates(), key=lambda p: int(p.name))


def redact(text):
    """Best-effort log minimization, not a promise that logs are anonymous."""
    lines = []
    for line in text.splitlines():
        if re.search(r'(?i)authorization|bearer\s|cookie|secret|password|access[_ -]?token|refresh[_ -]?token|'
                     r'client[_ -]?token|invite[_ -]?key|invitation|relay[_ -]?key|private[_ -]?key|'
                     r'GOW3_LOCAL_PEER_|GOW3_PROFILE_|["\x27]?token["\x27]?\s*[:=]', line):
            lines.append('[sensitive diagnostic line omitted]')
            continue
        # Do not export raw hex dumps that could encode an HTTP credential/body.
        payload = re.sub(r'^\[\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}\.\d{3}Z\] ', '', line)
        if re.match(r'^\s*(?:[0-9a-fA-F]{4,16}[: ]+)?(?:[0-9a-fA-F]{2} ){8,}', payload):
            lines.append('[hex dump omitted]')
            continue
        line = re.sub(r'(?i)[A-Z]:[\\/]Users[\\/][^\\/\s"\x27]+', '%USERPROFILE%', line)
        line = re.sub(r'/home/[^/\s]+', '~', line)
        line = re.sub(r'(?i)\b[0-9a-f]{32,}\b', '[hex value omitted]', line)
        line = re.sub(r'(https?://[^\s?\x23]+)[?\x23][^\s]*', r'\1[parameters omitted]', line)
        line = re.sub(r'\b(?:\d{1,3}\.){3}\d{1,3}\b', '[IP]', line)
        lines.append(line)
    return '\n'.join(lines) + '\n'


def bounded_log(path):
    with path.open('rb') as stream:
        size = os.fstat(stream.fileno()).st_size
        if size <= FILE_LIMIT:
            raw = stream.read(FILE_LIMIT)
        else:
            head = stream.read(FILE_LIMIT // 2)
            stream.seek(max(0, size - FILE_LIMIT // 2))
            tail = stream.read(FILE_LIMIT // 2)
            # Remove partial boundary lines, including possibly partial secrets.
            head = head.rsplit(b'\n', 1)[0] if b'\n' in head else b''
            tail = tail.split(b'\n', 1)[1] if b'\n' in tail else b''
            raw = head + b'\n[... middle omitted: log size limit ...]\n' + tail
    return redact(raw.decode('utf-8', 'replace')), size > FILE_LIMIT


def bounded_trace(path):
    # Re-encode only complete records with the capture's exact numeric schema.
    with path.open('rb') as stream:
        raw = stream.read(TRACE_LIMIT + 1)
    rows = []
    for line in raw[:TRACE_LIMIT].splitlines(keepends=True):
        if not line.endswith(b'\n') or len(line) > 1024:
            continue
        try:
            record = json.loads(line)
        except (ValueError, UnicodeError, RecursionError):
            continue
        if valid_record(record):
            rows.append(json.dumps(record, separators=(',', ':')) + '\n')
    return ''.join(rows), len(raw) > TRACE_LIMIT


def create_bundle(folder, destination, version='unknown'):
    """Latest three runs, bounded log excerpts and manifest; exclusive local output."""
    folder, destination = Path(folder), Path(destination)
    sources = [('client.log', safe_file(folder, 'client.log'))]  # older launchers
    for run in recent_runs(folder):
        sources.extend((f'runs/{run.name}/{name}', safe_file(run, name)) for name in LOG_FILES)
    manifest = {'format': 1, 'client_version': version,
                'created_utc': datetime.now(timezone.utc).isoformat(),
                'maximum_runs': RUN_COUNT, 'maximum_bytes_per_log': FILE_LIMIT,
                'files': [], 'skipped': [],
                'privacy': 'Logs may include player names and hardware details. Review before sharing. No automatic upload.'}
    # Do not overwrite existing archives or any other user-selected file.
    with destination.open('xb') as output:
        try:
            with zipfile.ZipFile(output, 'w', compression=zipfile.ZIP_DEFLATED, compresslevel=6) as archive:
                for name, path in sources:
                    if path is None: continue
                    try:
                        if path.name == TRACE_FILE:
                            text, truncated = bounded_trace(path)
                        else:
                            text, truncated = bounded_log(path)
                    except OSError:
                        manifest['skipped'].append(name)
                        continue
                    archive.writestr(name, text)
                    manifest['files'].append({'name': name, 'truncated': truncated})
                archive.writestr('support-manifest.json', json.dumps(manifest, indent=2))
                archive.writestr('README.txt',
                    'Stragglers support package\n\n'
                    'Selected logs from up to three recent runs, plus the legacy client log if present.\n'
                    'Large logs retain their beginning and end; omitted middles are marked.\n'
                    'A running game may continue writing after this snapshot.\n'
                    'Credentials, settings, saves, game files and packet captures are excluded.\n'
                    'Common sensitive fields are redacted, but player names/hardware may remain.\n'
                    'Review the files before sharing. Nothing was uploaded.\n')
        except BaseException:
            output.close()
            destination.unlink(missing_ok=True)
            raise
    return manifest


def cache_roots(folder, repo, custom_cache=None):
    """Known main-launcher and multiplayer profile locations, never a disk scan."""
    roots = [Path(custom_cache)] if custom_cache else [data_root(Path(repo)) / 'analysis/tlou-user/cache']
    profiles = Path(folder) / 'game-profiles'
    if profiles.is_dir() and not is_link(profiles):
        for profile in profiles.iterdir():
            if re.fullmatch(r'[0-9a-f]{32}', profile.name) and not is_link(profile) and profile.is_dir():
                runtime = profile / 'runtime'
                if runtime.is_dir() and not is_link(runtime): roots.append(runtime / 'cache')
    return list(dict.fromkeys(p.resolve() for p in roots if p.is_dir()))


def validate_cache_entry(root, path):
    root, path = Path(root).resolve(), Path(path)
    if (path.parent.resolve() != root or not CACHE_NAME.fullmatch(path.name)
            or is_link(path) or path.resolve().parent != root):
        raise ValueError('Refusing an unexpected cache path or linked cache entry.')
    # Recycle Bin operations must not traverse links to saves or other data.
    visited = 0
    if path.is_dir():
        for directory, dirs, files in os.walk(path, followlinks=False):
            for name in dirs:
                if (Path(directory) / name).relative_to(path).as_posix() != 'pipeline-binaries':
                    raise ValueError('Unexpected subfolder in cache; no files will be cleared.')
            for name in files:
                if not known_cache_file((Path(directory) / name).relative_to(path)):
                    raise ValueError(f'Unexpected file in cache ({(Path(directory) / name).relative_to(path)}); no files will be cleared.')
            for name in dirs + files:
                visited += 1
                if visited > 200000: raise ValueError('Cache is too large for automatic validation. Use the folder view.')
                if is_link(Path(directory) / name):
                    raise ValueError('Cache contains a link/junction; automatic clearing is disabled.')
    elif path.suffix == '.zip':
        # A title-named archive might be a user's backup rather than a shader cache.
        with zipfile.ZipFile(path) as archive:
            if len(archive.infolist()) > 200000 or any(not known_cache_file(i.filename) for i in archive.infolist() if not i.is_dir()):
                raise ValueError('Archive is not a recognized shader cache; no files will be cleared.')
    else:
        raise ValueError('Expected a shader cache directory or archive.')
    return path.resolve()


def cache_plan(roots):
    plan = []
    for root in roots:
        root = Path(root).resolve()
        if not root.is_dir(): continue
        for path in root.iterdir():
            if CACHE_NAME.fullmatch(path.name):
                plan.append((root, validate_cache_entry(root, path)))
    return plan


def clear_cache(plan, ensure_stopped, recycle):
    ensure_stopped()
    paths = [validate_cache_entry(root, path) for root, path in plan]
    ensure_stopped()  # Recheck after filesystem validation, immediately before mutation.
    if paths and not recycle(paths):
        raise RuntimeError('Some cache entries could not be moved to the Recycle Bin. No permanent-delete fallback was used.')
    return len(paths)
# Stragglers Online changes on 2026-11-20, 2026-11-21, 2026-11-22, 2026-12-20. See CHANGES.md.
