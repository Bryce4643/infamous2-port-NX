#!/bin/bash
# Container step: glslang (the guest shader translator, HLSL -> SPIR-V) built for Switch 2 with devkitA64, from
# deps/glslang-src into deps/glslang-install-switch2. As switch/scripts/glslang.sh, with the Switch 2 CPU. It is a
# static library that uses only the C/C++ library, so devkitPro's Switch CMake toolchain builds it unchanged.
set -eu
R=/src
SRC="$R/deps/glslang-src"; B=/tmp/glslang-build-switch2; I="$R/deps/glslang-install-switch2"
if [ -f "$I/lib/cmake/glslang/glslang-config.cmake" ]; then echo "== glslang for Switch 2: ready"; exit 0; fi
[ -d "$SRC" ] || { echo "== FAILED: no deps/glslang-src: run switch2/build.sh deps first"; exit 1; }
F="-mcpu=cortex-a78c+crypto -mtp=soft -ftls-model=local-exec -ffunction-sections -fdata-sections -D__SWITCH__"
mkdir -p "$R/work/logs"
L="$R/work/logs/glslang-switch2.log"
cmake -S "$SRC" -B "$B" -G Ninja -DCMAKE_TOOLCHAIN_FILE=/opt/devkitpro/cmake/Switch.cmake -DCMAKE_BUILD_TYPE=Release \
    "-DCMAKE_C_FLAGS=$F" "-DCMAKE_CXX_FLAGS=$F" -DCMAKE_INSTALL_PREFIX="$I" -DBUILD_SHARED_LIBS=OFF -DBUILD_EXTERNAL=OFF \
    -DENABLE_OPT=OFF -DENABLE_GLSLANG_BINARIES=OFF -DGLSLANG_TESTS=OFF -DENABLE_HLSL=ON -DENABLE_SPIRV=ON \
    -DGLSLANG_ENABLE_INSTALL=ON > "$L" 2>&1 || { tail -20 "$L"; echo "== FAILED: glslang configure ($L)"; exit 1; }
cmake --build "$B" -j "${JOBS:-4}" >> "$L" 2>&1 || { tail -20 "$L"; echo "== FAILED: glslang build ($L)"; exit 1; }
cmake --install "$B" >> "$L" 2>&1
echo "== glslang for Switch 2: built (deps/glslang-install-switch2)"
