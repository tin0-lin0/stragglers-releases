"""Launcher-owned PKG installation dialog; all disk work stays off the Tk thread."""
from pathlib import Path
import queue
import sys
import threading
import time
import traceback
import tkinter as tk
from tkinter import filedialog, ttk
from tkinter.scrolledtext import ScrolledText

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/"tools"))
from stragglers_paths import data_root, managed
from stragglers_i18n import translator
from pkg_install import Orbis, inspect, install, destination, gib, normalize_hash, InstallError, INVALID_HASH


class Installer(tk.Toplevel):
    def __init__(self, parent, on_complete, initial_root=None):
        super().__init__(parent)
        self.tr = translator(parent)
        self.managed = managed()
        if self.managed:
            initial_root = data_root(ROOT)
            initial_root.mkdir(parents=True, exist_ok=True)
        self.title("Install from PKG")
        self.geometry("800x680");self.minsize(740,600)
        self.on_complete=on_complete
        self.events=queue.Queue();self.cancel=threading.Event();self.busy=False
        self.plan=None;self.runner=None
        self.phase=None;self.phase_started=0;self.last_activity=0;self.last_percent=-1
        self.package=tk.StringVar();self.folder=tk.StringVar(value=str(initial_root or ROOT.parent))
        self.expected=tk.StringVar();self.status=tk.StringVar(value="Choose your base-game or update PKG to begin.")
        body=ttk.Frame(self,padding=20);body.pack(fill="both",expand=True);body.columnconfigure(1,weight=1)
        ttk.Label(body,text="Install your game package",font=("Segoe UI",17,"bold")).grid(row=0,column=0,columnspan=3,sticky="w",pady=(0,12))
        ttk.Label(body,text="Supports CUSA00552 base 1.00 and update 1.11. Existing installations stay untouched.",wraplength=740).grid(row=1,column=0,columnspan=3,sticky="w",pady=(0,14))
        ttk.Label(body,text="Package").grid(row=2,column=0,sticky="w",padx=(0,12))
        ttk.Entry(body,textvariable=self.package,state="readonly").grid(row=2,column=1,sticky="ew")
        self.choose=ttk.Button(body,text="Choose PKG…",command=self.pick_package);self.choose.grid(row=2,column=2,padx=(8,0))
        ttk.Label(body,text="Install parent folder").grid(row=3,column=0,sticky="w",pady=14)
        self.folder_entry=ttk.Entry(body,textvariable=self.folder);self.folder_entry.grid(row=3,column=1,sticky="ew")
        self.browse=ttk.Button(body,text="Browse…",command=self.pick_folder);self.browse.grid(row=3,column=2,padx=(8,0))
        if self.managed:
            self.folder_entry.configure(state="readonly")
            self.browse.configure(state="disabled")
        ttk.Label(body,text=self.tr("SHA-256 (optional)")).grid(row=4,column=0,sticky="w")
        self.hash_entry=ttk.Entry(body,textvariable=self.expected);self.hash_entry.grid(row=4,column=1,columnspan=2,sticky="ew")
        self.hint=tk.StringVar()
        self.hash_help=ttk.Label(body,textvariable=self.hint,wraplength=670)
        self.hash_help.grid(row=5,column=0,columnspan=3,sticky="w",pady=(6,14))
        self.details=tk.StringVar(value="The title, version, extracted size and available space will appear here.")
        ttk.Label(body,textvariable=self.details,wraplength=740,justify="left").grid(row=6,column=0,columnspan=3,sticky="w")
        self.bar=ttk.Progressbar(body,maximum=100);self.bar.grid(row=7,column=0,columnspan=3,sticky="ew",pady=(16,8))
        ttk.Label(body,textvariable=self.status,wraplength=740,justify="left").grid(row=8,column=0,columnspan=3,sticky="nw")
        ttk.Label(body,text="Installation log").grid(row=9,column=0,columnspan=3,sticky="w",pady=(12,4))
        self.console=ScrolledText(body,height=9,wrap="word",state="disabled",font=("Consolas",9),
                                  background="#181818",foreground="#ddd",insertbackground="white")
        self.console.grid(row=10,column=0,columnspan=3,sticky="nsew")
        body.rowconfigure(10,weight=1)
        buttons=ttk.Frame(body);buttons.grid(row=11,column=0,columnspan=3,sticky="ew",pady=(12,0))
        self.install_button=ttk.Button(buttons,text="Install package",command=self.begin_install,state="disabled");self.install_button.pack(side="left")
        self.cancel_button=ttk.Button(buttons,text="Cancel operation",command=self.request_cancel,state="disabled");self.cancel_button.pack(side="left",padx=8)
        ttk.Button(buttons,text="Close",command=self.close).pack(side="right")
        self.folder.trace_add("write",lambda *_: self.update_space())
        self.destination_ready=False
        self.expected.trace_add("write",lambda *_: self.validate_checksum())
        self.validate_checksum()
        self.protocol("WM_DELETE_WINDOW",self.close);self.after(100,self.poll)

    def validate_checksum(self):
        try:
            expected=normalize_hash(self.expected.get())
        except InstallError:
            self.hint.set(self.tr(INVALID_HASH))
            self.hash_help.configure(foreground="#be4228")
            self.install_button.configure(state="disabled")
            return False
        self.hash_help.configure(foreground="")
        self.hint.set(self.tr("The installer will compare the PKG with your checksum.") if expected else
                      self.tr("No checksum? Leave this blank. The installer will skip the full SHA-256 scan and still check package integrity."))
        ready=self.plan and self.destination_ready and not self.busy
        self.install_button.configure(state="normal" if ready else "disabled")
        return bool(ready)

    def set_busy(self,value):
        self.busy=value
        controls=(self.choose,self.hash_entry) if self.managed else (self.choose,self.browse,self.folder_entry,self.hash_entry)
        for widget in controls: widget.configure(state="disabled" if value else "normal")
        self.cancel_button.configure(state="normal" if value else "disabled")
        self.install_button.configure(state="disabled")
        if not value: self.bar.stop();self.update_space()

    def progress(self,phase,fraction): self.events.put(("progress",phase,fraction))

    def log(self,line): self.events.put(("log",line))

    def append_log(self,line):
        text=time.strftime("[%H:%M:%S] ")+line+"\n"
        at_bottom=self.console.yview()[1]>=.99
        self.console.configure(state="normal");self.console.insert("end",text)
        lines=int(self.console.index("end-1c").split(".")[0])
        if lines>1000: self.console.delete("1.0",f"{lines-1000}.0")
        self.console.configure(state="disabled")
        if at_bottom: self.console.see("end")
        path=data_root(ROOT)/"analysis/pkg-install.log"
        try:
            path.parent.mkdir(parents=True,exist_ok=True)
            with path.open("a",encoding="utf-8") as output: output.write(text)
        except OSError: pass  # A logging failure must not break installation/cancellation.

    def work(self,kind,operation):
        self.cancel.clear();self.phase=None;self.set_busy(True)
        def run():
            try: self.events.put((kind,operation()))
            except Exception as exc:
                log=data_root(ROOT)/"analysis/pkg-install.log";log.parent.mkdir(parents=True,exist_ok=True)
                with log.open("a",encoding="utf-8") as output: traceback.print_exc(file=output)
                self.events.put(("error",str(exc)))
        threading.Thread(target=run,daemon=True).start()

    def pick_package(self):
        path=filedialog.askopenfilename(parent=self,title="Choose a PS4 package",filetypes=[("PS4 package","*.pkg"),("All files","*")])
        if path: self.inspect_path(path)

    def inspect_choice(self, key, path):
        self.inspect_path(path, expected_kind='base' if key == 'game' else 'update')

    def inspect_path(self,path,expected_kind=None):
        if self.package.get() and path != self.package.get():
            self.expected.set("")
        self.destination_ready=False
        self.package.set(path);self.plan=None;self.details.set("Inspecting package…")
        def operation():
            self.runner=Orbis(log=self.log)
            if expected_kind:
                from factions_storage import local_path
                if not local_path(path).is_file():
                    raise InstallError(self.tr('Incomplete game files. Check the extraction and try again.'))
            plan = inspect(path,self.runner,self.cancel,self.progress)
            if expected_kind and plan.kind != expected_kind:
                from factions_storage import BAD_BASE, BAD_UPDATE
                raise InstallError(self.tr(BAD_BASE if expected_kind == 'base' else BAD_UPDATE))
            return plan
        self.work("inspected",operation)

    def pick_folder(self):
        path=filedialog.askdirectory(parent=self,title="Choose the installation parent folder",initialdir=self.folder.get())
        if path: self.folder.set(path)

    def update_space(self):
        if not self.plan or self.busy: return
        p=self.plan
        self.details.set(f"The Last of Us Remastered · {p.kind.title()} {p.version}\n"
            f"PKG: {gib(p.stamp[0])}    Extracted files: {gib(p.unpacked)}    Required with working space: {gib(p.required)}\n"
            f"Destination: {Path(self.folder.get())/p.directory}")
        try:
            _,_,free=destination(p,self.folder.get())
            self.status.set(self.tr("Ready. {free} available on the destination drive.",free=gib(free)))
            self.destination_ready=True
        except Exception as exc:
            self.status.set(str(exc));self.destination_ready=False
        self.validate_checksum()

    def begin_install(self):
        if not self.validate_checksum(): return
        plan,folder,expected=self.plan,self.folder.get(),self.expected.get()
        self.work("installed",lambda: install(plan,folder,self.runner,self.cancel,self.progress,expected))

    def request_cancel(self):
        self.cancel.set();self.status.set("Cancelling and cleaning up this installation…")

    def close(self):
        if self.busy: self.request_cancel()
        else: self.destroy()

    def poll(self):
        try:
            while True:
                event=self.events.get_nowait();kind=event[0]
                if kind=="log": self.append_log(event[1])
                elif kind=="progress":
                    now=time.monotonic()
                    if self.phase!=event[1]:
                        self.phase=event[1];self.phase_started=now;self.last_activity=now;self.last_percent=-1
                        self.append_log(self.phase)
                    elapsed=int(now-self.phase_started)
                    percent=f" · {event[2]*100:.0f}%" if event[2] is not None else ""
                    if not self.cancel.is_set(): self.status.set(f"{self.tr(self.phase)}{percent} · {elapsed//60:02d}:{elapsed%60:02d} elapsed")
                    bucket=int(event[2]*10) if event[2] is not None else -1
                    if now-self.last_activity>=10 or bucket>self.last_percent:
                        self.append_log(f"{self.phase}{percent} ({elapsed}s elapsed)")
                        self.last_activity=now;self.last_percent=bucket
                    if event[2] is None:
                        if self.bar.cget("mode")!="indeterminate":
                            self.bar.configure(mode="indeterminate");self.bar.start(15)
                    else:
                        self.bar.stop();self.bar.configure(mode="determinate",value=event[2]*100)
                elif kind=="inspected":
                    self.plan=event[1];self.set_busy(False)
                    self.append_log(f"Package identified: {self.plan.kind} {self.plan.version}; {gib(self.plan.unpacked)} to extract.")
                elif kind=="installed":
                    self.set_busy(False);self.bar.configure(mode="determinate",value=100)
                    self.status.set(f"Installed successfully: {event[1]}\nThe launcher now uses this folder.")
                    self.append_log(f"Installed successfully: {event[1]}")
                    self.on_complete(self.plan.kind,event[1])
                elif kind=="error":
                    self.set_busy(False);self.status.set(event[1])
                    self.append_log(event[1])
                    if self.plan is None: self.details.set("This package could not be prepared for installation.")
        except queue.Empty: pass
        self.after(100,self.poll)
# Stragglers Online changes on 2026-11-16, 2026-12-20, 2026-12-21, 2026-12-23. See CHANGES.md.
