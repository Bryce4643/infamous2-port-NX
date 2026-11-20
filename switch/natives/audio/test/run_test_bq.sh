#!/bin/bash
# Replay test of the native audio biquad filter bank against the lifted function (x86-64 host, AVX2 + FMA).
#   run_test_bq.sh [cases] [seed] [san|plain] [mode: 0 replay (default), 1 the native's check run, 2 benchmark]
#   Every call goes through the engine's own dispatch code (spu_channels.c lines cut out by extract_real_dispatch.py: registry,
#   spu_lifted_lookup, spu_native_entry and its matcher), the native registered by its own constructor, the module resident in a
#   context slot as a GET leaves it, with negative controls (broken image match). No stub of spu_native_entry exists.
#   MUTATE=1..3  builds the native with one deliberate error (a negative control: the run must FAIL).
set -eu
HERE="$(cd "$(dirname "$(readlink -f "$0")")" && pwd)"
R="$(cd "$HERE/../../../.." && pwd)"
OUT="${OUT:-$R/work/aud-test-bq}"
CASES="${1:-20000}"; SEED="${2:-1}"; SAN="${3:-san}"; MODE="${4:-0}"
LIFT="$R/work/port-switch/spu/relocmod_00907980"
[ -f "$LIFT/spu_recomp.c" ] || { echo "no $LIFT/spu_recomp.c: the Switch lift first"; exit 1; }
mkdir -p "$OUT"
FLAGS="-mavx2 -mfma -msse4.1 -DSPU_LS_FASTPATH=1 -DSPU_FLOAT_RZ_ONLY=1 -fno-strict-aliasing -fwrapv -ffp-contract=off -w"
INC="-I$R/engine/runtime/spu -I$R/engine/include -I$R/engine/runtime/ppu -I$R/engine/runtime/memory -I$R/engine/runtime/syscalls -I$R/engine/runtime/platform -I$LIFT -I$HERE/.."
if [ "$SAN" = san ]; then OPT="-O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer"; else OPT="-O2"; fi
python3 -I "$HERE/extract_real_dispatch.py" "$R/engine/runtime/spu/spu_channels.c" "$OUT/real_dispatch.inc"
RFLAGS="-I$OUT -I$HERE"
if [ -n "${MUTATE_MATCHER:-}" ]; then   # the run92 bug: the matcher without the resident_code / code_base clause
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
cp "$LIFT/spu_recomp.c" "$OUT/lifted_bq.c"
python3 -I "$HERE/../patch_lifted.py" biquad "$OUT/lifted_bq.c"
cp "$HERE/../aud_biquad_native.c" "$OUT/aud_biquad_native.c"
if [ -n "${MUTATE:-}" ]; then
    case "$MUTATE" in
    1) sed -i 's/uint32_t acc = s_fma(c0, x, p);/uint32_t acc = s_fma(c1, x, p);/' "$OUT/aud_biquad_native.c" ;;
    2) sed -i 's/static __attribute__((noinline, cold)) uint32_t s_fma_slow(uint32_t a, uint32_t b, uint32_t c) { return spu__fma_lane(a, b, c, 0, 0); }/static __attribute__((noinline, cold)) uint32_t s_fma_slow(uint32_t a, uint32_t b, uint32_t c) { return f_bits(__builtin_fmaf(bits_f(a), bits_f(b), bits_f(c))); }/' "$OUT/aud_biquad_native.c" ;;
    3) sed -i 's/x2 = x1; y2 = y1; x1 = x; y1 = y;/x2 = x1; y2 = y1; x1 = y; y1 = x;/' "$OUT/aud_biquad_native.c" ;;
    esac
    cmp -s "$HERE/../aud_biquad_native.c" "$OUT/aud_biquad_native.c" && { echo "mutation $MUTATE did not change the source"; exit 1; }
fi
cp "$HERE/test_aud_bq.c" "$OUT/test_aud_bq.c"
gcc $OPT $FLAGS $INC -c "$OUT/lifted_bq.c" -o "$OUT/lifted_bq.o"
gcc $OPT $FLAGS $RFLAGS -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -I"$OUT" $INC -c "$OUT/test_aud_bq.c" -o "$OUT/test_aud_bq.o"
gcc $OPT -c "$HERE/stubs.c" -o "$OUT/stubs.o"
gcc $OPT "$OUT/test_aud_bq.o" "$OUT/lifted_bq.o" "$OUT/stubs.o" -o "$OUT/test_aud_bq" -lm
ASAN_OPTIONS=detect_leaks=0 "$OUT/test_aud_bq" "$CASES" "$SEED" "$MODE"
