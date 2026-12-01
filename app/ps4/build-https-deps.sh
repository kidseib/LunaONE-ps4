#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
set -euo pipefail

if [[ $# -ne 1 ]]; then
    printf 'Usage: %s BUILD_DIRECTORY\n' "$0" >&2
    exit 2
fi
: "${OO_PS4_TOOLCHAIN:?Set OO_PS4_TOOLCHAIN to the OpenOrbis SDK directory}"
source_root="$(cd -- "$(dirname -- "$0")/../.." && pwd)"
mkdir -p -- "$1"
build_root="$(cd -- "$1" && pwd)"
stage="$build_root/stage"
toolchain="$source_root/cmake/PS4-openorbis.cmake"

curl_version=8.23.0
curl_hash=8dadd7d2536a314f982ad05a651b713f426bf7d02cc2c76cffb9796f2218e6c5
curl_archive="$build_root/curl-$curl_version.tar.xz"
tls_version=3.6.7
tls_hash=a7e8bcbec0e6f761b4af24f25677626b35f762f68eef79c08677a363212d11f6
tls_archive="$source_root/third_party/streaming/mbedtls-$tls_version.tar.bz2"
# The same user header the app's targets compile with (cmake/MbedTLS.cmake),
# so the TLS record sizes and DTLS options of the library and its users match.
tls_user_config="-DMBEDTLS_USER_CONFIG_FILE='\"lunacore_dtls_config.h\"' -I$source_root/third_party/streaming"

if [[ ! -f "$curl_archive" ]]; then
    curl --fail --silent --show-error --location         "https://curl.se/download/curl-$curl_version.tar.xz" --output "$curl_archive.tmp"
    mv -- "$curl_archive.tmp" "$curl_archive"
fi
printf '%s  %s\n' "$curl_hash" "$curl_archive" "$tls_hash" "$tls_archive" | sha256sum --check
tar -xf "$curl_archive" -C "$build_root"
tar -xf "$tls_archive" -C "$build_root"

common=(-G Ninja "-DCMAKE_TOOLCHAIN_FILE=$toolchain" "-DCMAKE_INSTALL_PREFIX=$stage" -DCMAKE_BUILD_TYPE=Release)
CFLAGS="${CFLAGS:-} $tls_user_config -DMBEDTLS_NO_PLATFORM_ENTROPY -DMBEDTLS_ENTROPY_HARDWARE_ALT" cmake     -S "$build_root/mbedtls-$tls_version" -B "$build_root/build-mbedtls" "${common[@]}"     -DENABLE_PROGRAMS=OFF -DENABLE_TESTING=OFF -DMBEDTLS_FATAL_WARNINGS=OFF
cmake --build "$build_root/build-mbedtls" --target install

CFLAGS="${CFLAGS:-} $tls_user_config -DSOL_IP=0" cmake     -S "$build_root/curl-$curl_version" -B "$build_root/build-curl" "${common[@]}"     "-DLUNAONE_PS4_DEPENDENCIES=$stage" "-DCMAKE_PREFIX_PATH=$stage"     -DBUILD_SHARED_LIBS=OFF -DBUILD_CURL_EXE=OFF -DBUILD_TESTING=OFF     -DBUILD_LIBCURL_DOCS=OFF -DBUILD_MISC_DOCS=OFF -DCURL_USE_OPENSSL=OFF     -DCURL_USE_MBEDTLS=ON -DCURL_USE_PKGCONFIG=OFF -DCURL_USE_LIBPSL=OFF     -DCURL_ZLIB=OFF -DCURL_BROTLI=OFF -DCURL_ZSTD=OFF -DUSE_NGHTTP2=OFF     -DUSE_LIBIDN2=OFF -DENABLE_THREADED_RESOLVER=OFF -DENABLE_IPV6=OFF     -DUSE_UNIX_SOCKETS=OFF -DCURL_DISABLE_LDAP=ON -DHAVE_STROPTS_H=OFF
cmake --build "$build_root/build-curl" --target install
printf 'PS4 HTTPS libraries installed in %s\n' "$stage"
