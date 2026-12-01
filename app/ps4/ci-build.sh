#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Reproducible PS4 build: pinned toolchain and LLVM, pinned dependency archives,
# then build, package, validate and checksum.
#
# Usage: app/ps4/ci-build.sh [STAGE] [WORK_DIRECTORY]
#   STAGE  tools | deps | build | package | all   (default: all)
#   WORK   defaults to <repository>/build/ci
# The stages are separate so a CI run names the stage that failed instead of
# one opaque step, and so a later stage can be re-run without repeating the
# downloads.
#
# Environment:
#   LUNAONE_LIBSSL11_DIR  optional directory holding libssl.so.1.1/libcrypto.so.1.1,
#                         needed by PkgTool.Core on hosts that only ship OpenSSL 3.
set -euo pipefail

root="$(cd -- "$(dirname -- "$0")/../.." && pwd)"

stage=all
work=""
case "${1:-}" in
    tools | deps | build | package | all)
        stage="$1"
        work="${2:-}"
        ;;
    *)
        work="${1:-}"
        ;;
esac
work="${work:-$root/build/ci}"
mkdir -p -- "$work"
work="$(cd -- "$work" && pwd)"

# The helper scripts are stored without an executable bit, so make them runnable
# before this script calls them.
chmod +x "$root"/app/ps4/*.sh 2>/dev/null || true

toolchain_url="https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain/releases/download/v0.5.4/toolchain-llvm-18.tar.gz"
toolchain_sha256="3c7cd5bb593ca74fa1c13fd59f3938dc0fc07985167f7275063019e63abe4526"
llvm_url="https://github.com/llvm/llvm-project/releases/download/llvmorg-18.1.8/clang+llvm-18.1.8-x86_64-linux-gnu-ubuntu-18.04.tar.xz"
llvm_sha256="54ec30358afcc9fb8aa74307db3046f5187f9fb89fb37064cdde906e062ebf36"

require_tools()
{
    for tool in cmake ninja curl tar xz sha256sum openssl; do
        command -v "$tool" >/dev/null || {
            printf 'Missing required tool: %s\n' "$tool" >&2
            exit 1
        }
    done
    local cmake_version
    cmake_version="$(cmake --version | head -1 | awk '{print $3}')"
    if [[ "$(printf '%s\n3.25\n' "$cmake_version" | sort -V | head -1)" != "3.25" ]]; then
        printf 'CMake 3.25 or newer is required (found %s)\n' "$cmake_version" >&2
        exit 1
    fi
    command -v magick >/dev/null || command -v convert >/dev/null || {
        printf 'ImageMagick (magick or convert) is required for the package icon\n' >&2
        exit 1
    }
}

fetch()
{
    local url="$1" sha256="$2" output="$3" name="$4"
    if [[ ! -f "$output" ]]; then
        printf 'Downloading %s\n' "$name"
        curl --fail --location --retry 3 --silent --show-error "$url" --output "$output"
    fi
    printf '%s  %s\n' "$sha256" "$output" | sha256sum --check --status || {
        printf '%s checksum mismatch\n' "$name" >&2
        exit 1
    }
}

setup_env()
{
    export OO_PS4_TOOLCHAIN="$work/sdk/PS4Toolchain"
    export PATH="$work/llvm/bin:$PATH"
    if [[ -n "${LUNAONE_LIBSSL11_DIR:-}" ]]; then
        export LD_LIBRARY_PATH="$LUNAONE_LIBSSL11_DIR${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
        export CLR_OPENSSL_VERSION_OVERRIDE=1.1
    fi
    export DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1
    export DOTNET_BUNDLE_EXTRACT_BASE_DIR="$work/dotnet"
}

stage_tools()
{
    require_tools
    printf '== toolchain\n'
    fetch "$toolchain_url" "$toolchain_sha256" "$work/toolchain.tar.gz" "OpenOrbis toolchain"
    if [[ ! -d "$work/sdk/PS4Toolchain" ]]; then
        mkdir -p "$work/sdk"
        tar -xzf "$work/toolchain.tar.gz" -C "$work/sdk" --strip-components=1
    fi
    printf '== llvm\n'
    fetch "$llvm_url" "$llvm_sha256" "$work/llvm.tar.xz" "LLVM 18.1.8"
    if [[ ! -d "$work/llvm" ]]; then
        tar -xf "$work/llvm.tar.xz" -C "$work"
        mv "$work/clang+llvm-18.1.8-x86_64-linux-gnu-ubuntu-18.04" "$work/llvm"
    fi
    # The 18.04 LLVM build links libtinfo.so.5; without it every compile fails
    # with a loader error instead of a compiler error.
    if ! "$work/llvm/bin/clang" --version >/dev/null 2>&1; then
        printf 'LLVM clang cannot run: install libtinfo5 (the ubuntu-18.04 LLVM build needs libtinfo.so.5)\n' >&2
        exit 1
    fi
    df -h "$work" || true
}

stage_deps()
{
    printf '== HTTPS dependencies\n'
    "$root/app/ps4/build-https-deps.sh" "$work/https"
    printf '== video dependencies\n'
    "$root/app/ps4/build-video-deps.sh" "$work/video"
}

stage_build()
{
    printf '== configure\n'
    cmake -S "$root" -B "$work/ps4" -G Ninja \
        -DCMAKE_TOOLCHAIN_FILE="$root/cmake/PS4-openorbis.cmake" \
        -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF \
        "-DLUNAONE_PS4_DEPENDENCIES=$work/https/stage;$work/video/stage"
    printf '== compile\n'
    cmake --build "$work/ps4" --target lunaone_ps4
}

stage_package()
{
    printf '== package\n'
    "$root/app/ps4/fetch-ca-bundle.sh" "$work/ps4/cacert.pem"
    "$root/app/ps4/package.sh" "$work/ps4/lunaone_ps4" "$work/ps4/cacert.pem" "$work/dist"
    local package
    package="$(find "$work/dist" -maxdepth 1 -name '*.pkg' -print -quit)"
    "$OO_PS4_TOOLCHAIN/bin/linux/PkgTool.Core" pkg_validate "$package" | tee "$work/pkg-validate.log"
    if grep -q '\[FAIL\]' "$work/pkg-validate.log"; then
        printf 'Package validation reported failures\n' >&2
        exit 1
    fi
    (
        cd "$work/dist"
        sha256sum "$(basename "$package")" > "$(basename "$package").sha256"
        cat "$(basename "$package").sha256"
    )
    printf 'Build complete: %s\n' "$package"
}

setup_env
case "$stage" in
    tools) stage_tools ;;
    deps) stage_deps ;;
    build) stage_build ;;
    package) stage_package ;;
    all)
        stage_tools
        stage_deps
        stage_build
        stage_package
        ;;
esac
