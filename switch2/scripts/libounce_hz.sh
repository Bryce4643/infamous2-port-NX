#!/bin/bash
# Container helper: a copy of libounce.a for the port and the probe, in work/build-switch2/hz2-lib, with mimalloc's
# mi_manage_os_memory made global (it is local to malloc.o). switch2/horizon2/hz2_heap.c calls it to add the heap
# piece beside the guest window as a second malloc arena. The copy is named libnx.a: link with -L<that dir> ahead of
# libounce's own lib folder and -lnx finds it (libounce's libnx.a is INPUT(libounce.a), which ld resolves in its own
# folder first, so a copy named libounce.a elsewhere would not be used).
set -eu
DKP=/opt/devkitpro
D=/src/work/build-switch2/hz2-lib
mkdir -p "$D"
if [ ! -f "$D/libnx.a" ] || [ $DKP/libounce/lib/libounce.a -nt "$D/libnx.a" ]; then
    $DKP/devkitA64/bin/aarch64-none-elf-objcopy --globalize-symbol=mi_manage_os_memory \
        $DKP/libounce/lib/libounce.a "$D/libnx.a.tmp" && mv "$D/libnx.a.tmp" "$D/libnx.a" && rm -f "$D/libounce.a"
fi
$DKP/devkitA64/bin/aarch64-none-elf-nm "$D/libnx.a" 2>/dev/null | grep -q " T mi_manage_os_memory$" \
    || { echo "== FAILED: mi_manage_os_memory is not global in $D/libounce.a"; exit 1; }
echo "$D"
