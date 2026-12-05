#!/bin/bash
# Container step: configure the Switch 2 lift (work/port-switch2) with switch2/cmake/switch2-clang.cmake and compile
# every object into work/build-switch2, keeping going past errors. As switch/scripts/compile.sh: nothing is linked
# here (the port's own clang link of Infamous2Recomp is expected to fail); switch2/scripts/link.sh is the real link.
#   compile.sh [jobs]
# SWITCH2_PGO (profile-guided optimisation; each mode has its own build tree inside the build volume):
#   gen          instrumented build (work/build-switch2/pgo-gen): counts which code runs; the Horizon layer dumps the
#                counters to logs/pgo.profraw every 60 s (switch2/scripts/pgo_rt.sh builds the counting runtime)
#   use:<file>   the build optimised with a merged profile (work/build-switch2/pgo-use)
set -u
R=/src
LIFT="$R/work/port-switch2"
B="$R/work/build-switch2"
PGO="${SWITCH2_PGO:-}"
pgo_flags=""
case "$PGO" in
    "") ;;
    gen) B="$B/pgo-gen"; pgo_flags=" -fprofile-generate -mllvm -disable-vp=true" ;;
    use:*) B="$B/pgo-use"; pgo_flags=" -fprofile-use=${PGO#use:} -Wno-profile-instr-unprofiled -Wno-profile-instr-out-of-date -Wno-backend-plugin" ;;
    *) echo "== FAILED: SWITCH2_PGO must be gen or use:<profdata>"; exit 1 ;;
esac
[ -n "$PGO" ] && echo "== PGO $PGO: build tree $B"
export PORT_LLVM=/opt/llvm
[ -f "$LIFT/CMakeLists.txt" ] || { echo "== FAILED: no work/port-switch2: run switch2/build.sh lift first"; exit 1; }
[ -f "$R/deps/glslang-install-switch2/lib/cmake/glslang/glslang-config.cmake" ] || {
    echo "== FAILED: no deps/glslang-install-switch2: run switch2/build.sh glslang first"; exit 1; }
mkdir -p "$B"
if [ ! -f "$B/build.ninja" ]; then
    cmake -S "$LIFT" -B "$B" -G Ninja \
        -DCMAKE_TOOLCHAIN_FILE="$R/switch2/cmake/switch2-clang.cmake" -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
        -DPS3RECOMP_DIR="$R/engine" -DPython3_EXECUTABLE=/usr/bin/python3 \
        -DPS3RECOMP_RSX_VULKAN=ON -DPS3RECOMP_VULKAN_INCLUDE_DIR=/opt/devkitpro/portlibs/switch2/include \
        -Dglslang_DIR="$R/deps/glslang-install-switch2/lib/cmake/glslang" \
        -DSDL2_DIR="$R/deps/sdl2-cmake-switch2" \
        -DCMAKE_PROJECT_INCLUDE="$R/switch/cmake/switch-project-include.cmake" \
        "-DPORT_LIFT_OPT=-O2" "-DPORT_SPU_ARCH=-DSPU_LS_FASTPATH=1;-DSPU_FLOAT_RZ_ONLY=1" \
        "-DCMAKE_C_FLAGS_RELEASE=-O2 -DNDEBUG$pgo_flags" "-DCMAKE_CXX_FLAGS_RELEASE=-O2 -DNDEBUG$pgo_flags" > "$B/configure.log" 2>&1 \
        || { tail -30 "$B/configure.log"; echo "== FAILED: configure (see work/build-switch2/configure.log)"; exit 1; }
fi
# EL0-forbidden system registers (cntvct_el0 reads hang Horizon; switch/tools/check_sysregs.py).
python3 -I "$R/switch/tools/check_sysregs.py" "$R/switch/natives" "$R/switch/horizon" "$R/switch2/horizon2" \
    "$R/natives/spu" "$R/engine/runtime" "$R/engine/libs" \
    || { echo "== FAILED: forbidden system-register access (switch/tools/check_sysregs.py)"; exit 1; }
echo "== compiling (log: work/build-switch2/build.log; the first build takes a long while)"
ninja -C "$B" -j "${1:-${JOBS:-3}}" -k 0 > "$B/build.log" 2>&1
rc=$?
cp "$B/build.log" "$R/work/logs/build-switch2.log" 2>/dev/null
# PGO: an object the compiler crashes on with the profile flags (clang 22.1.8's AArch64 instruction selection on
# three native SPU jobs, -fprofile-generate) is compiled once more without them: it runs uncounted / unoptimised by
# the profile, the rest of the build keeps them. Its line in build.log is marked so the count below skips it.
if [ -n "$PGO" ]; then
    for obj in $(grep '^FAILED: ' "$B/build.log" | grep -v 'Infamous2Recomp[^/]*$' | sed 's/^FAILED: //'); do
        cmd="$(ninja -C "$B" -t commands "$obj" | tail -1)"
        cmd="${cmd//$pgo_flags/}"
        if (cd "$B" && eval "$cmd") > "$B/pgo-fallback.log" 2>&1; then
            echo "== PGO: $obj compiled without the profile flags (the compiler crashed with them)"
            sed -i "s#^FAILED: $obj *\$#PGO-FALLBACK: $obj#" "$B/build.log"
        fi
    done
fi
other=$(grep '^FAILED: ' "$B/build.log" | grep -v -c 'Infamous2Recomp[^/]*$' || true)
if [ "$other" != "0" ]; then
    grep '^FAILED: ' "$B/build.log" | grep -v 'Infamous2Recomp[^/]*$' | head -n 20
    echo "== FAILED: $other objects did not compile (see work/logs/build-switch2.log)"
    exit 1
fi
if [ "$rc" != "0" ] && ! grep -q '^FAILED: ' "$B/build.log" && ! grep -q '^PGO-FALLBACK: ' "$B/build.log"; then
    tail -n 20 "$B/build.log"; echo "== FAILED: ninja exit $rc (see work/logs/build-switch2.log)"; exit 1
fi
echo "== compiled: next switch2/build.sh link${PGO:+ (with the same SWITCH2_PGO)}"
