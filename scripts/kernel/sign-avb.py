#!/usr/bin/env python3
"""Sign Linux boot images for AVB custom-key verified boot.

Prepares a self-contained output directory containing:
  - avb_pkmd.bin        Public key blob for `fastboot flash avb_custom_key`
  - boot.img            Linux boot image with signed AVB hash footer
  - vendor_boot.img     Linux vendor_boot image with signed AVB hash footer
  - dtbo.img            Retained DTBO (copied cleanly, or re-signed with --re-sign-dtbo)
  - vbmeta_<slot>.img   Signed vbmeta for target slot (Flags: 0, boot/vendor_boot/dtbo)
  - SHA256SUMS          Checksums for all generated artifacts
  - FLASHING-AVB.txt    Pre-lock verification checklist and fastboot commands

sde partition is based on 256gb model, ROW, "ALWAYS FUCKING CHECK THE PARTITION BEFORE CONTINUE,
IF YOU OWNING PRC OR NEC"

I AM WARNING YOU ONE LAST FUCKING TIME, DO NOT, DO THIS, IF YOU DON'T KNOW WHAT ARE YOU DOING, 
YOU WILL BRICK YOUR DEVICE, AND I WILL NOT BE RESPONSIBLE FOR THAT, IF YOU POINT FINGER AT ME,
I'LL LAUGH AT YOU.
"""

import argparse
import hashlib
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys

DEFAULT_KEY = pathlib.Path('avb.pem')  # provide your own avb.pem
DEFAULT_BOOT_SIZE = 100663296          # 96 MiB (sde13 / sde41 on ROW)
DEFAULT_VENDOR_BOOT_SIZE = 100663296   # 96 MiB (sde24 / sde52 on ROW)
DEFAULT_DTBO_SIZE = 25165824           # 24 MiB (sde17 / sde45 on ROW)


def resolve_avbtool(explicit: str) -> pathlib.Path:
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
    raise SystemExit(
        'Could not locate avbtool or avbtool.py (place avbtool.py beside sign-avb.py or pass --avbtool PATH)'
    )


def avbtool_cmd(avbtool: pathlib.Path, args: list[str]) -> list[str]:
    if avbtool.suffix == '.py':
        return [sys.executable, str(avbtool)] + args
    return [str(avbtool)] + args


def run_avbtool(avbtool: pathlib.Path, args: list[str], capture: bool = False) -> subprocess.CompletedProcess:
    res = subprocess.run(avbtool_cmd(avbtool, args), check=False, text=True, capture_output=capture)
    if res.returncode != 0:
        detail = ((res.stdout or '') + (res.stderr or '')).strip()
        raise RuntimeError(f'avbtool {" ".join(args[:2])} failed (rc={res.returncode}): {detail}')
    return res


def has_avb_footer(path: pathlib.Path) -> bool:
    size = path.stat().st_size
    if size < 64:
        return False
    with path.open('rb') as fh:
        fh.seek(-64, os.SEEK_END)
        return fh.read(4) == b'AVBf'


def verify_footer_ok(avbtool: pathlib.Path, path: pathlib.Path) -> bool:
    res = subprocess.run(
        avbtool_cmd(avbtool, ['verify_image', '--image', str(path)]),
        check=False,
        text=True,
        capture_output=True,
    )
    return res.returncode == 0


def sha256_file(path: pathlib.Path) -> str:
    h = hashlib.sha256()
    with path.open('rb') as fh:
        while chunk := fh.read(1024 * 1024):
            h.update(chunk)
    return h.hexdigest()


def deterministic_salt(part_name: str, payload_path: pathlib.Path) -> str:
    h = hashlib.sha256(f'asphalt-avb:{part_name}:'.encode('utf-8'))
    with payload_path.open('rb') as fh:
        while chunk := fh.read(1024 * 1024):
            h.update(chunk)
    return h.hexdigest()


def verify_magic(path: pathlib.Path, expected: bytes, label: str) -> None:
    with path.open('rb') as fh:
        head = fh.read(len(expected))
    if head != expected:
        raise RuntimeError(f'{label} ({path}) magic mismatch: expected {expected!r}, got {head!r}')


def read_manifest_partition_size(flash_dir: pathlib.Path) -> int | None:
    manifest = flash_dir / 'manifest.json'
    if not manifest.is_file():
        return None
    try:
        data = json.loads(manifest.read_text(encoding='utf-8'))
    except (OSError, ValueError):
        return None
    val = data.get('partition_size')
    return int(val) if isinstance(val, int) and val > 0 else None


def parse_avb_info(info_text: str) -> dict[str, object]:
    parsed: dict[str, object] = {}
    if m := re.search(r'^Image size:\s*(\d+)\s+bytes', info_text, re.MULTILINE):
        parsed['image_size'] = int(m.group(1))
    if m := re.search(r'^Public key \(sha1\):\s*([0-9a-fA-F]+)', info_text, re.MULTILINE):
        parsed['pubkey_sha1'] = m.group(1).lower()
    if m := re.search(r'^Algorithm:\s*(\S+)', info_text, re.MULTILINE):
        parsed['algorithm'] = m.group(1)
    if m := re.search(r'^Rollback Index:\s*(\d+)', info_text, re.MULTILINE):
        parsed['rollback_index'] = int(m.group(1))
    return parsed


def infer_dtbo_size(avbtool: pathlib.Path, src_dtbo: pathlib.Path) -> int:
    if has_avb_footer(src_dtbo):
        info = run_avbtool(avbtool, ['info_image', '--image', str(src_dtbo)], capture=True).stdout
        meta = parse_avb_info(info)
        img_sz = meta.get('image_size')
        if isinstance(img_sz, int) and img_sz > 0:
            return img_sz
    file_sz = src_dtbo.stat().st_size
    if file_sz > 0 and file_sz % (1024 * 1024) == 0:
        return file_sz
    return DEFAULT_DTBO_SIZE


def sign_partition_image(
    avbtool: pathlib.Path,
    src: pathlib.Path,
    dst: pathlib.Path,
    part_name: str,
    part_size: int,
    key: pathlib.Path,
    algorithm: str,
    rollback_index: int,
    random_salt: bool = False,
) -> None:
    shutil.copy2(src, dst)
    if has_avb_footer(dst):
        run_avbtool(avbtool, ['erase_footer', '--image', str(dst)])
    cmd = [
        'add_hash_footer',
        '--image', str(dst),
        '--partition_name', part_name,
        '--partition_size', str(part_size),
        '--hash_algorithm', 'sha256',
        '--key', str(key),
        '--algorithm', algorithm,
        '--rollback_index', str(rollback_index),
    ]
    if not random_salt:
        cmd.extend(['--salt', deterministic_salt(part_name, dst)])
    run_avbtool(avbtool, cmd)


def main() -> int:
    ap = argparse.ArgumentParser(description='Offline AVB signer for asphalt Linux slot.')
    ap.add_argument('--flash-dir', required=True, help='Input flash dir with boot.img, vendor_boot.img, and optional dtbo')
    ap.add_argument('--slot', choices=('a', 'b'), default='b', help='Target A/B slot for Linux vbmeta/commands (default: b)')
    ap.add_argument('--key', default=str(DEFAULT_KEY), help=f'Signing RSA PEM key (default: {DEFAULT_KEY})')
    ap.add_argument('--out', default='', help='Output directory (default: <flash-dir>-avb-signed)')
    ap.add_argument('--avbtool', default='', help='Explicit path to avbtool / avbtool.py (default: sibling or PATH)')
    ap.add_argument('--dtbo', default='', help='Explicit dtbo image path (default: dtbo-retained.img or dtbo.img in --flash-dir)')
    ap.add_argument('--android-vbmeta', default='', help='Optional Android vbmeta_<other_slot>.img to verify key match and rollback index')
    ap.add_argument('--algorithm', default='SHA256_RSA4096', help='AVB signing algorithm (default: SHA256_RSA4096)')
    ap.add_argument('--rollback-index', type=int, default=None, help='AVB rollback index (default: match --android-vbmeta or 0)')
    ap.add_argument('--boot-size', type=int, default=None, help='boot partition size in bytes (default: manifest.json or 96 MiB)')
    ap.add_argument('--vendor-boot-size', type=int, default=None, help='vendor_boot partition size in bytes (default: manifest.json or 96 MiB)')
    ap.add_argument('--dtbo-size', type=int, default=None, help='dtbo partition size in bytes (default: dtbo footer/MiB size or 24 MiB)')
    ap.add_argument('--re-sign-dtbo', action='store_true', help='Rebuild AVB hash footer on dtbo.img instead of retaining existing valid footer')
    ap.add_argument('--random-salt', action='store_true', help='Use random AVB salts instead of deterministic payload-derived salts')
    args = ap.parse_args()

    avbtool = resolve_avbtool(args.avbtool)
    flash_dir = pathlib.Path(args.flash_dir).expanduser().resolve()
    key = pathlib.Path(args.key).expanduser().resolve()
    if not flash_dir.is_dir():
        raise SystemExit(f'Input --flash-dir does not exist: {flash_dir}')
    if not key.is_file():
        raise SystemExit(f'Missing --key PEM file: {key}')

    src_boot = flash_dir / 'boot.img'
    src_vendor = flash_dir / 'vendor_boot.img'
    for req in (src_boot, src_vendor):
        if not req.is_file():
            raise SystemExit(f'Missing required image: {req}')

    if args.dtbo:
        src_dtbo = pathlib.Path(args.dtbo).expanduser().resolve()
        if not src_dtbo.is_file():
            raise SystemExit(f'Specified --dtbo does not exist: {src_dtbo}')
    elif (flash_dir / 'dtbo-retained.img').is_file():
        src_dtbo = flash_dir / 'dtbo-retained.img'
    elif (flash_dir / 'dtbo.img').is_file():
        src_dtbo = flash_dir / 'dtbo.img'
    else:
        src_dtbo = None

    verify_magic(src_boot, b'ANDROID!', 'boot.img')
    verify_magic(src_vendor, b'VNDRBOOT', 'vendor_boot.img')

    manifest_part_size = read_manifest_partition_size(flash_dir)
    boot_size = args.boot_size if args.boot_size is not None else (manifest_part_size or DEFAULT_BOOT_SIZE)
    vendor_boot_size = args.vendor_boot_size if args.vendor_boot_size is not None else (manifest_part_size or DEFAULT_VENDOR_BOOT_SIZE)
    dtbo_size = args.dtbo_size if args.dtbo_size is not None else (infer_dtbo_size(avbtool, src_dtbo) if src_dtbo else DEFAULT_DTBO_SIZE)

    slot = args.slot
    other_slot = 'a' if slot == 'b' else 'b'

    out_dir = pathlib.Path(args.out).expanduser().resolve() if args.out else flash_dir.parent / f'{flash_dir.name}-avb-signed'
    if out_dir == flash_dir:
        raise SystemExit('Refusing to overwrite input --flash-dir in place; choose a separate --out directory')
    out_dir.mkdir(parents=True, exist_ok=True)

    pkmd_path = out_dir / 'avb_pkmd.bin'
    boot_out = out_dir / 'boot.img'
    vendor_out = out_dir / 'vendor_boot.img'
    dtbo_out = out_dir / 'dtbo.img'
    vbmeta_name = f'vbmeta_{slot}.img'
    vbmeta_out = out_dir / vbmeta_name

    print(f'[1/5] Extracting avb_pkmd.bin from {key.name}')
    run_avbtool(avbtool, ['extract_public_key', '--key', str(key), '--output', str(pkmd_path)])
    pkmd_bytes = pkmd_path.read_bytes()
    pkmd_sha256 = hashlib.sha256(pkmd_bytes).hexdigest()
    pkmd_sha1 = hashlib.sha1(pkmd_bytes).hexdigest()

    rollback_index = 0 if args.rollback_index is None else args.rollback_index
    if args.android_vbmeta:
        avb_ref = pathlib.Path(args.android_vbmeta).expanduser().resolve()
        if not avb_ref.is_file():
            raise SystemExit(f'Missing --android-vbmeta file: {avb_ref}')
        ref_info = run_avbtool(avbtool, ['info_image', '--image', str(avb_ref)], capture=True).stdout
        ref_meta = parse_avb_info(ref_info)
        ref_sha1 = ref_meta.get('pubkey_sha1')
        if ref_sha1 and ref_sha1 != pkmd_sha1:
            raise SystemExit(
                f'Key mismatch vs {avb_ref.name}: Android vbmeta pubkey sha1 is {ref_sha1}, '
                f'but {key.name} sha1 is {pkmd_sha1}. Refusing to sign with mismatched key.'
            )
        ref_alg = ref_meta.get('algorithm')
        if ref_alg and ref_alg != args.algorithm:
            raise SystemExit(
                f'Algorithm mismatch vs {avb_ref.name}: Android vbmeta uses {ref_alg}, '
                f'but --algorithm is {args.algorithm}.'
            )
        ref_rb = ref_meta.get('rollback_index')
        if isinstance(ref_rb, int):
            if args.rollback_index is None:
                rollback_index = ref_rb
                print(f'      Matched Android vbmeta: pubkey sha1={pkmd_sha1}, adopted rollback_index={rollback_index}')
            elif rollback_index < ref_rb:
                raise SystemExit(
                    f'Rollback index {rollback_index} is lower than {avb_ref.name} rollback index {ref_rb}. '
                    f'Use --rollback-index >= {ref_rb}.'
                )
            else:
                print(f'      Matched Android vbmeta: pubkey sha1={pkmd_sha1}, rollback_index={rollback_index} (>= {ref_rb})')

    print(f'[2/5] Adding AVB hash footers to boot.img ({boot_size} B) and vendor_boot.img ({vendor_boot_size} B)')
    sign_partition_image(
        avbtool, src_boot, boot_out, 'boot', boot_size, key, args.algorithm, rollback_index, random_salt=args.random_salt
    )
    sign_partition_image(
        avbtool, src_vendor, vendor_out, 'vendor_boot', vendor_boot_size, key, args.algorithm, rollback_index, random_salt=args.random_salt
    )

    include_imgs = [boot_out, vendor_out]
    dtbo_resigned = False
    if src_dtbo is not None:
        dtbo_has_footer = has_avb_footer(src_dtbo)
        dtbo_footer_valid = dtbo_has_footer and verify_footer_ok(avbtool, src_dtbo)
        if args.re_sign_dtbo or not dtbo_footer_valid:
            reason = (
                '--re-sign-dtbo' if args.re_sign_dtbo
                else ('no AVB footer' if not dtbo_has_footer else 'stale AVB footer mismatch (zeroed DTBO magic)')
            )
            print(f'[3/5] Re-signing dtbo.img ({dtbo_size} B) with AVB hash footer ({reason})')
            sign_partition_image(
                avbtool, src_dtbo, dtbo_out, 'dtbo', dtbo_size, key, args.algorithm, rollback_index, random_salt=args.random_salt
            )
            dtbo_resigned = True
        else:
            print('[3/5] Retaining valid dtbo AVB hash footer -> dtbo.img')
            shutil.copy2(src_dtbo, dtbo_out)
        include_imgs.append(dtbo_out)
    else:
        print('[3/5] No dtbo image present; omitting dtbo descriptor from vbmeta')

    print(f'[4/5] Building signed {vbmeta_name} (slot={slot}, rollback_index={rollback_index}, Flags: 0)')
    vbmeta_cmd = [
        'make_vbmeta_image',
        '--output', str(vbmeta_out),
        '--key', str(key),
        '--algorithm', args.algorithm,
        '--rollback_index', str(rollback_index),
        '--flags', '0',
    ]
    for img in include_imgs:
        vbmeta_cmd.extend(['--include_descriptors_from_image', str(img)])
    run_avbtool(avbtool, vbmeta_cmd)

    print('[5/5] Verifying signatures & descriptor digests offline')
    run_avbtool(avbtool, ['verify_image', '--image', str(boot_out), '--key', str(key)])
    run_avbtool(avbtool, ['verify_image', '--image', str(vendor_out), '--key', str(key)])
    if dtbo_resigned:
        run_avbtool(avbtool, ['verify_image', '--image', str(dtbo_out), '--key', str(key)])
    run_avbtool(avbtool, ['verify_image', '--image', str(vbmeta_out), '--key', str(key)])

    verify_magic(boot_out, b'ANDROID!', 'signed boot.img')
    verify_magic(vendor_out, b'VNDRBOOT', 'signed vendor_boot.img')

    vb_info = run_avbtool(avbtool, ['info_image', '--image', str(vbmeta_out)], capture=True).stdout

    artifacts = [pkmd_path, boot_out, vendor_out, vbmeta_out]
    if dtbo_out.is_file():
        artifacts.append(dtbo_out)
    sums_lines = [f'{sha256_file(p)}  {p.name}' for p in artifacts]
    (out_dir / 'SHA256SUMS').write_text('\n'.join(sums_lines) + '\n', encoding='utf-8')

    # generated FLASHING-AVB.txt for guideline, don't worry, it's producible
    # I'm not gonna fix this whole LLM Assisted comments
    checklist = f"""# AVB Custom-Key Prep (asphalt, slot {slot})
# Signing key      : {key.name} ({args.algorithm}, rollback_index={rollback_index})
# avb_pkmd.bin sha1: {pkmd_sha1}
# avb_pkmd.bin sha256: {pkmd_sha256}
# Partition sizes  : boot={boot_size}, vendor_boot={vendor_boot_size}, dtbo={dtbo_size}

## 1. MANDATORY checks on device BEFORE flashing/locking
# ALWAYS check your exact device partition sizes & labels first (especially on PRC / NEC / different storage SKUs):
#   sudo sh -c 'for p in boot_{slot} vendor_boot_{slot} dtbo_{slot} vbmeta_{slot}; do echo "$p: $(blockdev --getsize64 /dev/disk/by-partlabel/$p) bytes"; done'
# If any size differs from ({boot_size} / {vendor_boot_size} / {dtbo_size}), re-run sign-avb.py with --boot-size / --vendor-boot-size / --dtbo-size!

1) Inspect Android vbmeta_{other_slot} to confirm its Public key sha1 & Rollback Index match:
   sudo python3 avbtool.py info_image --image /dev/disk/by-partlabel/vbmeta_{other_slot}
   python3 avbtool.py info_image --image {vbmeta_name}
   -> Must match Public key (sha1) = {pkmd_sha1}.
   -> If vbmeta_{other_slot} has Rollback Index > {rollback_index}, re-run sign-avb.py with --rollback-index <N> (or pass --android-vbmeta).

2) In Android (slot {other_slot}):
   - Back up /dev/disk/by-partlabel/userdata (and metadata): `fastboot flashing lock` WIPES userdata + metadata!
   - Settings -> Developer options -> ensure "OEM unlocking" is ON in case you ever need to unlock again.

## 2. Flash signed images from this directory WHILE STILL UNLOCKED (from fastboot)
cd <this-signed-directory>
sha256sum -c SHA256SUMS
fastboot flash avb_custom_key avb_pkmd.bin
fastboot flash boot_{slot} boot.img
fastboot flash vendor_boot_{slot} vendor_boot.img
"""
    if dtbo_out.is_file():
        if dtbo_resigned:
            checklist += (
                f"# dtbo_{slot} MUST be flashed: input dtbo had an invalid/missing AVB footer (e.g. zeroed DTBO magic\n"
                f"# with stale stock footer); dtbo.img preserves payload bytes and adds a valid {key.name} hash footer.\n"
                f"fastboot flash dtbo_{slot} dtbo.img\n"
            )
        else:
            checklist += f"# Only needed if dtbo_{slot} on device differs:\n# fastboot flash dtbo_{slot} dtbo.img\n"
    checklist += f"""fastboot flash vbmeta_{slot} {vbmeta_name}

## 3. test BOTH slots unlocked before locking
fastboot set_active {slot} && fastboot reboot   # verify Linux boots cleanly
# Then switch to slot {other_slot} (e.g. `sudo asphalt-slot reboot {other_slot}`) # verify Android boots cleanly

## 4. Only after BOTH slots boot cleanly: lock bootloader (USERDATA will goes to shadow realm, backup first if needed)
# fastboot flashing lock

---
{vbmeta_name} info_image:
{vb_info}"""
    (out_dir / 'FLASHING-AVB.txt').write_text(checklist, encoding='utf-8')

    print(f'\nPrepared offline AVB bundle in: {out_dir}')
    print(f'avb_pkmd.bin sha1  : {pkmd_sha1}')
    print(f'avb_pkmd.bin sha256: {pkmd_sha256}')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
