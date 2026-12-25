"""Validated, cancellable CUSA00552 installs using the bundled Orbis CLI.

Each install publishes a new directory only after integrity and extraction succeed.
Existing installations are never merged into or overwritten.
"""
from contextlib import contextmanager
from dataclasses import dataclass
import codecs
import ctypes
import errno
import hashlib
import json
import os
from pathlib import Path, PureWindowsPath
import re
import shutil
import subprocess
import tempfile
import threading
import time
import uuid

from stragglers_paths import data_root, managed

ROOT = Path(__file__).resolve().parents[1]
GIB = 1024**3
STAGING = re.compile(r"\.CUSA00552(-patch)?\.install-[0-9a-f]{32}")
BUSY = "Another installation is already running. Wait for it to finish, then try again."
CONTENT_ID = "UP9000-CUSA00552_00-THELASTOFUS00000"


class InstallError(Exception): pass
class Cancelled(InstallError): pass
class WrongPackage(InstallError): "The chosen file itself is the problem. Another file can fix it."
class Busy(InstallError): pass


def gib(size): return f"{size/GIB:.2f} GiB"


@contextmanager
def only_installer(root):
    """One installation at a time in a managed data folder. Windows drops the lock if we are killed."""
    if os.name!="nt" or not managed():
        yield;return
    import msvcrt
    path=root/"analysis/pkg-install.lock";path.parent.mkdir(parents=True,exist_ok=True)
    with path.open("a+b") as lock:
        lock.seek(0)
        try: msvcrt.locking(lock.fileno(),msvcrt.LK_NBLCK,1)
        except OSError as exc:
            if exc.errno in (errno.EACCES,errno.EDEADLK): raise Busy(BUSY) from exc
            raise InstallError(f"Could not lock the installation folder: {exc}") from exc
        try: yield
        finally:
            lock.seek(0);msvcrt.locking(lock.fileno(),msvcrt.LK_UNLCK,1)


def clear_unfinished(root):
    """Remove what a killed installation left in the managed data folder. Call it with the lock held."""
    if not managed(): return
    for path in root.glob(".CUSA00552*.install-*"):
        if STAGING.fullmatch(path.name) and path.is_dir() and not path.is_symlink():
            shutil.rmtree(path,ignore_errors=True)


def end_with_us(process):
    """If this process is killed, Windows and Wine end the extractor too. Returns the clean-up call."""
    if os.name!="nt": return lambda: None
    class Limits(ctypes.Structure):   # JOBOBJECT_EXTENDED_LIMIT_INFORMATION
        _fields_=[("times",ctypes.c_int64*2),("flags",ctypes.c_uint32),("sets",ctypes.c_size_t*2),
                  ("active",ctypes.c_uint32),("affinity",ctypes.c_size_t),("classes",ctypes.c_uint32*2),
                  ("io",ctypes.c_uint64*6),("memory",ctypes.c_size_t*4)]
    kernel=ctypes.WinDLL("kernel32",use_last_error=True)
    kernel.CreateJobObjectW.restype=ctypes.c_void_p
    kernel.CreateJobObjectW.argtypes=[ctypes.c_void_p,ctypes.c_wchar_p]
    kernel.SetInformationJobObject.argtypes=[ctypes.c_void_p,ctypes.c_int,ctypes.c_void_p,ctypes.c_uint32]
    kernel.AssignProcessToJobObject.argtypes=[ctypes.c_void_p,ctypes.c_void_p]
    kernel.CloseHandle.argtypes=[ctypes.c_void_p]
    job=kernel.CreateJobObjectW(None,None)
    if not job: return lambda: None   # only an extra safeguard, so carry on without it
    limits=Limits(flags=0x2000)   # JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
    if kernel.SetInformationJobObject(job,9,ctypes.byref(limits),ctypes.sizeof(limits)):
        kernel.AssignProcessToJobObject(job,int(process._handle))
    return lambda: kernel.CloseHandle(job)


def folder_size(folder):
    """Bytes written so far. Files can move while Orbis finishes them."""
    total=0
    for parent,_,names in os.walk(folder):
        for name in names:
            try: total+=os.stat(os.path.join(parent,name)).st_size
            except OSError: pass
    return total


def identity(path):
    st = path.stat()
    return st.st_size, st.st_mtime_ns, st.st_ino


def check_cancel(cancel):
    if cancel.is_set(): raise Cancelled("Installation cancelled. Existing game files were preserved.")


def read_integrity_report(source, cancel):
    """Parse Orbis's streamed JSON, discarding individual checks after parsing.

    The checks array grows with every PFS block, not just the number of files.
    Keep memory bounded per value rather than imposing a total report limit.
    Summary/status/readability still govern whether installation can proceed.
    """
    reader=codecs.getreader("utf-8")(source)
    decoder=json.JSONDecoder()
    buffer=""; eof=False

    def fill():
        nonlocal buffer,eof
        check_cancel(cancel)
        chunk=reader.read(65536)
        buffer+=chunk
        eof=not chunk
        if len(buffer)>32*1024*1024:
            raise InstallError("An individual extractor report value exceeded its size limit.")

    def peek():
        nonlocal buffer
        buffer=buffer.lstrip()
        while not buffer and not eof:
            fill();buffer=buffer.lstrip()
        return buffer[:1]

    def take(token):
        nonlocal buffer
        if peek()!=token: raise InstallError("The extractor returned an invalid integrity report.")
        buffer=buffer[1:]

    def value():
        nonlocal buffer
        peek()
        while True:
            try:
                result,end=decoder.raw_decode(buffer)
                # A number may continue into the next chunk.
                if end==len(buffer) and not eof:
                    fill();continue
                buffer=buffer[end:]
                return result
            except json.JSONDecodeError:
                if eof: raise InstallError("The extractor returned a truncated or invalid integrity report.")
                fill()

    report={};seen=set()
    take('{')
    if peek()!='}':
        while True:
            key=value()
            if not isinstance(key,str) or key in seen:
                raise InstallError("The extractor returned invalid or duplicate report fields.")
            seen.add(key);take(':')
            if key=='checks':
                take('[')
                if peek()!=']':
                    while True:
                        check_cancel(cancel)
                        if not isinstance(value(),dict):
                            raise InstallError("The extractor returned an invalid integrity check.")
                        if peek()==']': break
                        take(',')
                take(']')
            else:
                report[key]=value()
            if peek()=='}': break
            take(',')
    take('}')
    if peek(): raise InstallError("The extractor returned trailing report data.")
    if report.get('schema_version')!=1 or 'checks' not in seen:
        raise InstallError("The extractor returned an unsupported integrity report.")
    return report


@contextmanager
def locked_package(path):
    """Prevent replacement/writes during validation and extraction on Windows."""
    if os.name != "nt":
        with path.open("rb"): yield
        return
    import ctypes
    from ctypes import wintypes
    api=ctypes.WinDLL("kernel32",use_last_error=True)
    api.CreateFileW.argtypes=[wintypes.LPCWSTR,wintypes.DWORD,wintypes.DWORD,ctypes.c_void_p,wintypes.DWORD,wintypes.DWORD,wintypes.HANDLE]
    api.CreateFileW.restype=wintypes.HANDLE
    api.CloseHandle.argtypes=[wintypes.HANDLE]
    handle=api.CreateFileW(str(path),0x80000000,1,None,3,0x80,None)
    if handle == wintypes.HANDLE(-1).value:
        raise InstallError("Cannot lock the PKG for reading. Finish downloading/copying it and close tools using it.")
    try: yield
    finally: api.CloseHandle(handle)


class Orbis:
    def __init__(self, folder=None, log=None):
        self.log=log or (lambda line: None)
        folder=Path(folder or (ROOT/"tools/orbis" if (ROOT/"tools/orbis").is_dir() else ROOT/"gow3_pc/out/orbis"))
        self.exe=folder/"orbis.exe"
        try:
            self.manifest=json.loads((folder/"manifest.json").read_text())
            if hashlib.sha256(self.exe.read_bytes()).hexdigest()!=self.manifest["sha256"]:
                raise InstallError("The bundled extractor failed its SHA-256 check. Re-extract the launcher bundle.")
        except (OSError,ValueError,KeyError) as exc:
            raise InstallError("Bundled PKG extractor is missing or invalid. Re-extract the full launcher bundle.") from exc

    def run(self, args, cancel, progress, phase, *, as_json=True, measure=None):
        check_cancel(cancel)
        # Files avoid pipe deadlocks and keep the streamed integrity report off RAM
        # until completion. The GUI only touches Tk on its main thread.
        with tempfile.TemporaryFile() as output, tempfile.TemporaryFile() as errors:
            self.log(f"orbis.exe: {phase}")
            p=subprocess.Popen([str(self.exe),*map(str,args)],stdout=output if as_json else subprocess.PIPE,stderr=subprocess.PIPE,
                stdin=subprocess.DEVNULL,creationflags=subprocess.CREATE_NO_WINDOW if os.name=="nt" else 0)
            release=end_with_us(p)
            def drain(pipe, capture):
                decoder=codecs.getincrementaldecoder("utf-8")("replace"); pending=""
                try:
                    while chunk:=pipe.read1(4096):
                        capture.write(chunk)
                        pending+=decoder.decode(chunk).replace("\r","\n")
                        while "\n" in pending:
                            line,pending=pending.split("\n",1)
                            if line.strip(): self.log(line[:4000])
                        if len(pending)>4000: self.log(pending[:4000]);pending=pending[4000:]
                    pending+=decoder.decode(b"",final=True)
                    if pending.strip(): self.log(pending[:4000])
                finally: pipe.close()
            readers=[threading.Thread(target=drain,args=(p.stderr,errors),daemon=True)]
            if not as_json: readers.append(threading.Thread(target=drain,args=(p.stdout,output),daemon=True))
            for reader in readers: reader.start()
            try:
                fraction=None;next_look=0
                while p.poll() is None:
                    check_cancel(cancel)
                    if measure and time.monotonic()>=next_look:
                        # A file that is just being renamed can be missing from one measurement.
                        fraction=max(fraction or 0,measure());next_look=time.monotonic()+1
                    progress(phase,fraction); cancel.wait(.2)
                for reader in readers: reader.join()
                check_cancel(cancel)
                output.seek(0); errors.seek(0)
                detail=errors.read(8192).decode("utf-8",errors="replace")
                if as_json and args[0]=='verify' and '--integrity' in args:
                    progress("Reading integrity verification results",None)
                    data=read_integrity_report(output,cancel)
                elif as_json:
                    raw=output.read(32*1024*1024+1)
                    if len(raw)>32*1024*1024: raise InstallError("Extractor metadata report exceeded its size limit.")
                    data=json.loads(raw) if raw else {}
                else:
                    data={}
                if data.get("summary"):
                    summary=data["summary"]
                    self.log(f"Integrity results: {summary.get('digests',0)} digests, {summary.get('macs',0)} filesystem checks, "
                             f"{summary.get('failed',0)} failed, {summary.get('unavailable',0)} unavailable.")
                self.log(f"orbis.exe finished (exit {p.returncode}).")
                # Exit 3 can mean a readable filesystem with an omitted metadata
                # entry. The installer validates the exact omissions and byte count.
                if p.returncode==3 and as_json and args[0]=='verify' and '--integrity' in args:
                    return data
                if p.returncode:
                    message=data.get("error") or "; ".join(data.get("warnings",[])) or detail
                    if args[0]!="extract" and ("key" in message.lower() or "decrypt" in message.lower()):
                        raise WrongPackage("This encrypted PKG cannot be unpacked by the included tool. Choose a supported package or use an already-extracted game folder. Nothing was installed.") from InstallError(message)
                    if args[0]=="verify" and data.get("summary"):   # checked and failed, not a crash or a read error
                        raise WrongPackage("Package integrity verification failed or was incomplete. Nothing was installed. Details are in analysis/pkg-install.log.") from InstallError(message or "Incomplete verification")
                    raise InstallError(message.strip()[:1800] or f"Extractor failed (exit {p.returncode}).")
                return data
            except json.JSONDecodeError as exc:
                raise InstallError("The extractor returned an invalid report.") from exc
            finally:
                if p.poll() is None: p.terminate()
                try: p.wait(timeout=5)
                except subprocess.TimeoutExpired: p.kill(); p.wait()
                for reader in readers: reader.join()
                release()


@dataclass(frozen=True)
class Plan:
    package: Path
    stamp: tuple
    kind: str
    version: str
    files: tuple
    unpacked: int
    required: int
    optional_metadata: tuple = ()

    @property
    def directory(self): return "CUSA00552" + ("-patch" if self.kind=="update" else "")


def package_kind(report, size):
    if report.get("schema_version")!=1 or report.get("warnings"):
        raise WrongPackage("Package metadata is incomplete or unsupported.")
    app=report.get("application") or {}; header=report.get("metadata") or {}
    if app.get("title_id")!="CUSA00552" or header.get("title_id")!="CUSA00552":
        raise WrongPackage("This build supports The Last of Us Remastered CUSA00552 only.")
    if app.get("content_id")!=CONTENT_ID or header.get("content_id")!=CONTENT_ID:
        raise WrongPackage("The package content ID does not match this game.")
    if header.get("pkg_size")!=size:
        raise WrongPackage("PKG length does not match its header. The file may be truncated or modified.")
    category,version=app.get("category"),app.get("app_version")
    if (category,version)==("gd","01.00"): return "base",version
    if (category,version)==("gp","01.11"): return "update",version
    raise WrongPackage(f"Unsupported package: category {category}, version {version}. Use base 1.00 or update 1.11.")


def file_inventory(report):
    if report.get("schema_version")!=1 or report.get("warnings"):
        raise WrongPackage("The full package filesystem is unavailable; metadata-only extraction cannot install the game.")
    files=[]; seen=set()
    for item in report.get("items",[]):
        name=item.get("path")
        # Non-file internal PKG entries have no extraction path.
        if name is None: continue
        win=PureWindowsPath(name)
        parts=name.replace("\\","/").split("/")
        if (not name or win.drive or win.root or any(p in ("",".","..") or p.endswith(("."," ")) or
                any(c in p for c in ':<>"|?*') or any(ord(c)<32 for c in p) or
                (os.path.isreserved(p) if hasattr(os.path,"isreserved") else PureWindowsPath(p).is_reserved()) for p in parts)):
            raise InstallError("Package contains an unsafe Windows filename.")
        key="/".join(parts).casefold()
        if key in seen: raise InstallError("Package contains conflicting filenames.")
        seen.add(key)
        if item.get("kind")=="file":
            size=item.get("size")
            if type(size) is not int or size<0: raise InstallError("Invalid extracted file size.")
            files.append(("/".join(parts),size))
    names={name.casefold() for name,_ in files}
    if not {"eboot.bin","sce_sys/param.sfo"} <= names:
        raise WrongPackage("Package is missing the game executable or PARAM.SFO.")
    return tuple(files)


def inspect(package, runner, cancel, progress):
    package=Path(package).resolve(strict=True)
    with locked_package(package):
        stamp=identity(package)
        with package.open("rb") as source:
            if source.read(4)!=b"\x7fCNT" or stamp[0]<4096:
                raise WrongPackage("This is not a complete PS4 PKG (invalid magic/header).")
        info=runner.run(["info",package,"--json"],cancel,progress,"Reading package details")
        kind,version=package_kind(info,stamp[0])
        listing=runner.run(["list",package,"--json"],cancel,progress,"Reading extracted file sizes")
        files=file_inventory(listing)
        total=sum(size for _,size in files)
        # Orbis can need an extra copy of the largest file on non-atomic filesystems.
        # Include allocation overhead and leave a 1 GiB / 5% working-space margin.
        required=total+max(size for _,size in files)+max(GIB,total//20)+len(files)*65536
        if identity(package)!=stamp: raise InstallError("PKG changed while it was being inspected.")
        optional=tuple(item['path'] for item in listing.get('items',[]) if
                       item.get('path')=='sce_sys/license.info' and item.get('source')=='metadata'
                       and item.get('entry_id')==1025 and item.get('key_index')==2)
        return Plan(package,stamp,kind,version,files,total,required,optional)


def verified_omissions(plan, report):
    summary=report.get('summary',{});readable=report.get('readability') or {}
    skipped=readable.get('skipped',[])
    omitted={entry.get('path') for entry in skipped}
    allowed=(omitted <= set(plan.optional_metadata) and len(omitted)==len(skipped) and
             all(entry.get('reason')=='no decryption key for slot 2' for entry in skipped))
    expected_bytes=plan.unpacked-sum(size for name,size in plan.files if name in omitted)
    if (not allowed or report.get('error') or report.get('status')!=('incomplete' if omitted else 'complete') or
            summary.get('failed',1) or summary.get('unavailable',1) or summary.get('digests',0)<1 or
            readable.get('status')!=('incomplete' if omitted else 'passed') or
            readable.get('bytes')!=expected_bytes):
        raise WrongPackage('Full game-file integrity verification did not pass. Nothing was installed.')
    return omitted


def extraction_paths(files, omitted):
    """Select whole directories where possible, without selecting omitted files."""
    selected=set()
    for name,_ in files:
        if name in omitted: continue
        parts=name.split('/')
        for end in range(1,len(parts)+1):
            prefix='/'.join(parts[:end])
            if not any(path==prefix or path.startswith(prefix+'/') for path in omitted):
                selected.add(prefix);break
    return sorted(selected)


def installation_parent(root):
    root=Path(root).resolve(strict=True)
    if managed() and root != data_root(ROOT).resolve(strict=True):
        raise InstallError("Install packages in the RecompLauncher data folder.")
    return root


def destination(plan, root):
    root=installation_parent(root)
    if not root.is_dir(): raise InstallError("Choose an existing installation parent folder.")
    target=root/plan.directory
    if target.exists() or target.is_symlink():
        raise InstallError(f"{target} already exists. Choose another parent folder or use the existing installation.")
    free=shutil.disk_usage(root).free
    if free<plan.required:
        raise InstallError(f"Not enough free space: need {gib(plan.required)}, available {gib(free)} on {root.anchor}.")
    return root,target,free


INVALID_HASH = "Use exactly 64 characters (0–9, A–F) for SHA-256. If you don’t have a trusted checksum, leave it blank."
SKIP_HASH = "Warning: No checksum supplied. Skipping the whole-file SHA-256 check. Package integrity checks still run."


def normalize_hash(value):
    value = value.strip()
    if value and not re.fullmatch(r"[a-fA-F0-9]{64}", value):
        raise InstallError(INVALID_HASH)
    return value.lower()


def install(plan, root, runner, cancel, progress, expected_hash=""):
    expected_hash = normalize_hash(expected_hash)
    root=installation_parent(root)   # before anything is cleaned up there
    with only_installer(root):
        clear_unfinished(root)
        return _install(plan, root, runner, cancel, progress, expected_hash)


def _install(plan, root, runner, cancel, progress, expected_hash):
    root,target,_=destination(plan,root)
    stage=None
    with locked_package(plan.package):
        if identity(plan.package)!=plan.stamp:
            raise InstallError("PKG changed since inspection. Select it again.")
        check_cancel(cancel)
        sha = None
        if expected_hash:
            digest=hashlib.sha256(); done=0
            with plan.package.open("rb") as source:
                while chunk:=source.read(8*1024*1024):
                    check_cancel(cancel);digest.update(chunk);done+=len(chunk)
                    progress("Calculating package SHA-256",done/plan.stamp[0])
            sha=digest.hexdigest()
            if sha!=expected_hash: raise InstallError("SHA-256 mismatch. Nothing was installed.")
        else:
            progress(SKIP_HASH, None)
        report=runner.run(["verify",plan.package,"--integrity","--json"],cancel,progress,"Checking stored hashes and filesystem integrity")
        omitted=verified_omissions(plan,report)
        summary=report['summary']
        if omitted:
            progress('Integrity passed for game files; optional license.info metadata is unavailable',None)
        # Recheck after hashing/validation: other applications may consume disk space.
        destination(plan,root);check_cancel(cancel)
        stage=root/("."+plan.directory+".install-"+uuid.uuid4().hex)
        stage.mkdir()
        try:
            args=["extract",plan.package,"--output",stage]
            if omitted:
                for path in extraction_paths(plan.files,omitted): args.extend(['--path',path])
            runner.run(args,cancel,progress,"Extracting game files",as_json=False,
                       measure=lambda: min(1,folder_size(stage)/max(1,plan.unpacked)))
            for name,size in plan.files:
                if name in omitted: continue
                check_cancel(cancel)
                path=stage/name
                if not path.is_file() or path.is_symlink() or path.stat().st_size!=size:
                    raise InstallError(f"Extracted file is missing or has the wrong size: {name}")
            # This manifest is an audit record, not a publisher-authenticity assertion.
            (stage/"install-receipt.json").write_text(json.dumps({"title_id":"CUSA00552","kind":plan.kind,
                "version":plan.version,"package_size":plan.stamp[0],"sha256":sha,
                "expected_sha256_matched":bool(expected_hash),"integrity":summary,
                "omitted_optional_metadata":report['readability'].get('skipped',[]),
                "extractor":runner.manifest,"installed_at":time.time()},indent=2),encoding="utf-8")
            check_cancel(cancel)
            progress("Finishing installation",None)
            for attempt in range(50):
                check_cancel(cancel)
                if target.exists(): raise InstallError("Destination appeared during installation; it was left untouched.")
                try:
                    stage.rename(target)  # same-volume rename, no replacement on Windows
                    break
                except PermissionError:
                    # Windows scanners can briefly retain directory handles after extraction.
                    if os.name!="nt" or attempt==49: raise
                    cancel.wait(.2)
            stage=None
            progress("Installation complete",1)
            return target
        finally:
            # Only remove this run's newly-created staging directory, never a game folder.
            if stage is not None and stage.exists():
                resolved=stage.resolve()
                if resolved.parent!=root or resolved!=stage or not stage.name.startswith("."+plan.directory+".install-"):
                    raise InstallError("Unexpected staging path; automatic cleanup was refused.")
                shutil.rmtree(stage)
# Stragglers Online changes on 2026-11-16, 2026-12-21, 2026-12-25. See CHANGES.md.
