"""Extract the four lifted job-scan functions, with their hook slots, verbatim from the live lift into one TU.

usage: python3 -I extract_hot.py <out hot.cpp> [<recompiled dir>]    (default <repo>/work/port-switch/recompiled)

Each function is `void func_X_lifted(...) { ... }` followed by the lifter's hook entry (static slot, ppu_hook_register,
`void func_X(ctx) { slot ? slot(ctx, func_X_lifted) : func_X_lifted(ctx) }`), exactly as ppu_fastpath._hook_entry wrote
them; the chunk preamble (helpers, PPU_MM_SNAP macros) is the first chunk's, up to its first function.  A SHA-1 per block
goes next to the output, so that a re-lift that changes one is visible.  Stops if a function is not in the hook form
(a lift without switch/hooks-switch.txt).
"""
import hashlib
import sys
from pathlib import Path

REC = Path(sys.argv[2]) if len(sys.argv) > 2 else Path(__file__).resolve().parents[5] / "work" / "port-switch" / "recompiled"
WANT = [
    ("func_0038ABF8", "ppu_recomp_007.cpp"),
    ("func_00032F24", "ppu_recomp_000.cpp"),
    ("func_00323D8C", "ppu_recomp_006.cpp"),
    ("func_0029A8EC", "ppu_recomp_005.cpp"),
]
out = Path(sys.argv[1])
pre = (REC / "ppu_recomp_007.cpp").read_text().split("\n")
first = next(i for i, l in enumerate(pre) if l.startswith("void func_"))
body = ["\n".join(pre[:first]) + "\n"]
sums = ["preamble ppu_recomp_007.cpp:1-%d sha1 %s" % (first, hashlib.sha1("\n".join(pre[:first]).encode()).hexdigest())]
cache = {}
for fn, fname in WANT:
    lines = cache.setdefault(fname, (REC / fname).read_text().split("\n"))
    start = next(i for i, l in enumerate(lines) if l.startswith("void %s_lifted(" % fn))
    end = next(i for i in range(start, len(lines)) if lines[i] == "}")
    entry = lines[end + 1:end + 4]
    if not (entry[0].startswith("static ppu_hook_fn volatile") and entry[1].startswith("static const int s_ppu_hook_") and
            entry[2].startswith("void %s(ppu_context* ctx) { ppu_hook_fn _h" % fn)):
        sys.exit("%s has no hook entry after its body: %r" % (fn, entry))
    text = "\n".join(lines[start:end + 4]) + "\n"
    sums.append("%s %s:%d-%d sha1 %s" % (fn, fname, start + 1, end + 4, hashlib.sha1(text.encode()).hexdigest()))
    body.append(text)
out.write_text("\n".join(body))
(out.parent / (out.name + ".sha1")).write_text("\n".join(sums) + "\n")
print("\n".join(sums))
