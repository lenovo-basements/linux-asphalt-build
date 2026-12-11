#!/bin/bash
# Build the asphalt (Lenovo Legion Y700 Gen 2) kernel and package
#
#   scripts/kernel/build-kernel.sh --src ~/linux --busybox ~/busybox \
#       --out /tmp/asphalt-build --artifacts ./out [--localversion -asphalt] \
#       [--rear-camera ov13b10|hi1339] \
#       [--fragment scripts/kernel/asphalt.config ...] [--defconfig y700.config]
#
# Packaging: with --busybox (static aarch64), make-boot.py builds boot.img +
# vendor_boot.img from scratch. --baseline <dir> instead repackages a known-good
# pair with package-boot.py (the old way, stricter DTB checks).
# --defconfig only acts when <out>/.config does not exist yet (a first build);
# an existing .config is never overwritten.
# Works on Linux (native arm64 or cross with LLVM) and on macOS (Homebrew
# llvm, lld, make, gnu-sed, coreutils). See scripts/README.md.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
SRC="" OUT="" ART="" BASELINE="" BUSYBOX="" LOCALVERSION="" JOBS="" DEFCONFIG="" REAR_CAMERA="ov13b10"
FRAGMENTS=()
EXTRA_DTSOS=()
DTB_NAME=sm8475-lenovo-asphalt-row
# root compatible differs from it on purpose. package-boot.py accepts exactly this
# list (msm-id/board-id/region_country stay pinned); --allow-compatible overrides.
ALLOW_COMPATIBLE="lenovo,asphalt-row lenovo,asphalt qcom,sm8475 qcom,sm8450 qcom,cape-mtp qcom,cape qcom,mtp"

FIRMWARE_RENAMES=(
    qcom/lenovo/tb320fc=qcom/lenovo/asphalt
)
FIRMWARE_DIR="$HERE/../../../asphalt-firmware"

usage() { sed -n '2,14p' "$0" | sed 's/^# \{0,1\}//'; exit "${1:-0}"; }
while [[ $# -gt 0 ]]; do
    case "$1" in
        --src) SRC="$2"; shift 2 ;;
        --out) OUT="$2"; shift 2 ;;
        --artifacts) ART="$2"; shift 2 ;;
        --baseline) BASELINE="$2"; shift 2 ;;
        --busybox) BUSYBOX="$2"; shift 2 ;;
        --localversion) LOCALVERSION="$2"; shift 2 ;;
        --defconfig) DEFCONFIG="$2"; shift 2 ;;
        --fragment) FRAGMENTS+=("$(cd "$(dirname "$2")" && pwd)/$(basename "$2")"); shift 2 ;;
        --rear-camera) REAR_CAMERA="$2"; shift 2 ;;
        --allow-compatible) ALLOW_COMPATIBLE="$2"; shift 2 ;;
        --firmware-dir) FIRMWARE_DIR="$2"; shift 2 ;;
        -j|--jobs) JOBS="$2"; shift 2 ;;
        -h|--help) usage 0 ;;
        *) echo "unknown option: $1" >&2; usage 1 ;;
    esac
done
[[ -n "$SRC" && -n "$OUT" && -n "$ART" ]] || usage 1
case "$REAR_CAMERA" in
    ov13b10) ;;
    hi1339) EXTRA_DTSOS+=("$HERE/asphalt-camera-hi1339.dtso") ;;
    *) echo "unknown --rear-camera '$REAR_CAMERA' (expected ov13b10 or hi1339)" >&2; exit 1 ;;
esac
if [[ -n "$BASELINE" && -n "$BUSYBOX" ]]; then
    echo "pass --busybox (build from scratch) or --baseline (repackage), not both" >&2
    exit 1
elif [[ -z "$BASELINE" && -z "$BUSYBOX" ]]; then
    echo "need --busybox <static aarch64 busybox> to build the boot images (see scripts/README.md)" >&2
    exit 1
fi
[[ -z "$BUSYBOX" || -f "$BUSYBOX" ]] || { echo "--busybox $BUSYBOX: no such file" >&2; exit 1; }
[[ -d "$FIRMWARE_DIR" ]] || { echo "asphalt-firmware not found at $FIRMWARE_DIR (use --firmware-dir)" >&2; exit 1; }
if [[ ! -f "$OUT/.config" && -z "$DEFCONFIG" ]]; then
    echo "$OUT/.config missing. First build? Add --defconfig y700.config (see scripts/README.md)" >&2
    exit 1
fi
JOBS="${JOBS:-$(getconf _NPROCESSORS_ONLN)}"
# Keep the builder's login and hostname out of the "Linux version" string.
export KBUILD_BUILD_USER="${KBUILD_BUILD_USER:-asphalt}"
export KBUILD_BUILD_HOST="${KBUILD_BUILD_HOST:-asphalt-build}"
mkdir -p "$ART/modules-root"
ART="$(cd "$ART" && pwd)"

make_args=(ARCH=arm64 LLVM=1)
if [[ "$(uname -s)" == Darwin ]]; then
    # macOS host: Homebrew toolchain plus small headers so the kernel's host
    # tools (modpost, gen_init_cpio, ...) build against Darwin's libc.
    brew="$(brew --prefix 2>/dev/null || echo /opt/homebrew)"
    # rustup is keg-only in Homebrew; its rustc (with rust-src) builds CONFIG_RUST.
    export PATH="$brew/opt/rustup/bin:$brew/opt/gnu-sed/libexec/gnubin:$brew/opt/coreutils/libexec/gnubin:$brew/opt/llvm/bin:$brew/bin:$PATH"
    MAKE=gmake
    compat="$HERE/host-compat"
    make_args=(ARCH=arm64 "LLVM=$brew/opt/llvm/bin/" "LD=$brew/opt/lld/bin/ld.lld"
               HOSTCC=/usr/bin/clang HOSTCXX=/usr/bin/clang++
               "HOSTCFLAGS=-O2 -I $compat"
               "HOSTCFLAGS_file2alias.o=-include $compat/uuid.h"
               "HOSTCFLAGS_gen_init_cpio.o=-include $compat/gen-cpio.h"
               HOSTLDFLAGS=--ld-path=/usr/bin/ld)
else
    MAKE=make
fi
run_make() { "$MAKE" -C "$SRC" O="$OUT" "${make_args[@]}" "$@"; }

if [[ ! -f "$OUT/.config" ]]; then
    # First build: generate .config from a config target in the kernel tree
    # (arch/arm64/configs/y700.config).
    mkdir -p "$OUT"
    run_make "$DEFCONFIG"
elif [[ -n "$DEFCONFIG" ]]; then
    echo "note: $OUT/.config exists, ignoring --defconfig $DEFCONFIG" >&2
fi

git -C "$SRC" rev-parse HEAD > "$ART/source.commit" 2>/dev/null || true
git -C "$SRC" diff HEAD --binary > "$ART/source.patch" 2>/dev/null || true
if [[ -n "$LOCALVERSION" ]]; then
    "$SRC/scripts/config" --file "$OUT/.config" --set-str LOCALVERSION "$LOCALVERSION"
fi
if [[ ${#FRAGMENTS[@]} -gt 0 ]]; then
    # Merge config fragments into the existing .config (no make here).
    KCONFIG_CONFIG="$OUT/.config" "$SRC/scripts/kconfig/merge_config.sh" -m -O "$OUT" \
        "$OUT/.config" "${FRAGMENTS[@]}"
    mkdir -p "$ART/fragments"
    cp "${FRAGMENTS[@]}" "$ART/fragments/"
fi
run_make olddefconfig
if [[ ${#FRAGMENTS[@]} -gt 0 ]]; then
    # olddefconfig silently drops options whose dependencies are not met:
    # list every requested value that did not survive.
    : > "$ART/fragments/not-applied.txt"
    for frag in "${FRAGMENTS[@]}"; do
        while IFS= read -r line; do
            case "$line" in
                CONFIG_*=*) want="$line"; sym="${line%%=*}" ;;
                "# CONFIG_"*" is not set") want="$line"; sym="${line#\# }"; sym="${sym%% *}" ;;
                *) continue ;;
            esac
            got="$(grep -E "^(# )?$sym[= ]" "$OUT/.config" || echo "$sym missing")"
            # a symbol whose dependencies are unmet is absent: that is "not set"
            [[ "$got" == "$sym missing" && "$want" == "# $sym is not set" ]] && continue
            if [[ "$got" != "$want" ]]; then
                echo "$(basename "$frag"): wanted '$want', got '$got'" >> "$ART/fragments/not-applied.txt"
            fi
        done < "$frag"
    done
    if [[ -s "$ART/fragments/not-applied.txt" ]]; then
        echo "WARNING: fragment values not applied (see $ART/fragments/not-applied.txt):" >&2
        cat "$ART/fragments/not-applied.txt" >&2
    fi
fi
run_make -j"$JOBS" Image modules "qcom/$DTB_NAME.dtb"

cp "$OUT/arch/arm64/boot/Image" "$OUT/arch/arm64/boot/dts/qcom/$DTB_NAME.dtb" \
   "$OUT/include/config/kernel.release" "$ART/"
cp "$OUT/.config" "$ART/kernel.config"
DTC="$OUT/scripts/dtc/dtc" FDTOVERLAY="$OUT/scripts/dtc/fdtoverlay" \
    "$HERE/apply-abl.sh" "$ART/$DTB_NAME.dtb" "$ART/$DTB_NAME-abl.dtb" ${EXTRA_DTSOS[@]+"${EXTRA_DTSOS[@]}"}

MOD_STAGE="$(mktemp -d "${TMPDIR:-/tmp}/asphalt-modules.XXXXXX")"
trap 'rm -rf "$MOD_STAGE"' EXIT
run_make DEPMOD=true INSTALL_MOD_PATH="$MOD_STAGE" INSTALL_MOD_STRIP=1 modules_install
# Arch Linux ARM has /lib -> usr/lib, so ship the modules under usr/lib.
mv "$MOD_STAGE/lib" "$MOD_STAGE/usr-lib.tmp"
mkdir -p "$MOD_STAGE/usr" && mv "$MOD_STAGE/usr-lib.tmp" "$MOD_STAGE/usr/lib"
chmod -R a+rX,go-w "$MOD_STAGE/usr"
tar_flags=(--owner=0 --group=0)
[[ "$(uname -s)" == Darwin ]] && tar_flags=(--uid 0 --gid 0 --uname root --gname root --no-xattrs)
(cd "$MOD_STAGE" && COPYFILE_DISABLE=1 tar "${tar_flags[@]}" -czf "$ART/modules.tar.gz" usr)
rm -rf "$ART/modules-root"
echo "BUILD-OK $(cat "$ART/kernel.release")"

rm -rf "$ART/flash"
if [[ -n "$BUSYBOX" ]]; then
    python3 "$HERE/make-boot.py" --image "$ART/Image" \
        --dtb "$ART/$DTB_NAME-abl.dtb" --config "$ART/kernel.config" \
        --kernel-release "$ART/kernel.release" --output "$ART/flash" \
        --busybox "$BUSYBOX" --firmware-dir "$FIRMWARE_DIR" > "$ART/package.log"
else
    python3 "$HERE/package-boot.py" --baseline "$BASELINE" --image "$ART/Image" \
        --dtb "$ART/$DTB_NAME-abl.dtb" --config "$ART/kernel.config" \
        --kernel-release "$ART/kernel.release" --output "$ART/flash" \
        --allow-compatible "$ALLOW_COMPATIBLE" \
        $(printf -- '--rename-firmware %s ' "${FIRMWARE_RENAMES[@]}") \
        --firmware-dir "$FIRMWARE_DIR" > "$ART/package.log"
fi
echo "PACKAGE-OK $ART/flash"
