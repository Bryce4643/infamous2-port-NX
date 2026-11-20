#!/bin/bash
# Host test of switch/natives/job213_220_native.c (the collision-query cull fast-forward of SPU job modules 213 and 220) against the lifted tree
# walks, through the engine's real dispatch code (x86-64, AVX2 + FMA; the native's NEON through enemy_neon_x86.h; MXCSR round-to-zero +
# flush-to-zero as the Switch's FPCR; the lifted float helpers cross-checked against their exact integer path, -DSPU_FLOAT_RZ_CHECK).
#   run_test_cull.sh [cases] [seed] [mode: 0 replay (default), 1 the native's own check run (PS3_NATIVE_J213/J220=2), 2 benchmark]
#   MUTATE=<n>        builds the native with one deliberate error (a negative control: the run must FAIL); the list is in MUTANTS below
#   MUTATE_MATCHER=1  takes the image match out of the engine's matcher (the run92 class of bug): must FAIL
# The lifted modules are read from work/port-switch/spu (the tree's files, patched or not) and patched in a COPY under $OUT (patch_cull.py), so a run
# leaves the tree alone and tests exactly the text patch_cull.py makes.
set -eu
HERE="$(cd "$(dirname "$(readlink -f "$0")")" && pwd)"
R="${R:-$(cd "$HERE/../../../.." && pwd)}"; NAT="${NAT:-$HERE/../..}"
OUT="${OUT:-${TMPDIR:-/tmp}/cull-test}"
CASES="${1:-20000}"; SEED="${2:-1}"; MODE="${3:-0}"
M213=jobmod_8fd02a060da4_ef430; M220=jobmod_cbb4b5c85d75_e59f8
rm -rf "$OUT/lifted"; mkdir -p "$OUT/lifted/$M213" "$OUT/lifted/$M220"
for m in $M213 $M220; do cp "$R/work/port-switch/spu/$m/spu_recomp.c" "$R/work/port-switch/spu/$m/spu_recomp.h" "$OUT/lifted/$m/"; done
python3 -I "$HERE/../patch_cull.py" "$OUT/lifted"
python3 -I "$HERE/extract_real_dispatch.py" "$R/engine/runtime/spu/spu_channels.c" "$OUT/real_dispatch.inc"
if [ -n "${MUTATE_MATCHER:-}" ]; then python3 -I - "$OUT/spu_native_dispatch.inc" <<'PYEOF'
import sys
p = sys.argv[1]; s = open(p).read()
old = ("if (s_native[i].image_id == ctx->resident_ovl || s_native[i].image_id == ctx->image_id ||\n"
       "            spu_native_reloc_running(ctx, s_native[i].image_id, addr)) {")
if old not in s: sys.exit("MUTATE_MATCHER: the matcher text was not found")
open(p, "w").write(s.replace(old, "if (0) {"))
PYEOF
fi
# the walks twice from the lifted files: with the hook (and the twin), and as the reference
python3 -I - "$OUT" <<'PYEOF'
import re, sys
out = sys.argv[1]
# per module: the walk's chain of functions (213: one; 220: 0x6BA0 sets up and jumps to 0x6C44, which jumps to the walk 0x6C64), the one with the hook last
CHAINS = {"213": ("jobmod_8fd02a060da4_ef430", [("000103B8", "ref213_walk")]),
          "220": ("jobmod_cbb4b5c85d75_e59f8", [("00006BA0", "ref220_walk"), ("00006C44", "ref220_6C44"), ("00006C64", "ref220_6C64")])}
for tag, (mod, chain) in CHAINS.items():
    lines = open("%s/lifted/%s/spu_recomp.c" % (out, mod), errors="replace").read().split("\n")
    def body_of(fn):
        head = "void %s_spu_func_%s(spu_context* ctx) {" % (mod, fn)
        st = lines.index(head)
        return lines[st:next(i for i in range(st, len(lines)) if lines[i] == "}") + 1]
    b = next(i for i, l in enumerate(lines) if l.startswith("/* ---- BEGIN cull twin"))
    e = next(i for i in range(b, len(lines)) if lines[i].startswith("/* ---- END cull twin"))
    twin = lines[b:e + 1]
    walk = chain[-1][0]
    if not any("spu_native_entry(ctx, " in l for l in body_of(walk)):
        sys.exit("the hook is not in the lifted walk")
    pre = ['#include "spu_recomp.h"', '#include "spu_helpers.h"', "static unsigned char spu_spec_fail[256];"]
    pre += ["void %s(spu_context* ctx);" % r for _, r in chain]
    hooked = [l for fn, _ in chain for l in body_of(fn) + [""]]
    names = {"%s_spu_func_%s" % (mod, fn): ref for fn, ref in chain}
    ref = []
    for fn, _ in chain:
        for l in body_of(fn):
            if "spu_native_entry" in l: continue
            for k, v in names.items(): l = l.replace(k, v)
            ref.append(l)
        ref.append("")
    # the reference's entry is named ref<tag>_walk (the test's name), whatever function that is in the chain
    first = chain[0][1]
    if first != "ref%s_walk" % tag: ref.append("void ref%s_walk(spu_context* ctx) { %s(ctx); }" % (tag, first))
    import os
    path, text = "%s/lifted_%s.c" % (out, tag), "\n".join(pre + hooked + [""] + twin + [""] + ref) + "\n"
    if not os.path.exists(path) or open(path).read() != text:
        open(path, "w").write(text)
print("walks extracted: hooked + twin + reference for 213 and 220 (220: the chain 0x6BA0 -> 0x6C44 -> 0x6C64)")
PYEOF
cp "$NAT/job213_220_native.c" "$OUT/job213_220_native.c"
if [ -n "${MUTATE:-}" ]; then python3 -I - "$OUT/job213_220_native.c" "$MUTATE" <<'PYEOF'
import sys
p, n = sys.argv[1], int(sys.argv[2])
MUTANTS = {
 1: ("vcgtq_f32(FV_(nc->qmax), FV_(bmin))", "vcgtq_f32(FV_(bmin), FV_(nc->qmax))", "the query-max test with its operands swapped"),
 2: ("bmin = vbslq_u32(gmn, mn2, mn1);", "bmin = vbslq_u32(gmn, mn1, mn2);", "the union's minimum picks the larger"),
 3: ("nc->two = (g[87]._u32[0] & g[88]._u32[0]) != 0;", "nc->two = 0;", "the second matrix never applies"),
 4: ("bmin = vcopyq_laneq_u32(bmin, 3, bmin, 2);", "bmin = vcopyq_laneq_u32(bmin, 3, bmin, 1);", "lane 3 of the box minimum is lane 1"),
 5: ("if (vgetq_lane_u32(qa, 3) & 0x00800000u)", "if (vgetq_lane_u32(qa, 3) & 0x00400000u)", "the matrix byte's bit tested is bit 6, not the sign"),
 6: ("for (; i < lim; i++) {", "for (; i <= lim; i++) {", "the last entry is taken natively too"),
 7: ("#define BOUND   0x5D800000u", "#define BOUND   0x7F800000u", "the bound is exponent 255 (large values overflow into Inf)"),
 8: ("for (int k = 0; k < 4; k++) ctx->gpr[81]._u32[k] = j;", "for (int k = 0; k < 1; k++) ctx->gpr[81]._u32[k] = j;", "only lane 0 of r81 is written"),
 9: ("    if (j == i0) return 0;\n    for (int k = 0; k < 4; k++) ctx->gpr[81]._u32[k] = j;", "    if (j == i0) return 0;\n    for (int k = 0; k < 4; k++) ctx->gpr[81]._u32[k] = j; ctx->gpr[80]._u32[0] = 0;", "a plain skip writes r80 too"),
 10: ("(vgetq_lane_u32(qa, 3) >> 16) & 0x7Fu;", "(vgetq_lane_u32(qa, 3) >> 16) & 0x3Fu;", "the matrix index uses 6 bits"),
 11: ("*mx = fadd_(cc, UV_(u));", "*mx = fsub_(cc, UV_(u)); *mn = fadd_(cc, UV_(u)); return; *mx = fadd_(cc, UV_(u));", "maximum and minimum swapped"),
 12: ("u = vmulq_laneq_f32(g, FV_(h), 1);", "u = vmulq_laneq_f32(g, FV_(h), 0);", "the half extent's first product uses hx"),
 13: ("const V cen = fmul_(fadd_(qa, qb), K_(0x3F000000u));", "const V cen = fadd_(qa, qb);", "the centre is not halved"),
 14: ("qmin = vsetq_lane_u32(g[83]._u32[0], qmin, 3);", "qmin = vcopyq_laneq_u32(qmin, 3, qmin, 2);", "lane 3 of the query minimum is lane 2, not r83 word 0"),
 15: ("if (vmaxvq_u32(mx) >= BOUND) return -1;", "if (vmaxvq_u32(mx) >= BOUND && 0) return -1;", "the range bound is not enforced"),
 16: ("const uint32_t e = (i << 5) + nc->base;", "const uint32_t e = (i << 4) + nc->base;", "the entry stride is 16"),
 17: ("|| !vminvq_u32(vceqq_u32(W_(g[82]), K_(0x00010203u)))", "|| 0", "the shuffle pattern is not checked"),
 18: ("vmaxvq_u32(vandq_u32(qmax, K_(EXP255))) == EXP255) { *why = DECL_QUERY; return 0; }", "0) { *why = DECL_QUERY; return 0; }", "exponent 255 in the query is not declined"),
 19: ("r._u32[k] = (i << 5) + w[k];", "r._u32[k] = ((i + 1) << 5) + w[k];", "the entry address quad of r80 is one entry off"),
 20: ("const uint32_t w[4] = { vgetq_lane_u32(hdr, 1), vgetq_lane_u32(hdr, 2), vgetq_lane_u32(hdr, 3), vgetq_lane_u32(hdr, 0) };", "const uint32_t w[4] = { vgetq_lane_u32(hdr, 0), vgetq_lane_u32(hdr, 1), vgetq_lane_u32(hdr, 2), vgetq_lane_u32(hdr, 3) };", "the entry address quad takes the header quad unrotated"),
 21: ("            ctx->gpr[80] = entry_r80(ctx, n - 1u);\n", "            (void)entry_r80;\n", "the exit hand-over does not set r80"),
 22: ("        ctx->gpr[80] = entry_r80(ctx, j);\n", "", "the candidate hand-over does not set r80"),
 23: ("for (int k = 0; k < 4; k++) ctx->gpr[81]._u32[k] = j;  /* a candidate", "for (int k = 0; k < 1; k++) ctx->gpr[81]._u32[k] = j;  /* a candidate", "the candidate hand-over sets lane 0 of r81 only"),
 24: ("if (s_jump_on && (stop == STOP_EXIT || stop == STOP_CAND)) {", "if (s_jump_on && (stop == STOP_EXIT || stop == STOP_CAND || stop == STOP_BOUND)) {", "an entry outside the model is handed to the hit path"),
}
old, new, what = MUTANTS[n][:3]
s = open(p).read()
if old not in s: sys.exit("MUTATE=%d: the text to change was not found" % n)
open(p, "w").write(s.replace(old, new, 1))
print("MUTANT %d: %s" % (n, what))
PYEOF
cmp -s "$NAT/job213_220_native.c" "$OUT/job213_220_native.c" && { echo "mutation did not change the source"; exit 1; }; fi
# RZCHECK=0 leaves the lifted float helpers' cross-check against their exact integer path off (faster; the default checks every op)
RZC="-DSPU_FLOAT_RZ_CHECK=1"; [ "${RZCHECK:-1}" = 0 ] && RZC=""
FLAGS="-O2 -mavx2 -mfma -msse4.1 -DSPU_LS_FASTPATH=1 -DSPU_FLOAT_RZ_ONLY=1 $RZC -fno-strict-aliasing -fwrapv -ffp-contract=off -w"
INC="-I$R/engine/runtime/spu -I$R/engine/include -I$R/engine/runtime/ppu -I$R/engine/runtime/memory -I$R/engine/runtime/syscalls -I$R/engine/runtime/platform"
for t in 213 220; do
    mod=$M213; [ $t = 220 ] && mod=$M220
    if [ ! -f "$OUT/lifted_$t.o" ] || [ "$OUT/lifted_$t.c" -nt "$OUT/lifted_$t.o" ]; then gcc $FLAGS $INC -I"$OUT/lifted/$mod" -c "$OUT/lifted_$t.c" -o "$OUT/lifted_$t.o"; fi
done
gcc $FLAGS -DCOL_NEON_SHIM=1 -DREAL_DISPATCH=1 $INC -I"$OUT" -I"$HERE" -c "$HERE/test_cull.c" -o "$OUT/test_cull.o"
gcc -O2 -c "$HERE/stubs_cull.c" -o "$OUT/stubs_cull.o"
gcc "$OUT/test_cull.o" "$OUT/lifted_213.o" "$OUT/lifted_220.o" "$OUT/stubs_cull.o" -o "$OUT/test_cull" -lm -lpthread
"$OUT/test_cull" "$CASES" "$SEED" "$MODE"
