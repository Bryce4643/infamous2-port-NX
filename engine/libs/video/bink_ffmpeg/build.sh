#!/usr/bin/env bash
# Build the common native codec from the upstream 7.1 release archive.
set -euo pipefail
if [[ $# != 3 || ($1 != host && $1 != switch) ]]; then
    echo "usage: bash build.sh {host|switch} ffmpeg-7.1.tar.xz output-directory" >&2
    exit 2
fi
target=$1
archive=$(realpath "$2")
output=$(realpath -m "$3")
here=$(cd -- "$(dirname -- "$0")" && pwd)
digest=$(sha256sum < "$archive")
[[ ${digest%% *} == 40973d44970dbc83ef302b0609f2e74982be2d85916dd2ee7472d30678a7abe6 ]] || {
    echo "unexpected FFmpeg archive digest" >&2
    exit 1
}
mkdir -p "$output"
source_dir="$output/ffmpeg-7.1"
mkdir "$source_dir"
tar xJf "$archive" --strip-components=1 -C "$source_dir"
cd "$source_dir"
patch --batch --fuzz=0 -p1 < "$here/ffmpeg-7.1-coded-percent.patch"
options=(--disable-everything --disable-autodetect --disable-doc --disable-programs
         --disable-network --enable-decoder=bink --enable-pic)
if [[ $target == switch ]]; then
    sdk=${DEVKITPRO:?set DEVKITPRO for the devkitA64/libnx SDK}
    export PATH="$sdk/devkitA64/bin:$PATH"
    compiler=aarch64-none-elf-gcc
    archiver=aarch64-none-elf-ar
    cflags=(-D__SWITCH__ -D_GNU_SOURCE -mtp=soft -fPIE -ftls-model=local-exec "-I$sdk/libnx/include")
    options+=(--disable-pthreads --enable-cross-compile --arch=aarch64 --cpu=cortex-a57
              --target-os=none --cross-prefix=aarch64-none-elf-
              "--extra-cflags=${cflags[*]}"
              "--extra-ldflags=-fPIE -Wl,-z,notext -specs=$sdk/libnx/switch.specs -L$sdk/libnx/lib"
              "--extra-libs=-lnx -lm")
else
    compiler=cc
    archiver=ar
    cflags=(-fPIC)
    options+=(--disable-x86asm)
fi
./configure "${options[@]}"
make -j"${JOBS:-2}" libavcodec/libavcodec.a libavutil/libavutil.a
"$compiler" -std=gnu11 -O2 -Wall -Wextra -Werror "${cflags[@]}" -I. \
    -c "$here/../bink_native.c" -o "$output/bink_native.o"
"$archiver" rcs "$output/libbink_native.a" "$output/bink_native.o"
if [[ $target == host ]]; then
    "$compiler" -shared -o "$output/bink_native.so" "$output/bink_native.o" \
        libavcodec/libavcodec.a libavutil/libavutil.a -pthread -lm
fi
