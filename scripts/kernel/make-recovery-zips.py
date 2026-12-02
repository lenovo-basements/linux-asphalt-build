#!/usr/bin/env python3
"""Generate whole-file releasekey-signed recovery ZIPs for Lineage Recovery.

if you have to use this, congratulations, you fucked it up somehow right?
(don't worry, i did as well.)

Implements AOSP bootable/recovery/otautil/verifier.cpp whole-file OTA signature
format:
  - ZIP payload with 0-byte EOCD comment
  - Detached CMS/PKCS#7 DER signature (-binary -nosmimecap -noattr, SHA-256)
  - 6-byte EOCD comment footer: <sig_start_le16> 0xff 0xff <comment_size_le16>

Partition labels/sizes default to SM8475 ROW 256 GB (/dev/block/bootdevice/by-name/*);
always verify your device's exact partition table and sizes (especially PRC / NEC).

only works if you can still able to boot aosp recovery, overwise, QFIL / Software Fix
"""

import argparse
import base64
import hashlib
import io
import os
import pathlib
import shutil
import struct
import subprocess
import sys
import tempfile
import zipfile

DEFAULT_CERT = pathlib.Path('releasekey.x509.pem')
DEFAULT_PK8 = pathlib.Path('releasekey.pk8')
DEFAULT_AVB_KEY = pathlib.Path('avb.pem')
DEFAULT_OUT = pathlib.Path('./recovery-zips')
DEFAULT_VBMETA_SIZE = 65536
DEFAULT_FRP_SIZE = 524288


def resolve_avbtool(explicit: str) -> pathlib.Path | None:
    if explicit:
        p = pathlib.Path(explicit).expanduser().resolve()
        if not p.is_file():
            raise SystemExit(f'Specified --avbtool not found: {p}')
        return p
    sibling = pathlib.Path(__file__).resolve().with_name('avbtool.py')
    if sibling.is_file():
        return sibling
    for name in ('avbtool', 'avbtool.py'):
        found = shutil.which(name)
        if found:
            return pathlib.Path(found).resolve()
    return None


def avbtool_cmd(avbtool: pathlib.Path, args: list[str]) -> list[str]:
    if avbtool.suffix == '.py':
        return [sys.executable, str(avbtool)] + args
    return [str(avbtool)] + args


def boot_slot_sh(target_slot: str, android_slot: str, vbmeta_size: int) -> str:
    slot_idx = 0 if target_slot == 'a' else 1
    return f"""#!/system/bin/sh
OUTFD=$2
ZIPFILE=$3
TARGET_SLOT="{target_slot}"
TARGET_IDX={slot_idx}
VB_PART="/dev/block/bootdevice/by-name/vbmeta_{android_slot}"
VB_SZ={vbmeta_size}

ui_print() {{
    echo "ui_print $1" > "/proc/self/fd/$OUTFD"
    echo "ui_print" > "/proc/self/fd/$OUTFD"
}}

ui_print "asphalt: switching active slot to $TARGET_SLOT (index $TARGET_IDX)..."

BOOTCTL=""
for cand in /system/bin/bootctl /vendor/bin/bootctl /sbin/bootctl; do
    if [ -x "$cand" ]; then
        BOOTCTL="$cand"
        break
    fi
done
if [ -z "$BOOTCTL" ]; then
    BOOTCTL="$(command -v bootctl 2>/dev/null)"
fi

if [ -n "$BOOTCTL" ]; then
    CUR="$("$BOOTCTL" get-current-slot 2>&1)"
    ui_print "Current slot index: $CUR"
    ZIPDIR="$(dirname "$ZIPFILE" 2>/dev/null)"
    for dir in /storage/sdcard1 /storage/usbotg "$ZIPDIR"; do
        [ -d "$dir" ] || continue
        [ "$dir" = "/sideload" ] && continue
        mount -o remount,rw "$dir" 2>/dev/null || true
        if [ -w "$dir" ] && [ -e "$VB_PART" ]; then
            dd if="$VB_PART" of="$dir/vbmeta_{android_slot}_live.img" bs="$VB_SZ" count=1 2>/dev/null && \
                ui_print "Saved $dir/vbmeta_{android_slot}_live.img"
            break
        fi
    done
    OUT="$("$BOOTCTL" set-active-boot-slot "$TARGET_IDX" 2>&1)"
    RC=$?
    ui_print "set-active-boot-slot $TARGET_IDX rc=$RC $OUT"
    AFTER="$("$BOOTCTL" get-current-slot 2>&1)"
    ui_print "Active slot index now: $AFTER"
    if [ "$RC" -eq 0 ]; then
        ui_print "Done! Select Reboot system now to boot slot $TARGET_SLOT."
    else
        ui_print "ERROR: bootctl set-active-boot-slot $TARGET_IDX failed."
    fi
    exit "$RC"
fi

ui_print "ERROR: bootctl not found in recovery."
ui_print "Available boot/slot helpers in /system/bin:"
ls /system/bin 2>/dev/null | grep -iE "boot|slot|ctl" | while read -r f; do
    ui_print "  /system/bin/$f"
done
exit 1
"""


def enable_oem_unlock_sh(android_slot: str, vbmeta_size: int, frp_size: int) -> str:
    return f"""#!/system/bin/sh
OUTFD=$2
ZIPFILE=$3
FRP="/dev/block/bootdevice/by-name/frp"
EXP_FRP_SZ={frp_size}
VB_PART="/dev/block/bootdevice/by-name/vbmeta_{android_slot}"
VB_SZ={vbmeta_size}

ui_print() {{
    echo "ui_print $1" > "/proc/self/fd/$OUTFD"
    echo "ui_print" > "/proc/self/fd/$OUTFD"
}}

ui_print "asphalt: enabling FRP OEM unlock bit..."

if [ ! -e "$FRP" ]; then
    ui_print "ERROR: $FRP not found"
    exit 1
fi

SZ="$(wc -c < "$FRP" 2>/dev/null | tr -d ' \\t\\r\\n')"
if [ -z "$SZ" ] || [ "$SZ" -lt 16 ] 2>/dev/null; then
    if [ "$EXP_FRP_SZ" -gt 0 ]; then
        SZ="$EXP_FRP_SZ"
    else
        ui_print "ERROR: could not determine FRP size ('$SZ')"
        exit 1
    fi
elif [ "$EXP_FRP_SZ" -gt 0 ] && [ "$SZ" != "$EXP_FRP_SZ" ]; then
    ui_print "ERROR: unexpected FRP size '$SZ' (expected $EXP_FRP_SZ; pass --frp-size if your SKU differs)"
    exit 1
fi

ZIPDIR="$(dirname "$ZIPFILE" 2>/dev/null)"
for dir in /storage/sdcard1 /storage/usbotg "$ZIPDIR"; do
    [ -d "$dir" ] || continue
    [ "$dir" = "/sideload" ] && continue
    mount -o remount,rw "$dir" 2>/dev/null || true
    if [ -w "$dir" ]; then
        dd if="$FRP" of="$dir/frp_backup.img" bs="$SZ" count=1 2>/dev/null && \
            ui_print "Saved $dir/frp_backup.img"
        if [ -e "$VB_PART" ]; then
            dd if="$VB_PART" of="$dir/vbmeta_{android_slot}_live.img" bs="$VB_SZ" count=1 2>/dev/null && \
                ui_print "Saved $dir/vbmeta_{android_slot}_live.img"
        fi
        break
    fi
done

SEEK_POS=$((SZ - 1))
TAIL_SKIP=$((SZ - 16))
printf '\\001' | dd of="$FRP" bs=1 seek="$SEEK_POS" count=1 conv=notrunc 2>/dev/null
RC=$?
TAIL="$(dd if="$FRP" bs=1 skip="$TAIL_SKIP" count=16 2>/dev/null | od -tx1 -An | tr -s ' ')"
ui_print "FRP tail bytes: $TAIL"

if [ "$RC" -eq 0 ]; then
    ui_print "Done! OEM unlock byte set (0x01)."
else
    ui_print "ERROR: failed writing $FRP (rc=$RC)"
fi
exit "$RC"
"""


def flash_recovery_sh(slot: str, expected_size: int, vbmeta_size: int) -> str:
    return f"""#!/system/bin/sh
OUTFD=$2
ZIPFILE=$3
REC="/dev/block/bootdevice/by-name/recovery_{slot}"
VB_PART="/dev/block/bootdevice/by-name/vbmeta_{slot}"
EXP_SZ={expected_size}
VB_SZ={vbmeta_size}

ui_print() {{
    echo "ui_print $1" > "/proc/self/fd/$OUTFD"
    echo "ui_print" > "/proc/self/fd/$OUTFD"
}}

ui_print "asphalt: flashing recovery_{slot} + dumping vbmeta_{slot}..."

if [ -n "$ZIPFILE" ] && [ -e "$VB_PART" ]; then
    DUMPED=""
    ZIPDIR="$(dirname "$ZIPFILE" 2>/dev/null)"
    for dir in /storage/sdcard1 /storage/usbotg "$ZIPDIR"; do
        [ -d "$dir" ] || continue
        [ "$dir" = "/sideload" ] && continue
        mount -o remount,rw "$dir" 2>/dev/null || true
        if [ -w "$dir" ]; then
            if dd if="$VB_PART" of="$dir/vbmeta_{slot}_live.img" bs="$VB_SZ" count=1 2>/dev/null; then
                ui_print "Saved $dir/vbmeta_{slot}_live.img"
                DUMPED=1
                break
            fi
        fi
    done
    if [ -z "$DUMPED" ]; then
        ui_print "Note: no writable removable storage for vbmeta_{slot} dump"
    fi
fi

if [ ! -e "$REC" ]; then
    ui_print "ERROR: $REC not found"
    exit 1
fi

DEV_SZ="$(wc -c < "$REC" 2>/dev/null | tr -d ' \\t\\r\\n')"
if [ -n "$DEV_SZ" ] && [ "$DEV_SZ" != "0" ] && [ "$DEV_SZ" != "$EXP_SZ" ]; then
    ui_print "ERROR: $REC size '$DEV_SZ' != expected '$EXP_SZ'"
    exit 1
fi

if ! command -v unzip >/dev/null 2>&1; then
    ui_print "ERROR: unzip not found in recovery"
    exit 1
fi

ui_print "Verifying zipped payload/recovery.img stream..."
PAY_SZ="$(unzip -p "$ZIPFILE" payload/recovery.img 2>/dev/null | wc -c | tr -d ' \\t\\r\\n')"
if [ "$PAY_SZ" != "$EXP_SZ" ]; then
    ui_print "ERROR: unzip -p payload size '$PAY_SZ' != expected '$EXP_SZ'"
    exit 1
fi

ui_print "Writing recovery.img ($EXP_SZ bytes) to recovery_{slot}..."
unzip -p "$ZIPFILE" payload/recovery.img | dd of="$REC" bs=1048576 conv=fsync 2>/dev/null
RC=$?
if [ "$RC" -eq 0 ]; then
    ui_print "Done! Reboot -> Recovery to use updated recovery_{slot}."
else
    ui_print "ERROR: dd to $REC failed (rc=$RC)"
fi
exit "$RC"
"""


def fix_vbmeta_sh(slot: str, vb_bytes: bytes, target_part_size: int) -> str:
    if len(vb_bytes) > target_part_size:
        raise ValueError(f'vbmeta_{slot} payload ({len(vb_bytes)} B) exceeds partition size {target_part_size}')
    padded = vb_bytes + (b'\x00' * (target_part_size - len(vb_bytes)))
    expected_sha = hashlib.sha256(padded).hexdigest()
    b64_text = base64.encodebytes(padded).decode('ascii').strip()
    arc_name = f'payload/vbmeta_{slot}.img'
    return f"""#!/system/bin/sh
OUTFD=$2
ZIPFILE=$3
VB="/dev/block/bootdevice/by-name/vbmeta_{slot}"
EXP_SZ={target_part_size}
EXP_SHA="{expected_sha}"
TMP="/tmp/vbmeta_{slot}_new.img"

ui_print() {{
    echo "ui_print $1" > "/proc/self/fd/$OUTFD"
    echo "ui_print" > "/proc/self/fd/$OUTFD"
}}

ui_print "asphalt: flashing Flags:0 vbmeta_{slot}..."

if [ ! -e "$VB" ]; then
    ui_print "ERROR: $VB not found"
    exit 1
fi

DEV_SZ="$(wc -c < "$VB" 2>/dev/null | tr -d ' \\t\\r\\n')"
if [ -n "$DEV_SZ" ] && [ "$DEV_SZ" != "0" ] && [ "$DEV_SZ" != "$EXP_SZ" ]; then
    ui_print "ERROR: $VB size '$DEV_SZ' != expected '$EXP_SZ'"
    exit 1
fi

rm -f "$TMP"
if [ -n "$ZIPFILE" ] && command -v unzip >/dev/null 2>&1; then
    unzip -p "$ZIPFILE" "{arc_name}" > "$TMP" 2>/dev/null || rm -f "$TMP"
fi

TMP_SZ="$(wc -c < "$TMP" 2>/dev/null | tr -d ' \\t\\r\\n')"
if [ "$TMP_SZ" != "$EXP_SZ" ]; then
    rm -f "$TMP"
    if command -v base64 >/dev/null 2>&1; then
        base64 -d <<'EOF_VBMETA_B64' > "$TMP"
{b64_text}
EOF_VBMETA_B64
    fi
fi

TMP_SZ="$(wc -c < "$TMP" 2>/dev/null | tr -d ' \\t\\r\\n')"
if [ -n "$TMP_SZ" ] && [ "$TMP_SZ" -gt 0 ] && [ "$TMP_SZ" -lt "$EXP_SZ" ] 2>/dev/null; then
    PAD_REM=$((EXP_SZ - TMP_SZ))
    dd if=/dev/zero bs=1 count="$PAD_REM" >> "$TMP" 2>/dev/null
    TMP_SZ="$(wc -c < "$TMP" 2>/dev/null | tr -d ' \\t\\r\\n')"
fi

if [ "$TMP_SZ" != "$EXP_SZ" ]; then
    ui_print "ERROR: decoded image size '$TMP_SZ' != $EXP_SZ"
    rm -f "$TMP"
    exit 1
fi

MAGIC="$(dd if="$TMP" bs=4 count=1 2>/dev/null)"
if [ "$MAGIC" != "AVB0" ]; then
    ui_print "ERROR: invalid AVB magic '$MAGIC'"
    rm -f "$TMP"
    exit 1
fi

if command -v sha256sum >/dev/null 2>&1; then
    GOT_SHA="$(sha256sum "$TMP")"
    GOT_SHA="${{GOT_SHA%% *}}"
    if [ "$GOT_SHA" != "$EXP_SHA" ]; then
        ui_print "ERROR: SHA256 mismatch ($GOT_SHA)"
        rm -f "$TMP"
        exit 1
    fi
fi

ui_print "Verified Flags:0 vbmeta_{slot} ($EXP_SHA)"
dd if="$TMP" of="$VB" bs="$EXP_SZ" count=1 conv=fsync 2>/dev/null
RC=$?
if [ "$RC" -ne 0 ]; then
    ui_print "ERROR: dd to $VB failed (rc=$RC)"
    rm -f "$TMP"
    exit "$RC"
fi

if command -v cmp >/dev/null 2>&1; then
    if dd if="$VB" bs="$EXP_SZ" count=1 2>/dev/null | cmp -s "$TMP" -; then
        ui_print "Readback cmp verified OK!"
    else
        ui_print "ERROR: readback cmp mismatch on $VB!"
        rm -f "$TMP"
        exit 1
    fi
elif command -v sha256sum >/dev/null 2>&1; then
    READ_SHA="$(dd if="$VB" bs="$EXP_SZ" count=1 2>/dev/null | sha256sum)"
    READ_SHA="${{READ_SHA%% *}}"
    ui_print "Readback sha256: $READ_SHA"
fi

rm -f "$TMP"
ui_print "Done! Select Reboot system now to boot slot {slot} (Yellow Verified Boot)."
exit 0
"""


def build_unsigned_zip(
    update_binary_src: str,
    updater_script_src: str = '# dummy\n',
    extra_files: list[tuple[str, pathlib.Path]] | None = None,
) -> bytes:
    buf = io.BytesIO()
    ts = (2026, 1, 1, 0, 0, 0)
    with zipfile.ZipFile(buf, 'w', compression=zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
        zi_bin = zipfile.ZipInfo('META-INF/com/google/android/update-binary', date_time=ts)
        zi_bin.external_attr = 0o100755 << 16
        zf.writestr(zi_bin, update_binary_src.encode('utf-8'))

        zi_scr = zipfile.ZipInfo('META-INF/com/google/android/updater-script', date_time=ts)
        zi_scr.external_attr = 0o100644 << 16
        zf.writestr(zi_scr, updater_script_src.encode('utf-8'))

        if extra_files:
            for arcname, src_path in extra_files:
                zi_ext = zipfile.ZipInfo(arcname, date_time=ts)
                zi_ext.external_attr = 0o100644 << 16
                zf.writestr(zi_ext, src_path.read_bytes(), compress_type=zipfile.ZIP_DEFLATED, compresslevel=6)
    return buf.getvalue()


def sign_ota_zip(raw_zip: bytes, cert: pathlib.Path, pk8: pathlib.Path) -> bytes:
    if raw_zip[-22:-18] != b'PK\x05\x06' or raw_zip[-2:] != b'\x00\x00':
        raise RuntimeError('Unexpected ZIP EOCD structure')
    signed_data = raw_zip[:-2]

    with tempfile.TemporaryDirectory() as td:
        td_path = pathlib.Path(td)
        data_path = td_path / 'signed_data.bin'
        pem_key_path = td_path / 'releasekey.pem'
        sig_path = td_path / 'sig.der'

        data_path.write_bytes(signed_data)
        subprocess.run(
            ['openssl', 'pkey', '-inform', 'DER', '-in', str(pk8), '-out', str(pem_key_path)],
            check=True,
            capture_output=True,
        )
        subprocess.run(
            [
                'openssl', 'cms', '-sign',
                '-binary',
                '-in', str(data_path),
                '-outform', 'DER',
                '-out', str(sig_path),
                '-signer', str(cert),
                '-inkey', str(pem_key_path),
                '-md', 'sha256',
                '-nosmimecap',
                '-noattr',
            ],
            check=True,
            capture_output=True,
        )
        sig_der = sig_path.read_bytes()

    if b'PK\x05\x06' in sig_der:
        raise RuntimeError('Generated DER signature unexpectedly contains EOCD magic bytes')

    comment_size = len(sig_der) + 6
    if comment_size > 0xffff:
        raise RuntimeError(f'Signature comment too large: {comment_size}')
    comment = sig_der + struct.pack('<HHH', comment_size, 0xffff, comment_size)
    return signed_data + struct.pack('<H', comment_size) + comment


def extract_rsa_sig_from_asn1_cms(sig_der: bytes) -> bytes:
    """Parse DER CMS ContentInfo -> SignedData -> SignerInfo encryptedDigest (matches verifier.cpp)."""
    def read_tlv(buf: bytes, pos: int):
        tag = buf[pos]
        pos += 1
        first = buf[pos]
        pos += 1
        if first < 0x80:
            length = first
        else:
            n = first & 0x7f
            length = int.from_bytes(buf[pos:pos + n], 'big')
            pos += n
        return tag, buf[pos:pos + length], pos + length

    def iter_children(seq_body: bytes):
        pos = 0
        out = []
        while pos < len(seq_body):
            tag, val, pos = read_tlv(seq_body, pos)
            out.append((tag, val))
        return out

    _, ci_body, _ = read_tlv(sig_der, 0)
    ci_children = iter_children(ci_body)
    _, sd_wrap = ci_children[1]
    _, sd_body, _ = read_tlv(sd_wrap, 0)
    sd_children = iter_children(sd_body)
    signer_infos_set = sd_children[-1][1]
    signer_info_seq = iter_children(signer_infos_set)[0][1]
    si_children = iter_children(signer_info_seq)
    enc_tag, enc_val = si_children[-1]
    if enc_tag != 0x04:
        raise RuntimeError(f'Expected OCTET STRING encryptedDigest (0x04), got 0x{enc_tag:02x}')
    return enc_val


def verify_ota_zip(zip_path: pathlib.Path, cert: pathlib.Path) -> None:
    data = zip_path.read_bytes()
    length = len(data)
    footer = data[length - 6:length]
    if footer[2] != 0xff or footer[3] != 0xff:
        raise RuntimeError(f'{zip_path.name}: bad EOCD footer magic {footer!r}')
    sig_start = footer[0] + (footer[1] << 8)
    comment_size = footer[4] + (footer[5] << 8)
    if sig_start != comment_size or sig_start <= 6:
        raise RuntimeError(f'{zip_path.name}: bad sig_start={sig_start}, comment_size={comment_size}')
    eocd_size = comment_size + 22
    eocd = data[length - eocd_size:length]
    if eocd[:4] != b'PK\x05\x06':
        raise RuntimeError(f'{zip_path.name}: EOCD offset mismatch')
    for i in range(4, eocd_size - 3):
        if eocd[i:i + 4] == b'PK\x05\x06':
            raise RuntimeError(f'{zip_path.name}: extra EOCD marker in comment')

    signed_len = length - eocd_size + 22 - 2
    signed_data = data[:signed_len]
    sig_der = eocd[eocd_size - sig_start:eocd_size - 6]
    rsa_sig = extract_rsa_sig_from_asn1_cms(sig_der)

    with tempfile.TemporaryDirectory() as td:
        td_path = pathlib.Path(td)
        sd_file = td_path / 'signed.bin'
        der_file = td_path / 'sig.der'
        pub_file = td_path / 'pub.pem'
        dig_file = td_path / 'sha256.bin'
        raw_sig_file = td_path / 'raw.sig'

        sd_file.write_bytes(signed_data)
        der_file.write_bytes(sig_der)
        dig_file.write_bytes(hashlib.sha256(signed_data).digest())
        raw_sig_file.write_bytes(rsa_sig)

        with zipfile.ZipFile(zip_path, 'r') as zf:
            bad = zf.testzip()
            if bad is not None:
                raise RuntimeError(f'{zip_path.name}: corrupt zip entry {bad}')

        subprocess.run(
            [
                'openssl', 'cms', '-verify',
                '-binary',
                '-inform', 'DER',
                '-in', str(der_file),
                '-content', str(sd_file),
                '-noverify',
                '-certfile', str(cert),
                '-out', os.devnull,
            ],
            check=True,
            capture_output=True,
        )

        pub_res = subprocess.run(
            ['openssl', 'x509', '-in', str(cert), '-pubkey', '-noout'],
            check=True,
            capture_output=True,
        )
        pub_file.write_bytes(pub_res.stdout)
        subprocess.run(
            [
                'openssl', 'pkeyutl', '-verify',
                '-pubin', '-inkey', str(pub_file),
                '-pkeyopt', 'digest:sha256',
                '-in', str(dig_file),
                '-sigfile', str(raw_sig_file),
            ],
            check=True,
            capture_output=True,
        )


def verify_recovery_avb(rec_path: pathlib.Path, avbtool: pathlib.Path | None, avb_key: pathlib.Path | None) -> None:
    with rec_path.open('rb') as fh:
        head = fh.read(8)
    if head != b'ANDROID!':
        raise SystemExit(f'{rec_path} is not a valid Android boot/recovery image (magic={head!r})')
    if avbtool is not None and avb_key is not None and avb_key.is_file():
        res = subprocess.run(
            avbtool_cmd(avbtool, ['verify_image', '--image', str(rec_path), '--key', str(avb_key)]),
            check=False,
            text=True,
            capture_output=True,
        )
        if res.returncode != 0:
            raise SystemExit(f'recovery image AVB verification failed:\n{res.stdout}\n{res.stderr}')
        print(f'Verified {rec_path.name} AVB signature against {avb_key.name}')


def verify_vbmeta_bytes(vb_path: pathlib.Path, avbtool: pathlib.Path | None, vbmeta_size: int) -> bytes:
    data = vb_path.read_bytes()
    if data[:4] != b'AVB0':
        raise SystemExit(f'{vb_path} is not a valid vbmeta image (magic={data[:4]!r})')
    if len(data) > vbmeta_size:
        raise SystemExit(f'{vb_path} size ({len(data)} B) exceeds --vbmeta-size ({vbmeta_size} B)')
    padded = data + (b'\x00' * (vbmeta_size - len(data)))
    if avbtool is not None:
        info = subprocess.check_output(
            avbtool_cmd(avbtool, ['info_image', '--image', str(vb_path)]),
            text=True,
        )
        if not any(line.strip() == 'Flags:                    0' or (line.strip().startswith('Flags:') and line.strip().endswith('0')) for line in info.splitlines()):
            raise SystemExit(f'{vb_path} does not have Flags: 0!\n{info}')
    return padded


def main() -> int:
    ap = argparse.ArgumentParser(description='Generate releasekey-signed Lineage Recovery zips.')
    ap.add_argument('--cert', default=str(DEFAULT_CERT), help=f'Signing X.509 cert PEM (default: {DEFAULT_CERT})')
    ap.add_argument('--pk8', default=str(DEFAULT_PK8), help=f'Signing PKCS#8 DER private key (default: {DEFAULT_PK8})')
    ap.add_argument('--avb-key', default=str(DEFAULT_AVB_KEY), help=f'Optional avb.pem to verify --recovery-img (default: {DEFAULT_AVB_KEY})')
    ap.add_argument('--avbtool', default='', help='Explicit path to avbtool / avbtool.py (default: sibling or PATH)')
    ap.add_argument('--android-slot', choices=('a', 'b'), default='a', help='Slot running Android/recovery (default: a)')
    ap.add_argument('--target-slot', choices=('a', 'b'), default='b', help='Target slot for boot-slot zip (default: b)')
    ap.add_argument('--vbmeta-size', type=int, default=DEFAULT_VBMETA_SIZE, help=f'vbmeta partition size in bytes (default: {DEFAULT_VBMETA_SIZE})')
    ap.add_argument('--frp-size', type=int, default=DEFAULT_FRP_SIZE, help=f'frp partition size in bytes (0 to auto-detect, default: {DEFAULT_FRP_SIZE})')
    ap.add_argument('--recovery-img', default='', help='Optional recovery.img to pack into asphalt-flash-recovery-<android-slot>-signed.zip')
    ap.add_argument('--vbmeta-img', '--vbmeta-a-img', dest='vbmeta_img', default='', help='Optional Flags:0 vbmeta.img to pack into asphalt-fix-vbmeta-<android-slot>-signed.zip')
    ap.add_argument('--out', default=str(DEFAULT_OUT), help=f'Output directory (default: {DEFAULT_OUT})')
    args = ap.parse_args()

    cert = pathlib.Path(args.cert).expanduser().resolve()
    pk8 = pathlib.Path(args.pk8).expanduser().resolve()
    out_dir = pathlib.Path(args.out).expanduser().resolve()
    if not cert.is_file() or not pk8.is_file():
        raise SystemExit(f'Missing signing cert/key: {cert}, {pk8}')
    out_dir.mkdir(parents=True, exist_ok=True)

    avbtool = resolve_avbtool(args.avbtool)
    a_slot = args.android_slot
    t_slot = args.target_slot

    boot_zip_name = f'asphalt-boot-slot-{t_slot}-signed.zip'
    oem_zip_name = 'asphalt-enable-oem-unlock-signed.zip'
    rec_zip_name = f'asphalt-flash-recovery-{a_slot}-signed.zip'
    vb_zip_name = f'asphalt-fix-vbmeta-{a_slot}-signed.zip'

    targets: list[tuple[str, str, list[tuple[str, pathlib.Path]] | None]] = [
        (boot_zip_name, boot_slot_sh(t_slot, a_slot, args.vbmeta_size), None),
        (oem_zip_name, enable_oem_unlock_sh(a_slot, args.vbmeta_size, args.frp_size), None),
    ]

    if args.recovery_img:
        rec_path = pathlib.Path(args.recovery_img).expanduser().resolve()
        if not rec_path.is_file():
            raise SystemExit(f'Missing --recovery-img: {rec_path}')
        avb_key = pathlib.Path(args.avb_key).expanduser().resolve() if args.avb_key else None
        verify_recovery_avb(rec_path, avbtool, avb_key)
        targets.append((
            rec_zip_name,
            flash_recovery_sh(a_slot, rec_path.stat().st_size, args.vbmeta_size),
            [('payload/recovery.img', rec_path)],
        ))

    tmp_vb_payload = None
    if args.vbmeta_img:
        vb_path = pathlib.Path(args.vbmeta_img).expanduser().resolve()
        if not vb_path.is_file():
            raise SystemExit(f'Missing --vbmeta-img: {vb_path}')
        padded_vb = verify_vbmeta_bytes(vb_path, avbtool, args.vbmeta_size)
        tmp_vb_payload = out_dir / f'.vbmeta_{a_slot}_padded.tmp'
        tmp_vb_payload.write_bytes(padded_vb)
        targets.append((
            vb_zip_name,
            fix_vbmeta_sh(a_slot, padded_vb, args.vbmeta_size),
            [(f'payload/vbmeta_{a_slot}.img', tmp_vb_payload)],
        ))

    sums = []
    try:
        for name, script, extra_files in targets:
            subprocess.run(['sh', '-n'], input=script, text=True, check=True)
            raw = build_unsigned_zip(script, extra_files=extra_files)
            signed = sign_ota_zip(raw, cert, pk8)
            out_path = out_dir / name
            out_path.write_bytes(signed)
            verify_ota_zip(out_path, cert)
            sha = hashlib.sha256(signed).hexdigest()
            sums.append(f'{sha}  {name}')
            print(f'Verified & wrote {out_path} ({len(signed)} B, sha256={sha[:16]}...)')
    finally:
        if tmp_vb_payload is not None and tmp_vb_payload.exists():
            tmp_vb_payload.unlink()

    (out_dir / 'SHA256SUMS').write_text('\n'.join(sums) + '\n', encoding='utf-8')

    readme = f"""# Lineage Recovery Signed Escape Zips (releasekey)

Use any zip from Lineage Recovery -> Apply update -> Choose from sdcard1 (microSD) or USB OTG:

1. {boot_zip_name}
   - Runs `bootctl set-active-boot-slot {'0' if t_slot == 'a' else '1'}` to switch active slot to slot {t_slot}
     even while the bootloader is locked, without touching FRP or wiping anything.
   - If removable storage is writable, also backs up `vbmeta_{a_slot}_live.img`.

2. {oem_zip_name}
   - Sets the last byte of `/dev/block/bootdevice/by-name/frp` to `0x01` (`fastboot flashing unlock`
     allowed), so you can unlock from fastboot without EDL if supported by ABL.
   - If removable storage is writable, saves `frp_backup.img` and `vbmeta_{a_slot}_live.img` first.
"""
    if args.recovery_img:
        readme += f"""
3. {rec_zip_name}
   - Verifies `unzip -p` stream length, dumps live `vbmeta_{a_slot}` (`vbmeta_{a_slot}_live.img`) to writable
     storage if available, and flashes the embedded AVB-signed recovery image onto `/dev/block/bootdevice/by-name/recovery_{a_slot}`.
"""
    if args.vbmeta_img:
        readme += f"""
4. {vb_zip_name}
   - Verifies size ({args.vbmeta_size} B), AVB0 magic, and SHA-256, then flashes Flags:0 `vbmeta_{a_slot}` onto
     `/dev/block/bootdevice/by-name/vbmeta_{a_slot}` and verifies via readback `cmp`.
"""
    (out_dir / 'README.txt').write_text(readme, encoding='utf-8')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
