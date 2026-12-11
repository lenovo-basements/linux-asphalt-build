#!/bin/sh
set -eu
in_dtb=$1
out_dtb=$2
shift 2
here=$(cd "$(dirname "$0")" && pwd)
dtc=${DTC:-dtc}
fdtoverlay=${FDTOVERLAY:-fdtoverlay}
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
"$dtc" -q -@ -I dts -O dtb -o "$tmp/00-abl.dtbo" "$here/asphalt-abl.dtso"
if [ "$#" -eq 0 ]; then
	"$fdtoverlay" -i "$in_dtb" -o "$out_dtb" "$tmp/00-abl.dtbo"
	exit 0
fi
n=$#
idx=1
for dtso in "$@"; do
	dtbo="$tmp/$(printf '%02d' "$idx").dtbo"
	"$dtc" -q -@ -I dts -O dtb -o "$dtbo" "$dtso"
	set -- "$@" "$dtbo"
	idx=$((idx + 1))
done
shift "$n"
"$fdtoverlay" -i "$in_dtb" -o "$out_dtb" "$tmp/00-abl.dtbo" "$@"
