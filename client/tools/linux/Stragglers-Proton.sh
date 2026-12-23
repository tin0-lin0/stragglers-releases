#!/usr/bin/env bash
# Stragglers Linux helper 2.0. Place next to the Windows client, then run as a regular user.
set -eu
umask 077
if ! command -v python3 >/dev/null || ! python3 -I -c 'import sys;sys.exit(sys.version_info < (3,8))' 2>/dev/null; then
    msg="Install Python 3.8 or later using your Linux software manager, then reopen Stragglers."
    echo "$msg" >&2
    if command -v kdialog >/dev/null; then kdialog --error "$msg"
    elif command -v zenity >/dev/null; then zenity --error --text="$msg"
    elif command -v xmessage >/dev/null; then xmessage "$msg"; fi
    exit 1
fi
exec python3 -I - "$0" "$@" <<'PY'
import argparse, fcntl, os, platform, re, secrets, shutil, subprocess, sys
from pathlib import Path

script = Path(sys.argv[1]).resolve()
home = Path.home()
def xdg(key, fallback):
    p = Path(os.environ.get(key) or fallback)
    return p if p.is_absolute() else home / fallback

share = xdg('XDG_DATA_HOME', '.local/share')
state = xdg('XDG_STATE_HOME', '.local/state') / 'stragglers-proton'
data = share / 'stragglers-proton'
exe = 'TLOU Stragglers Online Launcher.exe'
title = 'Stragglers for Linux'
parser = argparse.ArgumentParser(prog=script.name, description=title)
modes = parser.add_mutually_exclusive_group()
modes.add_argument('--check',action='store_true',help='print readiness, do not start anything')
modes.add_argument('--test',action='store_true',help='test the selected runtime using its built-in Windows command processor')
modes.add_argument('--install',action='store_true',help='create a per-user app menu entry for this folder')
runners = parser.add_mutually_exclusive_group()
runners.add_argument('--wine',action='store_true',help='select experimental system Wine')
runners.add_argument('--proton',action='store_true',help='use stable Steam Proton 11 or newer with Runtime 4 (default)')
parser.add_argument('--terminal',action='store_true',help='ask in this terminal instead of using desktop dialogs')
args = parser.parse_args(sys.argv[2:])
root = script.parent
gui = bool(os.getenv('DISPLAY') or os.getenv('WAYLAND_DISPLAY'))
terminal = args.terminal or args.check or args.test or args.install or (sys.stdout.isatty() and not gui)
which = shutil.which
def message(text, button=None, error=False):
    print(text, file=sys.stderr if error else sys.stdout, flush=True)
    if gui and not terminal:
        menus = ['kdialog','zenity'] if 'KDE' in os.getenv('XDG_CURRENT_DESKTOP','').upper() else ['zenity','kdialog']
        for tool in menus + ['yad','xmessage']:
            if not which(tool):
                continue
            if tool == 'kdialog':
                cmd = [tool,'--title',title]
                cmd += ['--yes-label',button,'--no-label','Cancel','--yesno',text] if button else ['--error' if error else '--msgbox',text]
            elif tool in ('zenity','yad'):
                cmd = [tool,'--title='+title,'--width=510','--no-markup','--text='+text]
                if tool == 'zenity':
                    cmd += ['--question','--ok-label='+button,'--cancel-label=Cancel'] if button else ['--error' if error else '--info']
                else:
                    cmd += ['--button=Cancel:1','--button='+button+':0'] if button else ['--button=OK:0']
            else:
                cmd = [tool,'-center','-title',title,'-buttons',button+':0,Cancel:1' if button else 'OK:0',text]
            try:
                result = subprocess.run(cmd).returncode
                if result >= 0: return result == 0
            except OSError: pass
        if not sys.stdout.isatty():
            tip = 'Install Zenity or KDialog, or run the script from a terminal.'
            if which('notify-send'): subprocess.run(['notify-send',title,tip])
            print(tip, file=sys.stderr)
            raise SystemExit(1)
    if not button: return True
    try:
        with open('/dev/tty','r',encoding='utf8') as tty:
            print(button+'? [y/N] ',end='',flush=True)
            return tty.readline().strip().lower() in ('y','yes')
    except OSError: return False

def fail(text):
    message(text,error=True)
    raise SystemExit(1)

def read(path):
    try: return path.read_text(encoding='utf-8', errors='replace')
    except OSError: return ''

def query(*cmd):
    try:
        p = subprocess.run(cmd,stdout=subprocess.PIPE,stderr=subprocess.DEVNULL,timeout=6,text=True,errors='replace')
        return p.stdout if p.returncode == 0 else ''
    except (OSError,subprocess.TimeoutExpired): return ''

def runnable(p):
    return p.is_file() and os.access(p,os.X_OK)

def stable_release(folder):
    """Prefer 11.x. Only try later stable releases declaring the same runtime."""
    match = re.fullmatch(r'Proton (\d{1,3})(?:\.(\d{1,3}))?', folder.name)
    if not match: return None
    major, minor = int(match[1]), int(match[2] or 0)
    if major < 11: return None
    manifest = read(folder / 'toolmanifest.vdf')
    runtime = re.search(r'"require_tool_appid"\s+"(\d+)"', manifest, re.I)
    if runtime and runtime[1] != '4183110': return None
    if major != 11 and not runtime: return None
    return major, minor

def compat_dir(major):
    # A newer runner could migrate the working 11.x prefix on first startup.
    return data / ('compatdata' if major == 11 else f'compatdata-{major}')

def mapped_drives(major):
    # Report existing custom drives only. No mapping changes or path disclosure.
    devices = compat_dir(major) / 'pfx/dosdevices'
    return sorted(p.name.upper() for p in devices.glob('[d-y]:')
                  if p.is_symlink() and p.is_dir() and p.resolve() != Path('/'))

def discover():
    # Only start native tools from the user's Steam installation or its library list.
    roots = [home/'.steam/root',home/'.steam/steam',share/'Steam',home/'.local/share/Steam',home/'.steam/debian-installation']
    if os.getenv('STEAM_ROOT'): roots = [Path(os.environ['STEAM_ROOT']).expanduser()]
    bases = [s.resolve() for s in roots if (s/'steamapps').is_dir()]
    flat = home/'.var/app/com.valvesoftware.Steam'
    snap = home/'snap/steam'
    native = dict.fromkeys(bases)
    sandboxes = []
    for name,base in [('Flatpak',flat),('Snap',snap)]:
        if base.is_dir():
            sandboxes.append(name)
            native = {s:None for s in native if base not in s.parents}
    best = (None,None,None,[])
    priority = ()
    for steam in native:
        paths = [steam/'steamapps/common']
        for vdf in (steam/'steamapps/libraryfolders.vdf',steam/'config/libraryfolders.vdf'):
            for val in re.findall(r'^\s*"(?:path|\d+)"\s+"(/[^"]+)"',read(vdf),re.M|re.I):
                paths.append(Path(val.replace('\\\\','\\'))/'steamapps/common')
        if os.getenv('STEAM_COMMON'): paths.insert(0,Path(os.environ['STEAM_COMMON']).expanduser())
        common = list(dict.fromkeys(p.resolve() for p in paths if p.is_dir()))
        found = [p for c in common for p in sorted(c.glob('Proton*')) if runnable(p/'proton')]
        releases = [(version, p) for p in found if (version := stable_release(p))]
        version,proton = max(releases, key=lambda pair: (pair[0][0] == 11, pair[0]),
                             default=((0,0),None))
        runtime = next((p/'SteamLinuxRuntime_4' for p in common if runnable(p/'SteamLinuxRuntime_4/_v2-entry-point')),None)
        score = (bool(proton and runtime), version[0] == 11, version, bool(runtime))
        if score > priority:
            priority, best = score, (steam,proton,runtime,found)
    return (*best,sandboxes)

def check_files():
    issues = []
    for rel in (exe,'python/pythonw.exe','python/python.exe','gow3_pc/out/gow3-probe.exe','launcher/tlou_launcher.pyw'):
        try:
            with (root/rel).open('rb') as f:
                magic = f.read(2)
                if not magic or (rel.endswith('.exe') and magic!=b'MZ'): raise ValueError()
        except (OSError,ValueError): issues.append(rel)
    if issues:
        fail('Missing, empty or invalid client files:\n'+'\n'.join(issues)+'\n\nExtract the complete Windows x64 ZIP into a writable folder. Put this script beside the launcher EXE.')
    if not os.access(root,os.W_OK): fail('Move the full client to a writable folder and try again.')

def install():
    # The desktop entry contains an explicit path, with no shell interpolation.
    if any(c in str(script) for c in '\r\n'): fail('Use a folder without line breaks.')
    escaped = re.sub(r'(["\x60$\\])',r'\\\1',str(script)).replace('\\','\\\\').replace('%','%%')
    dest = share/'applications/stragglers-proton.desktop'
    icon = root/'launcher/branding/stragglers-64.png'
    iconname = str(icon).replace('\\','\\\\') if icon.is_file() else 'applications-games'
    content = ('[Desktop Entry]\nType=Application\nName=Stragglers (Proton)\n'
               'Comment=Check Steam Proton and Wine, then start the Stragglers client\n'
               'Exec=/usr/bin/env bash "'+escaped+'"\nIcon='+iconname+'\n'
               'Terminal=false\nCategories=Game;\nStartupNotify=false\n')
    dest.parent.mkdir(exist_ok=True,parents=True)
    temp = dest.with_name('.stragglers-'+secrets.token_hex(6)+'.desktop')
    with temp.open('x',encoding='utf-8') as f: f.write(content)
    temp.replace(dest)
    print('Installed Stragglers (Proton) in your applications menu.\n'+str(dest))
    if not any(which(x) for x in ('kdialog','zenity','yad','xmessage')):
        print('Install Zenity or KDialog for graphical prompts.')
    return

def report():
    steam,proton,runtime,found,sandbox = discover()
    wine = which('wine') or which('wine64')
    winever = query(wine,'--version').strip().splitlines() if wine else []
    native = bool(proton and runtime)
    engine = None
    if native and not args.wine: engine='Proton'
    elif winever and args.wine: engine='Wine'
    errors, notes = [], []
    if platform.machine()!='x86_64': errors.append('The Windows x64 client needs x86-64 Linux.')
    flags = re.search(r'^flags\s*:\s*(.+)$', read(Path('/proc/cpuinfo')),re.M)
    if flags:
        missing = sorted({'avx','sse4_2','popcnt'}-set(flags[1].split()))
        if missing: notes.append('CPU features missing: '+', '.join(missing)+'. The game may not run.')
    caps = query('vulkaninfo','--summary') if which('vulkaninfo') else ''
    hardware = []
    for device in re.split(r'(?m)^\s*GPU\d+:\s*$',caps)[1:]:
        if 'PHYSICAL_DEVICE_TYPE_CPU' in device or re.search(r'llvmpipe|lavapipe|swiftshader',device,re.I): continue
        api = re.search(r'apiVersion\s*=\s*(\d+)\.(\d+)',device)
        name = re.search(r'deviceName\s*=\s*(.+)',device)
        if name and api: hardware.append(((int(api[1]),int(api[2])),name[1].strip()))
    gpus = ['Hardware Vulkan support unverified']
    if hardware:
        gpus = [f'{name} (Vulkan {api[0]}.{api[1]})' for api,name in hardware]
        if all(api < (1,3) for api,_ in hardware):
            notes.append('No detected GPU meets the game requirement. Update your graphics driver.')
        elif any(api < (1,3) for api,_ in hardware):
            notes.append('Choose a GPU with Vulkan 1.3 or newer when launching the game.')
    elif caps: notes.append('No hardware Vulkan GPU was detected. Check your graphics driver.')
    else: notes.append('Optional vulkaninfo check unavailable. You can still open the launcher.')
    if not engine:
        if args.wine: errors.append('Install Wine with 64-bit support or omit --wine to use Proton.')
        elif steam:
            missing = []
            if not proton: missing.append('Proton 11.0 (recommended stable release)')
            if not runtime: missing.append('Steam Linux Runtime 4.0')
            errors.append('In Steam, open Library → Tools, install '+' and '.join(missing)+', then run this helper again.')
        elif sandbox: errors.append('For sandboxed Steam, add the EXE inside Steam as a non-Steam game and force Proton 11 under Properties → Compatibility. Allow access to the client folder.')
        else: errors.append('Install native Steam, open it once, then install Proton 11.0 and Steam Linux Runtime 4.0 from Library → Tools.')
        if winever and not args.wine: errors.append('For experimental Wine support, explicitly run with --wine.')
    elif engine=='Wine':
        notes.append('Wine is experimental. It uses its own prefix. The game and sign-in may not work.')
    elif winever: notes.append('To try Wine separately, run this script with --wine.')
    if engine=='Wine' and sandbox and not steam: notes.append('For Flatpak or Snap Steam, you can also add the EXE in Steam as a non-Steam game.')
    if not gui and not args.check and not args.test: errors.append('Start the helper in a graphical desktop session.')
    label = 'native' if steam else 'not detected'
    if sandbox: label = ('native, ' if steam else '')+', '.join(sandbox)+' detected'
    ver = read(proton/'version').split() if proton else []
    detail = ver[-1].replace('proton-','').replace('-x86_64','') if ver else (proton.name if proton else '')
    proton_status = detail if proton else ('unverified in sandbox' if sandbox and not steam else 'missing')
    runtime_status = 'installed' if runtime else ('unverified in sandbox' if sandbox and not steam else 'missing')
    lines = ['Windows x64 client files found']
    if args.wine:
        lines.append('Wine: '+(winever[0] if winever else 'unavailable' if wine else 'not installed'))
    else:
        lines += ['Steam: '+label, 'Stable Proton: '+proton_status, 'Steam Linux Runtime 4: '+runtime_status]
    lines += ['', 'Game requirement: Vulkan 1.3 or newer', *('Detected: '+gpu for gpu in gpus)]
    if found and not proton: lines.append('Other versions: '+', '.join(p.name for p in found[:4]))
    lines += ['', 'This checks the launcher environment. Game files are selected in the launcher.']
    if engine=='Proton' and not errors:
        major = stable_release(proton)[0]
        if major != 11:
            notes.append(f'Proton {major} is untested. It uses a separate prefix and may need a new sign-in.')
        drives = mapped_drives(major)
        if drives:
            lines.append('Extra drive mappings in this prefix: '+', '.join(drives))
        lines.append('If Z: fails at a Linux mount point, try a drive mapped directly to your local game folder. Restart Proton after mapping.')
    if notes: lines += ['',*notes]
    if errors: lines += ['',*errors]
    text='\n'.join(lines)
    if errors: fail(text)
    if args.check or args.test: print(text,flush=True)
    elif not message(text,'Start with '+engine): raise SystemExit(0)
    return engine,steam,proton,runtime,wine

def start(engine,steam,proton,runtime,wine):
    state.mkdir(parents=True,exist_ok=True)
    lock=(state/'launch.lock').open('a')
    try: fcntl.flock(lock,fcntl.LOCK_EX|fcntl.LOCK_NB)
    except BlockingIOError: fail('Stragglers is already open or starting. Check the taskbar, or close it before trying again.')
    env=os.environ.copy()
    if engine=='Proton':
        compat=compat_dir(stable_release(proton)[0])
        compat.mkdir(parents=True,exist_ok=True)
        prefix=compat/'pfx'
        mounts=':'.join(filter(None,[str(root),str(data),env.get('STEAM_COMPAT_MOUNTS')]))
        env.update(STEAM_COMPAT_CLIENT_INSTALL_PATH=str(steam),STEAM_COMPAT_DATA_PATH=str(compat),
                   STEAM_COMPAT_INSTALL_PATH=str(root),STEAM_COMPAT_TOOL_PATHS=f'{proton}:{runtime}',
                   STEAM_COMPAT_MOUNTS=mounts,SteamAppId='0',SteamGameId='0',STEAM_COMPAT_APP_ID='0')
        cmd=[runtime/'_v2-entry-point','--verb=waitforexitandrun','--',proton/'proton','waitforexitandrun']
    else:
        prefix=data/'wine'
        prefix.mkdir(parents=True,exist_ok=True)
        env.update(WINEPREFIX=str(prefix),WINEARCH='win64')
        cmd=[wine]
    if args.test:
        marker='stragglers-test-'+secrets.token_hex(10)
        cmd += [r'C:\windows\system32\cmd.exe','/d','/c','mkdir','C:\\'+marker]
        log=state/('wine-test.log' if engine=='Wine' else 'proton-test.log')
    else:
        cmd.append(root/exe)
        log=state/'launcher.log'
    if log.exists(): log.replace(str(log)+'.previous')
    with log.open('x') as out:
        print('Starting '+engine+' in '+str(root),file=out,flush=True)
        status=subprocess.run(cmd,cwd=root,env=env,stdout=out,stderr=subprocess.STDOUT).returncode
    if status: fail(f'{engine} exited with status {status}.\nSee {log}')
    if args.test:
        proof=prefix/'drive_c'/marker
        if not proof.is_dir(): fail(f'Windows command did not complete. See {log}')
        proof.rmdir()
        print(engine+' Windows command passed. The Stragglers client was not opened.')

try:
    if os.geteuid()==0: fail('Run Stragglers as your regular desktop user.')
    check_files()
    if args.install: install()
    else:
        selected=report()
        if not args.check: start(*selected)
except OSError as exc:
    fail('Could not run the helper.\n'+str(exc))
PY
# Stragglers Online changes on 2026-12-15. See CHANGES.md.
