#!/usr/bin/env python3
"""Prepare and run Factions using the authenticated client's existing tunnels."""
import argparse
import json
import os
from pathlib import Path
import shutil
import signal
import subprocess
import sys

from factions_dlc import LOCAL_LABEL
from tlou_factions_content import inspect_content
from tlou_factions_downloads import prepare_downloads, prepare_login
from tlou_net_config import Crypto

ROOT = Path(__file__).resolve().parent.parent


def prepare_capture_directory(folder, launcher_owned=False, helper_trace=False):
    """Claim a fresh run once, preserving the UI's already-open client.log.

    Standalone callers still need a new directory. The UI creates its directory
    and client.log first; only that explicit hand-off may reuse a directory.
    A marker prevents a second helper from overwriting an earlier run's evidence.
    """
    if launcher_owned:
        if not folder.is_dir():
            raise ValueError('The launcher-owned run directory does not exist')
        if helper_trace:
            from factions_perf_trace import TRACE_FILE, TRACE_LIMIT
            from factions_support import is_link
            unexpected = any(p.name not in ('client.log', TRACE_FILE) or not p.is_file()
                             or (p.name == TRACE_FILE and (is_link(p) or p.stat().st_size > TRACE_LIMIT))
                             for p in folder.iterdir())
        else:
            unexpected = any(p.name != 'client.log' or not p.is_file() for p in folder.iterdir())
        if unexpected:
            raise FileExistsError('Run directory already contains helper output; start a new run')
    else:
        folder.mkdir(parents=True, exist_ok=False)
    with (folder / '.preparation-started').open('x', encoding='ascii') as marker:
        marker.write('This run has been claimed by the game preparation helper.\n')


def parse_args(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--game", type=Path, required=True)
    parser.add_argument("--update", type=Path, required=True)
    parser.add_argument("--seconds", type=int, required=True)
    parser.add_argument("--online-id", required=True)
    parser.add_argument("--profile", type=Path, required=True)
    parser.add_argument("--capture-dir", type=Path, required=True)
    parser.add_argument("--launcher-owned-run-dir", action="store_true")
    parser.add_argument("--helper-trace", action="store_true")
    parser.add_argument("--allow-high-ping", action="store_true")
    parser.add_argument("--minimum-players", type=int, choices=(2, 4, 6), default=6)
    args = parser.parse_args(argv)
    if args.helper_trace and not args.launcher_owned_run_dir:
        parser.error("--helper-trace requires --launcher-owned-run-dir")
    if not 0 <= args.seconds <= 3600:
        parser.error("--seconds must be 0 (unlimited) or 1..3600")
    allowed = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-"
    if not 1 <= len(args.online_id) <= 16 or any(c not in allowed for c in args.online_id):
        parser.error("Online ID must be 1-16 ASCII letters, digits, underscore or dash")
    return args


def prepare_game(args, folder, profile):
    env = os.environ.copy()
    env.update(TLOU_UPDATE=str(args.update.resolve()), GOW3_NET_ENABLE="1",
               GOW3_NP_SIGNED_IN="1", GOW3_NP_ONLINE_ID=args.online_id,
               GOW3_HTTP_FILES=str(folder / "http"),
               TLOU_CHEATS="none",
               GOW3_PAD_FILE=str(profile / "probe-pad.txt"))
    env.setdefault('GOW3_CONFIG', str(profile / 'tlou.ini'))
    # This host's NVIDIA driver crashes while querying the global pipeline key.
    env.setdefault("GOW3_PIPELINE_BINARIES", "0")
    content = inspect_content(args.game, args.update)
    (folder / "content.json").write_text(json.dumps(content, indent=2), encoding="utf-8")
    if content["missing_map_entries"] or content["unreadable_archives"]:
        print("Free-map level content is missing or unverified. This profile can connect but "
              "cannot play those maps. See content.json in the capture folder.", flush=True)
    bundled_dlc = env.get('STRAGGLERS_BUNDLED_DLC', '1') != '0'
    labels = list(dict.fromkeys(content["required_labels"] + ([LOCAL_LABEL] if bundled_dlc else [])))
    if len(labels) > 16:
        raise ValueError('Configured add-on labels exceed the native provider capacity')
    env['GOW3_ADDCONT'] = ','.join(labels)
    print(f"Local add-on labels: {env['GOW3_ADDCONT']}; bundled DLC {'enabled' if bundled_dlc else 'disabled'}.", flush=True)
    subprocess.run([sys.executable, "-B", "-E", "-s", str(ROOT / "tools/tlou_net_config.py"),
                    "--game", str(args.game), "build", "--host", "127.0.0.1",
                    "--out", str(folder / "http")] +
                   (['--bundled-dlc'] if bundled_dlc else []) +
                   ['--minimum-players', str(args.minimum_players)] +
                   (['--allow-high-ping'] if args.allow_high_ping else []),
                   env=env, cwd=ROOT, check=True)
    # Resolve the explicit update argument here rather than depending on the
    # child process's TLOU_UPDATE environment in the launcher process.
    update = args.update / "uroot" if (args.update / "uroot").is_dir() else args.update
    crypto = Crypto(update / "eboot.bin")
    prepare_downloads(args.game, folder / "http", crypto=crypto)
    prepare_login(folder / "http", crypto, env["GOW3_NP_ONLINE_ID"], update=update)
    return env


def main():
    args = parse_args()
    folder = args.capture_dir.resolve()
    prepare_capture_directory(folder, args.launcher_owned_run_dir, args.helper_trace)
    profile = args.profile.resolve()
    profile.mkdir(parents=True, exist_ok=True)
    probe = folder / "probe"
    env = prepare_game(args, folder, profile)
    print(f"Capture folder: {folder}", flush=True)
    print("Choose Factions MP. " + ("Close the game when finished." if args.seconds == 0 else
                                  "This session stops after the time limit."), flush=True)
    process = None
    try:
        with (folder / "launcher.log").open("wb") as log:
            process = subprocess.Popen([sys.executable, "-B", "-E", "-s", str(ROOT / "tools/probe_tlou.py"),
                "--game", str(args.game), "--boot", "--seconds", str(args.seconds),
                "--saves", str(profile), "--out", str(probe),
                "--diagnostics", str(profile / "runtime")], cwd=ROOT, env=env, stdout=log, stderr=subprocess.STDOUT,
                start_new_session=os.name != "nt",
                creationflags=subprocess.CREATE_NEW_PROCESS_GROUP if os.name == "nt" else 0)
            # Wait in short intervals so Ctrl+C can still stop the child tree on Windows.
            while True:
                try:
                    return process.wait(timeout=1)
                except subprocess.TimeoutExpired:
                    continue
    finally:
        if process and process.poll() is None:
            if os.name == "nt":
                subprocess.run(["taskkill", "/PID", str(process.pid), "/T", "/F"],
                               creationflags=subprocess.CREATE_NO_WINDOW, capture_output=True)
            else:
                os.killpg(process.pid, signal.SIGTERM)
            process.wait()
        if process:
            for name in ("boot.log", "boot.json"):
                source = probe / name
                if source.exists():
                    shutil.copy2(source, folder / name)
        print(f"Results saved in {folder}", flush=True)


if __name__ == "__main__":
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        sys.exit(130)
# Stragglers Online changes on 2026-12-20. See CHANGES.md.
