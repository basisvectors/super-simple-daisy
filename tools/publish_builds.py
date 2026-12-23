#!/usr/bin/env python3
"""publish_builds.py — build every firmware branch and refresh the web flasher.

Every local branch named firmware/* is checked out into a temporary git
worktree, built with make, and its .bin copied into docs/firmware/. The
flasher page (docs/index.html) lists whatever docs/firmware/manifest.json
names, so a new firmware branch shows up in the flasher after the next run.

Per branch the script reads:
  <folder>/Makefile        TARGET, and APP_TYPE (BOOT_NONE = internal flash,
                           BOOT_SRAM / BOOT_QSPI = needs the Daisy bootloader)
  <folder>/firmware.json   optional {"name", "summary"} shown in the flasher;
                           falls back to the README's first heading

Usage (from anywhere inside the repo):
  python3 tools/publish_builds.py
  git add docs && git commit -m "Update flasher builds" && git push

libDaisy and DaisySP are taken from the folder this repo sits in
(DaisyExamples/), or from $LIBDAISY_DIR / $DAISYSP_DIR. Build them first:
  make -C ../libDaisy && make -C ../DaisySP
"""

import datetime
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = subprocess.run(["git", "rev-parse", "--show-toplevel"], capture_output=True,
                      text=True, check=True).stdout.strip()
PARENT = os.path.dirname(ROOT)
LIBDAISY = os.path.abspath(os.environ.get("LIBDAISY_DIR", os.path.join(PARENT, "libDaisy")))
DAISYSP = os.path.abspath(os.environ.get("DAISYSP_DIR", os.path.join(PARENT, "DaisySP")))
OUT = os.path.join(ROOT, "docs", "firmware")

INTERNAL_ADDRESS = 0x08000000
QSPI_ADDRESS = 0x90040000
BOOTLOADER = "dsy_bootloader_v6_2-intdfu-10ms.bin"  # 10 ms: no 2 s boot delay


def git(*args, cwd=ROOT):
    return subprocess.run(["git", *args], cwd=cwd, capture_output=True, text=True,
                          check=True).stdout.strip()


def sha256(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def make_var(makefile, name, default=None):
    m = re.search(rf"^\s*{name}\s*[:?]?=\s*(\S+)", makefile, re.M)
    return m.group(1) if m else default


def readme_title(folder):
    path = os.path.join(folder, "README.md")
    if os.path.exists(path):
        for line in open(path, encoding="utf-8"):
            if line.startswith("# "):
                return line[2:].strip()
    return os.path.basename(folder)


def main():
    for lib in (LIBDAISY, DAISYSP):
        if not os.path.isdir(lib):
            sys.exit(f"missing {lib} (set LIBDAISY_DIR / DAISYSP_DIR)")
    shared = set(git("ls-tree", "--name-only", "main").split())
    branches = git("for-each-ref", "--format=%(refname:short)", "refs/heads/firmware/").split()
    if not branches:
        sys.exit("no firmware/* branches found")

    os.makedirs(OUT, exist_ok=True)
    firmwares = []
    tmp = tempfile.mkdtemp(prefix="ssd-build-")
    try:
        for branch in branches:
            slug = branch.split("/", 1)[1]
            wt = os.path.join(tmp, slug)
            git("worktree", "add", "--detach", "--force", wt, branch)
            try:
                folders = [d for d in git("ls-tree", "-d", "--name-only", branch).split()
                           if d not in shared]
                if len(folders) != 1:
                    print(f"skip {branch}: expected one firmware folder, found {folders}")
                    continue
                folder = os.path.join(wt, folders[0])
                makefile = open(os.path.join(folder, "Makefile")).read()
                target = make_var(makefile, "TARGET")
                app_type = make_var(makefile, "APP_TYPE", "BOOT_NONE")
                print(f"building {branch} ({folders[0]}, {app_type}) ...", flush=True)
                build = subprocess.run(
                    ["make", "-C", folder, f"-j{os.cpu_count() or 4}",
                     f"LIBDAISY_DIR={LIBDAISY}/", f"DAISYSP_DIR={DAISYSP}/"],
                    capture_output=True, text=True)
                if build.returncode != 0:
                    print(build.stdout[-3000:], build.stderr[-3000:])
                    sys.exit(f"build failed: {branch}")

                binname = f"{slug}.bin"
                shutil.copyfile(os.path.join(folder, "build", f"{target}.bin"),
                                os.path.join(OUT, binname))
                meta = {}
                meta_path = os.path.join(folder, "firmware.json")
                if os.path.exists(meta_path):
                    meta = json.load(open(meta_path, encoding="utf-8"))
                needs_boot = app_type != "BOOT_NONE"
                firmwares.append({
                    "id": slug,
                    "name": meta.get("name") or readme_title(folder),
                    "summary": meta.get("summary", ""),
                    "branch": branch,
                    "folder": folders[0],
                    "commit": git("rev-parse", "--short", branch),
                    "file": binname,
                    "size": os.path.getsize(os.path.join(OUT, binname)),
                    "sha256": sha256(os.path.join(OUT, binname)),
                    "app_type": app_type,
                    "needs_bootloader": needs_boot,
                    "address": f"0x{(QSPI_ADDRESS if needs_boot else INTERNAL_ADDRESS):08X}",
                })
                print(f"  -> docs/firmware/{binname}  {firmwares[-1]['size']} B")
            finally:
                git("worktree", "remove", "--force", wt)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
        git("worktree", "prune")

    boot_src = os.path.join(LIBDAISY, "core", BOOTLOADER)
    shutil.copyfile(boot_src, os.path.join(OUT, "daisy-bootloader.bin"))
    bootloader = {
        "name": "Daisy bootloader v6.2",
        "file": "daisy-bootloader.bin",
        "source": f"libDaisy/core/{BOOTLOADER}",
        "size": os.path.getsize(boot_src),
        "sha256": sha256(boot_src),
        "address": f"0x{INTERNAL_ADDRESS:08X}",
    }

    keep = {f["file"] for f in firmwares} | {"daisy-bootloader.bin", "manifest.json"}
    for name in os.listdir(OUT):
        if name.endswith(".bin") and name not in keep:
            os.remove(os.path.join(OUT, name))
            print(f"removed stale {name}")

    manifest = {
        "generated": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "firmwares": sorted(firmwares, key=lambda f: f["name"].lower()),
        "bootloader": bootloader,
    }
    with open(os.path.join(OUT, "manifest.json"), "w", encoding="utf-8") as f:
        json.dump(manifest, f, indent=2, ensure_ascii=False)
        f.write("\n")
    print(f"wrote docs/firmware/manifest.json ({len(firmwares)} firmwares)")


if __name__ == "__main__":
    main()
