#!/bin/bash
# Container step: the frame-generation backend for Switch 2 (optional; switch/lsfg/README.md).
# Builds lsfg-vk 2.0.0-dev (GPL-3.0, https://lsfg-vk.dev, archive https://git.lsfg-vk.dev/lsfg-vk-archive) with
# switch2/lsfg/lsfg-vk-switch.patch (a borrowed device, contexts with images of their own recorded into the
# caller's command buffer, no dlopen) into work/lsfg-sdk-switch2/{include,lib/liblsfg-vk.a}, the layout
# SWITCH_LSFG_SDK names. The source is the checkout in work/lsfg-vk (git clone https://git.lsfg-vk.dev/...
# lsfg-vk-archive work/lsfg-vk && git -C work/lsfg-vk checkout v2.0.0-dev && git -C work/lsfg-vk apply
# ../../switch2/lsfg/lsfg-vk-switch.patch). The shaders are read at run time from the player's own Lossless.dll;
# neither it nor this library is distributed. A build that links this library is GPL-3.0: keep it to yourself.
set -eu
R=/src
L="$R/work/lsfg-vk"
OUT="$R/work/lsfg-sdk-switch2"
B="$R/work/build-switch2/lsfg-objs"
DKP=/opt/devkitpro
CXX=$DKP/devkitA64/bin/aarch64-none-elf-g++
AR=$DKP/devkitA64/bin/aarch64-none-elf-gcc-ar
[ -f "$L/lsfg-vk-backend/src/lsfgvk.cpp" ] || { echo "== FAILED: no lsfg-vk source in work/lsfg-vk"; exit 1; }
grep -q openLocalContext "$L/lsfg-vk-backend/include/lsfg-vk-backend/lsfgvk.hpp" \
    || { echo "== FAILED: work/lsfg-vk is not patched (switch2/lsfg/lsfg-vk-switch.patch)"; exit 1; }
mkdir -p "$B" "$OUT/lib" "$OUT/include"
srcs="$(sed -n 's/^ *"\(src\/[^"]*\.cpp\)"[) ]*$/lsfg-vk-common\/\1/p' "$L/lsfg-vk-common/CMakeLists.txt" | grep '/vulkan/\|/errors')
$(sed -n 's/^ *"\(src\/[^"]*\.cpp\)"[) ]*$/lsfg-vk-backend\/\1/p' "$L/lsfg-vk-backend/CMakeLists.txt")"
objs=""
for s in $srcs; do
    o="$B/$(echo "$s" | tr / _ | sed 's/\.cpp$/.o/')"
    "$CXX" -c -O2 -g -std=gnu++20 -mcpu=cortex-a78c+crypto -mtp=soft -fPIE -ffunction-sections -fdata-sections \
        -D__SWITCH__ -D__SWITCH2__ -isystem $DKP/portlibs/switch2/include -isystem $DKP/libounce/include \
        -I "$L/lsfg-vk-common/include" -isystem "$L/lsfg-vk-common/thirdparty/include" \
        -I "$L/lsfg-vk-backend/include" -I "$L/lsfg-vk-backend/src" \
        -o "$o" "$L/$s" 2> "$o.log" || { cat "$o.log"; echo "== FAILED: $s"; exit 1; }
    objs="$objs $o"
done
rm -f "$OUT/lib/liblsfg-vk.a"
"$AR" rcs "$OUT/lib/liblsfg-vk.a" $objs
rm -rf "$OUT/include/lsfg-vk-backend" "$OUT/include/lsfg-vk-common"
cp -r "$L/lsfg-vk-backend/include/lsfg-vk-backend" "$L/lsfg-vk-common/include/lsfg-vk-common" "$OUT/include/"
echo "== lsfg-vk for Switch 2: work/lsfg-sdk-switch2 ($(echo $objs | wc -w) objects)"
