"""Hooks into a lifted relocmod_0090ce80 (the audio reverb module), for the Switch lift and for the replay test.

    python -I patch_lifted.py merged <spu_recomp.c>   the Switch lift: the hooks in the merged body of 0x16D8 (in place)
    python -I patch_lifted.py twin <in> <out>         the replay test: the hooks in the standalone chunk 0x2AF8 (the
                                                       same statements), and a stop at the next chunk 0x2DB0
    python -I patch_lifted.py biquad <spu_recomp.c>   the Switch lift and the replay test (a copy is made by the test): the
                                                       native entry at the head of relocmod_00907980's function 0x30, the
                                                       statement the lifter's SPU_NATIVE_FILE emits for a function start
    python -I patch_lifted.py flt4 <spu_recomp.c>     the same for relocmod_008f4300's function 0x30 (aud_flt4_native.c)
    (more function-head hooks: the HEADS table below)
    python -I patch_lifted.py gain <spu_recomp.c>     relocmod_00905b00: the native channel gain curve (aud_gain_native.c): a hook after the label
                                                       loc_00001328 of the float block in function 0x30 (the BLOCKS table below; the block's text
                                                       must hash like gen/aud_gain_block.inc, made by blocktool.py)
    python -I patch_lifted.py gain-twin <in> <out>    the replay test: the same hooks in the standalone chunk 0x1328 and stops at its successors
    python -I patch_lifted.py gainio <spu_recomp.c>   relocmod_00905b00: the native slot loops around the gain curve (aud_gainio_native.c): hooks with a
                                                       hand-over after the labels loc_000012B0 / loc_000014F8 of function 0x30 (LOOPS table; the loops'
                                                       text must hash like AUD_GAINIO_*_SHA in the native)
    python -I patch_lifted.py gainio-twin <in> <out>  the replay test: the same hooks in the standalone chunks 0x12B0 / 0x14F8, stops at 0x1328 / 0x1538
    python -I patch_lifted.py gainio-sha <spu_recomp.c>   print the two #defines for the native
    python -I patch_lifted.py tabmul <spu_recomp.c>   relocmod_008f7300: the native table-gain loop of function 0x2320 (aud_tabmul_native.c), hook with a hand-over
                                                       after the label loc_00002568 (also: tabmul-twin, tabmul-sha)
    python -I patch_lifted.py allpass <spu_recomp.c>  relocmod_0090ce80: the native all-pass loops of the reverb (aud_allpass_native.c): hooks with a hand-over
                                                       after the labels loc_00003428 / loc_00003278 of the merged body 0x16D8 (also: allpass-twin, allpass-sha)

The merged body (function relocmod_0090ce80_spu_func_000016D8) holds the loop as the labels loc_00002AE8 / loc_00002AF8 and
the back-branch `if (ctx->gpr[59]._u32[0] == 0) goto loc_00002AE8;`. Entry hook: right after `loc_00002AF8:`
(spu_native_entry(ctx, 0x2AF8u), its result is not needed: the native moves the state on, the lifted statements go on);
exit hook: after the back-branch (spu_native_entry(ctx, 0x2AF9u): the check run's comparison).
Idempotent: a file that has the hooks is left as it is. Fails (exit 1) on anything that is not the expected text.
"""
import re
import sys

ENTRY = "    (void)spu_native_entry(ctx, 0x2AF8u);   /* native audio reverb loop (switch/natives/audio/aud_fdn_native.c) */"
# The exit hook only has work in the check run (PS3_NATIVE_AUD=2): g_aud_check (aud_fdn_native.c, set when the mode is read at the
# first entry-hook call, which always comes first) keeps the idle loop exits from calling into spu_native_entry at all.
EXIT = ("    { extern int g_aud_check; if (__builtin_expect(g_aud_check, 0)) (void)spu_native_entry(ctx, 0x2AF9u); }"
        "   /* the check run's comparison (aud_fdn_native.c) */")
EXIT_LEGACY = "    (void)spu_native_entry(ctx, 0x2AF9u);   /* its check run's comparison */"     # the first version of this patch
BACK_MERGED = "        if (ctx->gpr[59]._u32[0] == 0) goto loc_00002AE8;"
BACK_TWIN = "        if (ctx->gpr[59]._u32[0] == 0) { SPU_DIRECT(ctx, (ctx->code_base + 0x2AE8u), relocmod_0090ce80_spu_func_00002AE8); }"
FN = "relocmod_0090ce80_spu_func_%08X"


def function_span(lines, addr, fn=FN):
    head = "void " + (fn % addr) + "(spu_context* ctx) {"
    start = [i for i, l in enumerate(lines) if l == head]
    if len(start) != 1:
        sys.exit("FAIL: expected one definition of %s, found %d" % (fn % addr, len(start)))
    end = next(i for i in range(start[0] + 1, len(lines)) if lines[i] == "}")
    return start[0], end


def hook_state(lines, s, e, what):
    """(entry, exit, legacy) statement counts inside lines[s:e]; every line that names one of the two keys must be exactly one of
    the known statements, so a half-edited or hand-edited hook stops the patch instead of passing as 'already there'."""
    seg = lines[s:e]
    ne = sum(1 for l in seg if l == ENTRY)
    nx = sum(1 for l in seg if l == EXIT)
    nl = sum(1 for l in seg if l == EXIT_LEGACY)
    named = sum(1 for l in seg if "spu_native_entry(ctx, 0x2AF8u)" in l or "spu_native_entry(ctx, 0x2AF9u)" in l)
    if named != ne + nx + nl:
        sys.exit("FAIL: %s: %d line(s) name the audio reverb hooks but only %d are the expected statements" % (what, named, ne + nx + nl))
    if ne > 1 or nx + nl > 1:
        sys.exit("FAIL: %s: duplicated hooks (entry %d, exit %d, legacy exit %d)" % (what, ne, nx, nl))
    return ne, nx, nl


def add_hooks(lines, s, e, entry_after, exit_after, what):
    """lines: the file's lines, [s, e) one function; the entry statement goes after index entry_after, the exit after exit_after."""
    ne, nx, nl = hook_state(lines, s, e, what)
    if (ne, nx, nl) == (1, 1, 0):
        return lines, False
    if (ne, nx, nl) == (1, 0, 1):                        # the first version's exit statement: replaced by the guarded one
        return [EXIT if l == EXIT_LEGACY else l for l in lines], True
    if (ne, nx, nl) != (0, 0, 0):
        sys.exit("FAIL: %s has the entry hook %d time(s) and the exit hook %d (legacy %d): not a state this patch makes" % (what, ne, nx, nl))
    out = lines[:exit_after + 1] + [EXIT] + lines[exit_after + 1:]          # the later line first: indices stay valid
    out = out[:entry_after + 1] + [ENTRY] + out[entry_after + 1:]
    return out, True


def patch_merged(src):
    lines = src.split("\n")
    s, e = function_span(lines, 0x16D8)
    body = range(s, e)
    lab = [i for i in body if lines[i] == "loc_00002AF8:"]
    back = [i for i in body if lines[i] == BACK_MERGED]
    if len(lab) != 1 or len(back) != 1:
        sys.exit("FAIL: the merged body has %d loc_00002AF8 labels and %d back-branches (expected 1 and 1)" % (len(lab), len(back)))
    if not lab[0] < back[0]:
        sys.exit("FAIL: the loop's back-branch is before its head")
    out, changed = add_hooks(lines, s, e, lab[0], back[0], "the merged body of 0x16D8")
    return "\n".join(out) if changed else src


STOP = "    { extern int g_h_stop; if (g_h_stop) return; }   /* replay test: stop where the loop ends */"


def patch_twin(src):
    """The replay test's reference: the standalone chunk 0x2AF8 with the same two hook statements as the merged body, and a
    stop at the chunk 0x2DB0 where the loop ends. Each part is counted in its own function, so the input may be the raw lift or
    the lift_post.py output (whose merged body already carries the hooks)."""
    lines = src.split("\n")
    s, e = function_span(lines, 0x2AF8)
    back = [i for i in range(s, e) if lines[i] == BACK_TWIN]
    if len(back) != 1:
        sys.exit("FAIL: the standalone chunk has %d back-branches (expected 1)" % len(back))
    lines, _ = add_hooks(lines, s, e, s, back[0], "the standalone chunk 0x2AF8")
    s, e = function_span(lines, 0x2DB0)
    nstop = sum(1 for l in lines[s:e] if "g_h_stop" in l)
    if nstop > 1 or (nstop == 1 and lines[s + 1] != STOP):
        sys.exit("FAIL: the chunk 0x2DB0 has %d stop statement(s), not the expected one" % nstop)
    if nstop == 0:
        lines = lines[:s + 1] + [STOP] + lines[s + 1:]
    return "\n".join(lines)


# ---- function-head hooks: the statement the lifter's SPU_NATIVE_FILE emits for a function start -----------------------------
# {mode: (module, function address, native file, description)}; the hook returns nonzero when the native did the function's work
HEADS = {
    "biquad": ("relocmod_00907980", 0x30, "aud_biquad_native.c", "native biquad filter bank"),
    "flt4": ("relocmod_008f4300", 0x30, "aud_flt4_native.c", "native four-state filter"),
}


def patch_head(src, mode):
    module, addr, native, what = HEADS[mode]
    mark = "switch/natives/audio/" + native
    fn = "void %s_spu_func_%08X(spu_context* ctx) {" % (module, addr)
    hook = "    if (spu_native_entry(ctx, 0x%Xu)) { SPU_RET(ctx); }   /* %s (%s) */" % (addr, what, mark)
    lines = src.split("\n")
    at = [i for i, l in enumerate(lines) if l == fn]
    if len(at) != 1:
        sys.exit("FAIL: expected one definition of %s function 0x%X, found %d" % (module, addr, len(at)))
    s = at[0]
    e = next(i for i in range(s + 1, len(lines)) if lines[i] == "}")
    named = [i for i in range(s, e) if "spu_native_entry(" in lines[i]]
    exact = [i for i in named if lines[i] == hook]
    if len(named) != len(exact) or len(exact) > 1:
        sys.exit("FAIL: %s function 0x%X has %d native-entry line(s), %d of them the expected statement" % (module, addr, len(named), len(exact)))
    if exact:
        if exact[0] != s + 1:
            sys.exit("FAIL: the native-entry statement of %s function 0x%X is not the function's first statement" % (module, addr))
        return src
    return "\n".join(lines[:s + 1] + [hook] + lines[s + 1:])


def patch_biquad(src):
    return patch_head(src, "biquad")


# ---- float-block hooks (blocktool.py): `if (spu_native_entry(ctx, KEY)) goto <done label>;` after a block's label, and the check run's
# ---- exit hook after the block ---------------------------------------------------------------------------------------------------
BLOCKS = {
    "gain": dict(module="relocmod_00905b00", image=318, fn=0x30, label="loc_00001328", done="spu_spec_done_9", chunk=0x1328, chunk_done="spu_spec_done_21",
                 key=0x1328, exit_key=0x1329, native="aud_gain_native.c", inc="gen/aud_gain_block.inc", check="g_aud_gain_check",
                 what="native channel gain curve", stops=(0x14F8, 0x1538)),
}


def _blocktool():
    import importlib.util, os
    sys.dont_write_bytecode = True                      # no __pycache__ in the source tree
    spec = importlib.util.spec_from_file_location("blocktool", os.path.join(os.path.dirname(os.path.abspath(__file__)), "blocktool.py"))
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


def _block_stmts(b, mode):
    entry = "    if (spu_native_entry(ctx, 0x%Xu)) goto %s;   /* %s (switch/natives/audio/%s) */"
    exitp = ("    { extern int %s; if (__builtin_expect(%s, 0)) (void)spu_native_entry(ctx, 0x%Xu); }   /* the check run's comparison (%s) */"
             % (b["check"], b["check"], b["exit_key"], b["native"]))
    return entry, exitp


def patch_block(src, mode, twin=False):
    """the entry hook after the block's label (the merged body) or at the start of the standalone chunk (twin), the guarded exit hook
    after the block; the lean statements of the block must hash like the generated include (blocktool.py)"""
    b = BLOCKS[mode]
    bt = _blocktool()
    lines = src.split("\n")
    name = "%s_spu_func_%08X" % (b["module"], b["chunk"] if twin else b["fn"])
    done = b["chunk_done"] if twin else b["done"]
    label = None if twin else b["label"]
    import os
    inc = os.path.join(os.path.dirname(os.path.abspath(__file__)), b["inc"])
    stmts, first, last = bt.lean_block(lines, name, label, done)
    want = bt.digest(stmts)
    sha = __import__("re").search(r'_BLOCK_SHA "([0-9a-f]+)"', open(inc).read())
    if not sha or sha.group(1) != want:
        sys.exit("FAIL: the lifted block of %s hashes to %s but %s has %s: regenerate it with blocktool.py gen" % (name, want, b["inc"], sha and sha.group(1)))
    entry_t, exit_s = _block_stmts(b, mode)
    entry_s = entry_t % (b["key"], done, b["what"], b["native"])
    s0, e0 = bt.function_lines(lines, name)
    named = [i for i in range(s0, e0) if "spu_native_entry(ctx, 0x%Xu)" % b["key"] in lines[i] or "spu_native_entry(ctx, 0x%Xu)" % b["exit_key"] in lines[i]]
    ne = [i for i in named if lines[i] == entry_s]
    nx = [i for i in named if lines[i] == exit_s]
    if len(named) != len(ne) + len(nx) or len(ne) > 1 or len(nx) > 1 or len(ne) != len(nx):
        sys.exit("FAIL: %s has %d hook line(s) for the %s native: entry %d, exit %d (expected 0 and 0, or 1 and 1)" % (name, len(named), mode, len(ne), len(nx)))
    if ne:
        return src
    # positions: the entry before the block's first statement, the exit right after the block's last line (the done label)
    lines = lines[:last + 1] + [exit_s] + lines[last + 1:]
    lines = lines[:first] + [entry_s] + lines[first:]
    return "\n".join(lines)


def patch_block_twin(src, mode):
    """the replay test's reference: the hooks in the standalone chunk of the label, and a stop at the chunks the block's tail jumps to"""
    b = BLOCKS[mode]
    out = patch_block(src, mode, twin=True)
    lines = out.split("\n")
    for addr in b["stops"]:
        name = "%s_spu_func_%08X" % (b["module"], addr)
        s0 = [i for i, l in enumerate(lines) if l == "void %s(spu_context* ctx) {" % name]
        if len(s0) != 1:
            sys.exit("FAIL: expected one definition of %s, found %d" % (name, len(s0)))
        e0 = next(i for i in range(s0[0], len(lines)) if lines[i] == "}")
        n = sum(1 for l in lines[s0[0]:e0] if "g_h_stop" in l)
        if n > 1 or (n == 1 and lines[s0[0] + 1] != STOP):
            sys.exit("FAIL: %s has %d stop statement(s), not the expected one" % (name, n))
        if n == 0:
            lines = lines[:s0[0] + 1] + [STOP] + lines[s0[0] + 1:]
    return "\n".join(lines)


# ---- loop hooks with a hand-over (aud_gainio_native.c): `(void)spu_native_entry(ctx, KEY);` after a loop's label, the check run's guarded exit
# ---- hook after its back-branch. The native runs passes and returns; the lifted loop goes on with the pass it was about to run. -------------
LOOPS = {
    "tabmul": dict(module="relocmod_008f7300", fn=0x2320, native="aud_tabmul_native.c", check="g_aud_tabmul_check",
                   loops=({"label": "loc_00002568", "chunk": 0x2568, "key": 0x2568, "exit_key": 0x2569, "sha": "AUD_TABMUL_SHA", "stop": None},)),
    "allpass": dict(module="relocmod_0090ce80", fn=0x16D8, native="aud_allpass_native.c", check="g_aud_allpass_check",
                    loops=({"label": "loc_00003428", "chunk": 0x3428, "key": 0x3428, "exit_key": 0x3429, "sha": "AUD_ALLPASS_1_SHA", "stop": None},
                           {"label": "loc_00003278", "chunk": 0x3278, "key": 0x3278, "exit_key": 0x3279, "sha": "AUD_ALLPASS_2_SHA", "stop": None},
                           {"label": "loc_000022C0", "chunk": 0x22C0, "key": 0x22C0, "exit_key": 0x22C1, "sha": "AUD_ALLPASS_3_SHA", "stop": None})),
    "gainio": dict(module="relocmod_00905b00", fn=0x30, native="aud_gainio_native.c", check="g_aud_gainio_check",
                   loops=({"label": "loc_000012B0", "chunk": 0x12B0, "key": 0x12B0, "exit_key": 0x12B1, "sha": "AUD_GAINIO_A_SHA", "stop": 0x1328},
                          {"label": "loc_000014F8", "chunk": 0x14F8, "key": 0x14F8, "exit_key": 0x14F9, "sha": "AUD_GAINIO_C_SHA", "stop": 0x1538})),
}


def loop_stmts(bt, lines, name, label, chunk_addr):
    """(statements of the loop body up to its back-branch, index of the entry insertion point, index of the back-branch line)"""
    s0, e0 = bt.function_lines(lines, name)
    if label:
        lab = [i for i in range(s0, e0) if lines[i] == label + ":"]
        if len(lab) != 1:
            sys.exit("FAIL: %s has %d label(s) %s" % (name, len(lab), label))
        first = lab[0] + 1
        back = [i for i in range(first, e0) if lines[i].strip().endswith("goto %s;" % label) and lines[i].strip().startswith("if (")]
    else:
        first = s0 + 1
        while lines[first].strip().startswith("u128 "):
            first += 1
        back = [i for i in range(first, e0) if "SPU_DIRECT(ctx, (ctx->code_base + 0x%Xu)" % chunk_addr in lines[i] and lines[i].strip().startswith("if (")]
    if len(back) != 1:
        sys.exit("FAIL: %s: expected one back-branch of the loop at %s, found %d" % (name, label or hex(chunk_addr), len(back)))
    stmts = [l.strip() for l in lines[first:back[0]] if l.strip() and not l.strip().startswith("/*") and "spu_native_entry(" not in l and not l.strip().startswith("{ extern int g_aud")]
    return stmts, first, back[0]


def loop_digest(bt, stmts):
    return bt.digest(stmts)


def patch_loops(src, mode, twin=False):
    cfg = LOOPS[mode]
    bt = _blocktool()
    import os, re
    native = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), cfg["native"])).read()
    lines = src.split("\n")
    for lp in cfg["loops"]:
        name = "%s_spu_func_%08X" % (cfg["module"], lp["chunk"] if twin else cfg["fn"])
        stmts, first, back = loop_stmts(bt, lines, name, lp["label"], lp["chunk"])
        want = loop_digest(bt, stmts)
        m = re.search(r'#define %s "([0-9a-f]+)"' % lp["sha"], native)
        if not m or m.group(1) != want:
            sys.exit("FAIL: the lifted loop %s of %s hashes to %s, %s says %s: the native's model of the loop must be re-checked" %
                     (lp["label"], name, want, cfg["native"], m and m.group(1)))
        entry = "    (void)spu_native_entry(ctx, 0x%Xu);   /* native slot loop (switch/natives/audio/%s) */" % (lp["key"], cfg["native"])
        exitp = ("    { extern int %s; if (__builtin_expect(%s, 0)) (void)spu_native_entry(ctx, 0x%Xu); }   /* the check run's comparison (%s) */"
                 % (cfg["check"], cfg["check"], lp["exit_key"], cfg["native"]))
        s0, e0 = bt.function_lines(lines, name)
        named = [i for i in range(s0, e0) if "spu_native_entry(ctx, 0x%Xu)" % lp["key"] in lines[i] or "spu_native_entry(ctx, 0x%Xu)" % lp["exit_key"] in lines[i]]
        ne = [i for i in named if lines[i] == entry]
        nx = [i for i in named if lines[i] == exitp]
        if len(named) != len(ne) + len(nx) or len(ne) > 1 or len(nx) > 1 or len(ne) != len(nx):
            sys.exit("FAIL: %s has %d hook line(s) for the %s loop %s: entry %d, exit %d (expected 0 and 0, or 1 and 1)" % (name, len(named), mode, lp["label"], len(ne), len(nx)))
        if ne:
            continue
        lines = lines[:back + 1] + [exitp] + lines[back + 1:]
        lines = lines[:first] + [entry] + lines[first:]
    if twin:
        import re as _re
        for lp in cfg["loops"]:
            stop = lp["stop"]
            if stop is None:                       # the chunk the loop's chunk falls into: its last SPU_DIRECT
                cs, ce = bt.function_lines(lines, "%s_spu_func_%08X" % (cfg["module"], lp["chunk"]))
                tgt = [int(m.group(1), 16) for l in lines[cs:ce] for m in [_re.search(r"SPU_DIRECT\(ctx, \(ctx->code_base \+ 0x([0-9A-F]+)u\)", l)] if m and int(m.group(1), 16) != lp["chunk"]]
                if not tgt:
                    sys.exit("FAIL: the chunk of loop %s falls into no chunk" % lp["label"])
                stop = tgt[-1]
            name = "%s_spu_func_%08X" % (cfg["module"], stop)
            s0, e0 = bt.function_lines(lines, name)
            n = sum(1 for l in lines[s0:e0] if "g_h_stop" in l)
            if n > 1 or (n == 1 and lines[s0 + 1] != STOP):
                sys.exit("FAIL: %s has %d stop statement(s), not the expected one" % (name, n))
            if n == 0:
                lines = lines[:s0 + 1] + [STOP] + lines[s0 + 1:]
    return "\n".join(lines)


# ---- the audio decoder's IMDCT / FFT function (aud_dec_native.c): a whole-function native, generated by funcgen.py -----------------------------------
# One hook at the function's head (`if (spu_native_entry(ctx, 0x3650u)) { SPU_RET(ctx); }`, the form the lifter's own SPU_NATIVE_FILE hook has) and, before each of
# the function's SPU_RET statements, the check run's guarded exit hook (key 0x3651). The function's lifted text must hash like gen/aud_dec_3650.inc says.
DEC = dict(module="relocmod_008f7300", addr=0x3650, native="aud_dec_native.c", inc="gen/aud_dec_3650.inc", check="g_aud_dec_check")


def _funcgen():
    import importlib.util, os
    sys.dont_write_bytecode = True
    spec = importlib.util.spec_from_file_location("funcgen", os.path.join(os.path.dirname(os.path.abspath(__file__)), "funcgen.py"))
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


def patch_dec(src):
    import os
    d = DEC
    name = "%s_spu_func_%08X" % (d["module"], d["addr"])
    lines = src.split("\n")
    fg = _funcgen()
    want = fg.digest_of(lines, name)[0]
    inc = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), d["inc"])).read()
    sha = __import__("re").search(r'#define AUD_DEC_FN_SHA "([0-9a-f]+)"', inc)
    if not sha or sha.group(1) != want:
        sys.exit("FAIL: the lifted %s hashes to %s but %s was generated from %s: regenerate it with funcgen.py gen" % (name, want, d["inc"], sha and sha.group(1)))
    s, e = function_span(lines, d["addr"], d["module"] + "_spu_func_%08X")
    entry = "    if (spu_native_entry(ctx, 0x%Xu)) { SPU_RET(ctx); }   /* native IMDCT / FFT, whole function (switch/natives/audio/%s) */" % (d["addr"], d["native"])
    exitp = ("    { extern int %s; if (__builtin_expect(%s, 0)) (void)spu_native_entry(ctx, 0x%Xu); }   /* the check run's comparison (%s) */"
             % (d["check"], d["check"], d["addr"] + 1, d["native"]))
    named = [i for i in range(s, e) if "spu_native_entry(ctx, 0x%Xu)" % d["addr"] in lines[i] or "spu_native_entry(ctx, 0x%Xu)" % (d["addr"] + 1) in lines[i]]
    ne = [i for i in named if lines[i] == entry]
    nx = [i for i in named if lines[i] == exitp]
    rets = [i for i in range(s, e) if lines[i].strip() == "SPU_RET(ctx);"]
    if len(rets) != 3:
        sys.exit("FAIL: %s has %d SPU_RET statements (the native was generated for 3)" % (name, len(rets)))
    if len(named) != len(ne) + len(nx) or (len(ne), len(nx)) not in ((0, 0), (1, len(rets))):
        sys.exit("FAIL: %s has %d hook line(s) for the decoder native: entry %d, exit %d (expected none, or one entry and one exit before each of its %d returns)" % (name, len(named), len(ne), len(nx), len(rets)))
    if ne:
        if any(lines[r - 1] != exitp for r in rets) or lines[s + 1] != entry:
            sys.exit("FAIL: the decoder hooks of %s are not where this patch puts them" % name)
        return src
    for r in reversed(rets):
        lines = lines[:r] + [exitp] + lines[r:]
    lines = lines[:s + 1] + [entry] + lines[s + 1:]
    return "\n".join(lines)


if __name__ == "__main__":
    mode = sys.argv[1]
    if mode == "merged":
        p = sys.argv[2]
        src = open(p, errors="replace").read()
        new = patch_merged(src)
        if new != src:
            open(p, "w").write(new)
        print("audio reverb loop hooks:", "already there" if new == src else "added", "in", p)
    elif mode == "dec":
        p = sys.argv[2]
        src = open(p, errors="replace").read()
        new = patch_dec(src)
        if new != src:
            open(p, "w").write(new)
        print("audio dec hooks:", "already there" if new == src else "added", "in", p)
    elif mode in HEADS:
        p = sys.argv[2]
        src = open(p, errors="replace").read()
        new = patch_head(src, mode)
        if new != src:
            open(p, "w").write(new)
        print("audio %s hook:" % mode, "already there" if new == src else "added", "in", p)
    elif mode in BLOCKS:
        p = sys.argv[2]
        src = open(p, errors="replace").read()
        new = patch_block(src, mode)
        if new != src:
            open(p, "w").write(new)
        print("audio %s hook:" % mode, "already there" if new == src else "added", "in", p)
    elif mode.endswith("-twin") and mode[:-5] in BLOCKS:
        src = open(sys.argv[2], errors="replace").read()
        open(sys.argv[3], "w").write(patch_block_twin(src, mode[:-5]))
    elif mode in LOOPS:
        p = sys.argv[2]
        src = open(p, errors="replace").read()
        new = patch_loops(src, mode)
        if new != src:
            open(p, "w").write(new)
        print("audio %s loop hooks:" % mode, "already there" if new == src else "added", "in", p)
    elif mode.endswith("-twin") and mode[:-5] in LOOPS:
        src = open(sys.argv[2], errors="replace").read()
        open(sys.argv[3], "w").write(patch_loops(src, mode[:-5], twin=True))
    elif mode.endswith("-sha") and mode[:-4] in LOOPS:
        bt = _blocktool()
        lines = open(sys.argv[2], errors="replace").read().split("\n")
        cfg = LOOPS[mode[:-4]]
        for lp in cfg["loops"]:
            stmts, _, _ = loop_stmts(bt, lines, "%s_spu_func_%08X" % (cfg["module"], cfg["fn"]), lp["label"], lp["chunk"])
            print("#define %s \"%s\"   /* %d statements */" % (lp["sha"], loop_digest(bt, stmts), len(stmts)))
    elif mode == "twin":
        src = open(sys.argv[2], errors="replace").read()
        open(sys.argv[3], "w").write(patch_twin(src))
    else:
        sys.exit("usage: patch_lifted.py merged <file> | <%s> <file> | twin <in> <out> | <%s>-twin <in> <out>" % ("|".join(sorted(HEADS) + sorted(BLOCKS) + sorted(LOOPS)), "|".join(sorted(BLOCKS))))
