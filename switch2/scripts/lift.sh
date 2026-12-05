#!/bin/bash
# Container step: translate the game for Switch 2 into work/port-switch2 (a Docker volume). The Switch 1 lift
# (switch/scripts/lift.sh) unchanged in substance: the PPU x86-SIMD paths off, the Switch natives list and hooks,
# the native SPU rewrites as TUs of their own, the post checks. Only the paths differ (the image's Python and LLVM).
#   lift.sh            the lift and the post steps
#   lift.sh post-only  the post steps only, on an existing lift
set -eu
R=/src
P="$R/work/port-switch2"
PY=/opt/venv/bin/python
fail() { echo "== FAILED: $*"; exit 1; }
[ -f "$R/eboot/EBOOT_upd104.elf" ] || fail "no eboot/EBOOT_upd104.elf: run switch2/tools/prepare_psn.py first"
for m in liblv2 libsysmodule libsre; do [ -f "$R/work/fw/$m.prx" ] || fail "no work/fw/$m.prx: run switch2/tools/prepare_psn.py first"; done
[ -f "$R/deps/sdl2-cmake-switch2/sdl2-config.cmake" ] || fail "no deps/sdl2-cmake-switch2: run switch2/build.sh deps first"
jobs="${JOBS:-$(( $(nproc) / 2 ))}"; [ "$jobs" -gt 8 ] && jobs=8; [ "$jobs" -lt 1 ] && jobs=1
export PORT_PY="$PY" PORT_LLVM=/opt/llvm PORT_SDL2_DIR="$R/deps/sdl2-cmake-switch2" PORT_JOBS="$jobs" PORT_LIFT_JOBS="$jobs"
export PORT_DIR="$P" PORT_SPU_NATIVES_FILE="$R/switch/natives-switch.txt"
export PPU_VMX_SSE=0 PPU_VMX_FAST=0 PPU_VMX_CLEAN=0 PPU_VMX_INT=0 PPU_FP_SINGLE=0 PPU_FP_CVT=0
export PPU_HOOK_FILE_EXTRA="${PPU_HOOK_FILE_EXTRA-$R/switch/hooks-switch.txt}"
# PPU_MM_GATE / PPU_VM_RUNS_LOADS rewrite the PPU_MM memory block, which only the EBOOT lift has (rebuild_win.py
# step_ppu's "fast" set turns PPU_MM on there): exported for the firmware lift too, as switch/scripts/lift.sh does
# since hz-0.134, they stop it ("PPU_MM_GATE needs PPU_MM=1"). So two passes: the firmware without them.
gate="${PPU_MM_GATE:-1}"; runs="${PPU_VM_RUNS_LOADS:-1}"
unset PPU_MM_GATE PPU_VM_RUNS_LOADS
cd "$R"
mkdir -p "$R/work/logs"
L="$R/work/logs/lift-switch2.log"
if [ "${1:-}" != "post-only" ]; then
    echo "== lift for Switch 2 -> work/port-switch2 (log: work/logs/lift-switch2.log; 15-60 min)"
    "$PY" -I tools/rebuild.py --only inputs,port,firmware > "$L" 2>&1 \
        || { tail -25 "$L"; fail "the lift: inputs/port/firmware (see work/logs/lift-switch2.log)"; }
    PPU_MM_GATE="$gate" PPU_VM_RUNS_LOADS="$runs" "$PY" -I tools/rebuild.py --only ppu,spu,jobs >> "$L" 2>&1 \
        || { tail -25 "$L"; fail "the lift: ppu/spu/jobs (see work/logs/lift-switch2.log)"; }
fi
# The native SPU rewrites, as in switch/scripts/lift.sh (keep the two lists the same).
for f in natives/spu/job204_native.c natives/spu/edge223_native.c natives/spu/job216_bsp_native.c \
         switch/natives/job210_native.c switch/natives/job208_native.c switch/natives/job209_native.c \
         switch/natives/job211_native.c switch/natives/job218_native.c switch/natives/job201_native.c \
         switch/natives/job212_native.c switch/natives/job217_native.c switch/natives/job213_220_native.c switch/natives/audio/aud_fdn_native.c switch/natives/audio/aud_biquad_native.c \
         switch/natives/audio/aud_flt4_native.c switch/natives/audio/aud_gain_native.c switch/natives/audio/aud_allpass_native.c switch/natives/audio/aud_tabmul_native.c switch/natives/audio/aud_dec_native.c; do
    W="$P/spu/zz_native_$(basename "$f" .c)"
    mkdir -p "$W"
    printf '%s\n' '/* native SPU rewrite, built like the lifted SPU TUs */' "#include \"$R/$f\"" > "$W/spu_recomp.c"
done
"$PY" -I "$R/switch/scripts/lift_post.py" "$P/spu" || fail "the post check"
"$PY" -I "$R/switch/scripts/route_put_sites.py" "$P/recompiled"
echo "== lift ready: next switch2/build.sh compile"
