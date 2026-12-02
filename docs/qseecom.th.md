## เรื่องวุ่นๆวัยรุ่น qseecom

- `qcom_scm_qseecom` คุยกับ `keymaster64` ได้ (`ret=0 app_id=1`)
- ตอนแรก, `qcom_tzmem` buffers มันเฟลด้วย error -22, (`uefisecapp` ก็แตกเหมือนกัน), แต่พอเปลี่ยนมาใช้ 4KB แบบ single contiguous, มันได้เฉยเลยว่ะแชท.
- `GET_VERSION (0x200) > ret=0: status=0 major=4 minor=1 ta_major=4 ta_minor=1012`(Keymaster 4.1)
- `GET_DATE_SUPPORT (0x215) > ret=0: status=0`
- `GET_SUPPORTED_ALGORITHMS (0x101) > ret=0` ได้ -40 (`0xffffffd8`), ก็เท่ากับว่ารุ่นนี้ใช้ keymaster 4.1 ส่วน `0x100+` มันต้องการ HALs ฝั่ง Android (Keymaster command).

- `/dev/tee0` (qcomtee) ใช้คู่กับ LUKS2 ได้
- `UID 345 (CVMDeviceUniqueKey)` ผ่าน (`ret=0 result=0`)
- `IVMDeviceUniqueKey_OP_derive` ส่งมาเป็น 32-byte hardware-bound secret, ซึ่งมันตรงเป๊ะ ไม่ว่าจะเรียกกี่รอบหรือข้าม process ก็ตาม (`match=YES`)
- รวมๆก็... มันก็เปิดได้อะ (`result=0`), แต่ถ้าจะเอาแบบ รวมๆ ก็ตามนี้
- `CDeviceAttestation (62)`, 
- `CHavenTokenApp (78)`, 
- `CPFM (119)`, 
- `CQWESTAServices (120)`, 
- `CRegisterListenerCBO (87)`, 
- `CGPAppClient (409)`. 
- `CKeymasterApp (121)`,
- `CQRKS (71)` `returned 10`,
- `CDiagFuseService (265)`, 
- `CRegisterTABufCBO (268)`, 
- `CTProcessLoader (324)`, `returned 11`.

- เทสรัน `cryptsetup luksFormat --type luks2` with `qtee-luks-key` ใน production, ไม่มีปัญหาใดๆ,
`cryptsetup open` ก็เช่นกัน หลังจากใส่ `dm-crypt` ในเคอร์เนล (เดี๋ยวรวมกับ config ใน kernel หลักทีหลัง).