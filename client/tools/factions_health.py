"""Read-only client diagnostics, except for a bounded, expiring echo-only probe.

The launcher runs this in a time-limited subprocess. Credentials arrive over stdin,
never command-line arguments, persisted reports, or diagnostic output.
"""
from datetime import datetime
import http.client
import ipaddress
import json
import socket
import ssl
import sys
import time
from urllib.parse import urljoin, urlsplit
import xml.etree.ElementTree as ET

from factions_client import Endpoint, normalize_server_url

CHECKS = [('dns','DNS resolution'), ('connection','TCP / TLS connection'),
          ('server','Server health'), ('auth','Player sign-in / invitation'),
          ('udp','Outbound UDP / relay'), ('upnp','UPnP router status'), ('vpn','VPN connection')]
OPTIONAL_CHECKS = frozenset(('upnp', 'vpn'))
DNS_DETAIL = 'Resolved: {addresses}'
UDP_DETAIL = ('Encrypted UDP round trip passed, including full-size packets: '
              '{latency} ms to relay. Peer gameplay is not tested.')


def row(key, state, detail): return {'key':key, 'state':state, 'detail':detail}


def xml_document(body):
    if len(body)>65536 or b'<!DOCTYPE' in body.upper() or b'<!ENTITY' in body.upper():
        raise ValueError('Unsupported router description')
    return ET.fromstring(body)


def router_url(url, source):
    """Never follow an SSDP advertisement to another host, the Internet, or a redirect."""
    parsed=urlsplit(url)
    ip=ipaddress.IPv4Address(source)
    private=any(ip in ipaddress.IPv4Network(net) for net in ('10.0.0.0/8','172.16.0.0/12','192.168.0.0/16'))
    if (not private or parsed.scheme!='http' or parsed.hostname!=source or
            parsed.username or parsed.password or parsed.fragment):
        raise ValueError('Router URL is outside the responding private address')
    return parsed


def router_request(url, source, body=None, headers=None):
    parsed=router_url(url,source)
    connection=http.client.HTTPConnection(source,parsed.port or 80,timeout=1)
    try:
        path=(parsed.path or '/')+('?' + parsed.query if parsed.query else '')
        connection.request('POST' if body else 'GET',path,body,headers or {})
        response=connection.getresponse()
        if response.status!=200: raise ValueError('Router status unavailable')
        return xml_document(response.read(65537))
    finally: connection.close()


def upnp_check(discovery_seconds=1.5):
    query=('M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\n'
           'MAN: "ssdp:discover"\r\nMX: 1\r\n'
           'ST: urn:schemas-upnp-org:device:InternetGatewayDevice:1\r\n\r\n').encode()
    candidates={}
    try:
        with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as sock:
            sock.setsockopt(socket.IPPROTO_IP,socket.IP_MULTICAST_TTL,2)
            sock.bind(('',0));sock.sendto(query,('239.255.255.250',1900))
            deadline=time.monotonic()+discovery_seconds
            while time.monotonic()<deadline and len(candidates)<3:
                sock.settimeout(max(.01,deadline-time.monotonic()))
                try: packet,address=sock.recvfrom(8192)
                except socket.timeout:break
                lines=packet.decode('iso-8859-1').splitlines()
                if not lines or not lines[0].startswith('HTTP/1.1 200'):continue
                headers={k.strip().lower():v.strip() for line in lines[1:] if ':' in line for k,v in [line.split(':',1)]}
                location=headers.get('location','')
                try: router_url(location,address[0])
                except ValueError:continue
                candidates[location]=address[0]
    except OSError:
        return row('upnp','warn','Discovery unavailable on this network. UPnP is optional for relay play.')
    if not candidates:
        return row('upnp','warn','No UPnP gateway discovered. It may be disabled or discovery blocked; relay play does not require it.')
    for location,source in candidates.items():
        try:
            document=router_request(location,source)
            for service in document.findall('.//{*}service'):
                kind=service.findtext('{*}serviceType','')
                if kind not in ('urn:schemas-upnp-org:service:WANIPConnection:1',
                                'urn:schemas-upnp-org:service:WANIPConnection:2',
                                'urn:schemas-upnp-org:service:WANPPPConnection:1'):continue
                base=document.findtext('{*}URLBase',location) or location
                control=urljoin(base,service.findtext('{*}controlURL',''))
                envelope=(f'<s:Envelope xmlns:s="http://schemas.xmlsoap.org/soap/envelope/">'
                          f'<s:Body><u:GetStatusInfo xmlns:u="{kind}"/></s:Body></s:Envelope>').encode()
                status=router_request(control,source,envelope,{'Content-Type':'text/xml; charset="utf-8"',
                                      'SOAPAction':f'"{kind}#GetStatusInfo"'})
                state=status.findtext('.//{*}NewConnectionStatus','Unknown')
                if state=='Connected':
                    return row('upnp','pass','UPnP gateway responds and reports WAN connected. Port mapping is not tested or changed.')
                return row('upnp','warn','UPnP gateway found, but WAN-connected status is not confirmed. Port mapping is not tested.')
        except (OSError,ValueError,ET.ParseError,http.client.HTTPException):continue
    return row('upnp','warn','UPnP gateway advertised, but its WAN status could not be verified. Port mapping is not tested.')


def get_json(endpoint,path,authenticated=False):
    connection=endpoint.connection();connection.timeout=3
    try:
        connection.request('GET',path,headers=endpoint.headers() if authenticated else {})
        response=connection.getresponse();body=response.read(8193)
        if len(body)>8192:raise ValueError('Oversized response')
        result=json.loads(body)
        if not isinstance(result,dict):raise ValueError('Invalid server response')
        return response.status,result
    finally:connection.close()


def run_checks(server,invitation,include_upnp=True,identity=None,include_vpn=True):
    url=normalize_server_url(server)
    results={key:row(key,'skip','Not tested because a prerequisite failed.') for key,_ in CHECKS}
    report={'version':1,'server_url':'','checks':[], 'checked_at':None}
    relay_destination=None
    try:
        if not url:raise ValueError('Enter a server DNS name or URL.')
        endpoint=Endpoint(url,'x'*40)
        report['server_url']=url
        addresses=socket.getaddrinfo(endpoint.url.hostname,endpoint.url.port or (443 if endpoint.url.scheme=='https' else 80),socket.AF_UNSPEC,socket.SOCK_STREAM)
        unique=sorted({a[4][0] for a in addresses})
        if not unique:raise socket.gaierror()
        results['dns']=row('dns','pass',DNS_DETAIL.format(addresses=', '.join(unique[:3])))
        connection=endpoint.connection();connection.timeout=3
        try: connection.connect()
        finally: connection.close()
        results['connection']=row('connection','pass' if endpoint.url.scheme=='https' else 'warn',
            'TCP connected; TLS certificate verified.' if endpoint.url.scheme=='https' else 'TCP connected over unencrypted HTTP (private LAN only).')
        status,health=get_json(endpoint,'/healthz')
        if status!=200 or health.get('ok') is not True:
            results['server']=row('server','fail','The server reports unhealthy services.');return finish(report,results,include_upnp,include_vpn)
        results['server']=row('server','pass','Server reports healthy services.')
        if identity:
            from factions_client_settings import checked_credential
            checked_credential(identity,url)
        if not identity and len(invitation.strip())<32:
            results['auth']=row('auth','warn','Sign in with Discord to check authenticated services and UDP.')
        else:
            endpoint=Endpoint(url,'' if identity else invitation.strip())
            endpoint.identity=identity
            status,info=get_json(endpoint,'/v1/diagnostics',True)
            if status==401:
                results['auth']=row('auth','fail','Launcher sign-in was rejected. Sign in again.' if identity else 'Invitation key was rejected.')
            elif status==404:
                results['auth']=row('auth','warn','This server needs an update for authenticated diagnostics.')
            elif status==429:
                results['auth']=row('auth','pass','Player sign-in accepted.' if identity else 'Invitation accepted.')
                results['udp']=row('udp','warn','Diagnostic probes are busy. Try again in 15 seconds.')
            elif status!=200 or info.get('service')!='factions-gateway' or info.get('version')!=1 or info.get('ok') is not True:
                results['auth']=row('auth','fail','Authenticated diagnostics are unavailable or incompatible.')
            else:
                results['auth']=row('auth','pass','Player sign-in accepted. No matchmaking slot was created.' if identity else 'Invitation accepted. No account or matchmaking slot was created.')
                if info.get('mode')=='relay' and isinstance(info.get('relay'),dict):
                    client=None
                    try:
                        from factions_relay_client import RelayClient
                        client=RelayClient(info['relay'],'127.0.0.2','127.0.0.3')
                        relay_destination=client.sock.getpeername()[0]
                        client.start(timeout=4,probe_only=True,quiet=True)
                        results['udp']=row('udp','pass',UDP_DETAIL.format(latency=f'{client.rtt_ms:.2f}'))
                    except (OSError,ValueError,KeyError,RuntimeError,ImportError):
                        results['udp']=row('udp','fail','No successful full-size UDP round trip. Client network, server UDP port, DNS or relay may be blocking it.')
                    finally:
                        if client:client.close()
                else:
                    results['udp']=row('udp','warn','This server uses direct LAN mode. Internet outbound UDP has not been tested.')
    except socket.gaierror:
        results['dns']=row('dns','fail','DNS lookup failed. Check the name and your network connection.')
    except ssl.SSLCertVerificationError:
        results['connection']=row('connection','fail','TLS certificate could not be verified. Check hostname, server certificate and system clock.')
    except (OSError,ValueError,http.client.HTTPException):
        key=next((key for key in ('dns','connection','server','auth') if results[key]['state']=='skip'),'auth')
        results[key]=row(key,'fail',{'dns':'Enter a valid server DNS name or http(s) origin.',
            'connection':'Could not connect securely. Check hostname, port and server availability; Internet servers require HTTPS.',
            'server':'Health endpoint timed out or returned an invalid response.',
            'auth':'Authenticated diagnostics timed out or returned an invalid response.'}[key])
    return finish(report,results,include_upnp,include_vpn,relay_destination)


def finish(report,results,include_upnp,include_vpn=True,relay_destination=None):
    if include_upnp:results['upnp']=upnp_check()
    if include_vpn:
        try:
            from factions_vpn import vpn_check
            results['vpn']=vpn_check(relay_destination,timeout=2)
        except Exception:
            results['vpn']=row('vpn','skip','Could not determine VPN status. This optional check does not block play.')
    report['checks']=[results[key] for key,_ in CHECKS]
    report['checked_at']=datetime.now().astimezone().isoformat(timespec='seconds')
    return report


if __name__=='__main__':
    config=json.loads(sys.stdin.read(8193))
    print(json.dumps(run_checks(config.get('server_url',''),config.get('invite_key',''),identity=config.get('identity'))))
# Stragglers Online changes on 2026-11-16, 2026-11-18, 2026-12-20, 2026-12-21. See CHANGES.md.
