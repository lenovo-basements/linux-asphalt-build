# asphalt-gatekeeper (opt-in)

Hardware-enforced PIN/passphrase enrollment and rate-limiting backed by QTEE `keymaster64` (built-in Gatekeeper) and UFS RPMB on `asphalt` (SM8475).

Even if someone images rootfs or tampers with Linux userspace/timers, QTEE enforces exponential wrong-attempt lockouts (e.g. 30s after 5 wrong guesses) inside the UFS RPMB replay-protected partition.

## Components

- `qseecom_lite.ko` (`qseecom_lite/qseecom_lite.c`): out-of-tree kernel module exposing `/dev/qseecom_lite` (`0600`, `CAP_SYS_ADMIN` required). It registers legacy `TZ_SVC_LISTENER` buffers (`RPMB 0x2000`, `FILE 0x0a`) with QTEE and relays synchronous `APP_SEND` / `LISTENER_RESP` steps to userspace.
- `/usr/bin/asphalt-gatekeeper`: hardened CLI that forwards authenticated RPMB requests (`0x0002`, `0x0004` reads; `0x0003` MAC-signed writes only — `0x0001` Key Program is hard-blocked) to `/dev/bsg/<host>:0:0:49476`.

## Build

1. Build `asphalt-gatekeeper`:
   ```sh
   sudo scripts/build-packages.sh asphalt-gatekeeper
   sudo pacman -U pkgbuilds/out/opt-in/asphalt-gatekeeper-*.pkg.tar.*
   ```
2. Cross-compile `qseecom_lite.ko` against your built kernel tree (adjust paths/toolchain for your build host):
   ```sh
   gmake -C <kbuild-dir> M="$PWD/pkgbuilds/asphalt-gatekeeper/qseecom_lite" ARCH=arm64 LLVM=1 modules
   ```
   Install into `/lib/modules/<uname -r>/extra/qseecom_lite.ko`, run `sudo depmod -a`, and load with `sudo modprobe qseecom_lite`.

## Usage

Default Gatekeeper UID is `0x4C494E58` (`"LINX"`). Override with `--uid <id>` if needed; `--uid 0` is explicitly refused to avoid colliding with Android Slot A's primary user (`uid=0`).

```sh
sudo modprobe qseecom_lite
sudo asphalt-gatekeeper status

# Enroll a PIN/passphrase (reads stdin; max 256 bytes, optional trailing newline stripped)
printf '12345678\n' | sudo asphalt-gatekeeper enroll --handle /var/lib/asphalt-gk.handle

# Verify (exit codes: 0 = OK, 2 = INVALID, 3 = RETRY <ms>, 1 = error)
printf '12345678\n' | sudo asphalt-gatekeeper verify --handle /var/lib/asphalt-gk.handle

# Remove the Linux Gatekeeper user entry from RPMB state
sudo asphalt-gatekeeper delete-user
```

### Pairing with `asphalt-qtee-luks` (Tier 1)

Have your screen-locker / boot unlocker verify the PIN first with `asphalt-gatekeeper verify --handle ...` (enforcing hardware RPMB rate-limiting), and only pass the PIN to `qtee-luks-key` once Gatekeeper returns `0` (`OK`). Gatekeeper's PIN can be short (6–8 digits) while UFS RPMB caps brute force, whereas `qtee-luks-key` keeps disk keys offline-bound to `CVMDeviceUniqueKey`.

## Android Slot A Isolation

- Always uses non-zero `--uid` (default `0x4C494E58`, refusing `0`).
- Never calls `GK_NEW_DELETE_ALL_USERS` (only per-UID `GK_NEW_DELETE_USER`).
- Hard-blocks JEDEC `0x0001` (RPMB Key Program) and never touches Android's `/mnt/vendor/persist`.
