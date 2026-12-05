#!/bin/bash
# inFAMOUS 2 for Switch 2 (kaiHEN homebrew NRO): build it from your own copy of the game.
#
#   python switch2/tools/prepare_psn.py ...        (once: eboot/EBOOT_upd104.elf and work/fw/*.prx)
#   switch2/build.sh [all | deps | glslang | lift | compile | link | shell]
#
# Every step runs in the build image (SWITCH2_IMAGE, default inf2-switch2: docker build -t inf2-switch2
# switch2/docker), so the host needs only Docker and bash (Git Bash on Windows, or Linux). The lifted code and the
# objects live in two Docker volumes (inf2-port-switch2, inf2-build-switch2) instead of the checkout: Docker
# Desktop's Windows file sharing is slow for the build's gigabytes of generated C. The NROs are copied out to
# work/out-switch2/.
#
#   deps     glslang 15.1.0 source and SDL2 2.30.10 headers -> deps/                 (download, once)
#   glslang  glslang for Switch 2 -> deps/glslang-install-switch2                    (minutes, once)
#   lift     the game translated for Switch 2 -> volume inf2-port-switch2            (15-60 min)
#   compile  every object for aarch64 -> volume inf2-build-switch2                   (long)
#   link     the Horizon layer + the port -> work/out-switch2/*.nro                  (minutes)
#   probe    the hardware probe -> switch2/probe/inf2probe.nro                    (seconds)
#   lsfg     frame generation (optional): lsfg-vk -> work/lsfg-sdk-switch2         (a minute)
#   shell    a shell in the build image with the same mounts
# JOBS (default 3) sets the compile job count: each lifted PPU unit takes several GB of RAM to compile.
set -eu
R="$(cd "$(dirname "$0")/.." && pwd)"
IMAGE="${SWITCH2_IMAGE:-inf2-switch2}"
jobs="${JOBS:-3}"
user=()
case "$(uname -s)" in
    MINGW*|MSYS*|CYGWIN*) HOSTR="$(cd "$R" && pwd -W)"; export MSYS_NO_PATHCONV=1 ;;
    *) HOSTR="$R"; user=(--user "$(id -u):$(id -g)") ;;
esac
command -v docker >/dev/null 2>&1 || PATH="$PATH:/c/Program Files/Docker/Docker/resources/bin"
run() {   # run <script> [args...]
    local tty=(); [ -t 0 ] && [ -t 1 ] && tty=(-it)
    docker run --rm "${tty[@]}" "${user[@]}" -e HOME=/tmp -e JOBS="$jobs" -e SWITCH2_PGO="${SWITCH2_PGO:-}" \
        -v "$HOSTR:/src" -v inf2-port-switch2:/src/work/port-switch2 -v inf2-build-switch2:/src/work/build-switch2 \
        -w /src "$IMAGE" "$@"
}
step="${1:-all}"
case "$step" in
deps|glslang|lift|compile|link|probe|lsfg) run bash "/src/switch2/scripts/$step.sh" "${@:2}" ;;
shell) run bash ;;
all)
    for s in deps glslang lift compile link; do run bash "/src/switch2/scripts/$s.sh"; done ;;
*) sed -n '2,23p' "$0"; exit 2 ;;
esac
