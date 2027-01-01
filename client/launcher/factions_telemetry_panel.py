"""Live diagnostics from the running helper's atomic, credential-free snapshot."""
from datetime import datetime
import json
import time
from tkinter import ttk
import tkinter as tk

from factions_overlay import loss_text
from stragglers_i18n import translator


def number(value, suffix='', digits=1):
    return '—' if value is None else f'{value:.{digits}f}{suffix}'


class TelemetryPanel(ttk.Frame):
    def __init__(self, parent, folder, snapshot_path=None):
        super().__init__(parent, padding=18)
        self.tr = tr = translator(parent)
        self.path = snapshot_path or folder / 'analysis/factions-telemetry.json'
        self.status = tk.StringVar(value=tr('No client connected'))
        self.stamp = tk.StringVar(value=tr('No live sample yet'))
        ttk.Label(self, text=tr('Live connection'), font=('Segoe UI', 15, 'bold')).pack(anchor='w')
        self.status_label = ttk.Label(self, textvariable=self.status, wraplength=750)
        self.status_label.pack(anchor='w', pady=(10,4))
        ttk.Label(self, textvariable=self.stamp).pack(anchor='w', pady=(0,14))
        table = ttk.Frame(self); table.pack(fill='x')
        table.columnconfigure(1, weight=1)
        self.rows = {}
        labels = [('ping', 'Client ↔ relay ping'), ('up', 'Upload / download'),
                  ('down_loss', 'Relay → client loss (estimate)'), ('up_loss', 'Client → relay loss (estimate)'),
                  ('packets', 'Gameplay packets sent / received'), ('bytes', 'Total uploaded / downloaded'),
                  ('server', 'Server observation'), ('errors', 'Local rejected packets / send errors')]
        for i,(key,label) in enumerate(labels):
            ttk.Label(table,text=tr(label), wraplength=345).grid(row=i,column=0,sticky='nw',padx=(0,20),pady=8)
            self.rows[key] = tk.StringVar(value='—')
            ttk.Label(table,textvariable=self.rows[key],wraplength=430).grid(row=i,column=1,sticky='w',pady=8)
        ttk.Label(self,wraplength=750,text=tr(
            'Updates every second. Relay ping is measured about every 3 seconds. Upload loss and server observations '
            'refresh about every 5 seconds. Bandwidth includes keepalives over the last 5 full seconds.\n\n'
            'Loss estimates missing packets since connecting (↓ download, ↑ upload). Late packets can lower it. '
            'The overlay shows loss over the last 30 seconds, in yellow below 1% and red from 1%. Zero stays white. '
            'Ping measures the trip to the relay and back. Direct LAN telemetry is unavailable.')
            ).pack(anchor='w',pady=(16,0))

    def refresh(self, expected_pid=None):
        """Render and return the current helper sample, or None if unavailable."""
        tr = self.tr
        try:
            if self.path.stat().st_size > 65536: raise ValueError('Snapshot too large')
            report = json.loads(self.path.read_text())
            if report.get('version') != 1: raise ValueError('Unsupported snapshot')
            age = max(0, time.time()-report['updated_at'])
            stale = age > 5 or (expected_pid is not None and report.get('pid') != expected_pid)
            local = report['local']
            state = 'stale — helper is not updating' if stale else local['status']
            self.status.set(f"{report['player']} · {tr(local['mode'])} · {tr(state)}\n{report['server']}")
            self.status_label.configure(foreground='#157347' if state=='healthy' else '#946000')
            self.stamp.set(tr('Last sample: {time} ({age})', time=datetime.fromtimestamp(report['updated_at']).astimezone().strftime('%H:%M:%S %Z'), age=tr('{count}s ago', count=round(age))))
            for row in self.rows.values(): row.set('—')
            if stale or report['phase'] == 'stopped': return
            self.rows['ping'].set(tr('{ping} · last reply {age}', ping=number(local.get('rtt_ms'),' ms',2),
                                      age=tr('{count}s ago', count=number(local['pong_age_seconds'])) if local.get('pong_age_seconds') is not None else '—'))
            rate=lambda data,key: number(data.get(key)/1024 if data.get(key) is not None else None,' KiB/s')
            def loss(data):
                text = loss_text(data)
                return text + ' · ' + tr('{missing} / {total} packets', missing=data.get('sequence_gaps',0), total=data.get('sequence_expected',0))
            self.rows['up'].set(rate(local,'tx_bytes_per_second')+' / '+rate(local,'rx_bytes_per_second'))
            self.rows['down_loss'].set(loss(local) if local.get('sequence_expected') else tr('Waiting for packets'))
            self.rows['packets'].set(f"{local.get('tx_data_packets',0):,} / {local.get('rx_data_packets',0):,}")
            self.rows['bytes'].set(number(local.get('tx_bytes',0)/1048576,' MiB',3)+' / '+number(local.get('rx_bytes',0)/1048576,' MiB',3))
            self.rows['errors'].set(f"{local.get('rejected_packets',0)} / {local.get('send_errors',0)}")
            server = report.get('server_sample')
            if not server:
                self.rows['server'].set(tr('Waiting for a telemetry-enabled server'))
                return report
            server_age=max(0,time.time()-server['received_at'])
            if server_age > 15:
                self.rows['server'].set(tr('Stale ({count}s since response)', count=round(server_age)))
                return report
            own=next(iter(server.get('players',[])),None)
            if own:
                self.rows['up_loss'].set(loss(own) if own.get('sequence_expected') else tr('Waiting for packets'))
                validation = tr('UDP endpoint validated') if own['validated'] else tr('UDP validation pending')
                rates = tr('Received {rx} · sent {tx}', rx=rate(own,'rx_bytes_per_second'), tx=rate(own,'tx_bytes_per_second'))
                self.rows['server'].set(validation + ' · ' + tr('{count}s ago', count=round(server_age)) + '\n' + rates)
            return report
        except (OSError, ValueError, KeyError, TypeError, AttributeError, OverflowError):
            self.status.set(tr('No readable live sample yet. Connect and launch to begin.'))
            for row in self.rows.values(): row.set('—')
# Stragglers Online changes on 2026-11-16, 2026-12-19, 2026-12-20, 2027-01-01. See CHANGES.md.
