"""Original starter build routine, with configurable MSYS2 location."""
import os, subprocess
from pathlib import Path
from package_factions import windows_version
from client_inventory import STARTER
ROOT=Path(__file__).resolve().parents[1]
VERSION="0.6.7-beta.9"

def starter(output, stage, version=VERSION):
    _, numbers = windows_version(version)
    (output / 'tlou-version.h').write_text(
        f'#define TLOU_VERSION {numbers}\n#define TLOU_VERSION_STR "{version}"\n', encoding='ascii')
    bins = Path(os.environ.get('STRAGGLERS_MSYS', 'C:/msys64'))/'clang64/bin'
    env = dict(os.environ, PATH=str(bins) + os.pathsep + os.environ['PATH'])
    resources = output / 'resources.o'
    subprocess.run([bins / 'windres.exe', '-I', ROOT / 'launcher', '-I', output,
                    '-DSTRAGGLERS_STARTER', '-DSTRAGGLERS_ICON', ROOT / 'launcher/tlou-starter.rc',
                    '-O', 'coff', '-o', resources], check=True, env=env)
    subprocess.run([bins / 'clang.exe', '-O2', '-s', '-Wall', '-Wextra', '-Werror', '-static',
                    '-municode', '-mwindows', '-DLAUNCHER_SCRIPT=L"tlou_launcher.pyw"',
                    ROOT / 'launcher/tlou-launcher.c', resources, '-o', stage / STARTER], check=True, env=env)
    exe = (stage / STARTER).read_bytes()
    if exe.count(version.encode('utf-16le')) < 2:
        raise ValueError('Starter file/product version strings missing')
# Stragglers Online changes on 2026-12-15, 2026-12-19, 2026-12-21, 2026-12-22, 2026-12-23, 2026-12-25, 2026-12-26, 2026-12-27, 2026-12-28, 2026-12-29, 2027-01-01. See CHANGES.md.
