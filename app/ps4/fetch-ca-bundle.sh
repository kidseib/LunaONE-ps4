#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Builds the small CA bundle that is shipped inside the PS4 package as
# /app0/cacert.pem, or checks a bundle that was built earlier.
#
# curl.se's bundle is about 230 KB of ~140 roots, and libcurl loads all of it
# into memory before the first request. The app only talks to Amazon, so this
# bundle keeps the roots the Luna endpoints actually chain to:
#   api.amazon.com  -> GeoTrust TLS RSA CA G1 -> DigiCert Global Root G2
#   www.amazon.com  -> Amazon RSA 2048 M04    -> Amazon Root CA 1
# The extra Amazon and DigiCert roots cover the other marketplaces and the
# cross-signed variants the servers present.
set -euo pipefail

# Recorded from the verified bundle; a changed upstream certificate or a
# different ordering fails the build instead of shipping silently.
expected_sha256=37a03d122ae7c32e78f11f378ee3d4e77d01720c0a81039522e27a1d0ffd04c9

expected_names=(
    "Amazon Root CA 1"
    "Amazon Root CA 2"
    "Amazon Root CA 3"
    "Starfield Services Root Certificate Authority - G2"
    "DigiCert Global Root CA"
    "DigiCert Global Root G2"
    "DigiCert Global Root G3"
)

check_bundle()
{
    local bundle="$1"
    if [[ ! -f "$bundle" ]]; then
        printf 'CA bundle not found: %s\n' "$bundle" >&2
        return 1
    fi

    local count
    count="$(grep -c 'BEGIN CERTIFICATE' "$bundle")"
    if [[ "$count" -ne "${#expected_names[@]}" ]]; then
        printf 'CA bundle has %s certificates, expected %s\n' \
            "$count" "${#expected_names[@]}" >&2
        return 1
    fi

    # Validate one certificate at a time: split the bundle into temporary PEMs.
    local work
    work="$(mktemp -d)"
    local result=0
    awk -v dir="$work" '
        /BEGIN CERTIFICATE/ { file = sprintf("%s/%03d.pem", dir, ++n) }
        file { print > file }
        /END CERTIFICATE/ { close(file); file = "" }
    ' "$bundle"

    local certificate
    for certificate in "$work"/*.pem; do
        if ! openssl x509 -in "$certificate" -noout -subject >/dev/null 2>&1; then
            printf 'CA bundle contains an unparsable certificate: %s\n' "$certificate" >&2
            result=1
            continue
        fi
        local name
        name="$(openssl x509 -in "$certificate" -noout -subject -nameopt multiline |
            sed -n 's/^ *commonName *= //p')"
        local matched=0
        local expected
        for expected in "${expected_names[@]}"; do
            if [[ "$name" == "$expected" ]]; then
                matched=1
                break
            fi
        done
        if [[ "$matched" -eq 0 ]]; then
            printf 'CA bundle contains an unexpected certificate: %s\n' "$name" >&2
            result=1
        fi
    done
    rm -rf -- "$work"

    if [[ "$result" -ne 0 ]]; then
        return 1
    fi

    local actual
    actual="$(sha256sum "$bundle" | awk '{print $1}')"
    if [[ "$actual" != "$expected_sha256" ]]; then
        printf 'CA bundle checksum mismatch: %s\n' "$actual" >&2
        return 1
    fi

    printf 'CA bundle OK: %s (%s certificates, %s bytes, sha256 %s)\n' \
        "$bundle" "$count" "$(wc -c < "$bundle")" "$actual"
}

if [[ "${1:-}" == "--check" ]]; then
    if [[ $# -ne 2 ]]; then
        printf 'Usage: %s --check BUNDLE\n' "$0" >&2
        exit 2
    fi
    check_bundle "$2"
    exit $?
fi

if [[ $# -ne 1 ]]; then
    printf 'Usage: %s OUTPUT_PEM\n       %s --check BUNDLE\n' "$0" "$0" >&2
    exit 2
fi

sources=(
    https://www.amazontrust.com/repository/AmazonRootCA1.pem
    https://www.amazontrust.com/repository/AmazonRootCA2.pem
    https://www.amazontrust.com/repository/AmazonRootCA3.pem
    https://www.amazontrust.com/repository/SFSRootCAG2.pem
    https://cacerts.digicert.com/DigiCertGlobalRootCA.crt.pem
    https://cacerts.digicert.com/DigiCertGlobalRootG2.crt.pem
    https://cacerts.digicert.com/DigiCertGlobalRootG3.crt.pem
)

output="$1"
mkdir -p -- "$(dirname -- "$output")"
work="$(mktemp -d)"
trap 'rm -rf -- "$work"' EXIT

: > "$work/bundle.pem"
for url in "${sources[@]}"; do
    name="$(basename -- "$url")"
    curl --fail --silent --show-error --location --retry 3 --max-time 60 \
        "$url" --output "$work/$name"
    openssl x509 -in "$work/$name" -noout -subject >/dev/null
    cat -- "$work/$name" >> "$work/bundle.pem"
done

count="$(grep -c 'BEGIN CERTIFICATE' "$work/bundle.pem")"
if [[ "$count" -ne "${#sources[@]}" ]]; then
    printf 'expected %s certificates, found %s\n' "${#sources[@]}" "$count" >&2
    exit 1
fi

actual="$(sha256sum "$work/bundle.pem" | awk '{print $1}')"
if [[ "$actual" != "$expected_sha256" ]]; then
    printf 'CA bundle checksum mismatch: %s\n' "$actual" >&2
    exit 1
fi

mv -- "$work/bundle.pem" "$output"
check_bundle "$output"
