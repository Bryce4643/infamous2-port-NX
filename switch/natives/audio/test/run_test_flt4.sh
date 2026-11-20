#!/bin/bash
# Replay test of the native audio four-state filter (relocmod_008f4300 0x30) against the lifted function, through the engine's own
# dispatch code (x86-64 host, AVX2 + FMA).
#   run_test_flt4.sh [cases] [seed] [san|plain] [mode: 0 replay (default), 1 the native's check run, 2 benchmark]
#   MUTATE=1..4  builds the native with one deliberate error (a negative control: the run must FAIL).
#   MUTATE_MATCHER=1  takes the resident_code / code_base clause out of the engine's matcher (the run92 bug): must FAIL.
set -eu
HERE="$(cd "$(dirname "$(readlink -f "$0")")" && pwd)"
R="$(cd "$HERE/../../../.." && pwd)"
OUT="${OUT:-$R/work/aud-test-flt4}"
CASES="${1:-20000}"; SEED="${2:-1}"; SAN="${3:-san}"; MODE="${4:-0}"
LIFT="$R/work/port-switch/spu/relocmod_008f4300"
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
cp "$LIFT/spu_recomp.c" "$OUT/lifted_flt4.c"
python3 -I "$HERE/../patch_lifted.py" flt4 "$OUT/lifted_flt4.c"
cp "$HERE/../aud_flt4_native.c" "$OUT/aud_flt4_native.c"
cp "$HERE/../aud_common.h" "$HERE/../aud_float.h" "$OUT/"
if [ -n "${MUTATE:-}" ]; then
    case "$MUTATE" in
    1) sed -i 's/uint32_t v = aud_fma(c1, s0, aud_fm(c0, t));/uint32_t v = aud_fma(c1, s1, aud_fm(c0, t));/' "$OUT/aud_flt4_native.c" ;;
    2) sed -i 's/const uint32_t t = aud_fa(x, s1);/const uint32_t t = aud_fa(x, s0);/' "$OUT/aud_flt4_native.c" ;;
    3) sed -i 's/s1 = s0; s0 = x; s3 = s2; s2 = y;/s1 = s0; s0 = y; s3 = s2; s2 = x;/' "$OUT/aud_flt4_native.c" ;;
    4) sed -i 's/aud_st32(ls, PP, P);/aud_st32(ls, PP, P + 4);/' "$OUT/aud_flt4_native.c" ;;
    esac
    cmp -s "$HERE/../aud_flt4_native.c" "$OUT/aud_flt4_native.c" && { echo "mutation $MUTATE did not change the source"; exit 1; }
fi
cp "$HERE/test_aud_flt4.c" "$OUT/test_aud_flt4.c"
gcc $OPT $FLAGS $INC -c "$OUT/lifted_flt4.c" -o "$OUT/lifted_flt4.o"
gcc $OPT $FLAGS $RFLAGS -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -I"$OUT" $INC -c "$OUT/test_aud_flt4.c" -o "$OUT/test_aud_flt4.o"
gcc $OPT -c "$HERE/stubs.c" -o "$OUT/stubs.o"
gcc $OPT "$OUT/test_aud_flt4.o" "$OUT/lifted_flt4.o" "$OUT/stubs.o" -o "$OUT/test_aud_flt4" -lm
ASAN_OPTIONS=detect_leaks=0 "$OUT/test_aud_flt4" "$CASES" "$SEED" "$MODE"
