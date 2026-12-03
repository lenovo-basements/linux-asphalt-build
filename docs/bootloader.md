## Relock bootloader

I highly, highly **not recommend** you to do this or follow this section, however if you think it's good idea to relock bootloader (which giving you zero benefit), then i won't stop you.

this tablet uses [AVBv2](https://android.googlesource.com/platform/external/avb/+/master/README.md) with avb-custom-keys support

**Requirements**

- ability to read and think carefully
- Actual knowledge of AOSP build systems
- Understand how AVBv2 works
- Know How to sign images with your own private key

**Warning**

- ZUI is **NOT** support for relock bootloader, don't even dare trying it
- **BACKUP** sn.img, persist.img and oemowninfo.img first (these 3 images are very important, one is serial number information (if it gone, you're fucked) persist contain sensors calibration and others data, third is device info, but better backup at first place). if thing went wrong, i'll take 0 responsible.
- once you do this, you **must** sign images everytime you update kernel, are you sure you want to do this?
- LineageOS is recommend target to relock bootloader, however, just pick whatever AOSP you like (PixelOS, EvolutionX or whatever.)
- if you're using [armada os](https://github.com/armada-os/armada), or any distro that require to modified ABL **DO NOT** relock the bootloader
- Relock bootloader will make your data disappear like a magic, backup first
- if you're using ROW and any firmware that newer than 17.0.339, extra careful is required (AvbRSAPublicKey embedded in ABL, [Source](https://miner7222.github.io/ltbox/en/index.html#supported-devices)), PRC? congratulations. you can relock pretty much almost all firmware versions

### Procedure (Android side)
- **I'm gonna warn you one last time, DO NOT do this unless you're sure and know what you're upto**
- **this guide won't hand holding, i'm assume you know what is avb_custom_key, knowing how to build custom rom, etc.**
- **this guide cover for dualboot (android and linux) first, linux only have a bit different step**
- **sn.img is require if you plan to unlock it again, back it up first**
- **this whole shitshow is tested on 17.0.373**

1. have private key setup first, since i mainly use lineageos, [use this lineage-priv](https://github.com/ItsVixano/android_vendor_lineage-priv_keys), always verify by changing from

```
-include vendor/lineage-priv/keys/keys.mk
```

to

```
include vendor/lineage-priv/keys/keys.mk
```

on https://github.com/LineageOS/android_vendor_lineage/blob/lineage-24.0/config/common.mk#L305 to ensure build inherit correct private key and signing

2. on BoardConfig.mk or BoardConfigCommon.mk, setup AVB that look like this

```
# Verified Boot
BOARD_AVB_ENABLE := true

BOARD_AVB_KEY_PATH := vendor/lineage-priv/keys/avb.pem
BOARD_AVB_ALGORITHM := SHA256_RSA4096
BOARD_AVB_ROLLBACK_INDEX := $(PLATFORM_SECURITY_PATCH_TIMESTAMP)

BOARD_AVB_RECOVERY_KEY_PATH := vendor/lineage-priv/keys/avb.pem
BOARD_AVB_RECOVERY_ALGORITHM := SHA256_RSA4096
BOARD_AVB_RECOVERY_ROLLBACK_INDEX := $(PLATFORM_SECURITY_PATCH_TIMESTAMP)
BOARD_AVB_RECOVERY_ROLLBACK_INDEX_LOCATION := 1

BOARD_AVB_VBMETA_SYSTEM := system system_ext product
BOARD_AVB_VBMETA_SYSTEM_KEY_PATH := vendor/lineage-priv/keys/avb.pem
BOARD_AVB_VBMETA_SYSTEM_ALGORITHM := SHA256_RSA4096
BOARD_AVB_VBMETA_SYSTEM_ROLLBACK_INDEX := $(PLATFORM_SECURITY_PATCH_TIMESTAMP)
BOARD_AVB_VBMETA_SYSTEM_ROLLBACK_INDEX_LOCATION := 2

BOARD_MOVE_GSI_AVB_KEYS_TO_VENDOR_BOOT := true
```

Note: `BOARD_AVB_MAKE_VBMETA_IMAGE_ARGS` must be disabled or equal to flag `0`, otherwise `FirstStageMountVBootV2` will trigger and "will" refuse booting into system. Also make sure `ro.oem_unlock_supported=1` is set (e.g. in `vendor.prop`), otherwise Developer Options won't show the OEM unlocking toggle after locking.

3. build it (use `mka updatepackage`) so it won't override opposite slot

4. once it built, flash it with fastboot (asphalt have broken fastbootd rebooting so you have to manually reach by `advanced > enter fastboot`) to continue, wait for it to finished and confirm booting into android

5. once it boot, extract `avb_pkmd.bin` from `avb.pem` (or let `sign-avb.py` extract it automatically), and keep it, android side is done

### Procedure (Linux side)

1. verify target slot partition first with following command

```
sudo sh -c 'for p in boot_<slot> vendor_boot_<slot> dtbo_<slot> vbmeta_<slot>; do
  echo "$p: $(blockdev --getsize64 /dev/disk/by-partlabel/$p) bytes"
done'
```

2. if dualbooting android on opposite slot (eg: a), dump its vbmeta with following command

```
sudo dd if=/dev/disk/by-partlabel/vbmeta_a of=vbmeta_android.img bs=65536 count=1
```

3. sign the linux images

```
python3 scripts/kernel/sign-avb.py \
  --flash-dir /path/to/build/flash \
  --slot b \
  --key /path/to/avb.pem \
  --android-vbmeta /path/to/vbmeta_android.img
```

Note: pass `--boot-size`, `--vendor-boot-size`, and/or `--dtbo-size` if step 1 showed different sizes than ROW (`100663296` / `100663296` / `25165824`). If running Linux-only without Android, omit `--android-vbmeta` and pass `--rollback-index <N>` if needed.

4. flash the images with following commands

```
cd /path/to/build/flash-avb-signed
sha256sum -c SHA256SUMS

fastboot flash avb_custom_key avb_pkmd.bin
fastboot flash boot_b boot.img
fastboot flash vendor_boot_b vendor_boot.img
fastboot flash dtbo_b dtbo.img
fastboot flash vbmeta_b vbmeta_b.img
```

Note: "ALWAYS" test booting on both slots and confirm that it matches before relocking bootloader

5. run `fastboot flashing lock`, if it's successfully relock, it should show `ID:` matching `sha256sum` from `avb_pkmd.bin`

### How to switch slots while bootloader is locked

- on linux, do `sudo asphalt-slot reboot a`
- on android, do `bootctl set-active-boot-slot 1 && reboot` or `service call android.hardware.boot.IBootControl/default 9 i32 1 && reboot` (requires root, so always have `userdebug` adb root, or magisk/ksu with `boot` AVB-signed using the same `avb.pem` so `Flags: 0` AVB isn't tripped)

### How to update linux kernel without unlocking

1. Re-run `sign-avb.py` on the new kernel's `flash/` dir with the same `--key` and `--rollback-index` (`>=` current)
2. verify `SHA256SUMS`, and flash directly from Linux:

```
sudo dd if=boot.img        of=/dev/disk/by-partlabel/boot_b        bs=1M conv=fsync
sudo dd if=vendor_boot.img of=/dev/disk/by-partlabel/vendor_boot_b bs=1M conv=fsync
sudo dd if=vbmeta_b.img    of=/dev/disk/by-partlabel/vbmeta_b      bs=64K conv=fsync

# Only needed if dtbo changed:
sudo dd if=dtbo.img      of=/dev/disk/by-partlabel/dtbo_b        bs=1M conv=fsync
```

Note: if you messed it up and still allow to reboot to recovery, use `make-recovery-zips.py` (signed with `releasekey.x509.pem` + `releasekey.pk8`, flashed via microSD/OTG in AOSP Recovery) as recovery method,
Otherwise, QFIL or Software Fix.
