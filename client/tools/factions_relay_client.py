"""Client transport for the legacy and dynamic relay protocols.

Exercise both ends together when changing either protocol.
"""
import hmac
import ipaddress
import re
import secrets
import select
import socket
import struct
import threading
import time

from cryptography.exceptions import InvalidTag
from cryptography.hazmat.primitives.ciphers.aead import AESGCM
from factions_telemetry import Traffic

HEADER = struct.Struct('!4s16sQBB')
FRAGMENT = struct.Struct('!QHH')
MAGIC = b'FRL1'
ROUTE_SIZE = 16
MAX_PEERS = 32
HELLO, CHALLENGE, CONFIRM, READY, DATA, PING, PONG = range(1, 8)
CHUNK = 1100
MAX_PACKET = HEADER.size + ROUTE_SIZE + FRAGMENT.size + CHUNK + 16
MAX_DATAGRAM = 65507
CHANNELS = (3658, 49000)


class Codec:
    """Fresh independent direction keys per allocation; monotonically unique nonces."""
    def __init__(self, allocation, send_key, receive_key, version=1):
        if version not in (1, 2): raise ValueError('Unsupported relay protocol')
        self.magic = b'FRL2' if version == 2 else MAGIC
        self.allocation = bytes.fromhex(allocation)
        if len(self.allocation) != 16: raise ValueError('Invalid relay allocation')
        self.send_cipher = AESGCM(bytes.fromhex(send_key))
        self.receive_cipher = AESGCM(bytes.fromhex(receive_key))
        self.sequence = 0
        self.highest, self.bitmap = -1, 0
        self.lock = threading.Lock()
        self.traffic = Traffic()

    def encode(self, kind, channel=0, body=b''):
        with self.lock:
            sequence = self.sequence
            self.sequence += 1
        header = HEADER.pack(self.magic, self.allocation, sequence, kind, channel)
        return header + self.send_cipher.encrypt(sequence.to_bytes(12, 'big'), body, header)

    def decode(self, packet):
        if not HEADER.size + 16 <= len(packet) <= MAX_PACKET: raise ValueError('Packet size')
        magic, allocation, sequence, kind, channel = HEADER.unpack_from(packet)
        if magic != self.magic or allocation != self.allocation: raise ValueError('Allocation')
        if sequence <= self.highest:
            delta = self.highest - sequence
            if delta >= 1024 or self.bitmap & (1 << delta): raise ValueError('Replay')
        body = self.receive_cipher.decrypt(sequence.to_bytes(12, 'big'), packet[HEADER.size:], packet[:HEADER.size])
        # Only authenticated packets can advance the replay window.
        if sequence > self.highest:
            self.bitmap = ((self.bitmap << min(sequence-self.highest, 1024)) | 1) & ((1 << 1024)-1)
            self.highest = sequence
        else:
            self.bitmap |= 1 << (self.highest-sequence)
        self.traffic.packet('rx', len(packet), kind, sequence)
        return kind, channel, body


class Assembly:
    def __init__(self, timing=None):
        self.messages = {}
        self.timing = timing
        self.last_arrival = None

    def invalid(self):
        if self.timing is not None:
            self.timing.invalid_fragments += 1

    def receive(self, channel, body):
        if len(body) < FRAGMENT.size: return self.invalid()
        message, index, count = FRAGMENT.unpack_from(body)
        data = body[FRAGMENT.size:]
        if not 1 <= count <= 60 or index >= count or len(data) > CHUNK: return self.invalid()
        if index < count-1 and len(data) != CHUNK: return self.invalid()
        if index == count-1 and (count-1)*CHUNK+len(data) > MAX_DATAGRAM: return self.invalid()
        now = time.monotonic()
        previous_size = len(self.messages)
        self.messages = {k:v for k,v in self.messages.items() if now-v[0] < 2}
        if self.timing is not None:
            arrival = time.perf_counter_ns()
            if self.last_arrival is not None:
                self.timing.peer_arrival_gap_max_ns = max(self.timing.peer_arrival_gap_max_ns, arrival-self.last_arrival)
            self.last_arrival = arrival
            self.timing.expired += previous_size-len(self.messages)
            self.timing.partial_peak = max(self.timing.partial_peak, len(self.messages))
        key = (channel, message)
        if key not in self.messages:
            if count == 1: return data
            if len(self.messages) >= 16:
                if self.timing is not None: self.timing.capacity_drops += 1
                return None
            self.messages[key] = (now, count, {})
            if self.timing is not None:
                self.timing.partial_peak = max(self.timing.partial_peak, len(self.messages))
        _, expected, parts = self.messages[key]
        if expected != count:
            if self.timing is not None: self.timing.count_conflicts += 1
            return None
        parts.setdefault(index, data)
        if len(parts) != count: return None
        del self.messages[key]
        result = b''.join(parts[i] for i in range(count))
        return result if len(result) <= MAX_DATAGRAM else None


class RelayClient:
    """Outbound encrypted UDP plus a loopback stand-in for the remote game."""
    def __init__(self, manifest, self_ip, peer_ip=None, peers=None, trace=None):
        if manifest.get('version') not in (1, 2): raise ValueError('Unsupported relay protocol')
        self.version = manifest['version']
        self.codec = Codec(manifest['allocation'], manifest['send_key'], manifest['receive_key'], self.version)
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1024*1024)
        try:
            address = socket.getaddrinfo(manifest['host'], int(manifest['port']), socket.AF_INET, socket.SOCK_DGRAM)[0][4]
            self.sock.connect(address)
        except BaseException: self.sock.close(); raise
        self.self_ip, self.peer_ip = self_ip, peer_ip
        self.locals = []
        self.peers = {}
        self.local_routes = {}
        self.peer_lock = threading.RLock()
        self.peer_assemblies = {}
        self.started = False
        self.initial_peers = peers or []
        self.stop = threading.Event()
        self.ready = threading.Event()
        self.last_pong = 0
        self.rtt_ms = None
        self.timing = None
        if trace is not None:
            from factions_perf_trace import RelayTiming
            self.timing = RelayTiming(trace)
        self.assembly = Assembly(self.timing)
        self.message = 0
        self.thread = None
        self.cookie = None

    def send(self, kind, channel=0, body=b''):
        try:
            packet = self.codec.encode(kind, channel, body)
            self.sock.send(packet)
            self.codec.traffic.packet('tx', len(packet), kind)
        except OSError: self.codec.traffic.error('send_errors')

    def send_ping(self):
        # The relay echoes this timestamp verbatim. The bundled Windows Python
        # uses 15.625 ms ticks for monotonic(), too coarse for round trips.
        size = FRAGMENT.size + CHUNK + (ROUTE_SIZE if self.version == 2 else 0)
        nonce = secrets.token_bytes(8)
        self.send(PING, body=(struct.pack('!d', time.perf_counter()) + nonce).ljust(size, b'\0'))

    def telemetry(self):
        age = time.monotonic()-self.last_pong if self.last_pong else None
        status = ('stopped' if self.stop.is_set() else 'connecting' if not self.ready.is_set()
                  else 'healthy' if age is not None and age <= 6 else 'degraded')
        return dict(self.codec.traffic.snapshot(), mode='relay', status=status,
                    rtt_ms=self.rtt_ms, pong_age_seconds=age)

    def start(self, timeout=10, probe_only=False, quiet=False):
        try:
            for port in (() if probe_only or self.version == 2 else CHANNELS):
                local = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
                self.locals.append(local)
                local.bind((self.peer_ip, port))
                # An unopened local game port must not poison later UDP receives on Windows.
                if hasattr(socket, 'SIO_UDP_CONNRESET'): local.ioctl(socket.SIO_UDP_CONNRESET, False)
            self.started = True
            if self.version == 2 and not probe_only: self.update_peers(self.initial_peers)
            self.thread = threading.Thread(target=self.run, daemon=True)
            self.thread.start()
            if not self.ready.wait(timeout):
                raise RuntimeError('UDP relay unreachable. This network may block UDP, or the server UDP port is not exposed.')
            if not quiet: print(f'Encrypted UDP relay connected ({self.rtt_ms:.2f} ms round trip)', flush=True)
        except BaseException:
            self.close(); raise

    def run(self):
        next_probe = 0
        while not self.stop.is_set():
            now = time.monotonic()
            if self.timing is not None:
                try:
                    self.timing.tick(self)
                except Exception:
                    # A failed diagnostic sample must never stop packet forwarding.
                    with self.peer_lock:
                        self.timing = self.assembly.timing = None
                        for assembly in self.peer_assemblies.values(): assembly.timing = None
            if now >= next_probe:
                if not self.ready.is_set() or now-self.last_pong > 12:
                    self.send(HELLO, body=secrets.token_bytes(32))
                else:
                    self.send_ping()
                next_probe = now+(3 if self.ready.is_set() else .5)
            with self.peer_lock: sockets = [self.sock]+list(self.locals)
            try: readable, _, _ = select.select(sockets, [], [], .1)
            except (OSError, ValueError):
                if self.stop.is_set(): break
                continue
            for current in readable:
                try:
                    if current is self.sock:
                        packet = self.sock.recv(MAX_PACKET+1)
                        try: kind, channel, body = self.codec.decode(packet)
                        except (ValueError, InvalidTag):
                            self.codec.traffic.error('rejected_packets')
                            continue
                        if kind == CHALLENGE and len(body) == 32:
                            self.cookie = body
                            self.send(CONFIRM, body=body)
                        elif kind == READY and self.cookie and hmac.compare_digest(body, self.cookie):
                            # Check the actual maximum wire size before launching,
                            # not just a tiny hello that could hide an MTU black hole.
                            self.send_ping()
                        elif kind == PONG and self.cookie and len(body) == FRAGMENT.size+CHUNK+(ROUTE_SIZE if self.version == 2 else 0):
                            self.rtt_ms = (time.perf_counter() - struct.unpack_from('!d', body)[0]) * 1000
                            self.last_pong = time.monotonic()
                            self.ready.set()
                        elif kind == DATA and channel in (0, 1) and self.ready.is_set() and self.locals:
                            if self.version == 2:
                                self.receive_peer(channel, body)
                            else:
                                data = self.assembly.receive(channel, body)
                                if data is not None: self.locals[channel].sendto(data, (self.self_ip, CHANNELS[channel]))
                    else:
                        data, address = current.recvfrom(MAX_DATAGRAM+1)
                        with self.peer_lock:
                            route = self.local_routes.get(current) if self.version == 2 else None
                            if self.version == 2 and route is None: continue
                            channel = route[1] if route else self.locals.index(current)
                            if address != (self.self_ip, CHANNELS[channel]) or len(data) > MAX_DATAGRAM: continue
                            destination = bytes.fromhex(route[0]) if route else b''
                            self.message += 1
                            count = max(1, (len(data)+CHUNK-1)//CHUNK)
                            for index in range(count):
                                self.send(DATA, channel, destination+FRAGMENT.pack(self.message,index,count)+data[index*CHUNK:(index+1)*CHUNK])
                except (OSError, ValueError, InvalidTag): continue

    def update_peers(self, peers):
        """Replace only the loopback roster; the authenticated relay session stays live."""
        if self.version != 2: raise ValueError('Dynamic roster requires relay protocol 2')
        if not isinstance(peers, list) or len(peers) > MAX_PEERS-1: raise ValueError('Invalid peer roster')
        checked = {}
        addresses, names = set(), set()
        for peer in peers:
            if not isinstance(peer, dict): raise ValueError('Invalid peer')
            allocation, address, name = peer.get('allocation'), peer.get('address'), peer.get('name')
            if not isinstance(allocation, str) or not re.fullmatch('[a-f0-9]{32}', allocation): raise ValueError('Invalid peer allocation')
            if not isinstance(name, str) or not re.fullmatch('[A-Za-z0-9_-]{1,16}', name): raise ValueError('Invalid peer name')
            ip = ipaddress.IPv4Address(address)
            if ip.packed[:3] != bytes((127, 0, 0)) or not 2 <= ip.packed[3] <= 254 or str(ip) == self.self_ip:
                raise ValueError('Peer must be a distinct loopback address')
            if allocation == self.codec.allocation.hex() or allocation in checked or address in addresses or name.lower() in names:
                raise ValueError('Duplicate peer identity')
            addresses.add(address); names.add(name.lower())
            checked[allocation] = dict(peer)
        with self.peer_lock:
            old_sockets = {(self.peers[a]['address'], channel): sock for sock,(a,channel) in self.local_routes.items()}
            new_routes, created = {}, []
            try:
                for allocation, peer in checked.items():
                    for channel, port in enumerate(CHANNELS):
                        local = old_sockets.get((peer['address'], channel))
                        if local is None:
                            local = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
                            created.append(local)
                            if hasattr(socket, 'SO_EXCLUSIVEADDRUSE'): local.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
                            local.bind((peer['address'], port))
                            if hasattr(socket, 'SIO_UDP_CONNRESET'): local.ioctl(socket.SIO_UDP_CONNRESET, False)
                        new_routes[local] = (allocation, channel)
            except BaseException:
                for local in created: local.close()
                raise
            for local in self.locals:
                if local not in new_routes: local.close()
            self.local_routes, self.locals, self.peers = new_routes, list(new_routes), checked
            self.peer_assemblies = {a:self.peer_assemblies.get(a) or Assembly(self.timing) for a in checked}

    def receive_peer(self, channel, body):
        if len(body) < ROUTE_SIZE+FRAGMENT.size: return
        allocation = body[:ROUTE_SIZE].hex()
        with self.peer_lock:
            if allocation not in self.peers: return
            data = self.peer_assemblies[allocation].receive(channel, body[ROUTE_SIZE:])
            if data is None: return
            local = next((sock for sock, route in self.local_routes.items() if route == (allocation, channel)), None)
            if local: local.sendto(data, (self.self_ip, CHANNELS[channel]))

    def close(self):
        self.stop.set()
        if self.thread: self.thread.join(2)
        self.sock.close()
        for local in self.locals: local.close()
# Stragglers Online changes on 2026-12-20. See CHANGES.md.
