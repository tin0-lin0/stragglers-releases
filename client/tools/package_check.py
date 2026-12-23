"""Checks a package folder holds no game file and nothing of this machine, then zips it.

usage: package_check.py <stage folder> <zip file>
The folder's name is the top folder in the zip.
"""
import sys
from pathlib import Path
import zipfile

# Formats the game comes in; art and icons are the game's too (Python's and Pillow's own stay).
FORBIDDEN = {".psarc", ".sprx", ".prx", ".elf", ".pkg", ".sfo", ".dds", ".bk2", ".bsf", ".at9", ".ico"}
FORBIDDEN_NAMES = {"eboot.bin", "tlou.ini", "launcher.json", "boot-linked.bin", "icon0.png", "pic0.png", "pic1.png"}
FORBIDDEN_FOLDERS = {"analysis", "user", "assets"}
ROOT = Path(__file__).resolve().parent.parent
# This machine: the user's folder (as a path: the bare name can be part of an ordinary word, such as
# the repository's owner in launcher/updater.py) and where the repository is, in both slash forms.
PRIVATE = [f"{Path.home().parent.name}\\{Path.home().name}".encode(), f"{Path.home().parent.name}/{Path.home().name}".encode(),
           str(ROOT).encode(), ROOT.as_posix().encode()]


def main():
    stage, archive = Path(sys.argv[1]), Path(sys.argv[2])
    files = [p for p in sorted(stage.rglob("*")) if p.is_file()]
    bad = []
    for path in files:
        relative = path.relative_to(stage)
        inside_python = relative.parts[0] == "python"
        if path.name.lower() in FORBIDDEN_NAMES or set(relative.parts[:-1]) & FORBIDDEN_FOLDERS:
            bad.append(str(relative))
        elif path.suffix.lower() in FORBIDDEN and not inside_python and relative.as_posix() != 'launcher/branding/stragglers.ico':
            bad.append(str(relative))
        elif not inside_python:
            if path.suffix.lower() != ".dll" and any(word in path.read_bytes() for word in PRIVATE):
                bad.append(f"{relative} (a path of this machine)")
    if bad:
        raise SystemExit("Not packaged, these should not ship:\n  " + "\n  ".join(bad))
    if any((stage / marker).is_file() for marker in
           ('TLOU Stragglers Online Launcher.exe', 'launcher/factions_launcher.pyw', 'tools/factions_client.py')):
        from client_inventory import check_inventory
        check_inventory((p.relative_to(stage).as_posix() for p in files),
                        lambda name: (stage / name).read_bytes())
    with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED, compresslevel=9, strict_timestamps=False) as out:
        for path in files:
            out.write(path, Path(stage.name) / path.relative_to(stage))
    print(f"{len(files)} files, {sum(p.stat().st_size for p in files) >> 20} MiB -> {archive.stat().st_size >> 20} MiB")


if __name__ == "__main__":
    main()
# Stragglers Online changes on 2026-11-16, 2026-11-17, 2026-11-18, 2026-12-20. See CHANGES.md.
