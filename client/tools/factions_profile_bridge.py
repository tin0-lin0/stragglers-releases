"""Loopback-only profile transport between native runtime and authenticated gateway."""
import hashlib
import hmac
import http.client
import secrets
import socket
import socketserver
import struct
import threading
from urllib.parse import urlsplit

from factions_client_profile import MAX_PROFILE


def receive(sock, size):
    data = bytearray()
    while len(data) < size:
        part = sock.recv(size - len(data))
        if not part: raise EOFError('Truncated profile transport')
        data.extend(part)
    return bytes(data)


def profile_url(url, account):
    parsed = urlsplit(url)
    if parsed.scheme not in ('http', 'https') or parsed.username or parsed.password or parsed.fragment:
        return False
    # Exact observed PS4 proxy, path-style S3 and virtual-hosted S3 routes. The
    # game writes the account ID as unpadded hex; the server may send either form.
    short = account.lstrip('0')
    suffixes = [f"/profiles/{name}/profile.21" for name in {short, short.zfill(16)}] if short else []
    return ((parsed.hostname in ('127.0.0.1', 'localhost') and parsed.path in ['/s3/t1ps4.final.prod' + s for s in suffixes]) or
            (parsed.hostname == 's3.amazonaws.com' and parsed.path in ['/t1ps4.final.prod' + s for s in suffixes]) or
            (parsed.hostname == 't1ps4.final.prod.s3.amazonaws.com' and parsed.path in suffixes))


class ProfileBridge(socketserver.ThreadingTCPServer):
    allow_reuse_address = False
    daemon_threads = True

    def __init__(self, endpoint, account):
        self.endpoint, self.account = endpoint, account
        self.token = secrets.token_hex(32)
        self.lock = threading.Lock()
        self.revision, self.body = endpoint.profile_get()
        self.conflict = False
        self.unanswered = set()  # Saves sent with this revision that got no answer. The server may have one of them.
        super().__init__(('127.0.0.1', 0), ProfileHandler)
        self.thread = threading.Thread(target=self.serve_forever, daemon=True)
        self.thread.start()
        print(f"Profile loaded: {account['name']}, revision {self.revision}, {len(self.body)} bytes", flush=True)

    def save(self, data):
        """Store the profile on the server. Call with the lock held."""
        try:
            self._put(data)
        except RuntimeError as exc:
            if getattr(exc, 'status', None) != 409 or not self.unanswered: raise
            # Another client's save, or our own whose answer got lost on the way? Only the server knows.
            revision, body = self.endpoint.profile_get()
            if revision != self.revision + 1 or hashlib.sha256(body).digest() not in self.unanswered: raise
            print(f'Profile save {revision} had arrived without its answer. Saving goes on.', flush=True)
            self.revision = revision
            self.unanswered.clear()
            self._put(data)

    def _put(self, data):
        try:
            revision = self.endpoint.profile_put(self.revision, data)
        except Exception as exc:
            # A refusal is an answer. Silence, a broken answer or a server fault can come after the save was stored.
            if getattr(exc, 'status', 500) >= 500:
                self.unanswered.add(hashlib.sha256(data).digest())
                self.body = data    # If the game loads again, it gets its own newest progress and not an older one.
            raise
        self.revision, self.body = revision, data
        self.unanswered.clear()

    def environment(self):
        return {'GOW3_PROFILE_PORT': str(self.server_address[1]), 'GOW3_PROFILE_TOKEN': self.token}

    def close(self):
        self.shutdown(); self.server_close(); self.thread.join(timeout=2)


class ProfileHandler(socketserver.BaseRequestHandler):
    def handle(self):
        self.request.settimeout(15)
        status, response = 400, b''
        try:
            header = receive(self.request, 80)
            magic, method, url_size, body_size = struct.unpack('!4sIII', header[:16])
            if magic != b'FPR1' or not hmac.compare_digest(header[16:], self.server.token.encode()):
                status = 403
            elif method not in (0, 2, 4) or not 0 < url_size < 1024 or body_size > MAX_PROFILE:
                status = 400
            else:
                url = receive(self.request, url_size).decode('ascii')
                if not profile_url(url, self.server.account['game_account_id']):
                    status = 403
                else:
                    data = receive(self.request, body_size)
                    with self.server.lock:
                        if self.server.conflict:
                            status = 409
                        elif method == 4:
                            try:
                                self.server.save(data)
                                print(f'Profile saved: revision {self.server.revision}, {len(data)} bytes', flush=True)
                                status = 200
                            except RuntimeError as exc:
                                if getattr(exc, 'status', None) == 409: self.server.conflict = True
                                status = getattr(exc, 'status', 503)
                                print(f'Profile save failed: {exc}', flush=True)
                        else:
                            status, response = 200, self.server.body if method == 0 else b''
        except (OSError, EOFError, ValueError, RuntimeError, http.client.HTTPException) as exc:
            status = 503
            print(f'Profile transport failed ({type(exc).__name__})', flush=True)
        try: self.request.sendall(struct.pack('!4sII', b'FPR1', status, len(response)) + response)
        except OSError: pass
# Stragglers Online changes on 2026-11-16, 2026-12-20, 2026-12-25, 2027-01-01. See CHANGES.md.
