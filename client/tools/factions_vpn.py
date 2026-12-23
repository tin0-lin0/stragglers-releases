"""Local, optional VPN advisory. No traffic, elevation, inventory or uploaded data.

The native interface/route query runs in a bounded child process. Only fixed,
generic messages leave that process: driver descriptions and interface identifiers
are transient classification hints, never a diagnostic report or error payload.
"""
import ctypes
from dataclasses import dataclass
import ipaddress
import json
import os
from pathlib import Path
import re
import subprocess
import sys

IS_WINDOWS = os.name == 'nt'
_U8, _U16, _U32, _U64 = ctypes.c_uint8, ctypes.c_uint16, ctypes.c_uint32, ctypes.c_uint64


def _row(state, detail):
    return dict(key='vpn', state=state, detail=detail)


OUTCOMES = {
    'none': _row('pass', 'No recognized active VPN detected. Some VPN configurations cannot be detected.'),
    'other_route': _row('pass', 'A VPN adapter appears active, but the relay route does not appear to use it. Per-app routing may differ.'),
    'relay': _row('warn', 'The relay route appears to use a VPN. This may add latency or instability and affect other players, especially if you host. If appropriate, try without it and recheck. You can still play.'),
    'active': _row('warn', 'A VPN adapter appears active; the relay route could not be verified. This does not prove game traffic uses the VPN. You can still play.'),
    'unknown': _row('skip', 'VPN status could not be determined. This optional check does not block play.'),
    'unsupported': _row('skip', 'Local VPN detection is available on Windows only. This optional check does not block play.'),
}

# Hints apply only to operationally-up interfaces, never to installed applications.
# Do not match arbitrary "virtual", "tunnel", Ethernet, Hyper-V, WSL or Docker names.
_VPN_DESCRIPTION = re.compile(
    r'wireguard|wintun|openvpn|tap-windows|tailscale|nordlynx|nordvpn|'
    r'proton\s?vpn|mullvad|expressvpn|surfshark|fortinet|forticlient|'
    r'anyconnect|cisco secure client|globalprotect|pulse secure|ivanti|'
    r'check point.*vpn|\bvpn\b|wan miniport \((?:ikev2|sstp|l2tp|pptp)\)',
    re.IGNORECASE,
)


@dataclass(frozen=True)
class Adapter:
    luid: int
    operational_status: int
    description: str
    interface_type: int


def classify(adapters, route_luid=None, destination_requested=False):
    """Return only a generic advisory; operational Up is not a proven handshake."""
    active = [a for a in adapters if a.operational_status == 1]
    candidates = [a for a in active if _VPN_DESCRIPTION.search(a.description)]
    selected = next((a for a in active if a.luid == route_luid), None)
    if selected and any(a.luid == selected.luid for a in candidates):
        return dict(OUTCOMES['relay'])
    if candidates:
        return dict(OUTCOMES['other_route'] if selected else OUTCOMES['active'])
    # PPP can be dial-up, and an IP tunnel can be an IPv6 transition mechanism.
    # Neither is proof of a VPN. An unrecognized selected tunnel stays inconclusive.
    if (selected and selected.interface_type in (23, 131)) or (destination_requested and not selected):
        return dict(OUTCOMES['unknown'])
    return dict(OUTCOMES['none'])


class _AdapterAddresses(ctypes.Structure):
    # IP_ADAPTER_ADDRESSES_LH prefix through Luid. Length guards this partial view.
    _fields_ = [('Length', _U32), ('IfIndex', _U32), ('Next', ctypes.c_void_p),
                ('AdapterName', ctypes.c_void_p), ('FirstUnicastAddress', ctypes.c_void_p),
                ('FirstAnycastAddress', ctypes.c_void_p), ('FirstMulticastAddress', ctypes.c_void_p),
                ('FirstDnsServerAddress', ctypes.c_void_p), ('DnsSuffix', ctypes.c_void_p),
                ('Description', ctypes.c_void_p), ('FriendlyName', ctypes.c_void_p),
                ('PhysicalAddress', _U8 * 8), ('PhysicalAddressLength', _U32), ('Flags', _U32),
                ('Mtu', _U32), ('IfType', _U32), ('OperStatus', _U32), ('Ipv6IfIndex', _U32),
                ('ZoneIndices', _U32 * 16), ('FirstPrefix', ctypes.c_void_p),
                ('TransmitLinkSpeed', _U64), ('ReceiveLinkSpeed', _U64),
                ('FirstWinsServerAddress', ctypes.c_void_p), ('FirstGatewayAddress', ctypes.c_void_p),
                ('Ipv4Metric', _U32), ('Ipv6Metric', _U32), ('Luid', _U64)]


class _Sockaddr4(ctypes.Structure):
    _fields_ = [('family', _U16), ('port', _U16), ('address', _U8 * 4), ('zero', _U8 * 8)]


class _Sockaddr6(ctypes.Structure):
    _fields_ = [('family', _U16), ('port', _U16), ('flowinfo', _U32), ('address', _U8 * 16), ('scope', _U32)]


class _SockaddrInet(ctypes.Union):
    _fields_ = [('ipv4', _Sockaddr4), ('ipv6', _Sockaddr6), ('family', _U16)]


class _AddressPrefix(ctypes.Structure):
    _fields_ = [('Prefix', _SockaddrInet), ('PrefixLength', _U8)]


class _Route(ctypes.Structure):
    _fields_ = [('InterfaceLuid', _U64), ('InterfaceIndex', _U32), ('DestinationPrefix', _AddressPrefix),
                ('NextHop', _SockaddrInet), ('SitePrefixLength', _U8), ('ValidLifetime', _U32),
                ('PreferredLifetime', _U32), ('Metric', _U32), ('Protocol', _U32), ('Loopback', _U8),
                ('AutoconfigureAddress', _U8), ('Publish', _U8), ('Immortal', _U8), ('Age', _U32), ('Origin', _U32)]


def _destination(value):
    if value is None:
        return None
    if not isinstance(value, str) or len(value) > 80:
        raise ValueError('Invalid destination')
    address = ipaddress.ip_address(value)
    result = _SockaddrInet()
    if address.version == 4:
        result.ipv4.family = 2  # Windows AF_INET
        result.ipv4.address[:] = address.packed
    else:
        result.ipv6.family = 23  # Windows AF_INET6, not the Unix value
        result.ipv6.address[:] = address.packed
        scope = address.scope_id
        if scope is not None:
            if not scope.isdecimal() or not 0 <= int(scope) <= 0xffffffff:
                raise ValueError('Invalid IPv6 scope')
            result.ipv6.scope = int(scope)
    return result


def _native_probe(destination=None):
    if not IS_WINDOWS:
        return dict(OUTCOMES['unsupported'])
    # This client ships Windows x64. Refuse an unexpected ABI rather than risk a
    # native write with an incorrectly sized structure.
    if (ctypes.sizeof(ctypes.c_void_p) != 8 or ctypes.sizeof(_AdapterAddresses) != 232
            or _AdapterAddresses.Luid.offset != 224 or ctypes.sizeof(_SockaddrInet) != 28
            or ctypes.sizeof(_Route) != 104 or _Route.NextHop.offset != 44):
        return dict(OUTCOMES['unknown'])
    target = _destination(destination)
    library = ctypes.WinDLL('iphlpapi.dll')
    enumerate_adapters = library.GetAdaptersAddresses
    enumerate_adapters.argtypes = [_U32, _U32, ctypes.c_void_p, ctypes.c_void_p, ctypes.POINTER(_U32)]
    enumerate_adapters.restype = _U32
    size = _U32(15 * 1024)
    for _ in range(3):
        if not 0 < size.value <= 1024 * 1024:
            return dict(OUTCOMES['unknown'])
        buffer = ctypes.create_string_buffer(size.value)
        # Skip address lists, DNS servers and user-editable friendly names.
        status = enumerate_adapters(0, 1 | 2 | 4 | 8 | 32, None, buffer, ctypes.byref(size))
        if status != 111:  # ERROR_BUFFER_OVERFLOW; bounded retries for adapter churn
            break
    if status != 0:
        return dict(OUTCOMES['unknown'])
    adapters = []
    pointer = ctypes.addressof(buffer)
    visited = set()
    while pointer:
        if pointer in visited or len(visited) >= 1024:
            return dict(OUTCOMES['unknown'])
        visited.add(pointer)
        entry = ctypes.cast(pointer, ctypes.POINTER(_AdapterAddresses)).contents
        if entry.Length < ctypes.sizeof(_AdapterAddresses):
            return dict(OUTCOMES['unknown'])
        if entry.OperStatus == 1:
            description = ctypes.wstring_at(entry.Description) if entry.Description else ''
            adapters.append(Adapter(entry.Luid, entry.OperStatus, description, entry.IfType))
        pointer = entry.Next
    route_luid = None
    if target is not None:
        best_route = library.GetBestRoute2
        best_route.argtypes = [ctypes.POINTER(_U64), _U32, ctypes.POINTER(_SockaddrInet),
                              ctypes.POINTER(_SockaddrInet), _U32, ctypes.POINTER(_Route),
                              ctypes.POINTER(_SockaddrInet)]
        best_route.restype = _U32
        route, source = _Route(), _SockaddrInet()
        if best_route(None, 0, None, ctypes.byref(target), 0, ctypes.byref(route), ctypes.byref(source)) == 0:
            route_luid = route.InterfaceLuid
    return classify(adapters, route_luid, target is not None)


def vpn_check(destination=None, timeout=2.0):
    """Bound native calls; destination must be the relay's selected literal IP.

    No hostname lookup or packet is sent. Missing relay information still permits
    the local active-adapter check. All failures are optional and non-blocking.
    """
    if not IS_WINDOWS:
        return dict(OUTCOMES['unsupported'])
    try:
        _destination(destination)
        executable = Path(sys.executable)
        if executable.name.lower() == 'pythonw.exe':
            executable = executable.with_name('python.exe')
        result = subprocess.run([str(executable), '-B', '-E', '-s', str(Path(__file__).resolve()), '--probe'],
                                input=json.dumps({'destination': destination}), text=True,
                                stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                                timeout=max(.1, min(float(timeout), 2.0)),
                                creationflags=subprocess.CREATE_NO_WINDOW)
        if result.returncode or len(result.stdout) > 2048:
            return dict(OUTCOMES['unknown'])
        row = json.loads(result.stdout)
        # The child may output only these literal generic messages, even on error.
        if row not in OUTCOMES.values():
            return dict(OUTCOMES['unknown'])
        return row
    except (OSError, ValueError, TypeError, subprocess.SubprocessError):
        return dict(OUTCOMES['unknown'])


def main():
    result = OUTCOMES['unknown']
    try:
        request = json.loads(sys.stdin.read(513))
        if isinstance(request, dict) and set(request) <= {'destination'}:
            result = _native_probe(request.get('destination'))
    except Exception:
        pass  # Never serialize native exceptions, adapter metadata or input.
    print(json.dumps(result))


if __name__ == '__main__':
    main()
# Stragglers Online changes on 2026-11-18. See CHANGES.md.
