# asphalt-qtee-luks (opt-in)

Derives a 32-byte hardware-bound key by mixing QTEE's `CVMDeviceUniqueKey` (`UID 345` over upstream `/dev/tee0` / `qcomtee.ko`) with a passphrase from `stdin` using `HMAC-SHA256(hw_key, label || '\0' || passphrase)`.

## Requirements

- Kernel built with `scripts/kernel/asphalt.config` (`CONFIG_QCOMTEE=y`, `CONFIG_BLK_DEV_DM=y`, `CONFIG_DM_CRYPT=y`, `CONFIG_CRYPTO_XTS=y`) — or load `qcomtee` + `dm-crypt` before unlocking.
- `/dev/tee0` must be accessible (requires `root`).

## Build

```sh
sudo scripts/build-packages.sh asphalt-qtee-luks
sudo pacman -U pkgbuilds/out/opt-in/asphalt-qtee-luks-*.pkg.tar.*
```

## Usage

Format a LUKS2 partition or container (replace `<target>` with the partition/image):

```sh
printf '%s' "$PASSPHRASE" | sudo qtee-luks-key | \
  sudo cryptsetup luksFormat --type luks2 --key-file - <target>
```

Unlock it:

```sh
printf '%s' "$PASSPHRASE" | sudo qtee-luks-key | \
  sudo cryptsetup open --key-file - <target> <name>
```

Pass `--label <str>` (default `asphalt-luks2-v1`) to domain-separate keys for different volumes or slots.

## Security Model & Limits

tl;dr: good for basic protection, doesn't protect you from actual brute-force and root once booted,
just think as fancy encryption....

- **What it protects against:** Offline disk/UFS extraction and brute-force attacks on another machine. Even with a backup of the LUKS2 header and data, another chip cannot reproduce `CVMDeviceUniqueKey` without this specific SM8475 SoC's QTEE.
- **What it does NOT provide:** Hardware RPMB PIN-throttling counters (brute-force resistance still relies on LUKS2 Argon2id + passphrase strength), and `/dev/tee0` is accessible to `root` once booted.
- **Recovery keyslot:** Always add an independent, high-entropy recovery passphrase in a separate LUKS2 keyslot (`sudo cryptsetup luksAddKey <target>`) and keep it backed up offline. If a motherboard swap, RMA, or future firmware/QTEE change alters `CVMDeviceUniqueKey`, the QTEE-bound keyslot will no longer unlock without that fallback.
