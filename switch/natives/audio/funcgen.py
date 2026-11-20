"""funcgen.py -- turns one lifted SPU function into a native with the registers in locals (aud_dec_native.c's generated include).

    python -I funcgen.py gen <lifted spu_recomp.c> <function name> <module image> <out.inc>
    python -I funcgen.py sha <lifted spu_recomp.c> <function name>        the digest of the function's lifted text (patch_lifted.py checks it)

What it does. The lifted function keeps its 128 registers in ctx->gpr[] (memory the compiler must assume any call or store can change) and runs every
byte shuffle (shufb) through the engine's general helper, which decodes the control bytes on every call: ~14 AArch64 instructions for what is, in the
hot FFT passes, a lane permutation. The generated function is the SAME statements, text for text, with three mechanical changes:

  1. ctx->gpr[N] -> R[N], a local array indexed by constants only (the compiler keeps the values in registers); the registers the function reads are
     loaded from ctx at the start, every register it assigns anywhere is stored back at each exit (SPU_RET -> goto the exit), so the register file
     after the call is the lifted one in every register, not only the ABI-visible ones;
  2. the lifted code's per-site speculation counters (spu_spec_fail[K] < g_spu_spec_cap, spu_spec_fail[K]++) are dropped: the speculative path is always
     tried, and the exact (lean) path is taken whenever the speculative verdict fails, which is what the lifted code does too (the counters only stop
     speculating after repeated failures, a speed choice that never changes a result);
  3. spu_shufb(a, b, R[C]) where R[C] provably holds a constant from the module's own data (a forward dataflow over the function's control flow: the
     register's every reaching definition is `spu_ls_read128(ctx, ctx->code_base + (0xOFF))` of the SAME offset) and the control bytes form whole words
     (00 01 02 03 | 04 05 06 07 | ...): a lane shuffle of two vectors (SH). The native checks, once per call, that the local store holds exactly those
     constant quadwords (AUD_DEC_K) at code_base + offset, and declines otherwise.
Everything else (the float operations, the loads and stores, the integer operations, rotqby, cwd, ...) is the engine's own helper, applied to the same values in the same order.
A function with a call, an indirect branch, a channel access or any statement shape this script does not know stops it (exit 1)."""
import hashlib
import importlib.util
import os
import re
import sys


def blocktool():
    sys.dont_write_bytecode = True
    spec = importlib.util.spec_from_file_location("blocktool", os.path.join(os.path.dirname(os.path.abspath(__file__)), "blocktool.py"))
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


HOOK_MARK = ("spu_native_entry(", "{ extern int g_aud")


def function_text(lines, name):
    bt = blocktool()
    s, e = bt.function_lines(lines, name)
    return s, e


def digest_of(lines, name):
    bt = blocktool()
    s, e = bt.function_lines(lines, name)
    stmts = [l.strip() for l in lines[s + 1:e] if l.strip() and not any(h in l for h in HOOK_MARK)]
    return bt.digest(stmts), len(stmts)


RE_ASSIGN = re.compile(r"ctx->gpr\[(\d+)\] = ")
RE_CONST = re.compile(r"^\s*ctx->gpr\[(\d+)\] = spu_ls_read128\(ctx, ctx->code_base \+ \(0x([0-9A-Fa-f]+)\)\);$")
RE_LABEL = re.compile(r"^\s*(loc_[0-9A-F]+|spu_spec_done_\d+):")
RE_GOTO = re.compile(r"\bgoto (\w+);")
RE_SHUFB = re.compile(r"spu_shufb\((ctx->gpr\[\d+\]|L\d+_\d+), (ctx->gpr\[\d+\]|L\d+_\d+), ctx->gpr\[(\d+)\]\)")


def analyse(body, image):
    """per body line: the constant offset each register holds on entry to it (dict reg -> offset), None = unreached"""
    n = len(body)
    labels = {}
    for i, l in enumerate(body):
        m = RE_LABEL.match(l)
        if m:
            labels[m.group(1)] = i
    succ = []
    for i, l in enumerate(body):
        t = l.strip()
        tg = RE_GOTO.findall(l)
        for g in tg:
            if g not in labels:
                sys.exit("FAIL: line %d jumps to %s, which is not in the function" % (i, g))
        uncond = bool(re.match(r"^(goto \w+;|SPU_RET\(ctx\);)$", t))
        nxt = [] if uncond else ([i + 1] if i + 1 < n else [])
        succ.append(sorted(set([labels[g] for g in tg] + nxt)))
    state = [None] * n
    state[0] = {}
    work = [0]
    while work:
        i = work.pop()
        out = dict(state[i])
        l = body[i]
        m = RE_CONST.match(l)
        if m:
            out[int(m.group(1))] = int(m.group(2), 16)
        else:
            for r in RE_ASSIGN.findall(l):
                out.pop(int(r), None)
        for j in succ[i]:
            if state[j] is None:
                state[j] = dict(out)
                work.append(j)
            else:
                meet = {r: v for r, v in state[j].items() if out.get(r) == v}
                if meet != state[j]:
                    state[j] = meet
                    work.append(j)
    return state


def lane_pattern(image, off):
    q = image[off:off + 16]
    if len(q) != 16:
        return None
    idx = []
    for w in range(4):
        b = q[4 * w:4 * w + 4]
        if b[0] > 0x1C or b[0] % 4 or b[1] != b[0] + 1 or b[2] != b[0] + 2 or b[3] != b[0] + 3:
            return None
        idx.append(b[0] // 4)
    return idx


def generate(lifted, name, image_path, out_path):
    lines = open(lifted, errors="replace").read().split("\n")
    image = open(image_path, "rb").read()
    s, e = function_text(lines, name)
    d = next((i for i in range(s + 1, min(s + 4, e)) if lines[i].startswith("    u128 L")), None)
    if d is None:
        sys.exit("FAIL: %s does not start with the temporaries declaration" % name)
    decl = lines[d]
    body = [l for l in lines[d + 1:e] if not any(h in l for h in HOOK_MARK)]
    for i, l in enumerate(body):
        t = l.strip()
        if any(k in t for k in ("SPU_DIRECT", "spu_drain", "spu_rdch", "spu_wrch", "spu_indirect", "spu_halt", "spu_stop", "host_depth", "spu_img_restore", "spu_link")):
            sys.exit("FAIL: line %d of %s is a call or a channel / control operation (not a leaf): %s" % (i, name, t[:100]))
    state = analyse(body, image)
    used, assigned, folds, kuse = set(), set(), 0, {}
    out = []
    for i, l in enumerate(body):
        t = l
        for r in re.findall(r"ctx->gpr\[(\d+)\]", l):
            used.add(int(r))
        for r in RE_ASSIGN.findall(l):
            assigned.add(int(r))
        if re.search(r"if \(__builtin_expect\(spu_spec_fail\[\d+\] < g_spu_spec_cap, 1\)\) \{", t):
            t = re.sub(r"if \(__builtin_expect\(spu_spec_fail\[\d+\] < g_spu_spec_cap, 1\)\) \{", "{", t)
        if re.match(r"^\s*if \(spu_spec_fail\[\d+\] < 255\) spu_spec_fail\[\d+\]\+\+;\s*$", t):
            continue
        if "spu_spec_fail" in t:
            sys.exit("FAIL: line %d has a speculation counter this script does not know: %s" % (i, t.strip()[:100]))

        def fold(m):
            nonlocal folds
            c = int(m.group(3))
            off = state[i].get(c) if state[i] is not None else None
            if off is None:
                return m.group(0)
            idx = lane_pattern(image, off)
            if idx is None:
                return m.group(0)
            folds += 1
            kuse[off] = True
            return "SHUFW(%s, %s, %d, %d, %d, %d)" % (m.group(1), m.group(2), idx[0], idx[1], idx[2], idx[3])
        t = RE_SHUFB.sub(fold, t)
        t = re.sub(r"\bSPU_RET\(ctx\);", "goto aud_dec_exit;", t)
        out.append(t)
    text = "\n".join(out)
    text = re.sub(r"ctx->gpr\[(\d+)\]", r"R[\1]", text)
    # nothing may reach the context's registers behind the locals' back: after the rewrite the body names ctx only as the argument of the engine's local
    # store accessors and as ctx->code_base, and uses no SPU_* macro except the speculation accumulator's two (a macro such as SPU_RET reads ctx->gpr itself)
    rest = re.sub(r"spu_ls_(read|write)128\(ctx, ", "spu_ls_\\1128(CTX, ", text)
    rest = rest.replace("ctx->code_base", "CODE_BASE")
    if re.search(r"\bctx\b", rest):
        sys.exit("FAIL: %s still names ctx outside spu_ls_read128 / spu_ls_write128 / ctx->code_base after the rewrite: %s" % (name, re.search(r".*\bctx\b.*", rest).group(0).strip()[:120]))
    bad = [m for m in re.findall(r"\b(SPU_[A-Z0-9_]+)\b", rest) if m not in ("SPU_SPEC_INIT", "SPU_SPEC_OK")]
    if bad:
        sys.exit("FAIL: %s uses the macro %s, which the rewrite does not model" % (name, bad[0]))
    digest, nstmts = digest_of(lines, name)
    cname = "aud_decf_" + name.rsplit("_", 1)[1].lstrip("0")
    res = []
    res.append("/* GENERATED by funcgen.py from the lifted %s (%d statements, digest %s): do not edit; regenerate with" % (name, nstmts, digest))
    res.append(" *   python -I switch/natives/audio/funcgen.py gen work/port-switch/spu/relocmod_008f7300/spu_recomp.c %s <module image> switch/natives/audio/gen/%s.inc" % (name, os.path.basename(out_path)[:-4]))
    res.append(" * %d shuffles folded to lane permutations, %d constant quadwords of the module's data checked at each call. */" % (folds, len(kuse)))
    res.append('#define AUD_DEC_FN_SHA "%s"' % digest)
    res.append("#define AUD_DEC_NK %d" % len(kuse))
    res.append("static const struct { uint32_t off; uint32_t w[4]; } AUD_DEC_K[%d] = {" % max(1, len(kuse)))
    for off in sorted(kuse):
        w = [int.from_bytes(image[off + 4 * k:off + 4 * k + 4], "big") for k in range(4)]
        res.append("    { 0x%X, { 0x%08X, 0x%08X, 0x%08X, 0x%08X } }," % ((off,) + tuple(w)))
    if not kuse:
        res.append("    { 0, { 0, 0, 0, 0 } },")
    res.append("};")
    res.append("static int %s(spu_context* ctx)" % cname)
    res.append("{")
    res.append("    u128 R[128];")
    res.append(decl)
    for r in sorted(used | assigned):
        res.append("    R[%d] = ctx->gpr[%d];" % (r, r))
    res.append(text)
    res.append("aud_dec_exit:")
    for r in sorted(assigned):
        res.append("    ctx->gpr[%d] = R[%d];" % (r, r))
    res.append("    return 1;")
    res.append("}")
    open(out_path, "w").write("\n".join(res) + "\n")
    print("generated %s: %d lines, %d registers (%d assigned), %d shufb folded, %d constants" % (out_path, len(out), len(used | assigned), len(assigned), folds, len(kuse)))


if __name__ == "__main__":
    if len(sys.argv) >= 5 and sys.argv[1] == "gen":
        generate(sys.argv[2], sys.argv[3], sys.argv[4], sys.argv[5])
    elif len(sys.argv) == 4 and sys.argv[1] == "sha":
        d, n = digest_of(open(sys.argv[2], errors="replace").read().split("\n"), sys.argv[3])
        print('#define AUD_DEC_FN_SHA "%s"   /* %d statements */' % (d, n))
    else:
        sys.exit(__doc__)
