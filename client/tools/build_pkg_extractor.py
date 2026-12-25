"""Build the pinned MIT/Apache Orbis CLI and collect its dependency notices."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess

ROOT=Path(__file__).resolve().parents[1]
REVISION="acf5f5d64cd5095fd6227cafe995863c7750b833"
URL="https://github.com/Antti/orbis"
# Our changes to the pinned source, applied for the build and taken out again.
PATCHES=sorted((ROOT/"tools/patches").glob("orbis-*.patch"))


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source",type=Path,default=ROOT/"analysis/orbis-installer")
    args=parser.parse_args();source=args.source.resolve()
    if not source.exists():
        subprocess.run(["git","clone","--no-checkout",URL,str(source)],check=True)
        subprocess.run(["git","checkout","--detach",REVISION],cwd=source,check=True)
    revision=subprocess.check_output(["git","rev-parse","HEAD"],cwd=source,text=True).strip()
    if revision!=REVISION or subprocess.check_output(["git","diff","--name-only"],cwd=source,text=True).strip():
        raise SystemExit("Extractor source must be clean at the pinned revision: "+REVISION)
    env=os.environ.copy()
    env["RUSTFLAGS"]=" ".join(f"--remap-path-prefix={p}={label}" for path,label in [(ROOT,"repo"),(Path.home(),"user")] for p in (str(path),path.as_posix()))+" -C strip=debuginfo"
    applied=[]
    try:
        for patch in PATCHES:
            subprocess.run(["git","apply","--whitespace=nowarn",str(patch)],cwd=source,check=True)
            applied.append(patch)
        subprocess.run(["cargo","build","--release","--locked","-p","orbis-cli","--bin","orbis"],cwd=source,env=env,check=True)
    finally:
        for patch in reversed(applied):
            subprocess.run(["git","apply","--reverse","--whitespace=nowarn",str(patch)],cwd=source,check=True)
    out=ROOT/"gow3_pc/out/orbis";out.mkdir(parents=True,exist_ok=True)
    shutil.copy2(source/"target/release/orbis.exe",out/"orbis.exe")
    notices=out/"licenses";notices.mkdir(exist_ok=True)
    tree=subprocess.check_output(["cargo","tree","--locked","-p","orbis-cli","--edges","normal","--prefix","none","--format","{p}"],cwd=source,text=True)
    registry=Path(os.environ.get("CARGO_HOME",str(Path.home()/".cargo")))/"registry/src"
    packages=sorted(set(re.findall(r"^([\w-]+) v([^\s]+)",tree,re.M)))
    for name,version in packages:
        paths=[source/name] if (source/name/"Cargo.toml").is_file() else list(registry.glob(f"*/{name}-{version}"))
        for path in paths:
            files=[p for p in path.iterdir() if p.name.upper().startswith(("LICENSE","COPYING","NOTICE"))]
            if not files and (source/name).is_dir(): files=[source/"LICENSE-MIT",source/"LICENSE-APACHE"]
            for file in files:
                dest=notices/(name+"-"+version)/file.name;dest.parent.mkdir(parents=True,exist_ok=True)
                if file.is_dir(): shutil.copytree(file,dest,dirs_exist_ok=True)
                else: shutil.copy2(file,dest)
    for name in ("LICENSE-MIT","LICENSE-APACHE"):
        shutil.copy2(source/name,out/name)
    (out/"THIRD-PARTY.txt").write_text("Orbis source: "+URL+"\nRevision: "+REVISION+"\nChanged by Stragglers: "+(", ".join(p.name for p in PATCHES) or "no")+"\nLicense: MIT OR Apache-2.0\nDependency notices: licenses/\n\n"+"\n".join(n+" "+v for n,v in packages),encoding="utf-8")
    manifest={"repository":URL,"revision":revision,"license":"MIT OR Apache-2.0",
              "patches":{p.name:hashlib.sha256(p.read_bytes().replace(b"\r\n",b"\n")).hexdigest() for p in PATCHES},
              "sha256":hashlib.sha256((out/"orbis.exe").read_bytes()).hexdigest()}
    (out/"manifest.json").write_text(json.dumps(manifest,indent=2),encoding="utf-8")
    print("Built and pinned extractor:",out)


if __name__=="__main__":main()
# Stragglers Online changes on 2026-11-16, 2026-12-25. See CHANGES.md.
