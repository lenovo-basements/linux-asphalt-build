# Rootfs build script for lenovo y700 gen 2

<p align="center">
  <img width="1051" height="657" alt="image" src="https://github.com/user-attachments/assets/6bbcf9a0-ddd8-4c07-b14d-f9828ae97f9e" />
  <img width="1051" height="657" alt="image" src="https://github.com/user-attachments/assets/d335d65b-66d6-4138-8bd4-7c8437d3622a" />
</p>

<p align="center"> <a href="https://www.pixiv.net/en/artworks/151930453">wallpaper</a></p>

<p align="center"><a href="/README.md">English</a> | ภาษาไทย</p>

---

## รายละเอียด
สคริปต์ กับ rootfs สำหรับ **Arch Linux ARM** บน
**Lenovo Legion Y700 (2023) / NEC LAVIE Tab T9** — โมเดล `TB320FC / TAB09/Q01`, โค้ดเนม `asphalt`.

## คำเตือน
- โปรเจคนี้ใช้เคอร์เนลจาก [torvalds/linux](https://github.com/torvalds/linux). ไม่ต้องไปคาดหวังว่ามันจะเสถียร เพราะมันมีสิทธิ์ปังปินาศตอนไหนก็ได้ แล้วแต่ว่า merge มันจะเยอะขนาดไหน, merge ภายใน 24 ชั่วโมงหลังจาก linus ปล่อย version ใหม่
- บอกก่อนว่า กู **ไม่** รับผิดชอบอะไรทั้งนั้นถ้าหากอยู่ดีๆแท็บเล็ตมันจะมีปัญหา กล้องใช้ไม่ได้ คุยกับหัวหน้าไม่ได้ ถ้าโดนไล่ออกแล้วมาโทษกู กูจะขำกลิ้งให้ดู
- rootfs อันนั้นมีแค่ส่วนที่จำเป็นเท่านั้น หาวิธี compile dependencies เอาเอง
- ไม่ submit ขึ้น LKML แค่ android ก็ปวดหัวจะตายห่าแล้ว เพราะงั้น maintain ไปเรื่อยๆนั่นแหล่ะ พอ
- คืออันนี้ทำมาไว้ให้ตัวเองอ่าน eroge เฉยๆ ถ้าจะให้ปรับแต่งเกมมิ่งอะ ไม่ไหว ขี้เกียจ + ไม่ใช่ target.
- จำไว้ว่า rootfs นี้ทำมาเป็นแค่ฐาน เอาแค่ core ฟังก์ชั่นหลักให้มันแข็งแรงพอที่คนอื่นจะเอาไปทำเชี่ยอะไรก็ได้
- ไม่มี prebuilt images นะบอกก่อน จัดการ filesystem กันเอง, เลือกเองว่าจะใช้ fastboot flash slot ไหน

## เนื้อหา

- [Kernel source๖](https://github.com/lenovo-basements/lenovo-sm8475-mainline)
- [Firmware repo](https://github.com/lenovo-basements/asphalt-firmware)
- [What’s working](#whats-working)
- [Build instructions](scripts/README.md) (ไม่มีภาษาไทย ขี้เกียจเขียน)
- [Relock bootloader](#relock-bootloader)
- <a href="/docs/camera.th.md">แชท อยากระบายเรื่องกล้องรุ่นนี้ว่ะ</a>

## What’s working 

(อะไรใช้ได้บ้าง)

| Component | Notes |
| --- | --- |
| **เสียง** | รุ่นนี้ใช้ Cirrus Logic CS35L45, ใช้โค้ดผ่าน upstream แทน เพราะมันมีอยู่แล้ว ที่เหลือก็เบสิก linux (`ALSA + UCM`) แต่แนะนำให้จูนเอง ใช้ `EasyEffects` เพราะลำโพงแม่งกากฉิบหาย|
| **ไวไฟ / บลูทูธ** | WCN6855, ใช้โค้ดผ่าน upstream เหมือนกัน (เฟิร์มแวร์ใช้ของ xiaomi pad 6 pro (`OS3.0.7.0.VMYCNXM`) เพราะของ lenovo ต้องแก้บัค WMM ซึ่งมันไม่คุ้ม ต่อจะให้ใช้ claude fable ก็เถอะ ไม่คุ้ม เอาโทเคนไปทำอย่างอื่นดีกว่า) |
| **CPU** | Octa-core (1×3.19 GHz Cortex-X2 + 3×2.75 GHz Cortex-A710 + 4×1.80 GHz Cortex-A510) |
| **GPU** | Adreno 730 แต่ Freedreno โชว์เป็น FD725 (`0x07030002`) แทน. [Reference](https://raw.githubusercontent.com/termux/termux-packages/f8013fe24f/packages/mesa/0016-unofficial_support_adreno_710_720_722.patch) |
| **จอภาพ** | 30/60/120/144 Hz ใช้ได้หมดนะ. VRR ก็ได้ตั้งแต่ ~48 Hz ลากยาวถึง 144 Hz. จริงๆ 30 Hz มันรับนะ แต่ Lenovo ไม่ได้ตั้ง `mdss-dsi-qsync-min-refresh-rate` ไว้ มันเลยได้แค่ 48hz นั่นแหล่ะ [Reference](https://github.com/lolipuru/kernel_lenovo_sm8475-devicetrees/blob/lineage-24.0/qcom/display/display/cape-sde-display-common.dtsi), vrr ใช้ใน stylus ไม่ได้ ในรอมศูนย์มันก็ใช้ไม่ได้เหมือนกัน |
| **microSD** | ความเร็วไม่ได้แย่นะ ลองกับ SanDisk Ultra (A1) มันก็พอได้อยู่อะ (mount ในชื่อ `microSD` เพราะกันปัญหาชื่อซํ้า) ส่วนความเร็วก็แล้วแต่ machine god จะประทานพร |
| **ทัชสกรีน** | Novatek NT36523n — upstream + โค้ดฝั่ง lenovo นิดหน่อย สำหรับสไตลัส |
| **Fuel gauge** | ตอนนี้รีพอร์ตถูกต้อง 100% (เฟิร์มแวร์ lenovo แม่งรีพอร์ต `power_now` เป็น state of charge, วัดจาก Current × Voltage) ของแถมคือ SC8280XP แม่งก็รีพอร์ตเป็น µAh แทนที่จะเป็น mAh |
| **กล้อง** | ROW กับ PRC ใช้กล้องคนละชุดกัน อันนี้ของ ROW (`ov13b10`, `s5k4h7`, `sc202cs`) ถ้าใช้ NEC (เครื่องญี่ปุ่น)... โชคดี bro (เพราะใช้ `gc02m1` เป็น marco) ถ้าใช้เครื่อง PRC ก็โชคดีเช่นกัน กล้องแม่งคนละตัวเลย (`hi1339` ในเลนส์หลัก), flash ใช้ได้แล้วจา (`pm8350c_flash`)|
| **USB** | ใช้ได้หมดทั้ง 2 พอร์ตอะ รวมถึงต่ออกจอได้ y700 ทุกรุ่นใน้ usb แบบ priority หมด อันนี้อธิบายแยก [ที่นี่](/docs/port_priority.th.md), host mode กับ NCM ตอนนี้ก็ใส่มาให้ละ |
| **UFS** | Samsung KLUEG4RHGB, HS-GEAR 1 <> 4 วิ่งไปมาราวๆนี้แหล่ะ ใช้ได้ปกติละ |
| **Iris (VPU)** | ผ่าน V4L2. ถ้าจะใช้ VA-API (มึงใช้ brave) ต้องใช้ [qcom-va-driver](https://github.com/radxa-pkg/qcom-va-driver) แทน |
| **มอเตอร์สั่น** | AW86927 — ใช้ upstream + โค้ดจาก lenovo นิดหน่อย ไม่ง้ันมันไม่ออกสองฝั่ง, ที่ใส่ให้มี 7 ตัว, อีก 131 ที่เหลือเป็นของแถม (วัดดีเลย์อยู่ประมาณ 1 - 5ms, ใช้ค่ามัธยฐานของเวลาหน่วงเป็นตัววัด)|
| **เซ็นเซอร์** | มีแค่ปรับแสงอัตโนมัติ (`STK3A5x-Ambient`), กับฮอลล์เซ็นเซอร์ (`BU52053NVX`) ทื่ใส่มา, ไจโรสโคป (`BMI3X0`) กับ Proximity (`STK3A5x`) ใส่มา แต่ไปเปิดเองเอง ส่วน Pedometer กับ Magnetometer (`QMC630x`) ไม่ได้ใส่มา เพราะไม่รู้จะใส่มาทำไม*, ส่วน CDSP / SDSP / ADSP พวกนี้เวิร์คหมด. *แต่ถ้ามีใครต้องใช้ก็บอก ยินดีจะใส่มาให้ แต่ตอนนี้หาเหตุผลไม่ได้จริงๆ :P ไอที่เปิดใครจะเอาไปทำอะไรก็แล้วแต่ ใส่มาให้แล้ว |
| **Suspend** | ได้หมดทั้งปล่อยให้หลับเอง กับใช้ปุ่มให้มันหลับ. s2idle / deep อยากได้แบบไหนไปเลือกเอาเอง (ปล่อยยิงยาว 5 ชั่วโมงได้ `apss`: 100%, `aosd`/`cxsd`/`ddr`: 99.9%, `adsp`: 100%, `slpi`/`slpi_island`: 100% กับ `cdsp`: 100%, กินแบตราวๆ `0.19%/hr` (หรือ `< 8.2 mA` ในแบตที่ชาร์จที่ `4341 mAh`) โดยประมาณ, ตัวเลขนี้ใช้เพื่อการโฆษณาเท่านั้น.) |
| **ระบบชาร์จ** | Bypass charging ใช้ได้ แต่ไม่ 100% เท่ารอมศูนย์ (`pmic-glink` พอร์ตจาก SM8550, กับใช้โค้ด Lenovo จากเคอร์เนล NEC) |
| **ระบบความร้อน** | ใช้ได้ เล่นเกมได้อยู่ มี power profiles แถมไปให้, ADC thermistor มี 8 ตัว ใส่มาให้แล้วเอาไว้เช็คความร้อนต่อจุด (`pmk8350_die_temp`, `pm8350_die_temp`, `pm8350_msm_therm`, `pm8350_cam_flash_therm`, `pm8350_hot_pocket_therm`, `pm8350_wide_rfc_therm`, `pm8350_chg_therm2`, `pm8350_usb1_conn_ts_ntc`,) ถามว่าแม่นมั้ย มันก็พอวัดเบื้องต้นได้อะ (อย่าง `pm8350_chg_therm2` ใน mainline มัน 38.3 °C ต่างจาก zui ที่บอกราวๆ 37.8 °C เพราะงั้นไว้เช็คเบื้องต้นดีกว่า) |
| **สไตลัส** | AP500U / AP501U (Picasso). ใส่มาแล้ว เบื้องต้นใส่มาแล้ว แต่ถ้าอยากได้ของดี เชิญ [asphalt-pen-service](https://github.com/lenovo-basements/asphalt-pen-service) เทสเคลียร์แมพ 7 ดาวใน osu!lazer |
| **Gestures** | ใส่มาหมดละ ทั้ง `DT2W`, `pen_mode`, `game_mode`, `panel orientation` |
| **qseecom** | อืม, จะว่าไงดี [ไปอ่านต่อในนี้ละกัน](/docs/qseecom.md)|

## อะไรที่แม่งพังเหมือนอนาคตบ้าง

| Component | Notes |
| --- | --- |
| **HDR** | จอนอกที่มีไม่รับ HDR (DHI-PM19-S201S) จอในใช้ได้หมด แต่ต้องใช้ dummy EDID เท่านั้น |
| **AV1** | ไปด่า qcom ว่าทำไมมึงไม่ใส่ hardware acceleration มาให้ เพราะงั้นอย่าหาเปิด AV1 เด็ดขาด |
| **โมเด็ม** | แท็บเล็ตนี้มันไม่มีโมเด็ม เปิดยังไงมันก็ไม่มา เหมือนแฟนเก่าที่จากไป. |
| **GPS** | แท็บเล็ตนี้ไม่มี GPS ถ้าจะเดินป่าแนะนำให้ใช้มือถือ ไม่ก็เข็มทิศ. |
| **NFC** | แท็บเล็ตมันไม่มี NFC ว้อย ไม่ต้องเอาไปแตะ true wallet ที่เซเว่น |

## รายละเอียดทางเทคนิค
| Component | Notes |
| --- | --- |
| **WIFI** | ath11k เจอปัญหา D3cold พัง แล้วเป็นแค่กับ lenovo ด้วยนะ ไปอ่านเอาใน [Reference](https://lore-kernel.gnuweeb.org/ath11k/0fbb0b6e-c849-4e26-9c46-2ac4986f6b52@hauke-m.de/t/) เพราะรายละเอียดมันหนามาก (firmware มันรีโหลดเองตลอด อย่าไปคิดไรเยอะ)|
| **Browser** | youtube ambient mode แม่งส้นตีนมากๆ แม่งทำ zero-copy พังหมด (YUV มันต้องแปลงแล้วก็คัดไป RGBA canvas cross-fade มันเลยพัง เพราะงั้นมันเลย render ที่่ 144hz อย่างเดียว VRR มันใช้ไม่ได้) อย่าหาเปิดเชียว นอกจากจะต่อจอนอก (เทสแล้ว 2.71w (SDR) / 2.8 (HDR) ถ้าไม่ได้เปิด แต่ถ้าเปิด หวานเจี๊ยบ กินไปเต็มๆ 33w (บางทีก็ 35w) |
| **Persist** | ถ้าจะบู๊ต mainline linux persist ต้องไม่พัง **ห้าม** บู๊ต rootfs เด็ดขาดถ้า persist พัง, ถ้าเกิดอยู่ในรอมศูนย์ **สำรอง** persist ก่อน, ถ้าพัง **มึงไม่สามารถยืม persist จากคนอื่นได้** (คือจะบู๊ตก็ได้ แต่ถ้ามีปัญหาคือมา ไม่รับประกันเรื่องความเสถียร, และไม่รับ issues tracking นะ) |
| **Waydroid** | แนะนำให้ build เอง กราบเลย build เองเถอะ ใช้ AI ช่วยหรืออะไรก็ได้แต่ช่วย build เองเถอะ ขอร้อง แต่ถ้าขี้เกียจจริงๆ `sudo pacman -S waydroid` แต่จะได้แค่ android 13, เลือกเอา|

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

## อยาก Dualboot?

ทำได้ แต่อย่าหาทำจะดีกว่า แต่ก็นะ ใครห้าม แต่มันมีเงื่อนไขอยู่

- ถ้าใช้ ZUI* ต้องใช้ slot B เท่านั้น เพราะ ZUI จะใช้ slot A เป็นหลัก
- ถ้าอยาก boot ไป os อื่น (พวก unixnu หรือ windows ผ่าน mu-silicium) แนะนำให้ถาม AI หาวิธี boot ผ่าน sdcard จะดีกว่า

## มันยังไง ทำไมมันทำได้?

1. ZUI มันไม่เหมือนหวย มันลงล็อคที่ slot A เลย (ถ้าอิงตาม rawprogram.xml มันเช็คแค่ start/end sectors)

2. ถ้าจะใช้รอมโม อย่างพวก LineageOS, Crdroid อะไรพวกนี้ อย่าใช้ recovery zip (ดูง่ายๆก็ ถ้าแตกไฟล์มามี payload.bin นั่นแหล่ะ recovery) ไม่งั้นมันจะทับ slot ตรงข้าม (ตัวอย่างก็ A > B / B < A [ไปอ่านต่อในนี้](https://source.android.com/docs/core/ota/virtual_ab?hl=th)) เพราะงั้น ถ้า build เอง ให้ใช้ `mka updatepackages` แล้ว flash ตรงๆผ่าน fastboot (`fastboot update *.zip`)

3. userdata ยังไงก็ต้อง repartition (format data แน่นอน เพราะงั้นถ้าเกมเยอะ ไป backup ก่อน) ถ้าไม่งั้นก็ใช้ microSD card (แนะนำให้ใช้อันที่มันใช้กับ switch 1 / 2 ได้ ไม่ก็ UHS-III แต่มันแพง) แต่เอาจริงๆ อย่าหาทำเลย มันช้า

Notes:
1. บางเคส ถ้าจะ dualboot กับรอมศูนย์ ระวัง​ EDL ถามหาเพราะบางเวอร์ชั่น lenovo bootloader มันหลอน

2. ถ้าพลาด partition พัง พิมพ์ `fastboot oem edl` ใน fastboot หรือเสียบสาย usb ตรงช่องขวา (ไอที่มันเป็น 3.1) + เร่งเสียงเพื่อเข้า EDL, แล้วใช้ QFIL (เครื่องจีน) ไม่ก็ lenovo software fix (เครื่องที่ไม่ใช่เครื่องจีนและญี่ปุ่น)

3. ถ้า restore แล้วอยาก relock เช็คว่า slot A/B มันเป็น ZUI หรือเปล่า เพราะมันมีเคสที่มัน flash แค่ slot เดียว เช็คก่อน relock นะเว้ย เดี๋ยวฉิบหาย

4. **หวังว่าจะไม่มีใคร modify ABL นะ หวังว่า อย่าทำเชียว**

## สำหรับพวก AI bros

- ข้าพเจ้า **ไม่** แคร์ว่าท่านจะเป็น AI bro, เพราะอันนั้นมันเป็นโปรเจคส่วนตัว.
- แต่ถ้ามึงเขียน issues หรือเปิด PR โดยใช้ AI แล้วไม่เทสมาก่อน ตอบคำถามข้าพเจ้าไม่ได้ หรือมึงให้ AI เปิด PR/issues ข้าพเจ้า **ขอปิด PR/Issues นั้นๆ โดยไม่อ่านแม้แค่บรรทัดเดียว** 

## ลิขสิทธิ์
โค้ดที่ใส่เพิ่มมาทั้งหมดถือลิขสิทธิ์แบบ GPL-2.0-only, นอกจากจะโน๊ตไว้.
ดูที่ LICENSE สำหรับลิขสิทธิ์ GPL-2.0 แบบเต็ม.

เฟิร์มแวร์ที่จัดทำโดย Qualcomm และ Lenovo เป็นกรรมสิทธิ์และไม่อยู่ภายใต้ใบอนุญาต GPL-2.0 ของโครงการนี้
ลิขสิทธิ์ทั้งหมดของเฟิร์มแวร์ดังกล่าวเป็นของผู้ถือลิขสิทธิ์แต่ละราย เฟิร์มแวร์เหล่านี้อยู่ภายใต้ข้อกำหนดการอนุญาตและการแจกจ่ายซ้ำตามต้นฉบับ

โครงการนี้ไม่ได้อ้างสิทธิ์ความเป็นเจ้าของเฟิร์มแวร์ที่เป็นกรรมสิทธิ์ใดๆ

