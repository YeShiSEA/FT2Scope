#!/usr/bin/env python3
"""Collect the non-glibc shared-library closure of an ELF binary."""
import os
import re
import shutil
import subprocess
import sys

SKIP_PREFIXES = (
    "linux-vdso.so", "ld-linux", "libc.so", "libm.so", "libpthread.so",
    "libdl.so", "librt.so", "libutil.so", "libresolv.so", "libnsl.so",
    "libgcc_s.so",  # bundled explicitly below when present
)

def ldd(path):
    out = subprocess.check_output(["ldd", path], text=True, stderr=subprocess.DEVNULL)
    libs = []
    for line in out.splitlines():
        m = re.search(r"(\S+)\s+=>\s+(/\S+)", line)
        if m:
            libs.append((m.group(1), m.group(2)))
        else:
            m = re.match(r"\s*(/\S+)", line)
            if m:
                bn = os.path.basename(m.group(1))
                libs.append((bn, m.group(1)))
    return libs

def main():
    binary, dest = sys.argv[1], sys.argv[2]
    os.makedirs(dest, exist_ok=True)
    seen = set()
    queue = [binary]
    while queue:
        path = queue.pop(0)
        if path in seen or not os.path.exists(path):
            continue
        seen.add(path)
        for soname, lib in ldd(path):
            real = os.path.realpath(lib)
            if soname.startswith(SKIP_PREFIXES) or os.path.basename(real).startswith(SKIP_PREFIXES):
                continue
            target = os.path.join(dest, soname)
            if not os.path.exists(target):
                shutil.copy2(real, target)
                print("copy", soname)
            if real not in seen:
                queue.append(real)
    # libstdc++ / libgcc_s are not glibc core; bundle them if present.
    for name in ("libstdc++.so.6", "libgcc_s.so.1"):
        out = subprocess.run(["sh", "-c", "ldconfig -p | awk '/%s/{print $NF; exit}'" % re.escape(name)],
                             text=True, capture_output=True).stdout.strip()
        if out and os.path.exists(out) and not os.path.exists(os.path.join(dest, name)):
            shutil.copy2(os.path.realpath(out), os.path.join(dest, name))
            print("copy", name)

if __name__ == "__main__":
    main()
