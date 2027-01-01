"""Build the complete Windows client ZIP from the source tree and third-party dependencies."""
import argparse
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import shutil
import subprocess
import sys
import zipfile
from build_client_064 import ROOT, VERSION, starter
from client_inventory import SOURCES, check_inventory

NATIVE = 'gow3_pc/out/gow3-probe.exe'
RELEASE_DIGEST = '1638ac8f6feb562a334edd4afcfdef9c7b1fa177a6c347686e32f59486b7f2b2'


def validate_name(name):
    path = PurePosixPath(name)
    if (name != path.as_posix() or path.is_absolute() or '..' in path.parts
            or ':' in name or '\\' in name or not (
                name.startswith(('licenses/', 'tools/orbis/', 'python/', 'gow3_pc/out/pydeps/'))
                or (path.parent.as_posix() == 'gow3_pc/out' and path.suffix.lower() == '.dll'))):
        raise ValueError('Invalid dependency path ' + name)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--native', type=Path, required=True, help='Rebuilt gow3-probe.exe')
    parser.add_argument('--output', type=Path, required=True, help='A new directory')
    parser.add_argument('--msys', type=Path, default=Path('C:/msys64'))
    inputs = parser.add_mutually_exclusive_group(required=True)
    inputs.add_argument('--dependencies', type=Path, help='Directory matching vendor-inputs.json')
    inputs.add_argument('--release', type=Path, help='Read only prebuilt third-party inputs from the published ZIP')
    parser.add_argument('--modified-dependencies', action='store_true',
                        help='Permit locally rebuilt or replaced third-party components in directory mode')
    args = parser.parse_args()
    if args.modified_dependencies and not args.dependencies:
        parser.error('Modified dependencies require a directory')
    os.environ['STRAGGLERS_MSYS'] = str(args.msys.resolve())
    output = args.output.resolve()
    native = args.native.resolve(strict=True)
    deps = json.loads((ROOT/'vendor-inputs.json').read_text(encoding='utf-8'))
    archive = None
    if args.release:
        if hashlib.sha256(args.release.read_bytes()).hexdigest() != RELEASE_DIGEST:
            raise ValueError('Expected the original 0.6.7-beta.9 Windows ZIP')
        archive = zipfile.ZipFile(args.release)
    output.mkdir(parents=True, exist_ok=False)
    stage = output/'TLOU-Community'
    try:
        for path, expected in deps.items():
            validate_name(path)
            data = archive.read('TLOU-Community/'+path) if archive else (args.dependencies/path).read_bytes()
            if not args.modified_dependencies and hashlib.sha256(data).hexdigest() != expected:
                raise ValueError('Dependency mismatch ' + path)
            dest = stage/path
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.write_bytes(data)
    finally:
        if archive:
            archive.close()
    shutil.copyfile(native, stage/NATIVE)
    shutil.copytree(ROOT/'gow3_pc/scripts', stage/'gow3_pc/scripts', ignore=shutil.ignore_patterns('*.pyc','__pycache__'))
    for name, path in SOURCES.items():
        dest = stage/name
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(ROOT/path, dest)
    shutil.copyfile(ROOT/'LICENSE', stage/'LICENSE.txt')
    shutil.copyfile(ROOT/'COPYING-GPL-3.0.txt', stage/'licenses/COPYING-GPL-3.0.txt')
    shutil.copyfile(ROOT/'THIRD-PARTY.txt', stage/'licenses/THIRD-PARTY.txt')
    starter(output, stage, VERSION)
    files = {p.relative_to(stage).as_posix() for p in stage.rglob('*') if p.is_file()}
    check_inventory(files, lambda name: (stage/name).read_bytes())
    result = output/f'Stragglers-Client-{VERSION}-windows-x64.zip'
    subprocess.run([sys.executable, '-B', ROOT/'tools/package_check.py', stage, result], check=True)
    with zipfile.ZipFile(result) as z:
        if z.testzip() or set(z.namelist()) != {'TLOU-Community/'+p for p in files}:
            raise RuntimeError('Package verification failed')
    digest = hashlib.sha256(result.read_bytes()).hexdigest()
    result.with_suffix('.zip.sha256').write_text(f'{digest}  {result.name}\n', encoding='ascii')
    print(result, digest)


if __name__ == '__main__':
    main()
# Stragglers Online changes on 2026-12-20, 2026-12-21, 2026-12-22, 2026-12-23, 2026-12-25, 2026-12-26, 2026-12-27, 2026-12-28, 2026-12-29, 2027-01-01. See CHANGES.md.
