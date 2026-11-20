#!/bin/bash
# inFAMOUS 2 for the Nintendo Switch (homebrew NRO): build it from your own copy of the game.
#
#   tools/setup.sh --prepare-only --disc <folder holding PS3_GAME> --rpcs3 <RPCS3 data folder>   (once, see README)
#   SWITCH_DEV_IMAGE=<image> switch/build.sh [all | glslang | lift | compile | link | renderer-pgo | renderer-pgo-use <route.profdata>]
#   switch/build.sh sdcard <SD card root or folder> [--program-only]
#
# Steps (all = glslang, lift, compile, link):
#   glslang  glslang cross-built for the Switch -> deps/glslang-install-switch          (container, minutes)
#   lift     the game translated for the Switch -> work/port-switch                     (this machine, 15-60 min)
#   compile  every object compiled for aarch64 -> work/build-switch                     (container, long)
#   link     the Horizon layer + the port linked -> work/build-switch/Infamous2Recomp.nro (container, minutes)
#   renderer-pgo  renderer counter training NRO (after compile and switch/pgo/fetch_runtime.py)
#   renderer-pgo-use <route.profdata>  profile-guided logged and quiet NROs (after compile)
#   sdcard   the card folder switch/infamous2-port laid out under <dir>                 (this machine)
# The container steps run in SWITCH_DEV_IMAGE, a Docker image with devkitA64, libnx and Mesa's NVK Vulkan driver
# for the Switch built into the portlibs (libvulkan.a): see switch/README.md. JOBS sets the job count.
set -eu
R="$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd)"
# 2026-11-20: 4 jobs by default (was nproc/2 = 8): the lifted PPU units take several GB each to compile, and
# 8 of them uncapped beside other work exhausted the laptop's RAM. SWITCH_BUILD_MEM caps the container (default 12g).
jobs="${JOBS:-4}"; [ "$jobs" -lt 1 ] && jobs=1
mem="${SWITCH_BUILD_MEM:-12g}"
in_container() {   # in_container <script> [args...]
    [ -n "${SWITCH_DEV_IMAGE:-}" ] || { echo "== FAILED: set SWITCH_DEV_IMAGE to the Switch build image (switch/README.md)"; exit 1; }
    # The checkout, and the targets of deps/, tools-cache/ and work/ when they are symlinks to elsewhere.
    local mounts=(-v "$R:$R") d t
    for d in deps tools-cache work; do
        t="$(readlink -f "$R/$d" 2>/dev/null || true)"
        case "$t" in ""|"$R"/*) ;; *) mounts+=(-v "$t:$t") ;; esac
    done
    if [ -n "${SWITCH_LSFG_SDK:-}" ]; then
        [ -d "$SWITCH_LSFG_SDK/include" ] && [ -f "$SWITCH_LSFG_SDK/lib/liblsfg-vk.a" ] || {
            echo "== FAILED: SWITCH_LSFG_SDK must contain include/ and lib/liblsfg-vk.a"; exit 1;
        }
        mounts+=(-v "$SWITCH_LSFG_SDK:$SWITCH_LSFG_SDK:ro")
    fi
    if [ "$step" = renderer-pgo-use ]; then
        mounts+=(-v "$profile:/tmp/renderer-route.profdata:ro")
    fi
    docker run --rm --memory="$mem" --memory-swap="$mem" --user "$(id -u):$(id -g)" -e HOME=/tmp -e JOBS="$jobs" -e SWITCH_LSFG_SDK "${mounts[@]}" -w "$R" "$SWITCH_DEV_IMAGE" \
        sh "$R/switch/scripts/$1" "${@:2}"
}
step="${1:-all}"
case "$step" in
glslang) in_container glslang.sh ;;
lift)    JOBS="$jobs" bash "$R/switch/scripts/lift.sh" "${@:2}" ;;
compile) in_container compile.sh "$jobs" ;;
link)    in_container link.sh ;;
renderer-pgo) in_container renderer-pgo.sh ;;
renderer-pgo-use)
    profile=$(realpath "${2:?provide the merged route.profdata}")
    [ -s "$profile" ] && [ -f "$profile" ] || { echo "Missing route profile" >&2; exit 1; }
    in_container renderer-pgo.sh --use /tmp/renderer-route.profdata ;;
sdcard)  bash "$R/switch/scripts/sdcard.sh" "${@:2}" ;;
all)
    in_container glslang.sh
    JOBS="$jobs" bash "$R/switch/scripts/lift.sh"
    in_container compile.sh "$jobs"
    in_container link.sh ;;
*) sed -n '2,17p' "$0"; exit 2 ;;
esac
