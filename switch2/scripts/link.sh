#!/bin/bash
# Container step: compile the Horizon layer for Switch 2 and link the compiled port in work/build-switch2 against it,
# libounce and OunceVK; wrap the result as two NROs in work/out-switch2: Infamous2Recomp.nro (logs) and
# Infamous2Recomp-quiet.nro (the same program; its file name turns logging off).
# The Horizon layer is the Switch 1 one (switch/horizon/src) except its memory file: hz_mman.c (process and code
# memory syscalls, refused under kaiHEN) is replaced by switch2/horizon2 (hz2_heap.c: the guest window carved from
# the heap in __libnx_initheap; hz2_mman.c: mmap and friends on it; hz2_live.c: live logs for FTP testing).
set -u
R=/src
S="$R/switch"
S2="$R/switch2"
B="$R/work/build-switch2"
OUT="$R/work/out-switch2"
# SWITCH2_PGO (compile.sh): gen links the counting runtime and makes Infamous2Recomp-pgo.nro (the training build);
# use:<file> links the optimised tree into the usual NRO names.
PGO="${SWITCH2_PGO:-}"
pgo_cflags=""; pgo_libs=""
case "$PGO" in
    gen) B="$B/pgo-gen"; pgo_cflags="-DHZ_PGO_GEN=1"
         pgo_libs="$(bash "$S2/scripts/pgo_rt.sh")" || { echo "== FAILED: the PGO runtime (pgo_rt.sh)"; exit 1; } ;;
    use:*) B="$B/pgo-use" ;;
esac
DKP=/opt/devkitpro
CC=$DKP/devkitA64/bin/aarch64-none-elf-gcc
O="$B/horizon2-objs"
E="$R/engine"
[ -f "$B/build.ninja" ] || { echo "== FAILED: no work/build-switch2: run switch2/build.sh compile first"; exit 1; }
mkdir -p "$O" "$OUT"
# Frame generation (switch/lsfg, optional): linked when switch2/build.sh lsfg has built the backend (or
# SWITCH_LSFG_SDK names one); SWITCH_LSFG_SDK=none leaves it out. Off at run time unless PS3RECOMP_LSFG=1.
LSFG="${SWITCH_LSFG_SDK:-$R/work/lsfg-sdk-switch2}"
[ "$LSFG" != none ] && [ -f "$LSFG/lib/liblsfg-vk.a" ] || LSFG=""
lsfg_flags=""; [ -n "$LSFG" ] && lsfg_flags="-DHZ_HAS_LSFG=1"
objs=""
for src in "$S"/horizon/src/*.c "$S2"/horizon2/*.c; do
    [ "$(basename "$src")" = hz_mman.c ] && continue
    obj="$O/$(basename "$src" .c).o"
    "$CC" -c -O2 -g -std=gnu17 -Wall -Wextra -mcpu=cortex-a78c+crypto -mtp=soft -fPIE $lsfg_flags $pgo_cflags \
        -ffunction-sections -D__SWITCH__ -D__SWITCH2__ -isystem "$S/horizon/include" -isystem $DKP/libounce/include \
        -isystem $DKP/portlibs/switch2/include -isystem $DKP/portlibs/switch/include -I "$S2/horizon2" \
        -I "$E/libs/video" -I "$E/runtime/spu" -I "$E/runtime/ppu" -I "$E/include" \
        -o "$obj" "$src" 2> "$obj.log" || { cat "$obj.log"; echo "== FAILED: $src"; exit 1; }
    objs="$objs $obj"
done
if [ -n "$LSFG" ]; then
    $DKP/devkitA64/bin/aarch64-none-elf-g++ -c -O2 -g -std=gnu++23 -Wall -Wextra -mcpu=cortex-a78c+crypto -mtp=soft \
        -fPIE -ffunction-sections -D__SWITCH__ -D__SWITCH2__ -isystem "$S/horizon/include" -isystem $DKP/libounce/include \
        -isystem $DKP/portlibs/switch2/include -isystem "$LSFG/include" -I "$E/libs/video" \
        -o "$O/lsfg_processor.o" "$S/lsfg/lsfg_processor.cpp" 2> "$O/lsfg_processor.o.log" \
        || { cat "$O/lsfg_processor.o.log"; echo "== FAILED: switch/lsfg/lsfg_processor.cpp"; exit 1; }
    objs="$objs $O/lsfg_processor.o $LSFG/lib/liblsfg-vk.a"
    echo "== frame generation linked ($LSFG)"
fi
echo "== Horizon layer compiled:$(echo $objs | wc -w) objects"
# OunceVK carries its own posix_memalign, which collides with the Horizon layer's (hz_misc.c): a private copy with it
# weakened lets the layer's version serve the engine and the driver (as the Switch 1 build did with Mesa's).
VK="$O/libouncevk_hz.a"
if [ ! -f "$VK" ] || [ $DKP/portlibs/switch2/lib/libouncevk.a -nt "$VK" ]; then
    $DKP/devkitA64/bin/aarch64-none-elf-objcopy --weaken-symbol=posix_memalign \
        $DKP/portlibs/switch2/lib/libouncevk.a "$VK" || { echo "== FAILED: weakening libouncevk.a"; exit 1; }
fi
# libounce with mi_manage_os_memory global, for hz2_heap.c's second malloc arena (libounce_hz.sh).
HZLIB="$(bash "$S2/scripts/libounce_hz.sh")" || exit 1
# devkitPro's Switch SDL2 (2.28.5, a Switch 1 portlib that libounce runs unchanged) serves the SDL calls the Horizon
# layer does not replace (game controllers, timers, cursors); its EGL dependency resolves to OunceVK's GL
# (portlibs/switch2 is searched first).
python3 -I "$S2/scripts/switch2_link.py" "$B" $objs $pgo_libs "$@" -lSDL2 -lEGL -lglapi "$VK" -ldrm_nouveau -lstdc++ -lexpat -lzstd -lz \
    -L"$HZLIB" -Wl,--wrap=_mallocInitialize -Wl,--wrap=main -Wl,--wrap=threadCreate -Wl,--wrap=pthread_attr_setstacksize -Wl,--wrap=getenv \
    -Wl,--wrap=pthread_mutex_lock -Wl,--wrap=pthread_create -Wl,--wrap=pthread_detach -Wl,--wrap=pthread_exit -Wl,--wrap=open -Wl,--wrap=stat -Wl,--wrap=rename -Wl,--wrap=nwindowQueueBuffer \
    -Wl,--wrap=SDL_OpenAudioDevice -Wl,--wrap=SDL_PauseAudioDevice -Wl,--wrap=SDL_CloseAudioDevice \
    -Wl,--wrap=SDL_QueueAudio -Wl,--wrap=SDL_GetQueuedAudioSize \
    -Wl,--wrap=SDL_InitSubSystem -Wl,--wrap=SDL_QuitSubSystem -Wl,--wrap=SDL_GetCurrentVideoDriver \
    -Wl,--wrap=SDL_CreateWindow -Wl,--wrap=SDL_DestroyWindow -Wl,--wrap=SDL_GetWindowFlags \
    -Wl,--wrap=SDL_GetWindowSize -Wl,--wrap=SDL_Vulkan_GetDrawableSize -Wl,--wrap=SDL_SetWindowFullscreen \
    -Wl,--wrap=SDL_GetWindowDisplayIndex -Wl,--wrap=SDL_GetDesktopDisplayMode -Wl,--wrap=SDL_GetCurrentDisplayMode \
    -Wl,--wrap=SDL_Vulkan_GetInstanceExtensions -Wl,--wrap=SDL_Vulkan_CreateSurface -Wl,--wrap=SDL_PollEvent \
    -Wl,--wrap=SDL_SetRelativeMouseMode -Wl,--wrap=SDL_GetRelativeMouseMode -Wl,--wrap=SDL_SetWindowGrab \
    -Wl,--wrap=SDL_ShowCursor -Wl,--wrap=SDL_WarpMouseInWindow -Wl,--wrap=SDL_CaptureMouse \
    || { head -40 "$B/undefined.txt"; cp "$B/link.log" "$B/undefined.txt" "$R/work/logs/" 2>/dev/null
         echo "== FAILED: link (see work/logs/link.log and undefined.txt)"; exit 1; }
if [ ! -f "$B/Infamous2Recomp.elf" ] || [ -s "$B/undefined.txt" ]; then
    echo "== FAILED: link (see work/logs/link.log and undefined.txt)"; exit 1
fi
# The ELF of each variant, for switch/tools/hz_profile.py on a profile taken with that build.
V="${LSFG:+-fg}"; TITLE="inFAMOUS 2 port${LSFG:+ (frame gen)}"
[ "$PGO" = gen ] && { V="-pgo"; TITLE="inFAMOUS 2 port (PGO training)"; }
cp -f "$B/Infamous2Recomp.elf" "$B/Infamous2Recomp$V.elf.keep"
VERSION="$(sed -n 's/^#define HZ_VERSION "\(.*\)"/\1/p' "$S/horizon/include/hz_build.h")-s2"
# hbmenu lists an NRO by the title in its NACP, so each variant has its own: with frame generation linked the
# NROs are Infamous2Recomp-fg[-quiet].nro, "inFAMOUS 2 port (frame gen)", next to the plain build's.
nro() {   # nro <file name> <title>
    $DKP/tools/bin/nacptool --create "$2" "ps3recomp / Horizon layer (Switch 2)" "$VERSION$V" "$B/$1.nacp" \
        && $DKP/tools/bin/elf2nro "$B/Infamous2Recomp.elf" "$OUT/$1.nro" \
            --nacp="$B/$1.nacp" --icon=$DKP/libounce/default_icon.jpg || exit 1
}
nro "Infamous2Recomp$V" "$TITLE"
nro "Infamous2Recomp$V-quiet" "$TITLE (no logs)"
ls -la "$OUT"
echo "== linked: work/out-switch2/Infamous2Recomp$V.nro and Infamous2Recomp$V-quiet.nro ($VERSION$V)"
