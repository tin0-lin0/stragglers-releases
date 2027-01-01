"""Portable Stragglers distribution boundary. Keep the server source tree private."""
import ast
import re
from pathlib import PurePosixPath

# All application files are opt-in. Only runtime dependencies from the reviewed,
# hash-pinned base archive are inherited as trees.
TOOLS = """
factions_bridge factions_client factions_client_log factions_client_login
factions_client_profile factions_client_settings carry_over factions_community_presence
factions_dlc factions_health factions_instance factions_party factions_perf_trace factions_presence
factions_profile_bridge factions_relay_client factions_storage factions_support
factions_telemetry factions_trophies factions_trophy_sync factions_voice factions_vpn stragglers_paths pkg_install pkg_setup probe_tlou run_game tlou_factions_content
tlou_factions_downloads tlou_factions_run tlou_net_config upscaler_choice
""".split()
LAUNCHER = """
factions_health_panel.py factions_launcher.pyw factions_overlay.py factions_party_panel.py factions_presence_panel.py
factions_support_panel.py factions_telemetry_panel.py factions_trophy_panel.py factions_voice_panel.py factions_welcome.py pkg_installer.py stragglers_ui.py stragglers_i18n.py
locales/multiplayer.json locales/panels.json locales/diagnostics.json locales/updates.json locales/signin.json locales/trophies.json locales/voice.json locales/welcome.json locales/carryover.json locales/party.json carry_over_window.py
tlou_launcher.pyw RELEASE-NOTES.txt branding/stragglers-64.png branding/trophies.png branding/stragglers.ico
""".split()
SOURCES = {f'tools/{name}.py': f'tools/{name}.py' for name in TOOLS}
SOURCES.update({f'launcher/{name}': f'launcher/{name}' for name in LAUNCHER})
SOURCES.update({
    'recomplauncher.json': 'launcher/recomplauncher.json',
    'release.json': 'server/client-release.json',
    'README.txt': 'launcher/README-community.txt',
    'tools/factions_dlc_catalog.json': 'tools/factions_dlc_catalog.json',
    'Allow Factions LAN.ps1': 'tools/factions_client_firewall.ps1',
    'Stragglers-Proton.sh': 'tools/linux/Stragglers-Proton.sh',
    'LINUX.txt': 'tools/linux/README.md',
})
STARTER = 'TLOU Stragglers Online Launcher.exe'
RUNTIME_TREES = ('python/', 'licenses/', 'tools/orbis/', 'gow3_pc/out/', 'gow3_pc/scripts/')
PRIVATE_MODULES = frozenset("""
factions_client_auth factions_gateway factions_match_activity factions_profile_inspect
factions_profiles factions_protocol_identity factions_relay factions_room_state
tlou_reference_backend tlou_two_players tlou_factions_test
""".split())
PRIVATE_CLASSES = {'Gateway', 'Relay', 'ReferenceBackend', 'ProfileStore', 'ClientAuthStore',
                   'RoomStateReader', 'ProtocolIdentity', 'ReferenceRoomPublisher', 'SessionActivity'}


def runtime_path(name):
    return name == 'LICENSE.txt' or name.startswith(RUNTIME_TREES)


_PRIVATE_REF = re.compile(r'\b(?:' + '|'.join(sorted(PRIVATE_MODULES)) + r')\b')


def check_source(name, data):
    """Reject server internals even when copied into an allowed client filename."""
    tree = ast.parse(data, filename=name)
    for node in ast.walk(tree):
        if isinstance(node, ast.Constant) and isinstance(node.value, str):
            if name == 'tools/factions_instance.py' and node.value == 'tlou_factions_test.py':
                continue  # Identify running copies of older clients.
            if _PRIVATE_REF.search(node.value):
                raise ValueError(f'Server or developer tool reference in {name} at line {node.lineno}')
        if isinstance(node, ast.ClassDef) and node.name in PRIVATE_CLASSES:
            raise ValueError(f'Server class {node.name} in {name}')
        modules = []
        if isinstance(node, ast.ImportFrom):
            modules = [node.module or '', *(a.name for a in node.names)]
        elif isinstance(node, ast.Import):
            modules = [a.name for a in node.names]
        if any(PRIVATE_MODULES.intersection(m.split('.')) for m in modules):
            raise ValueError(f'Server import in {name} at line {node.lineno}')


def check_inventory(files, read):
    """Accept only the reviewed client files and base runtime. Called before zipping."""
    names = set(files)
    required = set(SOURCES) | {STARTER}
    missing = sorted(required - names)
    if missing:
        raise ValueError(f'Missing client files: {missing}')
    for name in sorted(names):
        path = PurePosixPath(name)
        if (path.is_absolute() or '..' in path.parts or '\\' in name or ':' in name
                or name != path.as_posix() or (name not in required and not runtime_path(name))
                or path.stem.casefold() in PRIVATE_MODULES):
            raise ValueError(f'Unexpected client package file: {name}')
        if name.startswith('python/'):
            continue  # Pinned interpreter and third-party libraries.
        if path.suffix.lower() in ('.py', '.pyw'):
            check_source(name, read(name))
        elif path.suffix.lower() in ('.sh', '.ps1', '.cmd', '.bat'):
            if _PRIVATE_REF.search(read(name).decode('utf-8')):
                raise ValueError(f'Server reference in script {name}')
# Stragglers Online changes on 2026-12-20, 2026-12-25, 2026-12-26, 2026-12-27, 2026-12-29, 2027-01-01. See CHANGES.md.
