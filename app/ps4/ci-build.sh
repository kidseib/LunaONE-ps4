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
# downloads. Every stage except `tools` refuses to run without the pinned
# toolchain, so a standalone `build` can never quietly use the host compiler.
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
}

# The toolchain file picks clang from PATH, so a stage that runs without the
# pinned LLVM silently compiles with whatever the host calls clang.
assert_llvm()
{
    if [[ ! -x "$work/llvm/bin/clang-18" ]] || ! "$work/llvm/bin/clang-18" --version >/dev/null 2>&1; then
        printf 'The pinned LLVM 18.1.8 is missing or cannot run; run the tools stage first (its clang needs libtinfo5 on Ubuntu)\n' >&2
        exit 1
    fi
    for tool in clang clang++ ld.lld; do
        if [[ ! -x "$work/llvm/bin/$tool" ]]; then
            printf 'The pinned LLVM has no %s\n' "$tool" >&2
            exit 1
        fi
    done
}

# A download is written to a temporary name and only then moved into place, so
# an interrupted transfer cannot make every later run fail the checksum.
fetch()
{
    local url="$1" sha256="$2" output="$3" name="$4"
    if [[ -f "$output" ]] && printf '%s  %s\n' "$sha256" "$output" | sha256sum --check --status; then
        return
    fi
    rm -f -- "$output" "$output.tmp"
    printf 'Downloading %s\n' "$name"
    curl --fail --location --retry 3 --silent --show-error "$url" --output "$output.tmp"
    if ! printf '%s  %s\n' "$sha256" "$output.tmp" | sha256sum --check --status; then
        rm -f -- "$output.tmp"
        printf '%s checksum mismatch\n' "$name" >&2
        exit 1
    fi
    mv -- "$output.tmp" "$output"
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
    assert_llvm
    df -h "$work" || true
}

stage_deps()
{
    assert_llvm
    printf '== HTTPS dependencies\n'
    "$root/app/ps4/build-https-deps.sh" "$work/https"
    printf '== video dependencies\n'
    "$root/app/ps4/build-video-deps.sh" "$work/video"
}

stage_build()
{
    assert_llvm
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
    assert_llvm
    printf '== package\n'
    "$root/app/ps4/fetch-ca-bundle.sh" "$work/ps4/cacert.pem"
    "$root/app/ps4/package.sh" "$work/ps4/lunaone_ps4" "$work/ps4/cacert.pem" "$work/dist"
    # Name the artifact from the build label instead of globbing: a reused work
    # directory keeps the previous package, and publishing that one under a new
    # label would be a silent mistake.
    local label package
    label="$(tr -d '[:space:]' < "$work/ps4/lunaone-version.txt")"
    package="$work/dist/LunaONE-PS4-$label.pkg"
    if [[ ! -f "$package" ]]; then
        printf 'Expected %s after packaging; %s holds:\n' "$package" "$work/dist" >&2
        ls -l "$work/dist" >&2 || true
        exit 1
    fi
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
