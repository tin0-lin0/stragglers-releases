"""Cache the official PS4 multiplayer patch requested after session setup.

Only this fixed public asset is fetched; gameplay and account traffic stays local.
The original dotted S3 bucket hostname does not match S3's TLS certificate, so
use Amazon's HTTPS path-style URL with normal certificate verification.
"""
import hashlib
import hmac
import json
from pathlib import Path

from stragglers_paths import data_root
import shutil
import struct
import tempfile
import urllib.request
import zlib

from tlou_net_config import Crypto, ROOT, S3_HOST, psarc_members, psarc_read, update_folder

ASSET_PATH = "build/ps4/main/pak32/level-1.psarc.crypt"
ASSET_URL = "https://s3.amazonaws.com/t1ps4.final.prod/" + ASSET_PATH
NETWORKING_PATH = "build/ps4/main/text1/2.networking.crypt"
NETWORKING_URL = "https://s3.amazonaws.com/t1ps4.final.prod/" + NETWORKING_PATH
MAX_BYTES = 32 * 1024 * 1024


class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        raise ValueError("Unexpected redirect for official Factions asset")


def fetch_asset(url=ASSET_URL):
    if url not in (ASSET_URL, NETWORKING_URL):
        raise ValueError("Not a supported official asset URL")
    opener = urllib.request.build_opener(NoRedirect)
    with opener.open(url, timeout=30) as response:
        if response.status != 200:
            raise ValueError(f"Asset download returned HTTP {response.status}")
        advertised = response.headers.get("Content-Length")
        if advertised and int(advertised) > MAX_BYTES:
            raise ValueError("Official asset exceeds download size limit")
        data = response.read(MAX_BYTES + 1)
        if len(data) > MAX_BYTES or (advertised and len(data) != int(advertised)):
            raise ValueError("Official asset is oversized or incomplete")
        return data


def prepare_downloads(game, http_root, cache=None, *, crypto=None):
    cache = Path(cache) if cache is not None else data_root(ROOT) / "analysis/factions-downloads"
    cached = cache / ASSET_PATH
    data = cached.read_bytes() if cached.is_file() else fetch_asset()
    if not 24 < len(data) <= MAX_BYTES or (len(data) - 24) % 8:
        raise ValueError("Invalid encrypted Factions asset size")
    print("Validating official PS4 multiplayer patch...", flush=True)
    crypto = crypto if crypto is not None else Crypto(update_folder(game) / "eboot.bin")
    plain = crypto.decrypt(data)  # Verify the game's HMAC before publishing anything.
    if plain[:4] != b"PSAR":
        raise ValueError("Official asset is not a PSARC archive")
    cache.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=cache) as scratch:
        archive = Path(scratch) / "level.psarc"
        archive.write_bytes(plain)
        entries = [name for name in psarc_read(archive) if name]
        if not entries or not any("coop-" in name and "ingame14.pak" in name for name in entries):
            raise ValueError("Official asset has no PS4 multiplayer packages")
        if not cached.is_file():
            staged = Path(scratch) / "download.crypt"
            staged.write_bytes(data)
            cached.parent.mkdir(parents=True, exist_ok=True)
            staged.replace(cached)
    target = Path(http_root) / S3_HOST / ASSET_PATH
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(cached, target)
    report = {"url": ASSET_URL, "bytes": len(data), "sha256": hashlib.sha256(data).hexdigest(),
              "hmac_verified": True, "entries": entries}
    (Path(http_root) / "official-downloads.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(f"Prepared official PS4 patch ({len(data)} bytes, {len(entries)} entries)", flush=True)
    return report


def _text_ids(data):
    """Check the 1.11 sorted (string ID, relative offset) index before staging it."""
    count, = struct.unpack_from('<I', data)
    start = 4 + count * 8
    if not 0 < count <= 16384 or start >= len(data) or data[-1] != 0:
        raise ValueError('Invalid networking text table')
    ids = []
    for key, offset in struct.iter_unpack('<II', data[4:start]):
        if (ids and key <= ids[-1]) or start + offset >= len(data) or (offset and data[start + offset - 1]):
            raise ValueError('Invalid networking text index')
        ids.append(key)
    return ids


def _publish(path, data):
    # Never leave a partial download visible after a short write or disk error.
    f = tempfile.NamedTemporaryFile(dir=path.parent, delete=False)
    temp = Path(f.name)
    try:
        with f:
            f.write(data)
        temp.replace(path)
    finally:
        temp.unlink(missing_ok=True)


def _text_response(cache_file, source, crypto):
    # Encrypting all tables in Python is expensive. Check the source and the
    # complete ciphertext on every reuse. Only the payload goes to the runtime.
    size = 24 + ((len(source) + 7) // 8) * 8
    try:
        with cache_file.open('rb') as f:
            tag, response = f.read(20), f.read(size + 1)
        if len(response) == size and hmac.compare_digest(tag, crypto.text_cache_tag(source, response)):
            return response
    except OSError:
        pass
    response = crypto.encrypt(source)
    try:
        cache_file.parent.mkdir(parents=True, exist_ok=True)
        _publish(cache_file, crypto.text_cache_tag(source, response) + response)
    except OSError:
        pass  # A read-only or busy cache must not prevent this launch.
    return response


def _prepare_translations(update, target, cache, crypto):
    """Stage local 1.11 translations. The saved in-game selection can differ
    from the system language, and the player can change it without relaunching.
    """
    errors = (OSError, ValueError, IndexError, KeyError, struct.error, zlib.error)
    staged = []
    try:
        with psarc_members(Path(update) / 'patch.psarc', max_bytes=512 * 1024) as (_, member):
            english = Path(NETWORKING_PATH).with_suffix('')
            ids = _text_ids(member(english.as_posix()))
            # 1.11 has tables 2..23. Use the actual suffix of each request,
            # never a manifest position or a PS4 system language ID.
            for number in range(3, 24):
                name = english.with_name(f'{number}.networking')
                try:
                    source = member(name.as_posix())
                    if _text_ids(source) != ids:
                        raise ValueError('Mismatched networking text keys')
                    response = _text_response(cache / 'local-text' / f'{number}.cache', source, crypto)
                    _publish(target / (name.name + '.crypt'), response)
                    staged.append(number)
                except errors as exc:
                    print(f'Skipping local Factions text {number} ({type(exc).__name__}).', flush=True)
    except (*errors, SystemExit) as exc:
        print(f'Local text index unavailable ({type(exc).__name__}). Keeping the English download.', flush=True)
        return staged
    print(f'Prepared {len(staged)} additional Factions text tables from the local update.', flush=True)
    return staged


def prepare_login(http_root, crypto, online_id="LocalFactionsTest", cache=None, *, update=None):
    """Stage the observed login dependencies for the isolated local test account.

    Empty profile responses follow the reference backend's new-player behavior;
    they do not fabricate a PS3 profile structure for a PS4 client. Persistence
    through HTTP PUT remains separate work.
    """
    root = Path(http_root)
    cache = Path(cache) if cache is not None else data_root(ROOT) / "analysis/factions-downloads"
    cached = cache / NETWORKING_PATH
    data = cached.read_bytes() if cached.is_file() else fetch_asset(NETWORKING_URL)
    if not 24 < len(data) <= MAX_BYTES or (len(data) - 24) % 8:
        raise ValueError("Invalid networking download size")
    plain = crypto.decrypt(data)
    if not plain:
        raise ValueError("Empty official networking text")
    cached.parent.mkdir(parents=True, exist_ok=True)
    # Publish to cache only after integrity validation.
    if not cached.is_file():
        with tempfile.NamedTemporaryFile(dir=cached.parent, delete=False) as staged:
            staged.write(data)
            staged_path = Path(staged.name)
        try:
            staged_path.replace(cached)
        finally:
            staged_path.unlink(missing_ok=True)
    target = root / S3_HOST / NETWORKING_PATH
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(cached, target)
    translations = _prepare_translations(update, target.parent, cache, crypto) if update else []

    # Match runtime_services.c's synthetic NP identity, including its 16-byte limit.
    identity = online_id.encode("ascii")[:16].ljust(16, b"\0")
    name = identity.rstrip(b"\0").decode("ascii")
    if not name or any(c not in "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-" for c in name):
        raise ValueError("Invalid local test online ID")
    account = 1469598103934665603
    for byte in identity:
        account = ((account ^ byte) * 1099511628211) & 0xffffffffffffffff
    account = f"{account | 1:016x}"
    fixtures = {
        root / S3_HOST / f"userdata/{name}.txt.crypt": crypto.encrypt(b""),
        root / "127.0.0.1" / f"s3/t1ps4.final.prod/profiles/{account}/profile.21": b"",
        # Disable campaign telemetry in this multiplayer-only research profile.
        root / "t1.campaign.config.s3.amazonaws.com/campaign3.config.txt.crypt":
            crypto.encrypt(b"enable 0\ninterval 10\nenable-dlc-facebook 0\nenable-dlc-facebook-text 0\n"),
    }
    for path, body in fixtures.items():
        path.parent.mkdir(parents=True, exist_ok=True)
        if not path.exists():
            path.write_bytes(body)
    report = {"networking_url": NETWORKING_URL, "networking_sha256": hashlib.sha256(data).hexdigest(),
              "hmac_verified": True, "local_text_tables": translations, "online_id": name, "account_id": account,
              "profile": "empty new-player response; HTTP PUT persistence not implemented"}
    (root / "login-fixtures.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(f"Prepared local login fixtures for {name} ({account})", flush=True)
    return report
# Stragglers Online changes on 2026-11-16, 2026-12-15, 2026-12-20. See CHANGES.md.
