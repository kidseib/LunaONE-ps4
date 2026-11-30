#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
set -euo pipefail

if [[ $# -ne 1 ]]; then
    printf 'Usage: %s BUILD_DIRECTORY\n' "$0" >&2
    exit 2
fi
: "${OO_PS4_TOOLCHAIN:?Set OO_PS4_TOOLCHAIN to the OpenOrbis SDK directory}"
mkdir -p -- "$1"
build_root="$(cd -- "$1" && pwd)"
version=7.1.3
archive="$build_root/ffmpeg-$version.tar.xz"
if [[ ! -f "$archive" ]]; then
    curl --fail --silent --show-error --location         "https://ffmpeg.org/releases/ffmpeg-$version.tar.xz" --output "$archive.tmp"
    mv -- "$archive.tmp" "$archive"
fi
printf '%s  %s\n' f0bf043299db9e3caacb435a712fc541fbb07df613c4b893e8b77e67baf3adbe     "$archive" | sha256sum --check
tar -xf "$archive" -C "$build_root"

cat > "$build_root/ps4-cc" <<'WRAPPER'
#!/usr/bin/env bash
exec "${LUNAONE_PS4_CC:-clang}" --target=x86_64-unknown-freebsd12 -fshort-wchar -nostdlibinc     -isystem "$OO_PS4_TOOLCHAIN/include" -D_GNU_SOURCE -D__ORBIS__ "$@"
WRAPPER
cat > "$build_root/ps4-ld" <<'WRAPPER'
#!/usr/bin/env bash
set -euo pipefail
arguments=()
for argument in "$@"; do
    case "$argument" in
        -Wl,*) IFS=, read -r -a parts <<< "${argument#-Wl,}"; arguments+=("${parts[@]}");;
        *) arguments+=("$argument");;
    esac
done
exec "${LUNAONE_PS4_LD:-ld.lld}" -m elf_x86_64 -pie --script "$OO_PS4_TOOLCHAIN/link.x"     -L"$OO_PS4_TOOLCHAIN/lib" "${arguments[@]}" "$OO_PS4_TOOLCHAIN/lib/crt1.o" -lc -lkernel
WRAPPER
chmod +x "$build_root/ps4-cc" "$build_root/ps4-ld"

cd -- "$build_root/ffmpeg-$version"
./configure --cc="$build_root/ps4-cc" --ld="$build_root/ps4-ld" --prefix="$build_root/stage"     --arch=x86_64 --target-os=freebsd --enable-cross-compile --enable-pic     --disable-shared --enable-static --disable-autodetect --disable-programs --disable-doc     --disable-debug --disable-network --disable-everything --disable-avdevice --disable-avformat     --disable-avfilter --disable-swresample --disable-postproc --disable-pthreads --disable-asm     --enable-avcodec --enable-avutil --enable-swscale --enable-decoder=h264 --enable-parser=h264

# OpenOrbis exposes a sysctl symbol without the BSD header FFmpeg needs.
sed -i 's/^#define HAVE_SYSCTL 1$/#define HAVE_SYSCTL 0/' config.h
make -j"${LUNAONE_BUILD_JOBS:-8}"
make install
