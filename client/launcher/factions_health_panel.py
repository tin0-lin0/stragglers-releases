"""Tk diagnostics view; network work lives in a bounded subprocess, never the UI thread."""
from datetime import datetime
import json
import os
from pathlib import Path
import queue
import subprocess
import sys
import threading
import tkinter as tk
from stragglers_i18n import translator
from tkinter import ttk

from factions_health import CHECKS as NETWORK_CHECKS, DNS_DETAIL, OPTIONAL_CHECKS, UDP_DETAIL
from factions_client_profile import atomic_file
from factions_storage import FOUND, NETWORK, check_storage

CHECKS = [('storage', 'Game folder storage'), *NETWORK_CHECKS]
CHECK_SETTINGS = ('server_url', 'invite_key', 'game', 'update')

COLORS={'pass':'#157347','warn':'#946000','fail':'#b42318','skip':'#606770','running':'#175cd3'}
WORDS={'pass':'PASS','warn':'CHECK','fail':'FAIL','skip':'NOT TESTED','running':'RUNNING'}


def check_detail(tr, key, detail):
    """Render current and cached English reports without changing support logs."""
    if key in ('dns', 'udp'):
        template, field = (DNS_DETAIL, 'addresses') if key == 'dns' else (UDP_DETAIL, 'latency')
        before, after = template.split('{' + field + '}')
        if detail.startswith(before) and detail.endswith(after):
            value = detail.removeprefix(before).removesuffix(after)
            return tr(template, **{field: value})
    if key == 'storage':
        return storage_detail(tr, detail)
    return tr(detail)


def storage_detail(tr, detail):
    """Storage reports contain one or two drive descriptions and an optional warning."""
    if not detail.startswith(('Base: ', 'Update: ')):
        return folder_detail(tr, detail)
    if detail.endswith(NETWORK):
        return tr('{folder}: {reason}', folder=tr(detail.partition(': ')[0]), reason=tr(NETWORK))
    notes = []
    for sentence in detail.removesuffix('.').split('. '):
        folder, _, medium = sentence.partition(': ')
        if folder in ('Base', 'Update') and medium in ('SSD', 'HDD', 'drive media type unknown'):
            notes.append(tr('{folder}: {medium}.', folder=tr(folder), medium=tr(medium)))
        else:
            notes.append(tr(sentence + '.'))
    return ' '.join(notes)


def folder_detail(tr, detail):
    """A rejected folder's message can end by naming one or two suitable subfolders."""
    parts = []
    for template in reversed(FOUND.values()):
        before, after = template.split('{folder}')
        rest, found, name = detail.partition(before)
        if found and name.endswith(after):
            parts.insert(0, tr(template, folder=name.removesuffix(after)))
            detail = rest.removesuffix(' ')
    return ' '.join(([tr(detail)] if detail else []) + parts)


def same_settings(snapshot, values):
    return all(snapshot[key]==values[key].get().strip() for key in CHECK_SETTINGS)


class HealthPanel(ttk.Frame):
    def __init__(self, parent, values, folder, smoke=False, settings=None, allowed=lambda: True):
        super().__init__(parent,padding=18)
        self.tr = translator(parent)
        self.values,self.folder,self.smoke=values,Path(folder),smoke
        self.settings=settings
        self.allowed=allowed; self.generation=0; self.checked_time=None; self.stale=True; self.report=None; self.error=None
        self.brief=tk.StringVar(value=self.tr("Not checked yet"))
        self.entries=[]
        self.report_file=(settings.folder/'factions-health.json') if settings else self.folder/'analysis/factions-health.json'
        self.results=queue.Queue();self.closed=threading.Event();self.running=False
        self.process=None;self.process_lock=threading.Lock();self.snapshot=None
        self.summary=tk.StringVar(value=self.tr('Connection checks have not run yet.'))
        self.stamp=tk.StringVar(value=self.tr('Last checked: never'))
        self.target=tk.StringVar(value='')
        form=ttk.Frame(self);form.pack(fill='x')
        form.columnconfigure(1,weight=1)
        fields=[('server_url','Server DNS name or URL')]
        if not settings: fields.append(('invite_key','Invitation key'))
        for i,(key,label) in enumerate(fields):
            ttk.Label(form,text=self.tr(label)).grid(row=i,column=0,sticky='w',padx=(0,12),pady=5)
            entry=ttk.Entry(form,textvariable=values[key],show='*' if key=='invite_key' else '')
            entry.grid(row=i,column=1,sticky='ew',pady=5); self.entries.append(entry)
        ttk.Label(self,wraplength=730,text=self.tr('Uses your Discord launcher sign-in. No matchmaking slot is reserved by these checks.') if settings else
                  self.tr('A DNS name uses HTTPS. For a local server, enter http://address:port.')).pack(anchor='w',pady=(3,12))
        controls=ttk.Frame(self);controls.pack(fill='x')
        self.button=ttk.Button(controls,text=self.tr('Run checks'),command=self.run);self.button.pack(side='left')
        ttk.Label(controls,textvariable=self.stamp).pack(side='left',padx=12)
        ttk.Label(self,textvariable=self.target,wraplength=730).pack(anchor='w',pady=(8,4))
        self.rows={}
        table=ttk.Frame(self);table.pack(fill='x',pady=4)
        table.columnconfigure(2,weight=1)
        for i,(key,title) in enumerate(CHECKS):
            light=ttk.Label(table,text='● '+self.tr('NOT TESTED'),foreground=COLORS['skip'],width=15)
            light.grid(row=i,column=0,sticky='nw',pady=5)
            name = 'UPnP' if key == 'upnp' else self.tr(title)
            if key in OPTIONAL_CHECKS:
                name = self.tr('{name} (optional)', name=name)
            ttk.Label(table,text=name,wraplength=185).grid(row=i,column=1,sticky='nw',padx=(0,10),pady=5)
            detail=ttk.Label(table,text=self.tr('Not checked yet.'),wraplength=380)
            detail.grid(row=i,column=2,sticky='new',pady=5)
            detail.bind('<Configure>', lambda event: event.widget.configure(wraplength=max(80, event.width - 4)))
            self.rows[key]=(light,detail)
        ttk.Separator(self).pack(fill='x',pady=8)
        ttk.Label(self,textvariable=self.summary,wraplength=730).pack(anchor='w')
        ttk.Label(self,text=self.tr('Storage checks use the extracted base and update folders. PKG files are only used for installation. '
                  'Local SSDs, including external SSDs, are supported. Network folders cannot launch.\n'
                  'UPnP and VPN checks are optional. Storage and VPN information stay on this PC.'),
                  wraplength=730).pack(anchor='w',pady=(8,0))
        try:
            if self.report_file.stat().st_size<16384:
                previous=json.loads(self.report_file.read_text())
                self.display(previous)
                self.stale=True
                self.summary.set(self.tr('Previous results; checking again when this window opens.'))
        except (OSError,ValueError,KeyError,TypeError):pass
        self.traces=[(values[key],values[key].trace_add('write',self.changed)) for key in CHECK_SETTINGS]
        if not smoke:
            self.after(500,self.run)
            self.after(100,self.poll)

    def set_row(self,key,state,detail):
        light,label=self.rows[key]
        light.configure(text='● '+self.tr(WORDS[state]),foreground=COLORS[state])
        label.configure(text=check_detail(self.tr, key, detail))

    def changed(self,*_):
        self.generation+=1; self.stale=True; self.update_brief()
        self.summary.set(self.tr('Settings changed — previous results are out of date. Run checks again.'))

    def run(self):
        if self.running or self.closed.is_set() or not self.allowed():return
        self.snapshot={key:self.values[key].get().strip() for key in CHECK_SETTINGS}
        self.snapshot['generation']=self.generation
        self.running=True;self.error=None;self.button.configure(state='disabled')
        for key,_ in CHECKS:self.set_row(key,'running','Checking…')
        self.target.set(self.tr('Checking the configured server…'))
        self.summary.set(self.tr('Checking local storage and the connection. You can keep using the launcher.'))
        threading.Thread(target=self.worker,args=(dict(self.snapshot),),daemon=True).start()

    def worker(self,snapshot):
        process=None
        storage=check_storage(snapshot['game'],snapshot['update'])
        storage_row=dict(key='storage',state=storage['state'],detail=storage['detail'])
        self.results.put((snapshot,storage_row,'storage'))
        try:
            python=Path(sys.executable).with_name('python.exe') if os.name=='nt' else Path(sys.executable)
            with self.process_lock:
                if self.closed.is_set():return
                process=subprocess.Popen([str(python),'-B',str(self.folder/'tools/factions_health.py')],
                    cwd=self.folder,stdin=subprocess.PIPE,stdout=subprocess.PIPE,stderr=subprocess.PIPE,text=True,
                    creationflags=subprocess.CREATE_NO_WINDOW if os.name=='nt' else 0)
                self.process=process
            request={key:snapshot[key] for key in ('server_url','invite_key')}
            if self.settings:
                request['invite_key']=''
                try: request['identity']=self.settings.credential(snapshot['server_url'])
                except (ValueError,RuntimeError): request['identity']=None
            output,_=process.communicate(json.dumps(request),timeout=30)
            if process.returncode or len(output)>16384:raise ValueError('Diagnostic process failed')
            result=json.loads(output)
            result['checks'].insert(0,storage_row)
            self.results.put((snapshot,result,None))
        except subprocess.TimeoutExpired:
            if process:process.kill();process.communicate()
            self.results.put((snapshot,None,'Checks timed out. DNS, the network or the server may be unresponsive.'))
        except (OSError,ValueError):
            self.results.put((snapshot,None,'Checks could not finish. Check the client installation and try again.'))
        finally:
            with self.process_lock:self.process=None

    def display(self,report):
        self.set_row('storage','skip','Run checks to inspect the selected game folders.')
        for item in report['checks']:
            if item['key'] in self.rows and item['state'] in WORDS:
                self.set_row(item['key'],item['state'],str(item['detail'])[:1000])
        checked=datetime.fromisoformat(report['checked_at']).astimezone()
        self.stamp.set(self.tr('Last checked: {time}', time=checked.strftime('%Y-%m-%d %H:%M:%S %Z')))
        self.target.set(self.tr('Checked server: {url}', url=report['server_url']))
        self.checked_time=checked; self.report=report; self.stale=False
        failed=sum(item['state']=='fail' and item['key'] not in OPTIONAL_CHECKS for item in report['checks'])
        storage=next((item for item in report['checks'] if item['key']=='storage'),{})
        self.summary.set(storage_detail(self.tr, storage['detail']) if storage.get('state')=='fail' else
                         self.tr('{count} check(s) failed. See the details above.', count=failed) if failed else
                         storage_detail(self.tr, storage['detail']) if storage.get('state')=='warn' else
                         self.tr('Checks finished. Amber items are limitations or unverified checks, not proof of a failed connection.'))

    def update_brief(self):
        if self.running: self.brief.set(self.tr('Checking connection…')); return
        if self.error: self.brief.set(self.tr('Connection check did not finish · Try again')); return
        if not self.checked_time: self.brief.set(self.tr('Not checked yet')); return
        age=max(0,int((datetime.now().astimezone()-self.checked_time).total_seconds()))
        elapsed = self.tr('{count}s ago', count=age) if age<60 else self.tr('{count} min ago', count=age//60)
        checks={item['key']:item['state'] for item in self.report['checks']}
        passed=all(checks.get(key)=='pass' for key in ('dns','connection','server','auth','udp'))
        label=(self.tr('Results out of date') if self.stale else self.tr('Review game storage') if checks.get('storage')=='fail'
               else self.tr('Review connection checks') if not passed else self.tr('Review game storage') if checks.get('storage')!='pass'
               else self.tr('Required checks passed'))
        self.brief.set(self.tr('{label} · Checked {age}', label=label, age=elapsed))

    def poll(self):
        if self.closed.is_set():return
        try:
            snapshot,report,error=self.results.get_nowait()
            if error=='storage':
                if snapshot['generation']==self.generation and same_settings(snapshot,self.values):
                    self.set_row('storage',report['state'],report['detail'])
                self.after(100,self.poll)
                return
            self.running=False;self.button.configure(state='normal')
            if error:
                for key,_ in NETWORK_CHECKS:self.set_row(key,'skip','No completed result.')
                self.summary.set(self.tr(error)); self.stale=True; self.error=error
            else:
                self.display(report)
                try:atomic_file(self.report_file,json.dumps(report,indent=2).encode())
                except OSError:self.summary.set(self.tr('Checks finished; the report could not be saved locally.'))
                if same_settings(snapshot,self.values) and report.get('server_url'):
                    try:
                        if self.settings:
                            settings=self.settings.load()
                            settings.update(server_url=report['server_url'])
                            self.settings.save(settings)
                        else:
                            config=self.folder/'analysis/factions-client.json'
                            settings=json.loads(config.read_text()) if config.exists() else {}
                            settings.update(server_url=report['server_url'],invite_key=snapshot['invite_key'])
                            atomic_file(config,json.dumps(settings,indent=2).encode())
                    except (OSError,ValueError,RuntimeError):self.summary.set(self.tr('Checks finished; server settings could not be saved.'))
            if not same_settings(snapshot,self.values) or snapshot['generation']!=self.generation:self.changed()
        except queue.Empty:pass
        self.after(100,self.poll)

    def close(self):
        self.closed.set()
        for variable,trace in self.traces:variable.trace_remove('write',trace)
        with self.process_lock:
            if self.process and self.process.poll() is None:self.process.terminate()
# Stragglers Online changes on 2026-11-16, 2026-11-17, 2026-11-18, 2026-11-22, 2026-12-20, 2026-12-21, 2026-12-26. See CHANGES.md.
