"""Per-user launcher exclusion, including recognition of older portable copies."""
import ctypes
from ctypes import wintypes
import getpass
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess

_mutex = None
SCRIPTS = ('tlou_launcher.pyw','factions_launcher.pyw','factions_client.py','tlou_factions_run.py','tlou_factions_test.py','run_game.py','probe_tlou.py')
STARTERS = {'tlou launcher.exe','tlou stragglers online launcher.exe','factions multiplayer.exe','tlou game.exe'}
GAMES = {'gow3-probe.exe','gow3.exe'}


def conflicts(processes, own_pid=None, games_only=False):
    own_pid = own_pid or os.getpid()
    parents = {int(p['ProcessId']):int(p.get('ParentProcessId') or 0) for p in processes}
    excluded = {own_pid}
    cursor = parents.get(own_pid)
    while cursor and cursor not in excluded:
        excluded.add(cursor); cursor = parents.get(cursor)
    found=[]
    for p in processes:
        pid=int(p['ProcessId']); name=str(p.get('Name','')).lower()
        if pid in excluded: continue
        command=str(p.get('CommandLine') or '').lower()
        candidates = SCRIPTS[2:] if games_only else SCRIPTS
        script = name in ('python.exe','pythonw.exe') and any(
            re.search(r'(?:^|[\\/\s\"])'+re.escape(s)+r'(?:[\s\"]|$)',command) for s in candidates)
        if name in GAMES or script or (not games_only and name in STARTERS):
            found.append(f"{p.get('Name')} (PID {pid})")
    return found


def running_conflicts(games_only=False):
    if os.name != 'nt': return []
    # Scope to this Windows session; no command lines are logged or persisted.
    script = "$s=(Get-Process -Id "+str(os.getpid())+").SessionId; Get-CimInstance Win32_Process -Filter \"SessionId=$s\" | Select-Object ProcessId,ParentProcessId,Name,CommandLine | ConvertTo-Json -Compress"
    result=subprocess.run(['powershell.exe','-NoProfile','-NonInteractive','-Command',script],capture_output=True,text=True,timeout=12,creationflags=subprocess.CREATE_NO_WINDOW)
    if result.returncode: raise RuntimeError('Could not check for an existing game or launcher. Please close older copies and try again.')
    data=json.loads(result.stdout or '[]')
    return conflicts(data if isinstance(data,list) else [data], games_only=games_only)


def ensure_no_game():
    found=running_conflicts(games_only=True)
    if found: raise RuntimeError('A game is already running:\n'+ '\n'.join(found)+'\n\nClose it before launching another game. If it is stuck, restart Windows.')


def acquire():
    global _mutex
    if os.name != 'nt' or _mutex: return
    kernel=ctypes.WinDLL('kernel32',use_last_error=True)
    kernel.CreateMutexW.argtypes=[ctypes.c_void_p,wintypes.BOOL,wintypes.LPCWSTR]
    kernel.CreateMutexW.restype=wintypes.HANDLE
    # Global namespace also covers the same user in another RDP session.
    identity=os.environ.get('USERDOMAIN','')+'\\'+getpass.getuser()
    name='Global\\Stragglers.Client.'+hashlib.sha256(identity.casefold().encode()).hexdigest()[:24]
    handle=kernel.CreateMutexW(None,False,name)
    if not handle: raise RuntimeError('Could not acquire the launcher lock. Close older copies and try again.')
    already=ctypes.get_last_error()==183
    if already:
        kernel.CloseHandle.argtypes=[wintypes.HANDLE]; kernel.CloseHandle(handle)
        raise RuntimeError('Stragglers is already open. Close the existing launcher and game before opening this version.\n\nIf you cannot find the old window, restart Windows and try again.')
    _mutex=handle  # Windows releases it on process exit, including crashes.
    found=running_conflicts()
    if found: raise RuntimeError('Another launcher, helper, or game is still running:\n'+'\n'.join(found)+'\n\nClose it before opening this version. If it is stuck, restart Windows.')


def guard_startup():
    try: acquire(); return True
    except Exception as exc:
        import tkinter as tk
        from tkinter import messagebox
        root=tk.Tk(); root.withdraw()
        messagebox.showwarning('Stragglers · Already running',str(exc),parent=root)
        root.destroy(); return False
# Stragglers Online changes on 2026-11-17, 2026-11-18, 2026-12-20. See CHANGES.md.
