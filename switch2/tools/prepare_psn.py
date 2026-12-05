#!/usr/bin/env python3
"""Prepare the US PSN copy (NPUA80638) for the Switch 2 build, on Windows or Linux.

The port is built from the game's v1.04 code, which is the PSN copy's 01.03 (PPU-41a7d047...,
tools/rebuild_win.py). A PSN copy at 01.00 gets Sony's three PSN patches, installed in order like a
PS3 does, and its code is decrypted with the player's own license (.rap). No game content comes from
anywhere but the player's copy and Sony's update server.

    python switch2/tools/prepare_psn.py --game <NPUA80638 folder> --rap <the .rap> --rpcs3 <RPCS3 folder>

Writes (all gitignored, game-derived, never to be shared):
    work/psn-update/NPUA80638/   the patches 01.01 -> 01.03 merged (PARAM.SFO, USRDIR/...): laid over
                                 the base game when the SD card folder is made
    eboot/EBOOT_upd104.elf       the decrypted 01.03 EBOOT (checked against the PPU hash)
    work/fw/<module>.prx         liblv2, libsysmodule, libsre decrypted from RPCS3's firmware
Needs tools/ps3tool.py (taken from ../infamous2-port/tools if this checkout has none) and, for speed,
pycryptodome in the Python that runs ps3tool (--python).
"""
import argparse
import hashlib
import os
import shutil
import struct
import subprocess
import sys
import urllib.request

TITLE = "NPUA80638"
CONTENT_ID = "UP9000-NPUA80638_00-TRIALSHP06111244"
PPU_HASH = "PPU-41a7d047c573c78c0307506c9d1b52d15a66e4f5"
BASE = "http://b0.ww.np.dl.playstation.net/tppkg/np/NPUA80638/NPUA80638_T13/267aa9d5c0edcda7/"
# From https://a0.ww.np.dl.playstation.net/tpl/np/NPUA80638/NPUA80638-ver.xml (2026-12-05).
PATCHES = [
    ("01.01", 10362032, "dad76c6778da5c04e22b80d1b96acdb9189cae92", CONTENT_ID + "-A0101-V0100-PE.pkg"),
    ("01.02", 23580912, "391df0ae528565a1c9fa60ac6b9d51ebba49f0f4", CONTENT_ID + "-A0102-V0100-PE.pkg"),
    ("01.03", 112134688, "5780bc779a5a8430a157f1a85d3501709e95fa57", CONTENT_ID + "-A0103-V0100-PE.pkg"),
]
FW_MODULES = ("liblv2", "libsysmodule", "libsre")
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def say(s):
    print(s, flush=True)


def sony_sha1(path):
    """Sony's digest in <title>-ver.xml: SHA-1 of the package without its last 32 bytes."""
    size = os.path.getsize(path)
    h = hashlib.sha1()
    with open(path, "rb") as f:
        left = size - 32
        while left > 0:
            b = f.read(min(left, 1 << 20))
            if not b:
                break
            h.update(b)
            left -= len(b)
    return h.hexdigest()


def read_sfo(path):
    d = open(path, "rb").read()
    _, _, kt, dt, n = struct.unpack("<4sIIII", d[:20])
    out = {}
    for i in range(n):
        ko, fmt, ln, _, do = struct.unpack("<HHIII", d[20 + i * 16:36 + i * 16])
        k = d[kt + ko:d.index(b"\0", kt + ko)].decode()
        v = d[dt + do:dt + do + ln]
        out[k] = struct.unpack("<I", v)[0] if fmt == 0x404 else v.rstrip(b"\0").decode(errors="replace")
    return out


def ppu_hash(path):
    b = open(path, "rb").read()
    phoff, = struct.unpack_from(">Q", b, 0x20)
    phentsize, phnum = struct.unpack_from(">HH", b, 0x36)
    sha = hashlib.sha1()
    for i in range(phnum):
        t, f, off, va, pa, fs, ms, al = struct.unpack_from(">IIQQQQQQ", b, phoff + i * phentsize)
        sha.update(struct.pack(">II", t, f))
        if t == 1 and ms:
            sha.update(struct.pack(">QQ", va, ms))
            sha.update(b[off:off + fs])
    return "PPU-" + sha.hexdigest()


def download(url, path, size, sha1):
    if os.path.isfile(path) and os.path.getsize(path) == size and sony_sha1(path) == sha1:
        say(f"  have {os.path.basename(path)}")
        return
    say(f"  downloading {os.path.basename(path)} ({size >> 20} MiB)")
    req = urllib.request.Request(url, headers={"User-Agent": "inFAMOUS2-port-setup"})
    tmp = path + ".part"
    with urllib.request.urlopen(req, timeout=60) as r, open(tmp, "wb") as f:
        shutil.copyfileobj(r, f, 1 << 20)
    if os.path.getsize(tmp) != size or sony_sha1(tmp) != sha1:
        raise SystemExit(f"{os.path.basename(path)}: size or SHA-1 does not match Sony's list")
    os.replace(tmp, path)


def merge_tree(src, dst):
    for base, _, files in os.walk(src):
        rel = os.path.relpath(base, src)
        os.makedirs(os.path.join(dst, rel), exist_ok=True)
        for name in files:
            shutil.copy2(os.path.join(base, name), os.path.join(dst, rel, name))


def ps3tool(py, tool, *args, env=None):
    r = subprocess.run([py, "-I", tool, *args], env=env)
    if r.returncode:
        raise SystemExit(f"ps3tool {args[0]} failed ({r.returncode})")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--game", required=True, help="the NPUA80638 folder (PARAM.SFO, USRDIR/EBOOT.BIN)")
    ap.add_argument("--rap", required=True, help=f"your license, {CONTENT_ID}.rap")
    ap.add_argument("--rpcs3", required=True, help="RPCS3's folder (dev_flash/sys/external with firmware 4.93)")
    ap.add_argument("--python", default=sys.executable, help="the Python that runs ps3tool (with pycryptodome)")
    a = ap.parse_args()
    if os.path.exists(a.python):
        a.python = os.path.abspath(a.python)

    sfo = read_sfo(os.path.join(a.game, "PARAM.SFO"))
    if sfo.get("TITLE_ID") != TITLE:
        raise SystemExit(f"{a.game} is {sfo.get('TITLE_ID')}, not {TITLE}")
    say(f"game {TITLE} version {sfo.get('APP_VER')}")

    tool = os.path.join(ROOT, "tools", "ps3tool.py")
    newer = os.path.join(os.path.dirname(ROOT), "infamous2-port", "tools", "ps3tool.py")
    if os.path.isfile(newer):
        tool = newer     # v0.6.4's ps3tool (pkg, decrypt, pup); the fork's copy is older
    work = os.path.join(ROOT, "work")
    dl = os.path.join(work, "sony-downloads")
    stage = os.path.join(work, "psn-stage")
    update = os.path.join(work, "psn-update", TITLE)
    os.makedirs(dl, exist_ok=True)

    say("1. Sony's PSN patches")
    for ver, size, sha1, name in PATCHES:
        download(BASE + name, os.path.join(dl, name), size, sha1)

    say("2. unpacked in order 01.01 -> 01.03")
    shutil.rmtree(update, ignore_errors=True)
    for ver, _, _, name in PATCHES:
        out = os.path.join(stage, ver)
        shutil.rmtree(out, ignore_errors=True)
        ps3tool(a.python, tool, "pkg", os.path.join(dl, name), out)
        # the package may unpack into a title folder or straight into its contents
        src = os.path.join(out, TITLE) if os.path.isdir(os.path.join(out, TITLE)) else out
        merge_tree(src, update)
    shutil.rmtree(stage, ignore_errors=True)
    v = read_sfo(os.path.join(update, "PARAM.SFO")).get("APP_VER")
    if v != "01.03":
        raise SystemExit(f"the merged update says {v}, not 01.03")
    say(f"  {update}: PARAM.SFO {v}")

    say("3. the 01.03 EBOOT decrypted with your license")
    os.makedirs(os.path.join(ROOT, "eboot"), exist_ok=True)
    elf = os.path.join(ROOT, "eboot", "EBOOT_upd104.elf")
    env = dict(os.environ, PS3_RAP_DIR=os.path.dirname(os.path.abspath(a.rap)))
    if os.path.basename(a.rap) != CONTENT_ID + ".rap":
        raise SystemExit(f"the license must be named {CONTENT_ID}.rap")
    ps3tool(a.python, tool, "decrypt", os.path.join(update, "USRDIR", "EBOOT.BIN"), elf, env=env)
    h = ppu_hash(elf)
    if h != PPU_HASH:
        raise SystemExit(f"{elf} is {h}, not the port's v1.04 code {PPU_HASH}")
    say(f"  {elf}: {h} ok")

    say("4. firmware modules from RPCS3")
    fw = os.path.join(work, "fw")
    os.makedirs(fw, exist_ok=True)
    ext = os.path.join(a.rpcs3, "dev_flash", "sys", "external")
    for m in FW_MODULES:
        ps3tool(a.python, tool, "decrypt", os.path.join(ext, m + ".sprx"), os.path.join(fw, m + ".prx"))
        say(f"  {m}.prx {os.path.getsize(os.path.join(fw, m + '.prx'))} bytes")
    say("done")


if __name__ == "__main__":
    main()
