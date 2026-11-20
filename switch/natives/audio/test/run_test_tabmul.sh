#!/bin/bash
# Replay test of the native table-gain loop (relocmod_008f7300 function 0x2320, label loc_00002568) against the lifted loop, through the
# engine's own dispatch code (x86-64 host, AVX2 + FMA).
#   run_test_tabmul.sh [cases] [seed] [san|plain] [mode: 0 replay (default), 1 the native's check run, 2 benchmark]
#   MUTATE=1..4  builds the native with one deliberate error (a negative control: the run must FAIL):
#                1 the table word read one slot off, 2 the multiply replaced by a copy, 3 the accumulator update's compare unsigned, 4 the carried r11 words 1..3 dropped
#   MUTATE_MATCHER=1  takes the resident_code / code_base clause out of the engine's matcher (the run92 bug): must FAIL.
set -eu
HERE="$(cd "$(dirname "$(readlink -f "$0")")" && pwd)"
R="$(cd "$HERE/../../../.." && pwd)"
OUT="${OUT:-$R/work/aud-test-tabmul}"
CASES="${1:-20000}"; SEED="${2:-1}"; SAN="${3:-san}"; MODE="${4:-0}"
LIFT="$R/work/port-switch/spu/relocmod_008f7300"
[ -f "$LIFT/spu_recomp.c" ] || { echo "no $LIFT/spu_recomp.c: the Switch lift first"; exit 1; }
mkdir -p "$OUT"
FLAGS="-mavx2 -mfma -msse4.1 -DSPU_LS_FASTPATH=1 -DSPU_FLOAT_RZ_ONLY=1 -fno-strict-aliasing -fwrapv -ffp-contract=off -w"
INC="-I$R/engine/runtime/spu -I$R/engine/include -I$R/engine/runtime/ppu -I$R/engine/runtime/memory -I$R/engine/runtime/syscalls -I$R/engine/runtime/platform -I$LIFT -I$HERE/.."
if [ "$SAN" = san ]; then OPT="-O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer"; else OPT="-O2"; fi
RFLAGS="-I$OUT -I$HERE"
python3 -I "$HERE/extract_real_dispatch.py" "$R/engine/runtime/spu/spu_channels.c" "$OUT/real_dispatch.inc"
if [ -n "${MUTATE_MATCHER:-}" ]; then
    [ -f "$OUT/spu_native_dispatch.inc" ] || cp "$R/engine/runtime/spu/spu_native_dispatch.inc" "$OUT/spu_native_dispatch.inc"   # the matcher lives there
    python3 -I - "$OUT/spu_native_dispatch.inc" <<'PYEOF'
import sys
p = sys.argv[1]; s = open(p).read()
import re
t = re.sub(r"\|\|\s*spu_native_reloc_running\([^)]*\)", "", s)
if t == s: sys.exit("MUTATE_MATCHER: the matcher text was not found")
open(p, "w").write(t)
PYEOF
fi
python3 -I "$HERE/../patch_lifted.py" tabmul-twin "$LIFT/spu_recomp.c" "$OUT/lifted_tabmul.c"
cp "$HERE/../aud_tabmul_native.c" "$HERE/../aud_common.h" "$HERE/../aud_float.h" "$HERE/../aud_ops.h" "$OUT/"
if [ -n "${MUTATE:-}" ]; then
    case "$MUTATE" in
    1) sed -i 's/aud_ld32(ls, ta));/aud_ld32(ls, ta + 4u));/' "$OUT/aud_tabmul_native.c" ;;
    2) sed -i 's/const uint32_t out = aud_fm(aud_csflt(aud_ld32(ls, c->r8), 155), aud_ld32(ls, ta));/const uint32_t out = aud_csflt(aud_ld32(ls, c->r8), 155) + 0u * aud_ld32(ls, ta);/' "$OUT/aud_tabmul_native.c" ;;
    3) sed -i 's/const int up = (int32_t)r15\[i\] > (int32_t)m;/const int up = r15[i] > m;/' "$OUT/aud_tabmul_native.c" ;;
    4) sed -i 's/ctx->gpr\[11\]._u32\[i\] = c.r11\[i\]; ctx->gpr\[16\]._u32\[i\] = c.r16\[i\];/ctx->gpr[11]._u32[i] = i ? ctx->gpr[11]._u32[i] : c.r11[i]; ctx->gpr[16]._u32[i] = c.r16[i];/' "$OUT/aud_tabmul_native.c" ;;
    esac
    cmp -s "$HERE/../aud_tabmul_native.c" "$OUT/aud_tabmul_native.c" && { echo "mutation $MUTATE did not change the source"; exit 1; }
fi
cp "$HERE/test_aud_tabmul.c" "$OUT/test_aud_tabmul.c"
gcc $OPT $FLAGS $INC -c "$OUT/lifted_tabmul.c" -o "$OUT/lifted_tabmul.o"
gcc $OPT $FLAGS $RFLAGS -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -I"$OUT" $INC -c "$OUT/test_aud_tabmul.c" -o "$OUT/test_aud_tabmul.o"
gcc $OPT -c "$HERE/stubs.c" -o "$OUT/stubs.o"
gcc $OPT "$OUT/test_aud_tabmul.o" "$OUT/lifted_tabmul.o" "$OUT/stubs.o" -o "$OUT/test_aud_tabmul" -lm
ASAN_OPTIONS=detect_leaks=0 "$OUT/test_aud_tabmul" "$CASES" "$SEED" "$MODE"
