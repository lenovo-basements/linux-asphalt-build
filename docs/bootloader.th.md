## อยาก relock bootloader หรอ?

อยากจะบอกว่า **อย่าหาทำ** นอกจากว่าถ้าคิดแล้วว่าอยากล็อค ด้วยเหตุผลอะไร 108 ก็แล้วแต่ แต่ถ้าคิดจะล็อค คุณมาถูกทางแล้ว ไกด์นี้จะบอกวิธีว่าจะล็อคยังไงไม่ให้เสียเวลาโหลดไฟล์ EDL

แท็บเล็ตนี้ใช้ [AVBv2](https://android.googlesource.com/platform/external/avb/+/master/README.md) คู่กับ avb-custom-keys

**ต้องการอะไรบ้าง**

- ความสามารถในการอ่านเกิน 7 บรรทัด
- ต้องรู้ว่า build AOSP ยังไง
- เข้าใจว่า AVBv2 มันทำงานยังไง
- ต้องรู้ว่าจะ sign images ด้วย private key ตัวเองยังไง

**เตือนตั้งที่ 1**

- ZUI ไม่รองรับทุกกรณี ถ้าล็อค รับผิดชอบตัวเอง
- **แบ็คอัพ** sn.img, persist.img and oemowninfo.img ก่อน (สามอันนี้สำคัญมาก อันนึงเป็น serial number ใช้คู่กับ zui + restore tool, อันนึงเป็น calibration แทบจะทุกอย่าง อีกอัน ไม่รู้แบ็คอัพไว้ทำไม แต่มันบอกรายละเอียดเครื่อง) ถ้ามันพัง หรือหาย ถือว่าเตือนแล้ว
- lock เมื่อไหร่, sign image ทุกรอบที่อัพเดต เพราะงั้นถามใจตัวเองว่าอยากจะทำหรือเปล่า
- แนะนำให้ใช้ LineageOS แต่ อยากใช้อะไรก็ใช้ Evox, pixelos หรือเชี่ยไรก็ได้ ขอแค่เป็น AOSP พอ 
- ถ้ามีแพลนจะทำ [armada os](https://github.com/armada-os/armada), หรือ distro เจ้าไหนที่ต้องดัดแปลง abl **ห้ามล็อคเด็ดขาด**
- ล็อค bootloader ถือว่าข้อมูลของท่านจะหายไปเหมือนเวลาที่เขาหมดรัก เพราะงั้นแบ็คอัพก่อน
- (ROW) ถ้าใช้เฟิร์มแวร์ที่ใหม่กว่า 17.0.339 ล็อคได้ แต่ระวังหน่อย (AvbRSAPublicKey ที่ฝังมาใน ABL มันเสี่ยงเกินที่จะล็อค bootloader), [Source](https://miner7222.github.io/ltbox/en/index.html#supported-devices)), PRC? ยินดีด้วย แต่ยากกว่านิดนึง

### ขั้นตอน (ฝั่ง Android)
- **เตือนครั้งสุดท้าย คิดให้ดีก่อนจะ relock เพราะมันวุ่นวาย**
- **ไกด์นี้ไม่สอนอะไรทั้งนั้น เพราะถือว่ารู้เรื่องเกี่ยวกับ android ระดับหนึ่ง**
- **ไกด์นี้ cover ทั้ง linux only, android/linux**
- **sn.img จำเป็น ถ้าจะ unlock อีก เพราะงั้นแบ็คอัพก่อน**
- **เทสบน 17.0.373 เรียบร้อย มันล็อคได้ แต่ทางที่ดี อย่าเลย**

1. ตั้ง private key ก่อน, ถ้า build lineageos, [ใช้ lineage-priv](https://github.com/ItsVixano/android_vendor_lineage-priv_keys), แล้วเช็คว่าตั้งค่าถูกมั้ยโดยการแก้

```
-include vendor/lineage-priv/keys/keys.mk
```

ให้เป็น

```
include vendor/lineage-priv/keys/keys.mk
```

บน https://github.com/LineageOS/android_vendor_lineage/blob/lineage-24.0/config/common.mk#L305 เพราะต้องเช็คให้ชัวร์จริงๆว่า build จะใช้ private key ที่ตั้งไว้

2. แล้วตั้งค่า BoardConfig.mk หรือ BoardConfigCommon.mk, ให้ตั้ง AVB ตามนี้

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

ปล: `BOARD_AVB_MAKE_VBMETA_IMAGE_ARGS` ต้องปิด หรือไม่ก็ให้ใช้ --flag `0`, ไม่งั้น `FirstStageMountVBootV2` จะลั่นแล้วจะบู๊ตเข้าระบบไม่ได้ ติดแหง็กอยู่ที่ bootloader เหมือนพล็อตหนังในเว็บส้มดำ. แล้วก็เช็คด้วยว่า `ro.oem_unlock_supported=1` ตั้งแล้ว (ตัวอย่างก็ใน `vendor.prop`), ไม่งั้น Developer Options จะหายไปแล้วความฉิบหายจะเยือนมา ถ้าคิดจะ unlock อีก.

3. รันบิลด์ (ใช้ `mka updatepackage`) จะได้ไม่ทัน slot ตรงข้าม

4. บิลด์เสร็จแล้ว, flash ผ่าน fastboot (asphalt fastbootd แม่งพัง เพราะงั้นรอให้มันบู๊ตขึ้น recovery ก่อน แล้วค่อยไปที่ `advanced > enter fastboot`) แล้วก็รอ รอจนบู๊ตเข้า android

5. ถ้าบู๊ตแล้ว, แกะ `avb_pkmd.bin` ออกมาจาก `avb.pem` (ไม่งั้นก็ใช้ `sign-avb.py` แทนเพราะมันจะจัดการให้), แล้วเก็บไว้ไหนสักที่ เพราะมันต้องใช้

### ขั้นตอน (ฝั่ง Linux)

1. เช็คเป้า partition ก่อนด้วยคำสั่งนี้

```
sudo sh -c 'for p in boot_<slot> vendor_boot_<slot> dtbo_<slot> vbmeta_<slot>; do
  echo "$p: $(blockdev --getsize64 /dev/disk/by-partlabel/$p) bytes"
done'
```

2. ถ้า dualboot android บน slot ตรงข้าม (เช่น: a), สอย vbmeta ออกมาด้วยสำสั่งนี้

```
sudo dd if=/dev/disk/by-partlabel/vbmeta_a of=vbmeta_android.img bs=65536 count=1
```

3. sign linux images ตามนี้

```
python3 scripts/kernel/sign-avb.py \
  --flash-dir /path/to/build/flash \
  --slot b \
  --key /path/to/avb.pem \
  --android-vbmeta /path/to/vbmeta_android.img
```

ปล: ใช้ `--boot-size`, `--vendor-boot-size`, แล้วก็ `--dtbo-size` ถ้า partition ที่ออกมาจากขั้นตอนแรกขนาดมันไม่เท่ากับของ ROW (`100663296` / `100663296` / `25165824`). ถ้าเป็น Linux​ bro อย่างเดียว ไม่ใช่ด๋อย, ไม่ต้องใส่ `--android-vbmeta` แล้วก็ใส่ `--rollback-index <N>` ถ้าต้องใช้.

4. flash images ตามนี้

```
cd /path/to/build/flash-avb-signed
sha256sum -c SHA256SUMS

fastboot flash avb_custom_key avb_pkmd.bin
fastboot flash boot_b boot.img
fastboot flash vendor_boot_b vendor_boot.img
fastboot flash dtbo_b dtbo.img
fastboot flash vbmeta_b vbmeta_b.img
```

ปล: "เช็ค" ว่ามันบู๊ตปกติทั้งสอง slots ก่อนจะล็อค bootloader

5. พิมพ์ `fastboot flashing lock`, ถ้า relock สำเร็จ, จะต้องโชว์ `ID:` แมตช์กับ `sha256sum` จาก `avb_pkmd.bin`

### จะเปลี่ยน slots ยังไงถ้า bootloader มัน locked

- บน linux, พิมพ์ `sudo asphalt-slot reboot a` (ส่วนพวก tiling bro ทั้งหลาย, quickshell ช่วยได้)
- บน android, พิมพ์ `bootctl set-active-boot-slot 1 && reboot` ไม่ก็ `service call android.hardware.boot.IBootControl/default 9 i32 1 && reboot` (ต้องใช้ root, เพราะงั้นให้บิลด์ `userdebug` เพราะมี adb root รองรับ (ไม่ใช่ทุกรอม), ไม่งั้นก็ magisk/ksu แต่ `boot` ต้อง signed ด้วย `avb.pem` เดียวกัน และใช้ `Flags: 0` AVB จะได้ไม่สะดุดขาตัวเอง)

### แล้วอัพเดต linux kernel ยังไงถ้าไม่อยาก unlocking

1. แค่รัน `sign-avb.py` ใหม่ทุกครั้งที่บิลด์ kernel รันในโฟลเดอร์ `flash/` ด้วยคำสั่งเดิมๆอย่าง `--key` กับ `--rollback-index` (`>=` current)
2. เช็ค `SHA256SUMS`, แล้ว flash บน linux ด้วยคำสั่งนี้:

```
sudo dd if=boot.img        of=/dev/disk/by-partlabel/boot_b        bs=1M conv=fsync
sudo dd if=vendor_boot.img of=/dev/disk/by-partlabel/vendor_boot_b bs=1M conv=fsync
sudo dd if=vbmeta_b.img    of=/dev/disk/by-partlabel/vbmeta_b      bs=64K conv=fsync

# ถ้า dtbo เปลี่ยน:
sudo dd if=dtbo.img      of=/dev/disk/by-partlabel/dtbo_b        bs=1M conv=fsync
```

ปล: ถ้ามึงพลาด แต่ยังเข้า recovery ได้, ใช้ `make-recovery-zips.py` (signed ด้วย `releasekey.x509.pem` + `releasekey.pk8`, แล้ว flashed ผ่าน microSD/OTG in AOSP Recovery) ถือว่าเป็นตัวกู้ความฉิบหาย, ถ้าฉิบหายไปมากกว่านั้น... QFIL ไม่ก็ Software Fix.
