"""The replay test runs the standalone chunk 0x2AF8 of relocmod_0090ce80; the Switch build hooks the merged body of 0x16D8. This
checks that the loop is the same text in both (after the lifter's local numbering is normalised): every statement from the loop head
to the loop exit, the speculative float runs and their lean twins included.

    python -I check_twin.py <work/port-switch/spu/relocmod_0090ce80/spu_recomp.c>   (exit 0 and "identical" when it is)"""
import re
import sys

L = open(sys.argv[1], errors="replace").read().split("\n")


def norm(l):
    l = l.strip()
    l = re.sub(r"\bL\d+_\d+\b", "L", l)
    l = re.sub(r"spu_spec_fail\[\d+\]", "SF", l)
    l = re.sub(r"spu_spec_done_\d+", "DONE", l)
    l = re.sub(r"speculative float run \d+", "run", l)
    l = re.sub(r"\b_n\d+\b", "_n", l)
    l = l.replace("goto loc_00002AE8;", "JMP2AE8")
    l = l.replace("{ SPU_DIRECT(ctx, (ctx->code_base + 0x2AE8u), relocmod_0090ce80_spu_func_00002AE8); }", "JMP2AE8")
    return re.sub(r"if \(ctx->gpr\[59\]\._u32\[0\] == 0\) JMP2AE8", "BACKBRANCH", l)


a0 = [i for i, l in enumerate(L) if l == "loc_00002AF8:"]
a1 = [i for i, l in enumerate(L) if l == "loc_00002DB0:"]
if len(a0) != 1 or len(a1) != 1:
    sys.exit("FAIL: merged body labels not found")
merged = [norm(l) for l in L[a0[0] + 1:a1[0]] if l.strip() and "spu_native_entry" not in l]
s = [i for i, l in enumerate(L) if l.startswith("void relocmod_0090ce80_spu_func_00002AF8(")]
if len(s) != 1:
    sys.exit("FAIL: standalone chunk not found")
e = next(i for i in range(s[0] + 1, len(L)) if L[i] == "}")
twin = [norm(l) for l in L[s[0] + 2:e] if l.strip() and "spu_native_entry" not in l]
if twin and twin[-1].startswith("{ SPU_DIRECT(ctx, (ctx->code_base + 0x2DB0u)"):
    twin = twin[:-1]                                  # the merged body falls through into loc_00002DB0
bad = [i for i, (x, y) in enumerate(zip(merged, twin)) if x != y]
if len(merged) != len(twin) or bad:
    sys.exit("FAIL: merged %d statements, standalone %d, %d differ (first at %s)" % (len(merged), len(twin), len(bad), bad[:1]))
print("identical: %d statements from the loop head to the loop exit" % len(merged))
