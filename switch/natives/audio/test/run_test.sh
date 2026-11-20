#!/bin/bash
# Replay test of the native audio reverb loop against the lifted code (x86-64 host, AVX2 + FMA).
#   run_test.sh [cases] [seed] [san|plain] [check]
#   Every call goes through the engine's own dispatch code (spu_channels.c lines cut out by extract_real_dispatch.py: registry,
#   spu_lifted_lookup, spu_native_entry and its matcher), the native registered by its own constructor, the module resident in a
#   context slot as a GET leaves it, with negative controls (broken image match). No stub of spu_native_entry exists.
#   NEON=1: the native's NEON branch (the code the Switch runs) through neon_x86.h instead of its AVX2 branch.
#   MUTATE_MATCHER=1 (with REAL=1) takes the resident_code / code_base clause out of the matcher: the run92 bug, must FAIL.
# Needs the Switch lift (work/port-switch/spu/relocmod_0090ce80/). OUT (default: a directory beside the repo's work/)
# holds the objects. san = AddressSanitizer + UBSan on everything (default), plain = -O2 only.
#   MUTATE=1..4  builds the native with one deliberate error (a negative control: the run must FAIL).
set -eu
HERE="$(cd "$(dirname "$(readlink -f "$0")")" && pwd)"
R="$(cd "$HERE/../../../.." && pwd)"
OUT="${OUT:-$R/work/aud-test}"
CASES="${1:-20000}"; SEED="${2:-1}"; SAN="${3:-san}"; CHECK="${4:-}"
LIFT="$R/work/port-switch/spu/relocmod_0090ce80"
[ -f "$LIFT/spu_recomp.c" ] || { echo "no $LIFT/spu_recomp.c: the Switch lift first"; exit 1; }
mkdir -p "$OUT"
FLAGS="-mavx2 -mfma -msse4.1 -DSPU_LS_FASTPATH=1 -DSPU_FLOAT_RZ_ONLY=1 -fno-strict-aliasing -fwrapv -ffp-contract=off -w"
INC="-I$R/engine/runtime/spu -I$R/engine/include -I$R/engine/runtime/ppu -I$R/engine/runtime/memory -I$R/engine/runtime/syscalls -I$R/engine/runtime/platform -I$LIFT -I$HERE/.."
if [ "$SAN" = san ]; then OPT="-O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer"; else OPT="-O2"; fi
python3 -I "$HERE/extract_real_dispatch.py" "$R/engine/runtime/spu/spu_channels.c" "$OUT/real_dispatch.inc"
RFLAGS="-I$OUT -I$HERE"
[ -n "${NEON:-}" ] && RFLAGS="$RFLAGS -DAUD_NEON_SHIM=1"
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
python3 -I "$HERE/../patch_lifted.py" twin "$LIFT/spu_recomp.c" "$OUT/lifted_twin.c"
NATIVE="$HERE/../aud_fdn_native.c"
if [ -n "${MUTATE:-}" ]; then   # negative controls: the native wrong in one way
    cp "$NATIVE" "$OUT/aud_fdn_native.c"
    case "$MUTATE" in
    1) sed -i 's/v_stbe(ls + pe, v_flush(v_add(q, E)));/v_stbe(ls + pe, v_flush(v_sub(q, E)));/' "$OUT/aud_fdn_native.c" ;;
    2) sed -i 's/v_stbe(ls + pa, v_flush(nB));/v_stbe(ls + pa, nB);/' "$OUT/aud_fdn_native.c" ;;
    3) sed -i 's/const v4 t3 = v_add(C2, t1), t4 = v_add(C2, t2);/const v4 t3 = v_add(t1, C2), t4 = v_add(t2, D2);/' "$OUT/aud_fdn_native.c" ;;
    4) sed -i 's/put_be32(ls + g->cnt\[0\], cnt0 + 4u \* k);/put_be32(ls + g->cnt[0], cnt0 + 4u * k + 1);/' "$OUT/aud_fdn_native.c" ;;
    esac
    cmp -s "$NATIVE" "$OUT/aud_fdn_native.c" && { echo "mutation $MUTATE did not change the source"; exit 1; }
    NATIVE="$OUT/aud_fdn_native.c"; INC="$INC -I$OUT"
fi
cp "$HERE/test_aud_fdn.c" "$OUT/test_aud_fdn.c"; cp "$HERE/../aud_common.h" "$OUT/"
[ -n "${MUTATE:-}" ] || cp "$NATIVE" "$OUT/aud_fdn_native.c"
gcc $OPT $FLAGS $INC -c "$OUT/lifted_twin.c" -o "$OUT/lifted_twin.o"
gcc $OPT $FLAGS $RFLAGS -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -I"$OUT" $INC -c "$OUT/test_aud_fdn.c" -o "$OUT/test_aud_fdn.o"
gcc $OPT -c "$HERE/stubs.c" -o "$OUT/stubs.o"
gcc $OPT "$OUT/test_aud_fdn.o" "$OUT/lifted_twin.o" "$OUT/stubs.o" -o "$OUT/test_aud_fdn" -lm
ASAN_OPTIONS=detect_leaks=0 "$OUT/test_aud_fdn" "$CASES" "$SEED" ${CHECK:+${CHECK_ARG:-1}}
