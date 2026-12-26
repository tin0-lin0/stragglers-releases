"""RecompLauncher's setup step: install the chosen packages, or check the chosen folders.

Runs without a window. RecompLauncher reads `progress <0-1> <text>` lines and shows the last
printed lines when the step fails. `wrong-input <id> <reason>` sends the player back to that file.
"""
import argparse
import ctypes
import json
import os
from pathlib import Path
import shutil
import sys
import textwrap
import threading
import time
import traceback
import uuid

TOOLS = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS))

from factions_client_profile import atomic_file
from factions_client_settings import ClientSettings
from factions_storage import check_storage
import pkg_install
from pkg_install import GIB, Busy, InstallError, WrongPackage, gib
from stragglers_paths import data_root, managed

ROOT = TOOLS.parent
FOLDERS = {'game': 'CUSA00552', 'update': 'CUSA00552-patch'}
NAMES = {'game': 'base game', 'update': 'update'}
KINDS = {'game': 'base', 'update': 'update'}
CHECK_SHARE = .25   # checking reads the package, unpacking also writes it
WAIT = 5   # seconds between two looks at a running installation
CHECK_SPEED = 200e6   # bytes a second, about what a Steam Deck manages


class WrongInput(Exception):
    def __init__(self, key, reason):
        super().__init__(reason)
        self.key = key


class Progress:
    """Print a line when the text or the percentage changes, and now and then to show life."""
    def __init__(self, clock=time.monotonic):
        self.clock, self.last, self.at = clock, None, 0

    def __call__(self, share, text):
        line = f'progress {min(1, max(0, share)):.3f} {text}'
        now = self.clock()
        if line != self.last and (now - self.at >= .5 or share >= 1) or now - self.at >= 30:
            print(line, flush=True)
            self.last, self.at = line, now


class Console:
    """Proton can give this step a console window of its own, which RecompLauncher cannot read.

    It covers Easy Setup, so it has to explain itself to the player.
    """
    WIDTH, READING_TIME = 78, 45

    def __init__(self, out=None, sleep=time.sleep):
        self.out, self.sleep, self.last = out or sys.stdout, sleep, None
        self.say('', '  STRAGGLERS ONLINE', '', '  Checking your game files.',
                 '  Keep this window open and the device plugged in.', '')

    def say(self, *lines):
        print(*lines, sep='\n', file=self.out, flush=True)

    def __call__(self, share, text):
        filled = int(share * 20)
        line = f'  [{"#" * filled}{"-" * (20 - filled)}] {int(share * 100):3d}%  {text}'
        if line != self.last:
            print('\r' + line[:self.WIDTH].ljust(self.WIDTH), end='', file=self.out, flush=True)
            self.last = line

    def unpacking(self):
        self.say('', '', '  Unpacking your PKG files. This can take 30 minutes or more.', '')
        self.last = None

    def failed(self, reason):
        self.say('', '', '  Setup stopped.', '', *textwrap.wrap(reason, self.WIDTH - 4, initial_indent='  ', subsequent_indent='  '),
                 '', '  This window closes by itself. The reason is also in this file:',
                 *textwrap.wrap(str(data_root(ROOT) / 'analysis/pkg-install.log').removeprefix('Z:'), self.WIDTH - 4,
                                initial_indent='  ', subsequent_indent='  '))
        self.sleep(self.READING_TIME)


def in_console_window():
    """isatty() is no help: Wine calls the pipe that RecompLauncher reads a terminal too."""
    if os.name != 'nt':
        return False
    import msvcrt
    kernel, mode = ctypes.WinDLL('kernel32'), ctypes.c_uint32()
    kernel.GetConsoleMode.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
    try:
        return bool(kernel.GetConsoleMode(msvcrt.get_osfhandle(sys.stdout.fileno()), ctypes.byref(mode)))
    except (AttributeError, OSError, ValueError):   # no usable output
        return False


def cancelled_with(folder, every=1):
    """Cancel leaves this step running under Proton. RecompLauncher then removes its scratch folder.

    A new run gets an empty one, so our own file in it is gone in both cases.
    """
    cancel = threading.Event()
    if folder.is_dir():
        ours = folder / ('stragglers-setup-' + uuid.uuid4().hex)
        ours.touch()

        def watch():
            while ours.exists():
                time.sleep(every)
            cancel.set()
        threading.Thread(target=watch, daemon=True).start()
    return cancel


def valid_copy(folder, key):
    report = check_storage(folder, mode='pick_' + key, media=False)
    return report['roots']['game'] if 'roots' in report else None


def is_package(value):
    return value.lower().endswith('.pkg') and not Path(value).is_dir()


def package_stamp(value):
    """Tells one package file from another. None when it is gone."""
    try:
        info = os.stat(value)
        return [value, info.st_size, info.st_mtime_ns]
    except OSError:
        return None


def read_checked(path):
    """{input: [the package's stamp, its files with their sizes]} of the packages we unpacked."""
    try:
        data = json.loads(path.read_text(encoding='utf-8'))['checked']
        return {key: (stamp, files) for key, (stamp, files) in data.items() if stamp and files}
    except (OSError, ValueError, KeyError, TypeError, AttributeError):
        return {}


def complete_copy(folder, files):
    """Every file of the package is there in full, except for metadata the extractor had to leave out."""
    try:
        receipt = json.loads((folder / 'install-receipt.json').read_text(encoding='utf-8'))
        left_out = {item['path'] for item in receipt['omitted_optional_metadata'] if item['path'].startswith('sce_sys/')}
    except (OSError, ValueError, KeyError, TypeError, AttributeError):
        left_out = set()
    try:
        return all(name in left_out or (folder / name).stat().st_size == size for name, size in files)
    except OSError:
        return False


def one_line(error):
    return ' '.join(str(error).split())


def inspect_package(key, value, runner, cancel, progress):
    try:
        plan = pkg_install.inspect(value, runner, cancel, lambda *_: progress(0, f'Reading the {NAMES[key]} package'))
    except WrongPackage as exc:
        raise WrongInput(key, one_line(exc)) from exc
    except FileNotFoundError as exc:
        if Path(value).exists():   # something else is missing, such as the temporary folder
            raise
        raise WrongInput(key, 'File not found. Choose it again.') from exc
    if plan.kind != KINDS[key]:
        raise WrongInput(key, f'This package is the {NAMES["update" if key == "game" else "game"]}. '
                              f'Choose the {NAMES[key]} here.')
    return plan


def wait_for_turn(root, cancel, progress, share=0):
    """Remove leftovers of a killed run, once nobody else is installing."""
    while True:
        pkg_install.check_cancel(cancel)
        try:
            with pkg_install.only_installer(root):
                pkg_install.clear_unfinished(root)
            return
        except Busy:
            # A cancelled step or our own installer window can still hold the lock.
            progress(share, 'Waiting for another installation to finish')
            cancel.wait(WAIT)


def install_package(key, plan, root, runner, cancel, progress, start, span):
    name = NAMES[key]
    began, typical = time.monotonic(), max(1, plan.stamp[0] / CHECK_SPEED)
    def show(phase, fraction):
        if phase.startswith('Extracting'):
            done = fraction or 0
            progress(start + span * (CHECK_SHARE + (1 - CHECK_SHARE) * done),
                     f'Unpacking the {name}: {plan.unpacked * done / GIB:.1f} of {plan.unpacked / GIB:.1f} GiB')
        elif phase.startswith(('Checking', 'Reading integrity')):
            # The extractor stays silent here. Keep moving with the time, never up to the end.
            elapsed = time.monotonic() - began
            done = elapsed / (elapsed + typical)
            progress(start + span * CHECK_SHARE * done, f'Checking the {name} package')
    while True:
        wait_for_turn(root, cancel, progress, start)
        if valid_copy(root / FOLDERS[key], key):   # our own installer window was faster
            return root / FOLDERS[key]
        try:
            return pkg_install.install(plan, root, runner, cancel, show)
        except Busy:
            continue
        except WrongPackage as exc:
            raise WrongInput(key, one_line(exc)) from exc


class Log:
    """Keep the details. RecompLauncher versions before the fix lose this step's output under Proton."""
    def __init__(self, path):
        path.parent.mkdir(parents=True, exist_ok=True)
        self.path = path
        try:
            if path.exists() and path.stat().st_size > 4 << 20:
                path.unlink()
        except OSError:
            pass

    def __call__(self, line):
        try:
            with self.path.open('a', encoding='utf-8') as out:
                out.write(time.strftime('%Y-%m-%d %H:%M:%S ') + line + '\n')
        except OSError:
            pass   # a log that cannot be written must not stop the installation


def setup(choices, runner=None, progress=None, cancel=None, unpacking=lambda: None):
    progress, cancel = progress or Progress(), cancel or threading.Event()
    root = data_root(ROOT)
    root.mkdir(parents=True, exist_ok=True)
    marker = root / 'analysis/setup-complete.json'
    # With this file, RecompLauncher's Free Up Space offers to delete everything the player chose.
    # So it may only exist while all of that is packages we checked and have unpacked.
    unpacked = root / 'analysis/packages-unpacked.json'
    checked = read_checked(unpacked)
    stamps = {key: package_stamp(value) for key, value in choices.items()}
    def was_checked(key):   # a deleted package counts by its path, a drive that is away does not
        old, stamp = checked.get(key, (None,))[0], stamps.get(key)
        return bool(old) and (old == stamp if stamp else old[0] == choices[key])
    def all_unpacked():
        return all(is_package(value) and was_checked(key) and valid_copy(root / FOLDERS[key], key)
                   and complete_copy(root / FOLDERS[key], checked[key][1])
                   for key, value in choices.items())
    if not all_unpacked():
        unpacked.unlink(missing_ok=True)
    settings = ClientSettings()
    known = settings.game_folders()
    fresh = settings.new_inputs(choices)
    # Clients up to 0.6.6 did not always record what was chosen. Only a recorded choice can have changed.
    recorded = settings.managed_inputs()
    replaced = {key for key in fresh if key in recorded}
    selected, plans = {}, {}
    progress(0, 'Checking your files')
    wait_for_turn(root, cancel, progress)   # before the free space is measured
    if not all_unpacked():   # a cancelled run may have finished meanwhile
        unpacked.unlink(missing_ok=True)
    for key, name in FOLDERS.items():
        value, target = choices.get(key), root / name
        own = valid_copy(target, key)
        saved = (known.get(key) and valid_copy(known[key], key)) or own
        if key == 'game' and not saved:
            marker.unlink(missing_ok=True)
        package = value and is_package(value)
        # A working folder the player picked in our own launcher wins until they choose something else here.
        if package and key in replaced:
            saved = own
        if value and not package and (key in fresh or not saved):
            report = check_storage(value, mode='pick_' + key, media=False)
            if 'roots' in report:
                selected[key] = report['roots']['game']
            elif saved and key not in recorded:
                selected[key] = saved
            else:
                raise WrongInput(key, one_line(report['detail']))
        elif saved:
            selected[key] = saved
            if package and stamps[key] and not was_checked(key):   # not the one we unpacked
                try:
                    runner = runner or pkg_install.Orbis(log=Log(root / 'analysis/pkg-install.log'))
                    plan = inspect_package(key, value, runner, cancel, progress)
                    if complete_copy(target, plan.files):
                        checked[key] = stamps[key], plan.files
                except pkg_install.Cancelled:
                    raise
                except (WrongInput, InstallError, OSError):
                    if key in replaced:   # an old choice must not block the installed game
                        raise
        elif target.exists():
            raise InstallError(f'The installed {NAMES[key]} is incomplete. Delete this folder, then set up again: {target}')
        elif value:
            runner = runner or pkg_install.Orbis(log=Log(root / 'analysis/pkg-install.log'))
            plans[key] = inspect_package(key, value, runner, cancel, progress)
    if 'game' not in selected and 'game' not in plans:
        raise InstallError('The base game is not installed. Choose your base game package or folder.')

    if plans:
        marker.unlink(missing_ok=True)
        needed = used = 0
        for plan in plans.values():   # one after the other
            needed, used = max(needed, used + plan.required), used + plan.unpacked
        free = shutil.disk_usage(root).free
        if free < needed:
            raise InstallError(f'Not enough free space. The game needs {gib(needed)}, but only {gib(free)} is free. '
                               'Free up space, then set up again.')
        unpacking()
        total, start = sum(plan.unpacked for plan in plans.values()), 0
        for key, plan in plans.items():
            span = plan.unpacked / total
            selected[key] = str(install_package(key, plan, root, runner, cancel, progress, start, span))
            start += span
        for key in plans:
            if not valid_copy(selected[key], key):
                raise InstallError(f'The {NAMES[key]} could not be read after unpacking. Set up again.')

    changed = {key: value for key, value in selected.items()
               if key in fresh or key in plans or key not in known or not valid_copy(known[key], key)}
    checked.update({key: (stamps[key], plan.files) for key, plan in plans.items()})
    def record():
        if changed:
            settings.remember_game_folders(changed, inputs=choices)
        marker.parent.mkdir(parents=True, exist_ok=True)
        atomic_file(marker, json.dumps({'version': 1, 'installed': sorted(selected)}).encode())
        if not all_unpacked():
            unpacked.unlink(missing_ok=True)
        elif choices:   # none are left once the packages were deleted, then the record stays
            atomic_file(unpacked, json.dumps({'version': 1, 'checked': {key: checked[key] for key in choices}}).encode())
    while True:   # a cancelled run must not overwrite what the next one records
        pkg_install.check_cancel(cancel)
        try:
            with pkg_install.only_installer(root):
                record()
            break
        except Busy:
            cancel.wait(WAIT)
    progress(1, 'Ready for single player. The update 1.11 folder was not found.' if 'update' in known and 'update' not in selected
             else 'Game files are ready' if plans else 'Already set up')


def main(argv=None):
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, 'reconfigure'):
            stream.reconfigure(encoding='utf-8', errors='replace')
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--game')
    parser.add_argument('--update')
    args = parser.parse_args(argv)
    if not managed():
        print('This step runs from RecompLauncher. Start Stragglers Online to install packages without it.')
        return 2
    console = Console() if in_console_window() else None
    try:
        setup({key: value for key, value in vars(args).items() if value}, progress=console,
              cancel=cancelled_with(ROOT / '.recomplauncher-tmp'),
              unpacking=console.unpacking if console else lambda: None)
        return 0
    except (WrongInput, InstallError, OSError, ValueError) as exc:
        if not isinstance(exc, (WrongInput, InstallError)):
            traceback.print_exc()
        reason = one_line(exc) or type(exc).__name__
        try:
            Log(data_root(ROOT) / 'analysis/pkg-install.log')('Setup stopped: ' + reason)
        except (OSError, ValueError):
            pass
        if isinstance(exc, pkg_install.Cancelled):
            print(reason, flush=True)
        elif console:
            console.failed(reason)
        else:
            print((f'wrong-input {exc.key} ' if isinstance(exc, WrongInput) else '') + reason, flush=True)
    return 1


if __name__ == '__main__':
    raise SystemExit(main())
# Stragglers Online changes on 2026-12-25, 2026-12-26. See CHANGES.md.
