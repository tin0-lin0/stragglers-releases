"""Client-side TCP forwarding for game service tunnels."""
import ipaddress
import select
import socket
import threading
import time


SERVICES = ("ticket_server", "location_server", "voice_server", "session_manager")


class TunnelReports:
    """One budget per service per helper run. Output goes to the existing client.log."""
    LIMIT = 8

    def __init__(self):
        self.remaining = dict.fromkeys(SERVICES, self.LIMIT)
        self.lock = threading.Lock()

    def record(self, service, side, operation, error, started, last, observed):
        with self.lock:
            if not self.remaining.get(service):
                return
            self.remaining[service] -= 1

        def age(t):
            return '-' if t is None else str(max(0, int((observed - t) * 1000)))

        # Never format exceptions: messages can contain addresses, paths or credentials.
        reason = 'eof' if error is None else type(error).__name__[:32]
        codes = ''
        for key in ('errno', 'winerror', 'status'):
            value = getattr(error, key, None)
            if type(value) is int and -(2**31) <= value < 2**32:
                codes += f' {key}={value}'
        try:
            print(f'Tunnel end: service={service} first={side} op={operation} reason={reason}{codes}'
                  f' age_ms={age(started)} last_game_read_ms_ago={age(last[0])}'
                  f' last_server_read_ms_ago={age(last[1])}', flush=True)
        except (OSError, ValueError):
            pass  # A closed log pipe must not interfere with socket cleanup.


_LAN_NETWORKS = tuple(ipaddress.IPv4Network(net) for net in
                      ("10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16", "127.0.0.0/8"))


def lan_address(address):
    ip = ipaddress.IPv4Address(address)
    return any(ip in network for network in _LAN_NETWORKS)


def bridge(a, b, stop=None, *, service=None, reports=None):
    """Forward both directions until stopped, preserving TLS buffering and half-closes."""
    started = time.monotonic()
    # Each pump owns one timestamp. No payloads, histories, locks or log I/O on forwarding.
    last = [None, None]
    end_lock = threading.Lock()
    ended = False

    def copy(source, target, direction):
        nonlocal ended
        operation = 'poll'
        error = None
        eof = False
        try:
            while not stop or not stop.is_set():
                operation = 'poll'
                if not (getattr(source, "pending", lambda: 0)() or select.select([source], [], [], .5)[0]):
                    continue
                operation = 'recv'
                data = source.recv(32768)
                if not data:
                    eof = True
                    break
                # The peer may reply and close before sendall returns. Timestamp the
                # completed read so a failed write does not imply successful delivery.
                last[direction] = time.monotonic()
                operation = 'send'
                target.sendall(data)
        except (OSError, ValueError) as exc:
            error = exc
        finally:
            # Claim the first observation before half-close wakes the opposite pump.
            # An EOF on the persistent session can explain a lost lobby. Short-lived
            # services routinely use EOF for successful requests.
            with end_lock:
                first = not ended
                ended = True
                observed = time.monotonic()
                snapshot = tuple(last)
            try:
                target.shutdown(socket.SHUT_WR)
            except OSError:
                pass
            if (first and reports is not None and not (stop and stop.is_set())
                    and (error is not None or (eof and service == 'session_manager'))):
                endpoint = 1 - direction if operation == 'send' else direction
                reports.record(service, ('game', 'server')[endpoint], operation, error,
                               started, snapshot, observed)

    thread = threading.Thread(target=copy, args=(a, b, 0), daemon=True)
    thread.start()
    copy(b, a, 1)
    thread.join(timeout=3)
# Stragglers Online changes on 2026-12-20, 2026-12-23. See CHANGES.md.
