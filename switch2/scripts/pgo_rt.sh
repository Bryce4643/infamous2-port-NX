#!/bin/bash
# Container step (link.sh with SWITCH2_PGO=gen): compiler-rt's profile runtime for Switch 2, baremetal form, from
# deps/compiler-rt-profile-<version> (lib/profile + include/profile of the llvmorg tag matching /opt/llvm: the raw
# profile format is tied to the compiler version). Prints the library's path.
set -u
R=/src
V="$(/opt/llvm/bin/clang --version | sed -n 's/.*clang version \([0-9.]*\).*/\1/p' | head -1)"
SRC="$R/deps/compiler-rt-profile-$V"
O="$R/work/build-switch2/pgo-rt"
LIB="$O/libhzprof.a"
[ -f "$SRC/lib/profile/InstrProfiling.c" ] || { echo "no $SRC (compiler-rt $V lib/profile + include/profile)" >&2; exit 1; }
mkdir -p "$O"
if [ ! -f "$LIB" ] || [ -n "$(find "$SRC" "$R/switch2/pgo" -newer "$LIB" -type f | head -1)" ]; then
    rm -f "$O"/*.o "$LIB"
    for f in InstrProfiling InstrProfilingBuffer InstrProfilingInternal InstrProfilingPlatformLinux InstrProfilingValue \
             InstrProfilingVersionVar InstrProfilingWriter InstrProfilingNameVar; do
        /opt/llvm/bin/clang --target=aarch64-none-elf --sysroot=/opt/devkitpro/devkitA64/aarch64-none-elf --no-default-config \
            -mcpu=cortex-a78c+crypto -fPIE -fdirect-access-external-data -O2 -D__SWITCH__ -DCOMPILER_RT_PROFILE_BAREMETAL=1 \
            -I "$SRC/include" -I "$SRC/lib/profile" -c "$SRC/lib/profile/$f.c" -o "$O/$f.o" 2> "$O/$f.log" \
            || { cat "$O/$f.log" >&2; echo "compile failed: $f" >&2; exit 1; }
    done
    /opt/llvm/bin/clang --target=aarch64-none-elf --no-default-config -mcpu=cortex-a78c+crypto -fPIE -O2 \
        -c "$R/switch2/pgo/hz_profile_rt.c" -o "$O/hz_profile_rt.o" || exit 1
    /opt/llvm/bin/llvm-ar rcs "$LIB" "$O"/*.o || exit 1
fi
echo "$LIB"
