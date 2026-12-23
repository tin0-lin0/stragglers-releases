"""Client-side TCP forwarding for game service tunnels."""
import ipaddress
import select
import socket
import threading


_LAN_NETWORKS = tuple(ipaddress.IPv4Network(net) for net in
                      ("10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16", "127.0.0.0/8"))


def lan_address(address):
    ip = ipaddress.IPv4Address(address)
    return any(ip in network for network in _LAN_NETWORKS)


def bridge(a, b, stop=None):
    """Forward both directions until stopped, preserving TLS buffering and half-closes."""
    def copy(source, target):
        try:
            while not stop or not stop.is_set():
                if not (getattr(source, "pending", lambda: 0)() or select.select([source], [], [], .5)[0]):
                    continue
                data = source.recv(32768)
                if not data:
                    break
                target.sendall(data)
        except (OSError, ValueError):
            # A socket may close while the other thread is still polling it.
            pass
        finally:
            try:
                target.shutdown(socket.SHUT_WR)
            except OSError:
                pass

    thread = threading.Thread(target=copy, args=(a, b), daemon=True)
    thread.start()
    copy(b, a)
    thread.join(timeout=3)
# Stragglers Online changes on 2026-12-20. See CHANGES.md.
