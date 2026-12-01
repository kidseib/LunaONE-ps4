#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
set -euo pipefail

if [[ $# -ne 3 ]]; then
    printf 'Usage: %s PS4_ELF CA_BUNDLE OUTPUT_DIRECTORY\n' "$0" >&2
    exit 2
fi
: "${OO_PS4_TOOLCHAIN:?Set OO_PS4_TOOLCHAIN to the OpenOrbis SDK directory}"
source_root="$(cd -- "$(dirname -- "$0")/../.." && pwd)"
elf="$(realpath -- "$1")"
certs="$(realpath -- "$2")"
mkdir -p -- "$3"
out="$(realpath -- "$3")"
tools="$OO_PS4_TOOLCHAIN/bin/linux"
sample="$OO_PS4_TOOLCHAIN/samples/hello_world"
stage="$(mktemp -d "$out/lunaone-stage.XXXXXX")"
trap 'rm -rf -- "$stage"' EXIT
export DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1
export DOTNET_BUNDLE_EXTRACT_BASE_DIR="$stage/.dotnet"

title_id=LUNA00001
content_id="IV0000-${title_id}_00-LUNAONEPS4000000"
version_file="$(dirname -- "$elf")/lunaone-version.txt"
if [[ ! -f "$version_file" ]]; then
    printf 'Missing %s; configure with -DLUNAONE_PS4_VERSION=alpha.N\n' "$version_file" >&2
    exit 1
fi
label="$(tr -d '[:space:]' < "$version_file")"
if [[ ! "$label" =~ ^alpha\.([0-9]+)$ ]]; then
    printf 'Unsupported build label: %s\n' "$label" >&2
    exit 1
fi
# The SFO stores a two-digit build number: alpha.6 -> 00.06.
version="$(printf '00.%02d' "${BASH_REMATCH[1]}")"

mkdir -p "$stage/sce_sys/about" "$stage/sce_module"
"$tools/create-fself" -in="$elf" -out="$stage/orbis.oelf" --eboot "$stage/eboot.bin" --paid 0x3800000000000011
rm -- "$stage/orbis.oelf"
image_tool="$(command -v magick || command -v convert || true)"
if [[ -z "$image_tool" ]]; then
    printf 'ImageMagick (magick or convert) is required for the package icon\n' >&2
    exit 1
fi
"$image_tool" "$source_root/app/resources/LunaONE.png" -background '#111d29' -alpha remove \
    -resize 512x512 -gravity center -extent 512x512 "PNG24:$stage/sce_sys/icon0.png"
cp -- "$sample/sce_sys/about/right.sprx" "$stage/sce_sys/about/"
cp -- "$sample/sce_module/libc.prx" "$sample/sce_module/libSceFios2.prx" "$stage/sce_module/"
# The package CA bundle must be the verified Amazon/DigiCert root set.
"$source_root/app/ps4/fetch-ca-bundle.sh" --check "$certs"
cp -- "$certs" "$stage/cacert.pem"

sfo="$stage/sce_sys/param.sfo"
pkgtool="$tools/PkgTool.Core"
"$pkgtool" sfo_new "$sfo"
"$pkgtool" sfo_setentry "$sfo" APP_TYPE --type Integer --maxsize 4 --value 1
"$pkgtool" sfo_setentry "$sfo" APP_VER --type Utf8 --maxsize 8 --value "$version"
"$pkgtool" sfo_setentry "$sfo" ATTRIBUTE --type Integer --maxsize 4 --value 0
"$pkgtool" sfo_setentry "$sfo" CATEGORY --type Utf8 --maxsize 4 --value gd
"$pkgtool" sfo_setentry "$sfo" CONTENT_ID --type Utf8 --maxsize 48 --value "$content_id"
"$pkgtool" sfo_setentry "$sfo" DOWNLOAD_DATA_SIZE --type Integer --maxsize 4 --value 0
"$pkgtool" sfo_setentry "$sfo" SYSTEM_VER --type Integer --maxsize 4 --value 0
"$pkgtool" sfo_setentry "$sfo" TITLE --type Utf8 --maxsize 128 --value LunaONE
"$pkgtool" sfo_setentry "$sfo" TITLE_ID --type Utf8 --maxsize 12 --value "$title_id"
"$pkgtool" sfo_setentry "$sfo" VERSION --type Utf8 --maxsize 8 --value "$version"

(
    cd -- "$stage"
    "$tools/create-gp4" -out pkg.gp4 --content-id="$content_id"         --files "eboot.bin cacert.pem sce_sys/icon0.png sce_sys/param.sfo sce_sys/about/right.sprx sce_module/libc.prx sce_module/libSceFios2.prx"
    "$pkgtool" pkg_build pkg.gp4 "$stage"
)
mv -- "$stage/$content_id.pkg" "$out/LunaONE-PS4-$label.pkg"
printf 'Package: %s/LunaONE-PS4-%s.pkg (version %s)\n' "$out" "$label" "$version"
