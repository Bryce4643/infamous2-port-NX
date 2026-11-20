"""patch_cull.py -- the hook and the check twin of the collision-query cull loop (switch/natives/job213_220_native.c), put into the lifted
modules jobmod_8fd02a060da4_ef430 (image 213, tree walk 0x103B8) and jobmod_cbb4b5c85d75_e59f8 (image 220, tree walk 0x6C64). Idempotent.

    python -I patch_cull.py <work/port-switch/spu>

Natives-switch.txt hooks function STARTS; this loop is a label inside the tree-walk function, so the hook is put in by text (the audio
natives' float blocks are done the same way, switch/natives/audio/patch_lifted.py). Per module it:
  1. checks the shape of the loop (labels in order, the region between the box test and the hit path has no call, store or channel op, its
     only exits are the two the native knows) and that its text, normalised for addresses, is the one the native was written and tested
     against (REGION_SHA256: both modules have the same text);
  2. runs liveness.py on the tree-walk function and stops unless the properties the fast-forward's exactness rests on still hold: the
     only register the skipped iterations write that is live at the loop head is r81, and the skipped path's inputs are the nine
     registers the native reads (r1 r23 r81 r82 r83 r84 r86 r87 r88);
  3. puts `{ int _ff = spu_native_entry(ctx, <head>u); if (_ff == 1) goto <head>; if (_ff == 2) goto <exit label>; if (_ff == 3) goto <hit path>; }`
     into the loop head, right after the branch that sends an entry without a matrix straight to the box test (an entry that is only compared costs the lifted
     code less than the call; the entries with a matrix are the ones to hand over): the native moves r81 on and the loop goes on at the head with the index it
     left (return 1; 0 = nothing done, the lifted code goes on with this entry); or, when every entry is skipped, sets r80 and
     the walk goes on at the loop's exit label (return 2); or, at a candidate, sets r81 and r80 and the walk goes on at the hit path's first label (return 3).
     r80 is the one register of the skipped iterations that is live at the exit, r80 and r81 the ones live at the hit path: step 2 proves both. The engine's
     matcher finds the native by the registered (image, head address);
  4. appends the twin, `int <module>_cull_twin(spu_context* ctx, uint32_t limit)`: the lifted statements of the region from the head,
     with the gotos that leave the region turned into returns (1 = the first candidate, before its code; 2 = the loop's exit; 3 = r81
     reached `limit` at the head after at least one entry). The native's check run (PS3_NATIVE_J213/J220 = 2) runs it on the real
     context and compares; the host test uses it too. It has no stores, and no hook.
Stops (exit 1) on any text it does not expect."""
import hashlib
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import liveness  # noqa: E402

MODS = [
    dict(module="jobmod_8fd02a060da4_ef430", func="000103B8", head=0x105B8, test=0x10550, cand=0x10718, exit=0x10828),
    dict(module="jobmod_cbb4b5c85d75_e59f8", func="00006C64", head=0x6DA0, test=0x6D38, cand=0x6F00, exit=0x7010),
]
REGION_SHA256 = "5ac53a03021816e50d576c86177d4eb4cc3a30055c541088346cd8d9e39fa6fe"   # of the normalised region text (set from the run, see below)
EXPECT_INPUTS = {1, 23, 81, 82, 83, 84, 86, 87, 88}
BEGIN = "/* ---- BEGIN cull twin (switch/natives/enemy/patch_cull.py, switch/natives/job213_220_native.c) ---- */"
END = "/* ---- END cull twin ---- */"


def lab(a):
    return "loc_%08X" % a


def norm(lines, head):
    """a region's text with addresses taken relative to the loop head, spec run numbers dropped, locals' ordinals dropped"""
    out = []
    for l in lines:
        l = re.sub(r'loc_([0-9A-F]{8})', lambda m: "loc_%+d" % (int(m.group(1), 16) - head), l)
        l = re.sub(r'spu_spec_fail\[\d+\]', 'spu_spec_fail[N]', l)
        l = re.sub(r'spu_spec_done_\d+', 'spu_spec_done_N', l)
        l = re.sub(r'speculative float run \d+', 'speculative float run N', l)
        l = re.sub(r'\bL(\d+)_\d+', r'L\1_k', l)
        out.append(l)
    return out


def patch(path, m):
    src = open(path, errors="replace").read()
    lines = src.split("\n")
    mod, fa = m["module"], m["func"]
    header = "void %s_spu_func_%s(spu_context* ctx) {" % (mod, fa)
    at = [i for i, l in enumerate(lines) if l == header]
    if len(at) != 1:
        sys.exit("FAIL: expected one definition of %s, found %d" % (header, len(at)))
    f0 = at[0]
    f1 = next(i for i in range(f0, len(lines)) if lines[i] == "}")
    pos = {}
    for i in range(f0, f1):
        mm = re.match(r'^(loc_[0-9A-F]{8}):', lines[i])
        if mm:
            pos[mm.group(1)] = i
    for k in ("head", "test", "cand", "exit"):
        if lab(m[k]) not in pos:
            sys.exit("FAIL: %s: no label %s in function %s" % (mod, lab(m[k]), fa))
    if not (pos[lab(m["test"])] < pos[lab(m["head"])] < pos[lab(m["cand"])] < pos[lab(m["exit"])]):
        sys.exit("FAIL: %s: the loop's labels are not in the expected order" % mod)
    key = "0x%Xu" % m["head"]
    hook = ("    { const int _ff = spu_native_entry(ctx, %s); if (_ff == 1) goto %s; if (_ff == 2) goto %s; if (_ff == 3) goto %s; }   /* collision-query cull fast-forward "
            "(switch/natives/job213_220_native.c): 1 = r81 moved on, 2 = every entry skipped, on to the loop's exit; 3 = a candidate, on to the hit path */"
            % (key, lab(m["head"]), lab(m["exit"]), lab(m["cand"])))
    # the region: from the box test to the hit path (the hook line, if present, is not part of the loop's text)
    r0, r1 = pos[lab(m["test"])], pos[lab(m["cand"])]
    region = [l for l in lines[r0:r1] if "spu_native_entry" not in l]
    text = "\n".join(region)
    for bad in ("spu_ls_write128", "_spu_func_", "spu_indirect_branch", "SPU_RET", "spu_wrch", "spu_rdch", "spu_mfc", "return"):
        if bad in text:
            sys.exit("FAIL: %s: the loop region contains `%s`: the fast-forward's model does not cover that" % (mod, bad))
    inside = {lab(m["test"]), lab(m["head"])} | {mm.group(1) for l in region for mm in [re.match(r'^(loc_[0-9A-F]{8}):', l)] if mm}
    outside = set()
    for l in region:
        for t in re.findall(r'goto (loc_[0-9A-F]{8});', l):
            if t not in inside:
                outside.add(t)
    if outside != {lab(m["cand"]), lab(m["exit"])}:
        sys.exit("FAIL: %s: the loop region leaves through %s, expected %s" % (mod, sorted(outside), sorted([lab(m["cand"]), lab(m["exit"])])))
    if not re.match(r'^\s+goto %s;$' % lab(m["test"]), region[-1]):
        sys.exit("FAIL: %s: the loop region does not end in a jump back to the box test" % mod)
    digest = hashlib.sha256("\n".join(norm(region, m["head"])).encode()).hexdigest()
    if REGION_SHA256 and digest != REGION_SHA256:
        sys.exit("FAIL: %s: the loop's text is not the one the native was written against (sha256 %s, want %s)" % (mod, digest, REGION_SHA256))
    # liveness: what the fast-forward's exactness rests on
    pr = liveness.prove(path, mod, fa, "%X" % m["head"], "%X,%X" % (m["cand"], m["exit"]), quiet=True)
    if pr["both"] != {81} or pr["flagged"] or not pr["inputs"] <= EXPECT_INPUTS or 81 not in pr["inputs"]:
        sys.exit("FAIL: %s: the skipped iterations no longer fit the fast-forward: written and live at the head %s, flagged %s, inputs %s" %
                 (mod, sorted(pr["both"]), pr["flagged"], sorted(pr["inputs"])))
    # the exit hand-over (native returns 2, the hook is `goto <exit>`): the only register the skipped iterations write that is live at the exit label is r80
    pe = liveness.prove(path, mod, fa, "%X" % m["exit"], "%X,%X" % (m["cand"], m["exit"]), quiet=True)
    if pr["written"] & pe["live"] != {80}:
        sys.exit("FAIL: %s: the skipped iterations write %s that are live at the loop exit; the native sets r80 only" % (mod, sorted(pr["written"] & pe["live"])))
    # the candidate hand-over: r80 and r81 are the only registers of an iteration up to its box test that are live at the hit path's first label
    pc = liveness.prove(path, mod, fa, "%X" % m["cand"], "%X,%X" % (m["cand"], m["exit"]), quiet=True)
    if pr["written"] & pc["live"] != {80, 81}:
        sys.exit("FAIL: %s: the iterations write %s that are live at the hit path; the native sets r80 and r81 only" % (mod, sorted(pr["written"] & pc["live"])))
    # 3. the hook, in the head right after the branch that sends an entry without a matrix straight to the box test (an entry that is only compared costs the lifted
    #    code ~120 aarch64 instructions, less than the call; the entries with a matrix, 400 and up, are where the native pays). Earlier forms of the hook are replaced.
    h = pos[lab(m["head"])]
    brx = re.compile(r'^\s+if \(ctx->gpr\[3\]\._u16\[0\] == 0\) goto %s;$' % lab(m["test"]))
    added = []
    mine = [i for i in range(h + 1, pos[lab(m["cand"])]) if "spu_native_entry(ctx, %s)" % key in lines[i]]
    if [i for i in range(h + 1, pos[lab(m["cand"])]) if "spu_native_entry" in lines[i] and i not in mine]:
        sys.exit("FAIL: %s: another hook in the loop" % mod)
    br = [i for i in range(h + 1, pos[lab(m["cand"])]) if brx.match(lines[i])]
    if len(br) != 1:
        sys.exit("FAIL: %s: expected one `if (r3 hw0 == 0) goto %s` in the loop head, found %d" % (mod, lab(m["test"]), len(br)))
    if not (len(mine) == 1 and mine[0] == br[0] + 1 and lines[mine[0]] == hook):
        for i in sorted(mine, reverse=True):
            del lines[i]
        br = [i for i in range(h + 1, pos[lab(m["cand"])]) if brx.match(lines[i])]
        lines.insert(br[0] + 1, hook)
        added.append("hook")
    # 4. the twin (rebuilt every time: the file's own copy is dropped first)
    if BEGIN in lines:
        b = lines.index(BEGIN)
        e = lines.index(END, b)
        del lines[b:e + 1]
    while lines and lines[-1] == "":
        lines.pop()
    decl = [l for l in lines[f0 + 1:f0 + 6] if l.startswith("    u128 ")]
    tw = [BEGIN,
          "/* The lifted loop's statements from the box test to the hit path, run from the loop head on the context's registers (they store",
          " * nothing): returns 1 at the first candidate, 2 at the loop's exit, 3 when r81 reaches `limit` at the head. */",
          "int %s_cull_twin(spu_context* ctx, uint32_t limit) {" % mod] + decl + ["    int first = 1;", "    goto %s;" % lab(m["head"])]
    for l in region:
        l2 = l.replace("goto %s;" % lab(m["cand"]), "return 1;").replace("goto %s;" % lab(m["exit"]), "return 2;")
        tw.append(l2)
        if l.startswith(lab(m["head"]) + ":"):
            tw.append("    if (!first && ctx->gpr[81]._u32[0] == limit) return 3;")
            tw.append("    first = 0;")
    tw += ["}", END]
    lines += [""] + tw + [""]
    added.append("twin")
    new = "\n".join(lines)
    if new != src:
        open(path, "w").write(new)
    print("%s: %s; region sha256 %s; liveness: written and live at the head = {r81}, skipped path inputs = %s" %
          (os.path.basename(os.path.dirname(path)), ("changed (" + ", ".join(added) + ")") if new != src else "already patched", digest,
           " ".join("r%d" % x for x in sorted(pr["inputs"]))))
    return digest


def main():
    spu = sys.argv[1]
    digests = set()
    for m in MODS:
        p = os.path.join(spu, m["module"], "spu_recomp.c")
        if not os.path.exists(p):
            sys.exit("FAIL: no lifted module " + p)
        digests.add(patch(p, m))
    if len(digests) != 1:
        sys.exit("FAIL: the two modules' loops differ (the native models one text)")


main()
