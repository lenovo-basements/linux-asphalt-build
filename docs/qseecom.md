## Shitfest #2 aka. qseecom

- `qcom_scm_qseecom` can talk with `keymaster64` (`ret=0 app_id=1`)
- at first, `qcom_tzmem` buffers was failed with -22, (`uefisecapp` also have the same error), but after switching to 4KB single contiguous, it works.
- `GET_VERSION (0x200) > ret=0: status=0 major=4 minor=1 ta_major=4 ta_minor=1012`(Keymaster 4.1)
- `GET_DATE_SUPPORT (0x215) > ret=0: status=0`
- `GET_SUPPORTED_ALGORITHMS (0x101) > ret=0` return -40 (`0xffffffd8`), which keymaster 4.1 `0x100+` calls expect serialized Android Keymaster command.

- `/dev/tee0` (qcomtee) can be use as hardware bound LUKS2 as
- `UID 345 (CVMDeviceUniqueKey)` open successfully (`ret=0 result=0`)
- `IVMDeviceUniqueKey_OP_derive` returned a 32-byte hardware-bound secret, identical across repeated calls and separate processes (`match=YES`)
- overall, it successfully open `result=0`, in details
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

- `cryptsetup luksFormat --type luks2` with `qtee-luks-key`, works without any issues,
same as `cryptsetup open` after `dm-crypt` is implemented (will merged to mainline kernel later).

## Hardware PIN implementation 

in short, fuck my life
in short (2), basically it use legacy qseecom for hardware backed pin

in long:

- `CRegisterListenerCBO` actually works at first place

```
[open] CRegisterListenerCBO for RPMB (0x2000): ret=0 result=0 obj=0xaaf0564256b0
[register] listener=RPMB (0x2000): ret=0 result=0
[open] CRegisterListenerCBO for FILE (0xa): ret=0 result=0 obj=0xaaf056425790
[register] listener=FILE (0xa): ret=0 result=0
[open] CRegisterListenerCBO for TIME (0xb): ret=0 result=0 obj=0xaaf056425870
[register] listener=TIME (0xb): ret=0 result=0
READY: waiting up to 10s for callbacks...
```

- then `keymaster64` decided to buy some milk and leave with `-40` before touching with RPMB,
so `listener_obs` is sitting, looking on dad's chair

## how do i fix it?

- switch to `GK_NEW_VERIFY` (`0x00021002`) with the CBOR map from `GatekeeperSerialize::serializeClientVerify` return following

```
km_qseecom_probe: GET_VERSION (0x200) ret=0 status=0 ver=4.1 ta=4.1012
km_qseecom_probe: GK_NEW_VERIFY (0x21002, len=41) ret=0
km_qseecom_probe: gk_rsp: 00000000: e2 ff ff ff f8 00 00 00 00 00 00 00 00 00 00 00
```

- `keymaster64` parse `0x21002` CBOR request and returned `status = -30`, AOSP `password_handle_t` is 65+ bytes (`"Invalid enrolled password handle"` is lives in `keymaster_b`)

## so what next?

- `UFS RPMB LUN` is on kernel `/dev/bsg/0:0:0:49476` (`0xC4`), open without any issues (`fd=3`)
- `/dev/tee0` (`CRegisterListenerCBO`) receives live RPMB callbacks, loading `/dev/disk/by-partlabel/storsec` (`qcom.tz.storsecapp`) via `IAppLoader`, and run 2 RPMB (`0x2000`) straight to `listener_obs`

- Callback 1 (`cmd_id=0x103, RPMB_WRITE`): `num_frames=4, addr=0x0010, blk_cnt=4, msg_type=0x0003` (Authenticated Data Write) >  blocked by initial read-only guard.

- Callback 2 (`cmd_id=0x102, RPMB_READ`): `num_frames=1, addr=0x0000, msg_type=0x0002` (Read Write Counter) > hit `/dev/bsg/0:0:0:49476`, which returned `drv=8 dev=2` (`CHECK CONDITION — standard UFS UNIT ATTENTION` on first SCSI command after boot before REQUEST SENSE clears it, which is why `librpmb.so` has `rpmb_ufs_send_request_sense`).

- keymaster64 `GK_NEW_VERIFY` (`0x00021002`) with a 58-byte dummy `password_handle_v2` > `status=-1` (signature check).

## sanity restored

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

## not so fast son.

```
[RPMB] cmd_id=0x103 num_frames=4 buf_len=2048 cmd_off=0x18 rel=4
  req[0..3]: msg_type=0x0003 addr=0x0010 blk_cnt=4 wc=9581
  [BSG_WRITE_OK] resp_type=0x0300 result=0x0003 write_counter=9578
```

- for context, `result=0x0003` = JEDEC RPMB Counter failure, the actual `write_counter` is 9578
* QTEE's request wc on Run 3 = 9581 (9578 + 3)
* QTEE's request wc on Run 4 = 9582 (9578 + 4)

And

- `keymaster64` (`app_id=1`, Keymaster 4.1 `ta=4.1012`) CBOR protocol works end-to-end:
- `KEYMASTER_GET_VERSION` (`0x200`) > `status=0` (`ver=4.1 ta=4.1012`)
- `KM_NEW_GET_HMAC_SHARING_PARAMS` (`0x220e`) > `status=0` (73B CBOR `{seed, nonce`)
- `KM_NEW_COMPUTE_SHARING_HMAC` (`0x220f`) > `status=0` (37B CBOR `{sharingCheck}`)

- why `GK_NEW_ENROLL` still fucked? because it go through CBOR parsing, PRNG salt generation, and `gk_update_km_auth_list`,
then call `gk_storage_init` (`0x13c30`) → `sfs_rpmb_get` (`0x1a104`) to read Gatekeeper's RPMB/SFS table, zero callbacks ever hit Mink `CRegisterListenerCBO`

- fault? fucking `keymaster64` (`app_id=1`) is preload by fucking ABL over FUCKING legacy QSEECom, called it via `qcom_scm_qseecom_app_send` use the fucking legacy QSEECom SCM path, which only looks up listeners in QTEE's legacy QSEECom listener table (via `QSEECOM_TZ_CMD_LISTENER_REGISTER` + `QSEECOM_RESULT_INCOMPLETE`), not mink `CRegisterListenerCBO` `drivers/firmware/qcom/qcom_scm.c` doesn't **implement legacy QSEECom listeners yet** (`WARN_ON(res->result == QSEECOM_RESULT_INCOMPLETE`) at qcom_scm.c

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

## solution?

- middle man boyz, with Legacy `TZ_SVC_LISTENER` SMC relay (`/dev/qseecom_lite`)
- Registered legacy RPMB (`0x2000`) and FILE (`0x0a`) listeners via `TZ_SVC_LISTENER` (`owner=50`, `svc=2`, `cmd=1`), both returned `a0=0` `a1=0`.
- When `keymaster64` needs RPMB, TZ yields with `QSEECOM_RESULT_INCOMPLETE` (1), userspace gk_test.c forwards `0x0002/0x0004` reads and MAC-signed `0x0003` writes to `/dev/bsg/0:0:0:49476` (while hard-blocking `0x0001` Key Program, this one is real danger for dualboot), and resumes TZ via `cmd=3`.

## Tests

- `KEYMASTER_GET_VERSION` (`0x200`): `status=0` (`4.1`, `ta=4.1012`)  
- `KM_NEW_GET_HMAC_SHARING_PARAMS` (`0x220e`) + `COMPUTE_SHARING_HMAC` (`0x220f`):`status=0`
- `GK_NEW_ENROLL` (`0x00021001`) (`pw="12345678"`): Read RPMB blocks (`0x006c` x 34 frames, `0x008e` x 14 frames), wrote updated failure table (`0x006e` x 2 frames, `wc=9581`)
- Returned `status=0`, CBOR `{6: bstr(58)}` (real 58-byte password_handle)
- `GK_NEW_VERIFY` (`0x00021002`) with right PIN ("12345678"):
- Wrote RPMB (`wc=9582`), returned `status=0` and a 7-field CBOR `hw_auth_token` (including 32-byte hardware HMAC at key 16)
- `GK_NEW_VERIFY` with 6 wrong attempts ("00000000"):
* Attempts 1–4: `status=-38` (`wc=9583..9586`)
* Attempt 5: `status=30000` (`wc=9587`) — 30,000 ms (30s, hardware locked out)
* Attempt 6: `status=29985` (`wc=9588..9589`) — 29,985 ms left, enforced inside QTEE/RPMB (and impossible to reset by tampering with Linux storage)

## Dualbooting

in short: it works

- status: keymaster 4.1 `ta=4.1012` `bsg=/dev/bsg/0:0:0:49476` (`rc=0`) 
- enroll ("12345678"): read `0x006c` + `0x008e`, wrote `addr=0x0070` (`frames=2` `res=0x0000` `wc=9604`), `ENROLLED uid=0x4c494e58` handle=test.gk (`rc=0`) 
- verify (right "12345678"): wrote `0x0070` (`wc=9605`) → OK (`rc=0`)
- verify (wrong "00000000"): wrote `0x0070` (`wc=9606`) → INVALID (`rc=2`)
- verify (right "12345678"): wrote `0x0070` (`wc=9607`) → OK (`rc=0`)
- modprobe -r qseecom_lite: `rc=0`
