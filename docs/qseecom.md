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
