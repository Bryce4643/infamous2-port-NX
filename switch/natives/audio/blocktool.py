"""blocktool.py -- straight-line float blocks of the lifted audio modules as natives that run the SAME statements on one-word vectors.

    python -I blocktool.py gen    <spu_recomp.c> <function> <label> <done label> <out.inc> <name> <exact regs>
        write <out.inc>: the lean statements of the block that starts after `<label>:` and ends at `<done label>:; }`, as a C function
        over a register array R (ctx->gpr[n] -> R[n]), with its live-in / written registers and the hash of its text.
    python -I blocktool.py check  <spu_recomp.c> <function> <label> <done label> <inc>
        the same extraction on a (re-)lifted file, compared with the hash in <inc>: exit 1 if the lifter's output for the block changed.

The generated function is SCALAR C: every statement `dst = spu_op(args)` becomes the same operation on a 32-bit word (aud_ops.h, aud_float.h;
the conversions, the reciprocal estimates and the double-precision multiply call the engine's own spu_* functions on a splatted word).
Why this is exact (the argument the natives rely on; lanes.py checks both parts on the lifted C):
  A. the block is closed on word 0: word 0 of every register it writes depends only on word 0 of the registers it reads (and on both
     words of one constant quadword that a double-precision multiply reads, kept as it is). So the block can be run with every input
     register replaced by the splat of its word 0 and gives the same word 0.
  B. nothing after the block observes words 1..3 of the registers the native writes, or any word of the other registers the block
     writes (those are dead: overwritten before any read). So the native writes word 0 (splatted) of the live-out registers only.
Each operation is what the lifted code does to word 0 (the float operations: the host's under FPCR round-toward-zero + flush-to-zero with
the exact lane function as the fallback, exactly as spu__arz_* does for a lane; the others: the integer definition, or the engine's own
function on a splat). What the native saves is the work on words 1..3 (which sent every float operation to the exact 4-lane integer path
whenever one of them held an exponent-255 word), the speculative run that was thrown away when that happened, and the register file
traffic of 100+ statements. The replay test compares the native with the lifted chunk on random inputs, garbage in words 1..3 included.
The text's hash normalizes the temporaries' names (L<reg>_<n>: the lifter numbers them per function), so the standalone chunk of the same
label (the replay test's reference) hashes like the merged body (the Switch lift's hook site)."""
import hashlib
import re
import sys


def function_lines(lines, name):
    head = "void %s(spu_context* ctx) {" % name
    s = [i for i, l in enumerate(lines) if l == head]
    if len(s) != 1:
        sys.exit("FAIL: expected one definition of %s, found %d" % (name, len(s)))
    e = next(i for i in range(s[0] + 1, len(lines)) if lines[i] == "}")
    return s[0], e


def lean_block(lines, name, label, done):
    """(statements of the lean path, index of the first line of the region, index of the last)"""
    s, e = function_lines(lines, name)
    if label:
        lab = [i for i in range(s, e) if lines[i] == label + ":"]
        if len(lab) != 1:
            sys.exit("FAIL: %s has %d label(s) %s" % (name, len(lab), label))
        first = lab[0] + 1
    else:
        first = s + 1
        while lines[first].strip().startswith("u128 "):          # a chunk's temporaries declaration
            first += 1
    dn = [i for i in range(first, e) if lines[i].strip().startswith(done + ":;")]
    if len(dn) != 1:
        sys.exit("FAIL: %s has %d line(s) %s" % (name, len(dn), done))
    last = dn[0]
    out, skip = [], False
    for l in lines[first:last + 1]:
        t = l.strip()
        if skip:
            if l.startswith("      }") and t == "}":
                skip = False
            continue
        if t.startswith("{ spu_spec_acc") or t.startswith(done + ":;"):
            continue
        if t.startswith("if (__builtin_expect(spu_spec_fail["):
            skip = True
            continue
        if not t or t.startswith("/*") or "spu_native_entry(" in t or t.startswith("{ extern int g_aud"):
            continue                                   # (the hooks patch_lifted.py put in are not part of the block)
        out.append(t)
    return out, first, last


def canon(stmts):
    names = {}

    def rep(m):
        return names.setdefault(m.group(0), "T%d" % len(names))
    out = []
    for t in stmts:
        t = re.sub(r"\s*/\*.*?\*/", "", t)                                       # (the run's number is in a trailing comment)
        t = re.sub(r"\bL\d+_\d+\b", rep, t)
        t = re.sub(r"spu_spec_fail\[\d+\]", "spu_spec_fail[K]", t)          # the lifter numbers the speculative runs per function
        t = re.sub(r"\bspu_spec_done_\d+\b", "spu_spec_done_K", t)
        out.append(t)
    return out


def digest(stmts):
    return hashlib.sha256("\n".join(canon(stmts)).encode()).hexdigest()[:16]


def analyse(stmts):
    written, livein = [], []
    for t in stmts:
        m = re.match(r"(?:ctx->gpr\[(\d+)\]|(L\d+_\d+)) = (.*);$", t)
        if not m:
            sys.exit("FAIL: a statement of the block is not an assignment: " + t)
        for r in re.findall(r"ctx->gpr\[(\d+)\]", m.group(3)):
            if r not in written and r not in livein:
                livein.append(r)
        if m.group(1) and m.group(1) not in written:
            written.append(m.group(1))
    return sorted(int(r) for r in livein), sorted(int(r) for r in written)


# ---- the scalar emitter ---------------------------------------------------------------------------------------------------------
# op -> (result kind, C template); kinds: w = a 32-bit word, d = a u128 holding a double pair (fesd, dfm results). {a} {b} {c} = the operands,
# {i} = the immediate. Anything not listed stops the generator (add it with its definition from spu_helpers.h).
OPS = {
    "ceqi": ("w", "(({a}) == (uint32_t)({i})) ? ~0u : 0u"),
    "clgti": ("w", "(({a}) > (uint32_t)({i})) ? ~0u : 0u"),
    "or": ("w", "({a}) | ({b})"), "and": ("w", "({a}) & ({b})"), "andc": ("w", "({a}) & ~({b})"),
    "ori": ("w", "({a}) | (uint32_t)({i})"), "andi": ("w", "({a}) & (uint32_t)({i})"),
    "selb": ("w", "(({a}) & ~({c})) | (({b}) & ({c}))"),
    "ai": ("w", "({a}) + (uint32_t)({i})"), "sf": ("w", "({b}) - ({a})"),
    "shli": ("w", "aud_shl({a}, {i})"), "rotmi": ("w", "aud_rotm({a}, {i})"), "rotmai": ("w", "aud_rotma({a}, {i})"),
    "ilhu": ("w", "(uint32_t)({i}) << 16"),
    "fcgt": ("w", "(aud_fkey({a}) > aud_fkey({b})) ? ~0u : 0u"), "fceq": ("w", "(aud_flush0({a}) == aud_flush0({b})) ? ~0u : 0u"),
    "fa": ("w", "aud_fa({a}, {b})"), "fs": ("w", "aud_fs({a}, {b})"), "fm": ("w", "aud_fm({a}, {b})"),
    "fma": ("w", "aud_fma({a}, {b}, {c})"), "fms": ("w", "aud_fms({a}, {b}, {c})"), "fnms": ("w", "aud_fnms({a}, {b}, {c})"),
    "csflt": ("w", "aud_csflt({a}, {i})"), "cflts": ("w", "aud_cflts({a}, {i})"), "cfltu": ("w", "aud_cfltu({a}, {i})"),
    "frest": ("w", "aud_frest({a})"), "fi": ("w", "aud_fi({a}, {b})"),
    "fesd": ("d", "spu_fesd(aud_splat({a}))"), "dfm": ("d", "spu_dfm({a}, {b})"), "frds": ("w", "spu_frds({a})._u32[0]"),
}


def emit_scalar(stmts, exact, livein):
    decls, body, kind = [], [], {}
    seen = set()
    for t in stmts:
        m = re.match(r"(?:ctx->gpr\[(\d+)\]|(L\d+_\d+)) = spu_(\w+)\((.*)\);$", t)
        if not m:
            sys.exit("FAIL: cannot emit (not an op statement): " + t)
        dst = ("r" + m.group(1)) if m.group(1) else m.group(2)
        op = m.group(3)
        for suf in ("_lean", "_spec"):
            if op.endswith(suf):
                op = op[:-len(suf)]
        args = [a.strip() for a in split_args(m.group(4))]
        if op == "fsmbi":
            if int(args[0], 0) != 0:
                sys.exit("FAIL: fsmbi with a nonzero mask: " + t)
            k, c = "w", "0u"
        else:
            if op not in OPS:
                sys.exit("FAIL: op spu_%s is not in the scalar table (blocktool.py OPS): %s" % (op, t))
            k, tpl = OPS[op]
            vals, imm = [], None
            for a in args:
                if re.fullmatch(r"-?(0x[0-9A-Fa-f]+|\d+)", a):
                    imm = a
                else:
                    r = re.fullmatch(r"ctx->gpr\[(\d+)\]|(L\d+_\d+)", a)
                    if not r:
                        sys.exit("FAIL: operand %s of %s" % (a, t))
                    vals.append(("r" + r.group(1)) if r.group(1) else r.group(2))
            if op in ("dfm",):
                vals = [vals[0], vals[1]]                     # (a double pair, the constant quad r71)
            c = tpl.format(a=vals[0] if vals else "", b=vals[1] if len(vals) > 1 else "", c=vals[2] if len(vals) > 2 else "", i=imm)
        if dst not in seen:
            seen.add(dst)
            if dst.startswith("L"):
                decls.append("    %s %s;" % ("u128" if k == "d" else "uint32_t", dst))
            elif int(dst[1:]) not in livein:
                decls.append("    uint32_t %s;" % dst)   # a register written before it is read (not a live-in): declared here
        kind[dst] = k
        body.append("    %s = %s;" % (dst, c))
    # registers that are live-in are declared by the caller of this function with their initial value: drop their declaration here
    return "\n".join(body), decls


def split_args(txt):
    out, depth, cur = [], 0, ""
    for ch in txt:
        depth += ch == "("
        depth -= ch == ")"
        if ch == "," and depth == 0:
            out.append(cur)
            cur = ""
        else:
            cur += ch
    if cur.strip():
        out.append(cur)
    return out


def main():
    mode = sys.argv[1]
    src, fn, label, done = sys.argv[2], sys.argv[3], sys.argv[4], sys.argv[5]
    lines = open(src, errors="replace").read().split("\n")
    stmts, first, last = lean_block(lines, fn, label if label != "-" else "", done)
    h = digest(stmts)
    if mode == "gen":
        out, name, exact = sys.argv[6], sys.argv[7], [int(x) for x in sys.argv[8].split(",") if x]
        livein, written = analyse(stmts)
        outregs = [int(x) for x in sys.argv[9].split(",")] if len(sys.argv) > 9 else []
        body, decls = emit_scalar(stmts, exact, livein)
        with open(out, "w") as f:
            f.write("/* %s.inc -- GENERATED by switch/natives/audio/blocktool.py from the lifted %s, lines %d-%d (the lean path of the float\n"
                    " * block after %s); do not edit: the lift step (patch_lifted.py) compares the lifter's output with SHA below and stops if it differs. */\n"
                    % (name, fn, first + 1, last + 1, label))
            f.write("#define %s_BLOCK_SHA \"%s\"\n" % (name.upper(), h))
            f.write("/* registers read before written: %s */\n" % ", ".join(map(str, livein)))
            f.write("/* registers written: %s */\n" % ", ".join(map(str, written)))
            f.write("/* the block on word 0 of the context's registers (r%s as whole quadwords); out[i] = word 0 of r%s after it */\n" %
                    (", r".join(map(str, exact)), ", r".join(map(str, outregs))))
            f.write("static inline void %s_block(const spu_context* ctx, uint32_t out[%d])\n{\n" % (name, len(outregs)))
            f.write("\n".join(decls) + "\n")
            for r in livein:
                if r in exact:
                    f.write("    const u128 r%d = ctx->gpr[%d];\n" % (r, r))
                else:
                    f.write("    uint32_t r%d = ctx->gpr[%d]._u32[0];\n" % (r, r))
            f.write(body + "\n")
            for i, r in enumerate(outregs):
                f.write("    out[%d] = r%d;\n" % (i, r))
            f.write("}\n")
        print("%s: %d statements, %d live-in, %d written, sha %s -> %s" % (name, len(stmts), len(livein), len(written), h, out))
    elif mode == "check":
        inc = open(sys.argv[6]).read()
        m = re.search(r'_BLOCK_SHA "([0-9a-f]+)"', inc)
        if not m or m.group(1) != h:
            sys.exit("FAIL: the lifted block %s of %s hashes to %s, the generated %s has %s: regenerate it with blocktool.py gen" %
                     (label or "(whole chunk)", fn, h, sys.argv[6], m.group(1) if m else "(none)"))
        print("block %s of %s: statements match %s (sha %s)" % (label or "(whole chunk)", fn, sys.argv[6], h))
    else:
        sys.exit("usage: blocktool.py gen|check ...")


if __name__ == "__main__":
    main()
