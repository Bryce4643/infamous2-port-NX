#!/bin/bash
# Container step: the sources the Switch 2 build needs besides the image -> deps/ (as tools/setup.sh step 6 pins
# them): glslang 15.1.0 (the guest shader translator) and the SDL2 2.30.10 headers (the engine includes SDL2; the
# Horizon layer replaces every SDL call it makes, so no SDL library is linked), and an SDL2 CMake config for them.
set -eu
R=/src
D="$R/deps"
mkdir -p "$D/downloads"
get() {   # get <url> <file> <sha256>
    [ -f "$2" ] && echo "$3  $2" | sha256sum -c --quiet - 2>/dev/null && return
    wget -q -O "$2.part" "$1"
    echo "$3  $2.part" | sha256sum -c --quiet - || { echo "== FAILED: $2 does not match its pinned SHA-256"; exit 1; }
    mv "$2.part" "$2"
}
if [ "$(cat "$D/glslang-src/.source" 2>/dev/null)" != "KhronosGroup/glslang 15.1.0" ]; then
    # The tag's source archive (tools/setup.sh takes it unpinned too: GitHub's generated archives are not
    # guaranteed to stay byte-identical).
    wget -q -O "$D/downloads/glslang-15.1.0.tar.gz" https://codeload.github.com/KhronosGroup/glslang/tar.gz/refs/tags/15.1.0
    rm -rf "$D/glslang-src" && mkdir -p "$D/glslang-src"
    tar -xzf "$D/downloads/glslang-15.1.0.tar.gz" -C "$D/glslang-src" --strip-components 1
    echo "KhronosGroup/glslang 15.1.0" > "$D/glslang-src/.source"
fi
echo "== glslang 15.1.0 source: deps/glslang-src"
if [ ! -f "$D/sdl2-inc/SDL2/SDL.h" ]; then
    get https://github.com/libsdl-org/SDL/releases/download/release-2.30.10/SDL2-2.30.10.tar.gz "$D/downloads/SDL2-2.30.10.tar.gz" \
        f59adf36a0fcf4c94198e7d3d776c1b3824211ab7aeebeb31fe19836661196aa
    rm -rf "$D/sdl2-inc" && mkdir -p "$D/sdl2-inc/SDL2"
    tar -xzf "$D/downloads/SDL2-2.30.10.tar.gz" -C "$D/sdl2-inc/SDL2" --strip-components 2 SDL2-2.30.10/include
fi
# Headers only: the library path names no file, so the port's own link line (which the Switch link does not use)
# cannot pull in a desktop SDL.
mkdir -p "$D/sdl2-cmake-switch2"
cat > "$D/sdl2-cmake-switch2/sdl2-config.cmake" <<EOF
set(SDL2_FOUND TRUE)
set(SDL2_INCLUDE_DIRS "$D/sdl2-inc;$D/sdl2-inc/SDL2")
set(SDL2_LIBRARIES "")
if(NOT TARGET SDL2::SDL2)
  add_library(SDL2::SDL2 INTERFACE IMPORTED)
  set_target_properties(SDL2::SDL2 PROPERTIES INTERFACE_INCLUDE_DIRECTORIES "$D/sdl2-inc;$D/sdl2-inc/SDL2")
endif()
EOF
printf 'set(PACKAGE_VERSION "2.30.10")\nset(PACKAGE_VERSION_COMPATIBLE TRUE)\n' > "$D/sdl2-cmake-switch2/sdl2-config-version.cmake"
echo "== SDL2 2.30.10 headers: deps/sdl2-inc, CMake config deps/sdl2-cmake-switch2"
# compiler-rt's profile runtime sources for PGO training builds (switch2/scripts/pgo_rt.sh), at the llvmorg tag of the
# image's clang: the raw profile format is tied to the compiler version.
V="$(/opt/llvm/bin/clang --version | sed -n 's/.*clang version \([0-9.]*\).*/\1/p' | head -1)"
C="$D/compiler-rt-profile-$V"
if [ ! -f "$C/lib/profile/InstrProfilingWriter.c" ]; then
    u="https://raw.githubusercontent.com/llvm/llvm-project/llvmorg-$V/compiler-rt"
    mkdir -p "$C.part/include/profile" "$C.part/lib/profile"
    for f in InstrProfData.inc instr_prof_interface.h MemProfData.inc MIBEntryDef.inc; do
        wget -q -O "$C.part/include/profile/$f" "$u/include/profile/$f"
    done
    for f in InstrProfiling.c InstrProfiling.h InstrProfilingBuffer.c InstrProfilingInternal.c InstrProfilingInternal.h              InstrProfilingMerge.c InstrProfilingNameVar.c InstrProfilingPlatformLinux.c InstrProfilingPlatformOther.c              InstrProfilingPort.h InstrProfilingUtil.h InstrProfilingValue.c InstrProfilingVersionVar.c InstrProfilingWriter.c; do
        wget -q -O "$C.part/lib/profile/$f" "$u/lib/profile/$f"
    done
    rm -rf "$C" && mv "$C.part" "$C"
fi
echo "== compiler-rt $V profile runtime source: deps/compiler-rt-profile-$V"
