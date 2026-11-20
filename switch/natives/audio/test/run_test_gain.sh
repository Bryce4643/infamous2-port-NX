#!/bin/bash
# Replay test of the native audio channel gain curve (relocmod_00905b00, the float block at label loc_00001328) against the lifted code,
# through the engine's own dispatch code (x86-64 host, AVX2 + FMA).
#   run_test_gain.sh [cases] [seed] [san|plain] [mode: 0 replay (default), 1 the native's check run, 2 benchmark]
#   MUTATE=1..3  builds the native with one deliberate error (a negative control: the run must FAIL):
#                1 the generated block with two operands of its last select swapped, 2 only r9 written back, 3 the double constant r71's second word dropped
#   MUTATE_MATCHER=1  takes the resident_code / code_base clause out of the engine's matcher (the run92 bug): must FAIL.
set -eu
HERE="$(cd "$(dirname "$(readlink -f "$0")")" && pwd)"
R="$(cd "$HERE/../../../.." && pwd)"
OUT="${OUT:-$R/work/aud-test-gain}"
CASES="${1:-20000}"; SEED="${2:-1}"; SAN="${3:-san}"; MODE="${4:-0}"
LIFT="$R/work/port-switch/spu/relocmod_00905b00"
[ -f "$LIFT/spu_recomp.c" ] || { echo "no $LIFT/spu_recomp.c: the Switch lift first"; exit 1; }
mkdir -p "$OUT/gen"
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
# the lifted block must still be the text the generated include was made from (blocktool.py), merged body and chunk alike
python3 -I "$HERE/../blocktool.py" check "$LIFT/spu_recomp.c" relocmod_00905b00_spu_func_00000030 loc_00001328 spu_spec_done_9 "$HERE/../gen/aud_gain_block.inc"
python3 -I "$HERE/../blocktool.py" check "$LIFT/spu_recomp.c" relocmod_00905b00_spu_func_00001328 - spu_spec_done_21 "$HERE/../gen/aud_gain_block.inc"
python3 -I "$HERE/../patch_lifted.py" gain-twin "$LIFT/spu_recomp.c" "$OUT/lifted_gain.c"
cp "$HERE/../aud_gain_native.c" "$HERE/../aud_common.h" "$HERE/../aud_float.h" "$HERE/../aud_ops.h" "$OUT/"
cp "$HERE/../gen/aud_gain_block.inc" "$OUT/gen/"
if [ -n "${MUTATE:-}" ]; then
    case "$MUTATE" in
    1) sed -i 's/    r9 = ((r10) \& ~(r77)) | ((r25) \& (r77));/    r9 = ((r10) \& ~(r25)) | ((r77) \& (r25));/' "$OUT/gen/aud_gain_block.inc" ;;
    2) sed -i 's/for (int i = 0; i < 4; i++) ctx->gpr\[s_out\[i\]\] = splat(out\[i\]);/for (int i = 0; i < 1; i++) ctx->gpr[s_out[i]] = splat(out[i]);/' "$OUT/aud_gain_native.c" ;;
    3) sed -i 's/L75_355 = spu_dfm(L5_354, r71);/L75_355 = spu_dfm(L5_354, aud_splat(r71._u32[0]));/' "$OUT/gen/aud_gain_block.inc" ;;
    esac
    cmp -s "$HERE/../aud_gain_native.c" "$OUT/aud_gain_native.c" && cmp -s "$HERE/../gen/aud_gain_block.inc" "$OUT/gen/aud_gain_block.inc" && { echo "mutation $MUTATE did not change the source"; exit 1; }
fi
cp "$HERE/test_aud_gain.c" "$OUT/test_aud_gain.c"
gcc $OPT $FLAGS $INC -c "$OUT/lifted_gain.c" -o "$OUT/lifted_gain.o"
gcc $OPT $FLAGS $RFLAGS -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -I"$OUT" $INC -c "$OUT/test_aud_gain.c" -o "$OUT/test_aud_gain.o"
gcc $OPT -c "$HERE/stubs.c" -o "$OUT/stubs.o"
gcc $OPT "$OUT/test_aud_gain.o" "$OUT/lifted_gain.o" "$OUT/stubs.o" -o "$OUT/test_aud_gain" -lm
ASAN_OPTIONS=detect_leaks=0 "$OUT/test_aud_gain" "$CASES" "$SEED" "$MODE"
