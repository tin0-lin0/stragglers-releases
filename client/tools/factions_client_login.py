"""Bounded browser-approved launcher pairing; no OAuth secret or browser callback server."""
import http.client
import json
import secrets
import time
from urllib.parse import urlencode, urlsplit

from factions_client_settings import canonical_origin, checked_credential


class LoginError(RuntimeError):
    pass


def json_request(origin, path, data=None):
    origin = canonical_origin(origin)
    parsed = urlsplit(origin)
    if parsed.scheme != 'https': raise LoginError('Discord launcher sign-in requires an HTTPS server.')
    connection = http.client.HTTPSConnection(parsed.hostname, parsed.port, timeout=10)
    try:
        connection.request('GET' if data is None else 'POST', path,
                           None if data is None else json.dumps(data), {'Content-Type': 'application/json'})
        response = connection.getresponse()
        body = response.read(16385)
        if len(body) > 16384: raise LoginError('Sign-in service returned an oversized response.')
        result = json.loads(body)
        if not isinstance(result, dict): raise LoginError('Sign-in service returned an invalid response.')
        return response.status, result
    except (OSError, ValueError, http.client.HTTPException):
        raise LoginError('Could not reach the sign-in service securely. Check the server address and try again.') from None
    finally:
        connection.close()


def discover(server, request=json_request):
    server = canonical_origin(server)
    status, info = request(server, '/v1/auth-info')
    if status != 200 or info.get('auth_type') != 'discord-device':
        raise LoginError('This server does not support Discord launcher sign-in yet.')
    website = canonical_origin(info.get('website_url', ''))
    if not website.startswith('https://'): raise LoginError('Website sign-in must use HTTPS.')
    status, metadata = request(website, '/api/launcher/info')
    if status != 200 or metadata.get('version') != 1 or canonical_origin(metadata.get('server_url', '')) != server:
        raise LoginError('The website does not identify this multiplayer server.')
    for key, expected in [('start_endpoint', '/api/launcher/start'), ('poll_endpoint', '/api/launcher/poll'), ('revoke_endpoint', '/api/launcher/revoke')]:
        if metadata.get(key) not in (expected, website + expected):
            raise LoginError('The website uses an unsupported sign-in protocol.')
    return website


def sign_in(server, cancelled, show_code, open_browser, request=json_request):
    website = discover(server, request)
    secret = secrets.token_hex(32)
    status, pair = request(website, '/api/launcher/start', {'device_secret': secret, 'device_name': 'Stragglers Windows launcher'})
    if status != 200: raise LoginError('Could not begin sign-in. Please try again shortly.')
    import re
    if (not re.fullmatch(r'[a-f0-9]{32}', str(pair.get('device_code', ''))) or
            not re.fullmatch(r'[A-Z0-9]{5}-[A-Z0-9]{5}', str(pair.get('user_code', ''))) or
            pair.get('verification_uri') != website + '/launcher/authorize'):
        raise LoginError('The sign-in service returned an invalid pairing request.')
    interval = pair.get('interval', 3)
    duration = pair.get('expires_in', 600)
    if type(interval) is not int or not 3 <= interval <= 30 or type(duration) is not int or not 1 <= duration <= 600:
        raise LoginError('The sign-in service returned an invalid expiry.')
    url = website + '/launcher/authorize?' + urlencode({'code': pair['user_code']})
    if cancelled.is_set(): raise LoginError('Sign-in cancelled.')
    show_code(pair['user_code'], website)
    open_browser(url)
    deadline = time.monotonic() + duration
    while time.monotonic() < deadline:
        if cancelled.wait(min(interval, max(0, deadline - time.monotonic()))): raise LoginError('Sign-in cancelled.')
        status, reply = request(website, '/api/launcher/poll', {'device_code': pair['device_code'], 'device_secret': secret})
        if status == 429: continue
        if status == 403: raise LoginError('Sign-in was declined in the browser.')
        if status == 410: raise LoginError('Sign-in expired. Click Sign in with Discord to start again.')
        if status == 409: raise LoginError('Too many launcher sign-ins. Revoke an old device on the website’s Launcher access page, then try again.')
        if status != 200: raise LoginError('Sign-in could not be verified. Start again.')
        if reply.get('status') == 'pending': continue
        if reply.get('status') != 'approved': raise LoginError('Unexpected sign-in response.')
        credential = checked_credential(reply.get('credential'), server)
        if cancelled.is_set():
            request(website, '/api/launcher/revoke', {'player_id': credential['player_id'], 'secret': credential['secret']})
            raise LoginError('Sign-in cancelled.')
        return credential
    raise LoginError('Sign-in expired. Click Sign in with Discord to start again.')


def revoke(server, credential, request=json_request):
    website = discover(server, request)
    status, _ = request(website, '/api/launcher/revoke', {'player_id': credential['player_id'], 'secret': credential['secret']})
    if status not in (200, 401):
        raise LoginError('Server sign-out failed. Try again when the server is reachable.')
# Stragglers Online changes on 2026-11-16. See CHANGES.md.
