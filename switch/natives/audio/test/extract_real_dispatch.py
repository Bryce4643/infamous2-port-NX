"""Cut the engine's real SPU dispatch code out of engine/runtime/spu/spu_channels.c, verbatim, for the audio natives' tests.

    python -I extract_real_dispatch.py <spu_channels.c> <out.inc> [proposal-dir]

The earlier tests of the audio natives replaced spu_native_entry with a stub and called the hook functions directly, so they
never noticed that the engine's own matcher (resident_ovl / image_id only) did not match a relocatable module. The tests now
build the engine's registry, native table, matcher (spu_native_entry, spu_native_reloc_running) and function lookup
(spu_register_function, spu_lookup, spu_lifted_lookup) from these very lines. Three blocks are copied, each between two anchor
lines that must each occur exactly once; the script exits 1 if an anchor moves or a statement the test mirrors (the resident-code
slot a GET fills, the reloc mark, the code_base a dispatch sets) is no longer in the file:

  1. the function registry:  `typedef void (*spu_fn)(spu_context*);`  ..  up to `/* Report a CROSS-IMAGE match`
  2. cross-image report, native table + matcher, spu_lookup: `static void spu_report_cross_image(` .. up to
     `/* Which image registered a function at this LS address`
  3. spu_lifted_lookup (the dispatch that makes a relocatable module's function resident: finds the slot, sets code_base):
     `spu_lifted_fn spu_lifted_lookup(const spu_context* ctx, uint32_t lsa)` .. its closing brace

The native table and matcher (from `/* Native rewrites of lifted functions` to the end of spu_native_entry) are meant to live in
engine/runtime/spu/spu_native_dispatch.inc, included by spu_channels.c, so a test can include the engine's file itself. Until that
file exists the script cuts the region out of spu_channels.c into spu_native_dispatch.inc next to <out.inc> (a copy; block 2 then
holds an `#include "spu_native_dispatch.inc"` in its place, exactly what the engine's file will look like), and with a
[proposal-dir] it writes the hunk for the coordinator there: spu_native_dispatch.inc and spu_channels.c.patch. Once the engine has
the file, spu_channels.c contains the include line, no copy is written and the test's -I engine/runtime/spu finds the real one.

The block text is hashed into the output's first comment, so a log of a test run says which version of the engine it ran.
"""
import difflib
import hashlib
import os
import re
import sys


def one(lines, pred, what):
    hit = [i for i, l in enumerate(lines) if pred(l)]
    if len(hit) != 1:
        sys.exit("FAIL: expected exactly one %s in spu_channels.c, found %d" % (what, len(hit)))
    return hit[0]


def main():
    src, out = sys.argv[1], sys.argv[2]
    lines = open(src, errors="replace").read().split("\n")
    b1s = one(lines, lambda l: l == "typedef void (*spu_fn)(spu_context*);", "spu_fn typedef")
    b1e = one(lines, lambda l: l.startswith("/* Report a CROSS-IMAGE match"), "'Report a CROSS-IMAGE match' comment")
    b2s = one(lines, lambda l: l.startswith("static void spu_report_cross_image("), "spu_report_cross_image")
    b2e = one(lines, lambda l: l.startswith("/* Which image registered a function at this LS address"), "'Which image registered' comment")
    b3s = one(lines, lambda l: l.startswith("spu_lifted_fn spu_lifted_lookup(const spu_context* ctx, uint32_t lsa)"), "spu_lifted_lookup")
    b3e = next(i for i in range(b3s, len(lines)) if lines[i] == "}")
    if not (b1s < b1e <= b2s < b2e and b2e < b3s):
        sys.exit("FAIL: the anchors are not in the expected order (%d %d %d %d %d)" % (b1s, b1e, b2s, b2e, b3s))
    blocks = [lines[b1s:b1e], lines[b2s:b2e], lines[b3s:b3e + 1]]
    outdir = os.path.dirname(os.path.abspath(out))
    inc_copy = os.path.join(outdir, "spu_native_dispatch.inc")
    if os.path.exists(inc_copy):
        os.remove(inc_copy)
    b2 = blocks[1]
    region = [i for i, l in enumerate(b2) if l.startswith("/* Native rewrites of lifted functions")]
    has_include = any(l.strip() == '#include "spu_native_dispatch.inc"' for l in b2)
    if has_include:
        proposal = None                                           # the engine already moved it: its file is the real one
    else:
        if len(region) != 1:
            sys.exit("FAIL: expected one '/* Native rewrites of lifted functions' comment in the extracted block, found %d" % len(region))
        e0 = next(i for i, l in enumerate(b2) if l.startswith("int spu_native_entry(spu_context* ctx, uint32_t addr)"))
        e1 = next(i for i in range(e0, len(b2)) if b2[i] == "}")
        native = b2[region[0]:e1 + 1]
        open(inc_copy, "w").write("/* spu_native_dispatch.inc -- the SPU native-rewrite table and its matcher, moved verbatim out of spu_channels.c\n"
                                  " * (included there in place; included by switch/natives/audio/test/ so the tests run the engine's own matcher). */\n"
                                  + "\n".join(native) + "\n")
        blocks[1] = b2[:region[0]] + ['#include "spu_native_dispatch.inc"'] + b2[e1 + 1:]
        proposal = (native, b2e)
    text = "\n".join("\n".join(b) for b in blocks)
    full = text
    if os.path.exists(inc_copy):
        full += "\n" + open(inc_copy).read()
    elif has_include:
        inc = os.path.join(os.path.dirname(os.path.abspath(src)), "spu_native_dispatch.inc")
        if not os.path.exists(inc):
            sys.exit("FAIL: spu_channels.c includes spu_native_dispatch.inc but %s does not exist" % inc)
        full += "\n" + open(inc).read()
    for need in ("int spu_native_entry(spu_context* ctx, uint32_t addr)", "spu_native_reloc_running(", "void spu_register_function(uint32_t addr, spu_fn fn)",
                 "spu_fn spu_lookup(uint32_t addr, int image_id)", "static unsigned char s_reloc_img[4096];", "int spu_native_register(int image_id, uint32_t addr, int (*fn)(spu_context*))"):
        if need not in full:
            sys.exit("FAIL: the extracted blocks lack: " + need)
    # statements the test mirrors by hand (a GET that makes a relocatable module resident; the reloc mark; code_base at dispatch)
    for need in ("ctx->resident_code[slot].lsa = lsa;", "ctx->resident_code[slot].size = o->span;",
                 "ctx->resident_code[slot].source_ea = ea;", "ctx->resident_code[slot].image_id = o->image_id;",
                 "ctx->resident_code[slot].reloc = (uint32_t)o->reloc;", "s_reloc_img[image_id] = 1;",
                 "((spu_context*)ctx)->code_base = ctx->resident_code[slot].lsa;"):
        if need not in "\n".join(lines):
            sys.exit("FAIL: spu_channels.c no longer has the statement the test mirrors: " + need)
    digest = hashlib.sha256(full.encode()).hexdigest()[:16]
    with open(out, "w") as f:
        f.write("/* extracted from engine/runtime/spu/spu_channels.c by extract_real_dispatch.py: sha256 %s, lines %d-%d, %d-%d, %d-%d */\n" %
                (digest, b1s + 1, b1e, b2s + 1, b2e, b3s + 1, b3e + 1))
        for i, b in enumerate(blocks):
            f.write("/* ---- block %d ---- */\n" % (i + 1))
            f.write("\n".join(b) + "\n")
    if len(sys.argv) > 3 and proposal:
        pdir = sys.argv[3]
        os.makedirs(pdir, exist_ok=True)
        import shutil
        if os.path.abspath(os.path.join(pdir, "spu_native_dispatch.inc")) != os.path.abspath(inc_copy):
            shutil.copy(inc_copy, os.path.join(pdir, "spu_native_dispatch.inc"))
        old = lines
        new = lines[:lines.index(proposal[0][0])] + ['#include "spu_native_dispatch.inc"'] + lines[lines.index(proposal[0][-1], lines.index(proposal[0][0])) + 1:]
        with open(os.path.join(pdir, "spu_channels.c.patch"), "w") as f:
            f.writelines(l + "\n" for l in difflib.unified_diff(old, new, "a/engine/runtime/spu/spu_channels.c", "b/engine/runtime/spu/spu_channels.c", lineterm="", n=2))
        print("proposal written to", pdir)
    print("real dispatch code extracted: sha256 %s (%d + %d + %d lines)%s" % (digest, len(blocks[0]), len(blocks[1]), len(blocks[2]),
          "; native table from a copy of the region (engine file not there yet)" if not has_include else "; native table from the engine's spu_native_dispatch.inc"))


main()
