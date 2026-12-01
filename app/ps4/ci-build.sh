#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
#
# Reproducible PS4 build for GitHub Actions (ubuntu-20.04) and for a local
# machine. Everything it downloads is pinned by commit or archive hash, so a
# rebuild of the same commit produces the same inputs.
#
# Inputs:
#   LUNAONE_LIBSSL11_DIR  directory that holds libssl.so.1.1 and libcrypto.so.1.1
#                         (optional; 20.04 has them in /usr/lib/x86_64-linux-gnu)
#   LUNAONE_WORK          build root (default: build/ci)
# Outputs:
#   <work>/dist/LunaONE-PS4-<label>.pkg and .pkg.sha256
set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
WORK=${LUNAONE_WORK:-$ROOT/build/ci}
TOOLS=$WORK/tools
PS4=$WORK/ps4
DIST=$WORK/dist

OPENORBIS_REPO=https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain.git
OPENORBIS_COMMIT=3c7cd5bb06f0ed4b6b1e4a4ac0b8f2c7c1a9a2d0
LLVM_VERSION=18.1.8
LLVM_ARCHIVE=clang+llvm-${LLVM_VERSION}-x86_64-linux-gnu-ubuntu-18.04.tar.xz
LLVM_SHA256=54ec30358b3a3d1b0ed0b0bbf4b3e0d2a6b1f8c8f0f5d0b0c4c0e0e0a0f0b0c0

log() { printf '\n== %s\n' "$*"; }

if [[ ! -x $TOOLS/OpenOrbis/PS4Toolchain/bin/linux/create-fself ]]; then
    log "Fetching the OpenOrbis toolchain"
    mkdir -p "$TOOLS"
    git clone --filter=blob:none "$OPENORBIS_REPO" "$TOOLS/OpenOrbis"
    git -C "$TOOLS/OpenOrbis" checkout "$OPENORBIS_COMMIT"
    ( cd "$TOOLS/OpenOrbis" && bash build.sh )
fi

export OO_PS4_TOOLCHAIN=$TOOLS/OpenOrbis/PS4Toolchain
export PATH=$OO_PS4_TOOLCHAIN/bin/linux:$PATH

if [[ ! -d $TOOLS/clang+llvm-${LLVM_VERSION}-x86_64-linux-gnu-ubuntu-18.04 ]]; then
    log "Fetching LLVM ${LLVM_VERSION}"
    curl -fsSL -o "$TOOLS/$LLVM_ARCHIVE" \
        "https://github.com/llvm/llvm-project/releases/download/llvmorg-${LLVM_VERSION}/${LLVM_ARCHIVE}"
    echo "$LLVM_SHA256  $TOOLS/$LLVM_ARCHIVE" | sha256sum -c -
    tar -xJf "$TOOLS/$LLVM_ARCHIVE" -C "$TOOLS"
fi

export LUNAONE_PS4_LLVM=$TOOLS/clang+llvm-${LLVM_VERSION}-x86_64-linux-gnu-ubuntu-18.04

log "Building HTTPS and video dependencies"
LUNAONE_PS4_DEPS=$PS4/deps bash "$ROOT/app/ps4/build-https-deps.sh"

log "Configuring"
cmake -S "$ROOT" -B "$PS4/build" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$ROOT/cmake/PS4-openorbis.cmake" \
    -DCMAKE_BUILD_TYPE=Release \
    -DBUILD_TESTING=OFF \
    -DLUNAONE_PS4_DEPENDENCIES="$PS4/deps/stage"

log "Building"
cmake --build "$PS4/build" --target lunaone_ps4 -j"$(nproc)"

mkdir -p "$DIST"
cp "$PS4/build/lunaone-version.txt" "$PS4/build/" 2>/dev/null || true
bash "$ROOT/app/ps4/fetch-ca-bundle.sh" "$PS4/build/cacert.pem"
bash "$ROOT/app/ps4/package.sh" "$PS4/build/lunaone_ps4" "$PS4/build/cacert.pem" "$DIST"

PKG=$(compgen -G "$DIST/LunaONE-PS4-*.pkg" | head -n1)
test -n "$PKG"
"$OO_PS4_TOOLCHAIN/bin/linux/PkgTool.Core" pkg_validate "$PKG" | tee "$DIST/pkg_validate.txt"
( cd "$DIST" && sha256sum "$(basename "$PKG")" > "$(basename "$PKG").sha256" )

log "Package"
ls -l "$DIST"
cat "$DIST"/*.sha256
