"""lanes.py -- which lanes of a lifted function's registers can reach anything observable.

The audio natives compute the PREFERRED SLOT (word 0) of straight-line float code that the lifted function runs on whole quadwords.
That is exact only if (A) word 0 of every result depends on word 0 of the inputs alone, and (B) words 1..3 of the results are
never used for anything that is seen: a store, a branch, an address, a call argument, a returned register. This tool checks both on the
lifted C (spu_recomp.c) by a forward "taint" analysis over lane masks.

    python -I lanes.py <spu_recomp.c> <function name> A <first line> <last line> [exact regs]
        (A) the statements of the lean path in lines first..last (1-based, inclusive), run with words 1..3 of every register that is
            read before it is written marked tainted (regs listed in `exact regs`, comma separated, are untainted: e.g. 71, a
            constant quad that the block reads as a double from words 0 and 1). Passes when no register written in the block has
            word 0 tainted at the end. Prints the registers the block reads (live-in) and writes.
    python -I lanes.py <spu_recomp.c> <function name> B <line after the block> <regs written, comma separated> [<regs written but not
                       given to the caller>]
        (B) the whole function from that line on, with words 1..3 of the written registers tainted (and, for the second list, all
            four words: a register the native leaves as it was). Passes when no taint reaches a sink: the data of a store, a lane
            read by a branch, an address or a channel write, a call argument (r3..r10), the registers a return makes visible
            (r0, r1, r3's word 0, r80..r127), or a transfer to unknown code. A violation prints the statement and the path.

The model, per statement `dst = op(args)` (a lane mask is 4 bits, bit i = word i may differ from the lifted run):
  element-wise ops (add, logic, compares, shifts, float ops, conversions, estimates, selb ...): mask(dst) = OR of the masks of the sources;
  constants (il, ila, ilhu, fsmbi, ...): 0;  loads from the local store: 0;
  cross-lane byte shuffles (rotqby, shlqbyi, rotqmbyi, ...): all four words tainted if the data operand has any taint (or the count's word 0);
  shufb with a pattern made by cwd/cwx/chd/cbd/... (a word/halfword/byte insertion): the result is the old quadword b with word 0 of a
      put in: mask = mask(b) | (all if word 0 of a is tainted); words 1..3 of a are not used (the one rule that lets a scalar result reach a store);
  fesd / frds / dfm / dfa: the even/odd word pairs of the double-precision forms;  gb / orx / fsm: from the words they gather;
  anything else: all four words tainted if any source is (and the op is listed, so it can be added to the table).
Calls to other lifted functions and the control flow are followed as the lifted C writes them (labels, gotos, conditional gotos).
The spec (speculative) copies of float runs are dropped: they compute what the lean copies after them compute."""
import re
import sys

ELEM = set("""a ai ah ahi sf sfi sfh sfhi and andc andi andbi andhi or ori orc orbi orhi xor xori xorbi nor nand eqv selb ceq ceqi ceqb ceqbi
ceqh ceqhi cgt cgti cgtb cgtbi cgth cgthi clgt clgti clgtb clgtbi clgth clgthi fa fs fm fma fms fnms fcgt fceq fcmgt fcmeq shl shli shlh
shlhi rot roti roth rothi rotm rotmi rotma rotmai rothm rothmi rotmah rothmai clz cntb mpy mpyu mpyh mpyhh mpys mpyi mpyui mpya csflt cuflt
cflts cfltu frest frsqest fi cg cgx addx bg bgx sfx iohl xsbh xshw absdb avgb sumb""".split())
CONST = set("il ila ilh ilhu fsmbi".split())
CROSS = set("rotqby rotqbyi rotqbybi rotqbi rotqbii shlqby shlqbyi shlqbybi shlqbi shlqbii rotqmby rotqmbyi rotqmbybi rotqmbi rotqmbii".split())
PATTERN = set("cwd cwx chd chx cbd cbx cdd cdx".split())
import os
TRACE = os.environ.get("LANES_TRACE")


def norm(op):
    for suf in ("_lean", "_spec", "_ref"):
        if op.endswith(suf):
            op = op[:-len(suf)]
    return op[4:] if op.startswith("spu_") else op


def regs_of(expr):
    out = []
    for m in re.finditer(r"ctx->gpr\[(\d+)\]|\b(L\d+_\d+)\b|\b(_n\d+)\b", expr):
        out.append(("r%s" % m.group(1)) if m.group(1) else (m.group(2) or m.group(3)))
    return out


def strip_spec(lines):
    """the lean path only: drop `if (__builtin_expect(spu_spec_fail[N] < g_spu_spec_cap, 1)) {` ... its closing brace"""
    out, skip = [], False
    for l in lines:
        s = l.strip()
        if skip:
            if l.startswith("      }") and s == "}":
                skip = False
            continue
        if s.startswith("if (__builtin_expect(spu_spec_fail["):
            skip = True
            continue
        out.append(l)
    return out


class Analysis:
    def __init__(self, lines, first_line=1):
        self.lines = lines
        self.unknown = {}
        self.viol = []

    def op_mask(self, op, args, st, pat):
        """mask of the result of op(args) given the state st (reg -> mask) and which regs hold insertion patterns"""
        m = lambda r: st.get(r, 0)
        ra = [regs_of(a) for a in args]
        ma = [(m(r[0]) if r else 0) for r in ra]
        k = norm(op)
        if k in CONST:
            return 0, False
        if k in ("ls_read128",):
            return 0, False
        if k in ELEM:
            x = 0
            for v in ma:
                x |= v
            return x, False
        if k in PATTERN:
            return (0xF if (ma[0] & 1) else 0), True
        if k in ("shlqbyi", "rotqbyi", "rotqmbyi") and len(args) == 2 and re.fullmatch(r"-?\d+", args[1].strip()):
            n = int(args[1])                                 # a word-granular byte shift of a whole quadword: a lane permutation
            d = ma[0]
            if k == "shlqbyi" and n % 4 == 0 and 0 <= n <= 12:
                return (d >> (n // 4)) & 0xF, False                                  # dst word i <- src word i + n/4, zeros above
            if k == "rotqbyi" and n % 4 == 0 and 0 <= n <= 12:
                q = n // 4
                return ((d >> q) | (d << (4 - q))) & 0xF, False                      # dst word i <- src word (i + n/4) mod 4
            if k == "rotqmbyi" and n % 4 == 0 and -12 <= n <= 0:
                return (d << (-n // 4)) & 0xF, False                                 # shift right by -n bytes: dst word i <- src word i - |n|/4
        if k in CROSS:
            data = ma[0]
            cnt = (ma[1] & 1) if len(ma) > 1 and ra[1] else 0
            return (0xF if (data or cnt) else 0), False
        if k == "shufb":
            a, b, c = ma
            if ra[2] and ra[2][0] in pat:
                return (b | (0xF if (a & 1) else 0) | (0xF if c else 0)), False
            return (0xF if (a or b or c) else 0), False
        if k == "fesd":
            return (3 if ma[0] & 1 else 0) | (12 if ma[0] & 4 else 0), False
        if k == "frds":
            return (1 if ma[0] & 3 else 0) | (4 if ma[0] & 12 else 0), False
        if k in ("dfm", "dfa", "dfs"):
            x = ma[0] | ma[1]
            return (3 if x & 3 else 0) | (12 if x & 12 else 0), False
        if k in ("gb", "gbb", "gbh", "orx"):
            return (0xF if ma[0] else 0), False
        if k in ("fsm", "fsmb", "fsmh"):
            return (0xF if ma[0] & 1 else 0), False
        if k in ("xswd",):
            return (3 if ma[0] & 2 else 0) | (12 if ma[0] & 8 else 0), False
        self.unknown[k] = self.unknown.get(k, 0) + 1
        x = 0
        for v in ma:
            x |= v
        return (0xF if x else 0), False

    def lane_reads(self, expr):
        """(reg, word) pairs a condition/address expression reads through ._u32[k] / ._u16[k] / ._u8[k]"""
        out = []
        for m in re.finditer(r"(?:ctx->gpr\[(\d+)\]|\b(L\d+_\d+))\._u(32|16|8)\[(\d+)\]", expr):
            r = ("r" + m.group(1)) if m.group(1) else m.group(2)
            k = int(m.group(4))
            out.append((r, k if m.group(3) == "32" else k // 2 if m.group(3) == "16" else k // 4))
        return out

    def run(self, start, end, st0, check_return=True, label_of=None):
        """forward worklist from line index `start` (0-based) to `end` (exclusive); st0: reg -> mask. Returns the final state at `end`
        (for a block) and records violations."""
        L = self.lines
        labels = {}
        for i, l in enumerate(L):
            m = re.match(r"(loc_[0-9A-F]+):", l.strip())
            if m:
                labels[m.group(1)] = i
        states = {}
        work = [(start, dict(st0), frozenset())]
        seen_viol = set()
        final = None
        steps = 0
        while work:
            i, st, pat = work.pop()
            while True:
                steps += 1
                if steps > 3000000:
                    sys.exit("analysis did not converge")
                if i >= end or i >= len(L):
                    final = st if final is None else {r: final.get(r, 0) | st.get(r, 0) for r in set(final) | set(st)}
                    break
                key = i
                prev = states.get(key)
                if prev is not None:
                    pst, ppat = prev
                    if all((st.get(r, 0) | pst.get(r, 0)) == pst.get(r, 0) for r in st) and ppat <= pat | ppat:
                        break
                    merged = {r: st.get(r, 0) | pst.get(r, 0) for r in set(st) | set(pst)}
                    st = merged
                    pat = pat & ppat
                states[key] = (dict(st), pat)
                s = L[i].strip()
                if TRACE and re.search(TRACE, s):
                    print("  trace", i + 1, s[:100], {r: st[r] for r in regs_of(s) if r in st}, sorted(pat))
                if "spu_native_entry(" in s or s.startswith("{ extern int g_aud"):     # the hooks patch_lifted.py put in: the lifted path goes on
                    i += 1
                    continue
                if not s or s.startswith("/*") or s.startswith("u128 ") or s.startswith("{ spu_spec_acc") or s.startswith("spu_spec_done_") or s == "}":
                    i += 1
                    continue
                mlab = re.match(r"(loc_[0-9A-F]+):$", s)
                if mlab:
                    i += 1
                    continue
                if s.startswith("goto "):
                    i = labels[re.match(r"goto (loc_[0-9A-F]+);", s).group(1)]
                    continue
                if s.startswith("if ("):
                    cond = s[s.index("(") + 1:]
                    for r, lane in self.lane_reads(s):
                        if st.get(r, 0) >> lane & 1:
                            self.report(seen_viol, i, "condition reads a tainted word", r, lane)
                    g = re.search(r"goto (loc_[0-9A-F]+);", s)
                    if "SPU_RET" in s or "spu_halt" in s:
                        if "SPU_RET" in s:
                            self.check_ret(st, i, seen_viol)
                        # continues if the condition is false
                        i += 1
                        continue
                    if g:
                        work.append((labels[g.group(1)], dict(st), pat))
                        i += 1
                        continue
                    i += 1
                    continue
                if s.startswith("SPU_RET") or s.startswith("{ SPU_RET"):
                    self.check_ret(st, i, seen_viol)
                    break
                if s.startswith("return;"):
                    break
                if "SPU_DIRECT" in s or "spu_stop(" in s:
                    for r, v in st.items():
                        if v and re.match(r"r\d+$", r) and 2 <= int(r[1:]) < 128:
                            self.report(seen_viol, i, "transfer to unknown code with a tainted register", r, v)
                            break
                    break
                m = re.match(r"spu_ls_write128\(ctx, (.*), ((?:ctx->gpr\[\d+\])|L\d+_\d+)\);$", s)
                if m:
                    for r, lane in self.lane_reads(m.group(1)):
                        if st.get(r, 0) >> lane & 1:
                            self.report(seen_viol, i, "store address reads a tainted word", r, lane)
                    dr = regs_of(m.group(2))[0]
                    if st.get(dr, 0):
                        self.report(seen_viol, i, "store of a quadword with tainted words", dr, st.get(dr, 0))
                    i += 1
                    continue
                m = re.match(r"spu_wrch\(ctx, (\w+), ((?:ctx->gpr\[\d+\])|L\d+_\d+)\);", s)
                if m:
                    dr = regs_of(m.group(2))[0]
                    if st.get(dr, 0) & 1:
                        self.report(seen_viol, i, "channel write of a tainted word 0", dr, st.get(dr, 0))
                    i += 1
                    continue
                m = re.match(r"(?:ctx->gpr\[(\d+)\]|(L\d+_\d+)) = (.*);$", s)
                if m:
                    dst = ("r" + m.group(1)) if m.group(1) else m.group(2)
                    rhs = m.group(3)
                    # a call of another lifted function inside a link statement
                    if "spu_link(" in rhs and "spu_func_" in rhs:
                        for a in range(3, 11):
                            if st.get("r%d" % a, 0):
                                self.report(seen_viol, i, "call argument is tainted", "r%d" % a, st.get("r%d" % a, 0))
                        st["r0"] = 0
                        i += 1
                        continue
                    mo = re.match(r"(spu_\w+)\((.*)\)$", rhs)
                    if mo:
                        args = self.split_args(mo.group(2))
                        args = [a for a in args if a not in ("&_sa",)]
                        mask, is_pat = self.op_mask(mo.group(1), args, st, pat)
                        st[dst] = mask
                        if is_pat:
                            pat = pat | {dst}
                        else:
                            pat = pat - {dst}
                    else:
                        rr = regs_of(rhs)
                        st[dst] = st.get(rr[0], 0) if rr else 0                    # a copy (ctx->gpr[n] = Lk_j) or a constant
                        pat = pat - {dst}
                        if rr and rr[0] in pat:
                            pat = pat | {dst}
                    i += 1
                    continue
                m = re.search(r"relocmod_\w+_spu_func_[0-9A-F]+\(ctx\)", s)
                if m and not s.startswith("void"):
                    for a in range(3, 11):
                        if st.get("r%d" % a, 0):
                            self.report(seen_viol, i, "call argument is tainted", "r%d" % a, st.get("r%d" % a, 0))
                    i += 1
                    continue
                self.unknown["stmt:" + re.sub(r"\d+", "N", s)[:60]] = self.unknown.get("stmt:" + re.sub(r"\d+", "N", s)[:60], 0) + 1
                i += 1
        return final if final is not None else dict(st0)

    @staticmethod
    def split_args(txt):
        out, depth, cur = [], 0, ""
        for ch in txt:
            if ch == "(":
                depth += 1
            elif ch == ")":
                depth -= 1
            if ch == "," and depth == 0:
                out.append(cur.strip())
                cur = ""
            else:
                cur += ch
        if cur.strip():
            out.append(cur.strip())
        return out

    def check_ret(self, st, i, seen):
        for r in ["r0", "r1"] + ["r%d" % k for k in range(80, 128)]:
            if st.get(r, 0):
                self.report(seen, i, "return with a tainted callee-saved/link register", r, st.get(r, 0))
        if st.get("r3", 0) & 1:
            self.report(seen, i, "return value word 0 tainted", "r3", st.get("r3", 0))

    def report(self, seen, i, what, reg, detail):
        key = (i, what, reg)
        if key in seen:
            return
        seen.add(key)
        self.viol.append((i + 1, what, reg, detail, self.lines[i].strip()[:110]))


def load_function(path, name):
    L = open(path, errors="replace").read().split("\n")
    s = next(i for i, l in enumerate(L) if l.startswith("void %s(" % name))
    e = next(i for i in range(s, len(L)) if L[i] == "}")
    return L, s, e


def main():
    path, name, mode = sys.argv[1], sys.argv[2], sys.argv[3]
    L, s, e = load_function(path, name)
    if mode == "A":
        a, b = int(sys.argv[4]) - 1, int(sys.argv[5])
        exact = {("r" + x) for x in sys.argv[6].split(",")} if len(sys.argv) > 6 and sys.argv[6] else set()
        blk = strip_spec(L[a:b])
        # live-in registers: read before written along the (straight) block
        written, livein = set(), set()
        for l in blk:
            t = l.strip()
            m = re.match(r"(?:ctx->gpr\[(\d+)\]|(L\d+_\d+)) = (.*);$", t)
            if not m:
                continue
            for r in regs_of(m.group(3)):
                if r not in written:
                    livein.add(r)
            written.add(("r" + m.group(1)) if m.group(1) else m.group(2))
        livein = {r for r in livein if r.startswith("r")}
        st0 = {r: (0 if r in exact else 0xE) for r in livein}
        an = Analysis(blk)
        fin = an.run(0, len(blk), st0)
        regs_written = sorted(int(r[1:]) for r in written if r.startswith("r"))
        bad0 = [r for r in regs_written if fin.get("r%d" % r, 0) & 1]
        print("block lines %d-%d: %d lean statements, live-in %s" % (a + 1, b, len(blk), sorted(int(r[1:]) for r in livein)))
        print("registers written: %s" % regs_written)
        print("word 0 tainted in: %s" % (bad0 or "none"))
        print("unknown ops/statements:", an.unknown or "none")
        print("RESULT A:", "PASS (word 0 of every result depends on word 0 of the inputs alone)" if not bad0 and not an.unknown else "FAIL")
        return 1 if bad0 or an.unknown else 0
    if mode == "B":
        after = int(sys.argv[4]) - 1
        wr = [int(x) for x in sys.argv[5].split(",") if x]
        keep = [int(x) for x in sys.argv[6].split(",") if x] if len(sys.argv) > 6 else []
        body = strip_spec(L[s:e + 1])
        target = L[after]
        cand = [i for i, l in enumerate(body) if l == target]
        pos_orig = sum(1 for l in L[s:after] if l == target)
        idx = cand[pos_orig] if pos_orig < len(cand) else cand[-1]
        st0 = {"r%d" % r: 0xE for r in wr}
        for r in keep:
            st0["r%d" % r] = 0xF
        an = Analysis(body)
        an.run(idx, len(body), st0)
        print("function %s from line %d: tainted words 1-3 of r%s, all words of r%s" % (name, after + 1, wr, keep))
        print("unknown ops/statements:", an.unknown or "none")
        for v in an.viol:
            print("  VIOLATION line %d: %s (%s %s): %s" % v)
        ok = not an.viol and not an.unknown
        print("RESULT B:", "PASS (no tainted word reaches a store, branch, address, call or return)" if ok else "FAIL")
        return 0 if ok else 1


sys.exit(main())
