"""Troubleshooting stays available without sign-in or multiplayer enabled."""
from datetime import datetime
import json
import os
from pathlib import Path
import queue
import threading
import tkinter as tk
from stragglers_i18n import translator
from tkinter import filedialog, messagebox, ttk

from factions_support import create_bundle, cache_roots, cache_plan, clear_cache


class SupportPanel(ttk.Frame):
    def __init__(self, parent, settings, repo, can_clear):
        super().__init__(parent)
        self.tr = translator(parent)
        self.settings, self.repo, self.can_clear = settings, Path(repo), can_clear
        self.busy = False
        self.results = queue.Queue()
        self.status = tk.StringVar(value=self.tr('Local troubleshooting. Nothing is uploaded automatically.'))
        ttk.Label(self, text=self.tr('Troubleshooting'), font=('Segoe UI', 15, 'bold')).pack(anchor='w', padx=18, pady=(20,12))
        self.open_button = ttk.Button(self, text=self.tr('Open logs folder'), command=self.open_logs)
        self.open_button.pack(anchor='w', padx=18)
        ttk.Label(self, text=self.tr('Opens logs from this profile, including earlier client versions.'),
                  wraplength=790).pack(anchor='w', padx=18, pady=(5,20))
        self.trace_next_run = tk.BooleanVar(value=False)
        ttk.Checkbutton(self, text=self.tr('Record helper timing for the next multiplayer launch'),
                        variable=self.trace_next_run).pack(anchor='w', padx=18)
        ttk.Label(self, text=self.tr('Adds up to 2 MiB of local connection and packet timing to that run’s support logs.'),
                  wraplength=790).pack(anchor='w', padx=18, pady=(2,12))
        self.export_button = ttk.Button(self, text=self.tr('Create support package…'), command=self.export)
        self.export_button.pack(anchor='w', padx=18)
        ttk.Label(self, text=self.tr('Save a ZIP with up to three recent runs. Large logs include their beginning and end.\n'
                  'Excludes credentials, saves and game files. Logs may contain player names and hardware details;\n'
                  'review before sharing. A running game continues uninterrupted.'),
                  wraplength=790).pack(anchor='w', padx=18, pady=(5,20))
        self.clear_button = ttk.Button(self, text=self.tr('Clear shader cache…'), command=self.prepare_clear)
        self.clear_button.pack(anchor='w', padx=18)
        ttk.Label(self, text=self.tr('Moves known Stragglers game shader/pipeline caches to the Recycle Bin. Close the game first.\n'
                  'Can help with damaged caches; it is not a general crash fix. The next launch rebuilds shaders\n'
                  'and may take longer or stutter. Settings and saves are kept.'),
                  wraplength=790).pack(anchor='w', padx=18, pady=(5,20))
        ttk.Label(self, textvariable=self.status, wraplength=790).pack(anchor='w', padx=18, pady=10)

    def open_logs(self):
        try:
            folder = self.settings.folder / 'runs'
            folder.mkdir(parents=True, exist_ok=True)
            os.startfile(folder)
        except OSError as exc:
            messagebox.showerror(self.tr('Open logs'), str(exc), parent=self)

    def work(self, function, kind='done'):
        self.busy = True
        self.status.set(self.tr('Working…'))
        def run():
            try: self.results.put((kind, function()))
            except Exception as exc: self.results.put(('error', str(exc)))
        threading.Thread(target=run, daemon=True).start()

    def export(self):
        if self.busy: return
        downloads = Path.home() / 'Downloads'
        default = downloads if downloads.is_dir() else Path.home()
        target = filedialog.asksaveasfilename(parent=self, title=self.tr('Save Stragglers support package'),
                    initialdir=str(default), initialfile='Stragglers-Support-'+datetime.now().strftime('%Y%m%d-%H%M%S')+'.zip',
                    defaultextension='.zip', filetypes=[(self.tr('ZIP archive'), '*.zip')])
        if not target: return
        try:
            version = json.loads((self.repo / 'release.json').read_text(encoding='utf-8'))['version']
        except (OSError, ValueError, KeyError):
            try: version = json.loads((self.repo / 'server/client-release.json').read_text(encoding='utf-8'))['version']
            except (OSError, ValueError, KeyError): version = 'unknown'
        def save():
            report = create_bundle(self.settings.folder, target, version)
            return self.tr('Saved {count} log files to {target}. Review the ZIP before sharing; nothing was uploaded.', count=len(report['files']), target=target)
        self.work(save)

    def ensure_stopped(self):
        from factions_instance import ensure_no_game
        ensure_no_game()

    def prepare_clear(self):
        if self.busy or not self.can_clear(): return
        def prepare():
            self.ensure_stopped()
            from run_game import launcher_module
            launcher = launcher_module()
            env = launcher.game_env(launcher.read_switches(), overrides=launcher.read_overrides(), folders=launcher.read_folders())
            return cache_plan(cache_roots(self.settings.folder, self.repo, env.get('GOW3_GPU_CACHE_DIR')))
        self.work(prepare, 'plan')

    def poll(self):
        try:
            while True:
                kind, value = self.results.get_nowait()
                self.busy = False
                if kind == 'error':
                    self.status.set(self.tr('Troubleshooting failed: {error}', error=value))
                elif kind == 'plan':
                    if not self.can_clear():
                        self.status.set(self.tr('Close the game before clearing its cache.'))
                    elif not value:
                        self.status.set(self.tr('No recognized shader/pipeline cache was found in the configured locations. '
                                        'A launch that failed before graphics startup may not have created one. '
                                        'Caches in another client folder are not searched automatically. Nothing was changed.'))
                    elif messagebox.askyesno(self.tr('Clear shader cache'),
                            self.tr('Move these cache entries to the Recycle Bin?\n\n{paths}\n\nThe next launch rebuilds shaders and may stutter. Saves and settings are kept.',
                                    paths='\n'.join(str(p) for _, p in value)), parent=self):
                        def clear(plan=value):
                            from run_game import launcher_module
                            count = clear_cache(plan, self.ensure_stopped, launcher_module().recycle)
                            return self.tr('Moved {count} cache entries to the Recycle Bin. Shaders will rebuild on the next launch.', count=count)
                        self.work(clear)
                    else:
                        self.status.set(self.tr('Cache clearing cancelled. No files changed.'))
                else:
                    self.status.set(value)
        except queue.Empty: pass
        self.open_button.configure(state='normal')
        self.export_button.configure(state='disabled' if self.busy else 'normal')
        self.clear_button.configure(state='normal' if not self.busy and self.can_clear() else 'disabled')
# Stragglers Online changes on 2026-11-20, 2026-11-22, 2026-12-20. See CHANGES.md.
