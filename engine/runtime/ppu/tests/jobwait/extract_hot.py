"""Extract the lifted poll functions, verbatim, from the live lift into one translation unit.

usage: python3 -I extract_hot.py <out hot.cpp>   (reads <repo>/work/port-switch/recompiled)
The functions are copied byte for byte (a SHA-1 per function is written next to the output so a re-lift that changes
one is visible), preceded by `#include "ppu_recomp.h"` (the live lift's own header).
"""
import hashlib
import re
import sys
from pathlib import Path

REC = Path(__file__).resolve().parents[5] / "work" / "port-switch" / "recompiled"
WANT = {
    "func_0038B43C": "ppu_recomp_007.cpp",   # wait for a job-queue token (usleep(1) poll)
    "func_0038AAB8": "ppu_recomp_007.cpp",   # two-phase wait (inlined row check, then func_0054CE30)
    "func_0038AA14": "ppu_recomp_007.cpp",   # wait on func_0054CE30
    "func_0054CE30": "ppu_recomp_018.cpp",   # the ticket check AA14 and AAB8 phase 2 poll
    "func_0038ABF8": "ppu_recomp_007.cpp",   # the non-blocking check the scans call (used by the equivalence part of the test)
}
out = Path(sys.argv[1])
texts = {}
sums = []
_pre = (REC / "ppu_recomp_007.cpp").read_text().split("\n")
_first = next(i for i, l in enumerate(_pre) if l.startswith("void func_"))
body = ["\n".join(_pre[:_first]) + "\n"]    # the per-file preamble: includes, helpers and the PPU_MM_SNAP etc. macros
sums.append("preamble ppu_recomp_007.cpp:1-%d" % _first) if False else None
for fn, fname in WANT.items():
    if fname not in texts:
        texts[fname] = (REC / fname).read_text().split("\n")
    lines = texts[fname]
    start = next(i for i, l in enumerate(lines) if l.startswith(f"void {fn}("))
    end = next(i for i in range(start, len(lines)) if lines[i] == "}")
    text = "\n".join(lines[start:end + 1]) + "\n"
    sums.append(f"{fn} {fname}:{start + 1}-{end + 1} sha1 {hashlib.sha1(text.encode()).hexdigest()}")
    body.append(text)
out.write_text("\n".join(body))
(out.parent / (out.name + ".sha1")).write_text("\n".join(sums) + "\n")
print("\n".join(sums))
