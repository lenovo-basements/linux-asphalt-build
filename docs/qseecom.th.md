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

## Hardware PIN implementation 

สั้นๆครับ: ควย
สั้นๆอีกรอบ, คือแม่งใช้ legacy qseecom ต่างหาก สำหรับ hardware backed pin

ยาวๆ เกิน 7 บรรทัด:

- `CRegisterListenerCBO` คือแม่งใช้ได้แต่แรกแล้ว

```
[open] CRegisterListenerCBO for RPMB (0x2000): ret=0 result=0 obj=0xaaf0564256b0
[register] listener=RPMB (0x2000): ret=0 result=0
[open] CRegisterListenerCBO for FILE (0xa): ret=0 result=0 obj=0xaaf056425790
[register] listener=FILE (0xa): ret=0 result=0
[open] CRegisterListenerCBO for TIME (0xb): ret=0 result=0 obj=0xaaf056425870
[register] listener=TIME (0xb): ret=0 result=0
READY: waiting up to 10s for callbacks...
```

- แล้วก็ `keymaster64` กะว่าจะไปซื้อนม ส่งโค้ด `-40` มาให้ก่อนจะถึง RPMB,
`listener_obs` เลยนั่งมองเก้าอี้ที่พ่อเคยนั่ง

## แล้วแก้ไงวะ?

- ย้ายไปใช้ `GK_NEW_VERIFY` (`0x00021002`) กับ CBOR map จาก `GatekeeperSerialize::serializeClientVerify` ได้ค่าตามนี้

```
km_qseecom_probe: GET_VERSION (0x200) ret=0 status=0 ver=4.1 ta=4.1012
km_qseecom_probe: GK_NEW_VERIFY (0x21002, len=41) ret=0
km_qseecom_probe: gk_rsp: 00000000: e2 ff ff ff f8 00 00 00 00 00 00 00 00 00 00 00
```

- `keymaster64` แปะ `0x21002` CBOR request แล้วส่ง `status = -30`, AOSP `password_handle_t` ขนาดมันอยู่ที่ 65+ ไบต์ (`"Invalid enrolled password handle"` error นี้อยู่ใน `keymaster_b`)

## ไงต่อ?

- `UFS RPMB LUN` อยู่ใน kernel `/dev/bsg/0:0:0:49476` (`0xC4`), แล้วเปิดได้ ไม่มีปัญหา (`fd=3`)
- `/dev/tee0` (`CRegisterListenerCBO`) รับ RPMB callbacks, แล้วโหลด `/dev/disk/by-partlabel/storsec` (`qcom.tz.storsecapp`) ผ่าน `IAppLoader`, แล้วรันคำสั่ง RPMB 2 ตัว (`0x2000`) ไปที่ `listener_obs`

- คำสั่ง 1 (`cmd_id=0x103, RPMB_WRITE`): `num_frames=4, addr=0x0010, blk_cnt=4, msg_type=0x0003` (Authenticated Data Write) > กันไว้เพราะว่าตอนแรกตั้งไว้แค่ read-only.

- คำสั่ง 2 (`cmd_id=0x102, RPMB_READ`): `num_frames=1, addr=0x0000, msg_type=0x0002` (Read Write Counter) > โยนไปที่ `/dev/bsg/0:0:0:49476`, ซึ่งได้ `drv=8 dev=2` (`CHECK CONDITION — standard UFS UNIT ATTENTION` คำสั่ง SCSI แรกหลังจาก boot ก่อน REQUEST SENSE จะเคลียร์มัน, เพราะงั้นแหล่ะทำไม `librpmb.so` ถึงมี `rpmb_ufs_send_request_sense`).

- keymaster64 `GK_NEW_VERIFY` (`0x00021002`) ส่ง dummy ขนาด 58-byte ไปที่ `password_handle_v2` > `status=-1` (signature check).

## ค่าสติคืนมาหลังจากเล่น limbus company

```
[init] open(/dev/bsg/0:0:0:49476): fd=3 errno=0
  [REQUEST_SENSE] drv=0 xport=0 dev=0 key=0x00 asc=0x00 ascq=0x00
[register] listener=RPMB (0x2000): ret=0 result=0
[register] listener=FILE (0xa): ret=0 result=0
[register] listener=TIME (0xb): ret=0 result=0
[CALLBACK] listener=RPMB (0x2000) op=0 num_params=6
[RPMB] cmd_id=0x103 num_frames=4 buf_len=2048 cmd_off=0x18
  req[0..3]: msg_type=0x0003 addr=0x0010 blk_cnt=4 result=0x0000
  [BLOCKED WRITE] cmd_id=0x103 msg_type=0x0003
[SUPPL_NOTIFY] listener=RPMB (0x2000) status=1
[CALLBACK] listener=RPMB (0x2000) op=0 num_params=6
[RPMB] cmd_id=0x102 num_frames=1 buf_len=512 cmd_off=0x18
  req[0]: msg_type=0x0002 addr=0x0000 blk_cnt=0 result=0x0000
  [BSG_OK] msg_type=0x0002 resp_frames=1 resp_type=0x0200 result=0x0000 write_counter=9578
[SUPPL_NOTIFY] listener=RPMB (0x2000) status=1
[loadFromRegion] /storsec.mbn (32856 B): ret=0 result=1 controller=(nil)
```

## ช้าก่อนบุตรชาย.

```
[RPMB] cmd_id=0x103 num_frames=4 buf_len=2048 cmd_off=0x18 rel=4
  req[0..3]: msg_type=0x0003 addr=0x0010 blk_cnt=4 wc=9581
  [BSG_WRITE_OK] resp_type=0x0300 result=0x0003 write_counter=9578
```

- คืองี้, `result=0x0003` = JEDEC RPMB Counter failure, เพราะว่า `write_counter` อยู่ที่ 9578
* QTEE ขอ wc ตอน Run 3 = 9581 (9578 + 3)
* QTEE ขอ wc ตอน Run 4 = 9582 (9578 + 4)

แล้วก็

- `keymaster64` (`app_id=1`, Keymaster 4.1 `ta=4.1012`) CBOR protocol มันเวิร์ค:
- `KEYMASTER_GET_VERSION` (`0x200`) > `status=0` (`ver=4.1 ta=4.1012`)
- `KM_NEW_GET_HMAC_SHARING_PARAMS` (`0x220e`) > `status=0` (73B CBOR `{seed, nonce`)
- `KM_NEW_COMPUTE_SHARING_HMAC` (`0x220f`) > `status=0` (37B CBOR `{sharingCheck}`)

- แล้วทำไม `GK_NEW_ENROLL` มันยังแตกหล่ะ? เพราะมันลากยาวจาก CBOR > PRNG > `gk_update_km_auth_list`,
แล้วเรียก `gk_storage_init` (`0x13c30`) → `sfs_rpmb_get` (`0x1a104`) เพื่ออ่านตาราง RPMB/SFS จาก Gatekeeper, ไม่มี callbacks ถึง Mink `CRegisterListenerCBO` สักแอ๊ะ

- อะไรผิด? ไอส้นตีน `keymaster64` (`app_id=1`) ที่แม่ง preload บน ABL​ แม่งเสือกใช้ legacy QSEECom, โดยเรียกจาก `qcom_scm_qseecom_app_send` และแม่งใช้ legacy QSEECom SCM path, ซึ่งมันอ่านได้โดยใช้ QTEE legacy QSEECom listener table (via `QSEECOM_TZ_CMD_LISTENER_REGISTER` + `QSEECOM_RESULT_INCOMPLETE`) เท่านัน, ไม่ใช่ mink `CRegisterListenerCBO` `drivers/firmware/qcom/qcom_scm.c` doesn't **implement legacy QSEECom listeners yet** (`WARN_ON(res->result == QSEECOM_RESULT_INCOMPLETE`) ใน qcom_scm.c

```
	/*
	 * TODO: Handle incomplete and blocked calls:
	 *
	 * Incomplete and blocked calls are not supported yet. Some devices
	 * and/or commands require those, some don't. Let's warn about them
	 * prominently in case someone attempts to try these commands with a
	 * device/command combination that isn't supported yet.
	 */
	WARN_ON(res->result == QSEECOM_RESULT_INCOMPLETE);
	WARN_ON(res->result == QSEECOM_RESULT_BLOCKED_ON_LISTENER);
```

## แก้ไงหล่ะทีงี้?

- คนกลางไงหล่ะไอลูกชาย, ใช้ Legacy `TZ_SVC_LISTENER` ผ่าน SMC relay (`/dev/qseecom_lite`)
- legacy RPMB ส่งค่า (`0x2000`) กับ FILE (`0x0a`) โดยผ่าน `TZ_SVC_LISTENER` (`owner=50`, `svc=2`, `cmd=1`), ซึ่งแน่นอน ทั้งคู่ส่งค่ามาตามนี้ `a0=0` `a1=0`.
- ถ้า `keymaster64` ต้องใช้ RPMB, TZ ประเคนให้ด้วย `QSEECOM_RESULT_INCOMPLETE` (1), ผ่าน userspace gk_test.c ส่งค่า `0x0002/0x0004` มาให้อ่านแล้ว MAC-signed `0x0003` จากนั้นก็เขียนไปที่ `/dev/bsg/0:0:0:49476` (และแน่นอน บล็อค `0x0001` ไว้, ไอนี่อันตรายฉิบหายสำหรับ dualboot), แล้วค่อยรัน TZ ผ่าน `cmd=3`.

## เทส

- `KEYMASTER_GET_VERSION` (`0x200`): `status=0` (`4.1`, `ta=4.1012`)  
- `KM_NEW_GET_HMAC_SHARING_PARAMS` (`0x220e`) + `COMPUTE_SHARING_HMAC` (`0x220f`):`status=0`
- `GK_NEW_ENROLL` (`0x00021001`) (`pw="12345678"`): อ่าน RPMB blocks (`0x006c` x 34 frames, `0x008e` x 14 frames), เขียนตารางที่เฟลตามนี้ (`0x006e` x 2 frames, `wc=9581`)
- ส่งค่า `status=0`, ผ่าน CBOR `{6: bstr(58)}` (real 58-byte password_handle)
- `GK_NEW_VERIFY` (`0x00021002`) ถ้าใช้ PIN ถูก ("12345678"):
- เขียน RPMB (`wc=9582`), คืนค่า `status=0` และ 7-field CBOR `hw_auth_token` (รวม 32-byte hardware HMAC ผ่าน key 16)
- `GK_NEW_VERIFY` ด้วยการลอง PIN 6 ครั้ง ("00000000"):
* เทสรอบที่ 1–4: `status=-38` (`wc=9583..9586`)
* เทสรอบที่ 5: `status=30000` (`wc=9587`) — 30,000 ms (30s, hardware ไล่มึงออกจากบ้าน)
* เทสรอบที่ 6: `status=29985` (`wc=9588..9589`) — 29,985 ms, enforced ใน QTEE/RPMB (และแน่นอน tamper ไม่ได้นาจา)

## Dualbooting

สั้นๆ: มันใช้ได้

ยาวๆ :

- status: keymaster 4.1 `ta=4.1012` `bsg=/dev/bsg/0:0:0:49476` (`rc=0`) 
- enroll ("12345678"): read `0x006c` + `0x008e`, wrote `addr=0x0070` (`frames=2` `res=0x0000` `wc=9604`), `ENROLLED uid=0x4c494e58` handle=test.gk (`rc=0`) 
- verify (right "12345678"): wrote `0x0070` (`wc=9605`) → OK (`rc=0`)
- verify (wrong "00000000"): wrote `0x0070` (`wc=9606`) → INVALID (`rc=2`)
- verify (right "12345678"): wrote `0x0070` (`wc=9607`) → OK (`rc=0`)
- modprobe -r qseecom_lite: `rc=0`
