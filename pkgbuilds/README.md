# Device packages

Everything asphalt (Legion Y700 Gen 2) needs beyond stock Arch Linux ARM, as pacman packages: nothing is
hand-copied into `/usr/local` or `/etc`. `scripts/build-rootfs.sh` installs every
`out/*.pkg.tar.*` into the image with `pacman -U` after the stock packages; on a running
system `pacman -U out/*.pkg.tar.*` updates them.

| package | what | source |
|---|---|---|
| `asphalt-device-support` | daemons, units, udev, UCM, WirePlumber, tuned, haptics, sensors glue (`../rootfs`) | this repo |
| `asphalt-firmware` | device firmware + SSC sensor configs | `../../asphalt-firmware` |
| `linux-asphalt` | modules (+ Image, DTBs, boot images for reference) of one kernel build | a `build-kernel.sh` output dir |
| `qrtr`, `pd-mapper` | QRTR library/tools, protection-domain mapper | upstream, pinned |
| `hexagonrpc` | FastRPC server for the sensor DSP (+ local changes) | upstream + patch |
| `sensh` | SSC sensor shell + `sscregistrygen` (+ local changes) | upstream + patches |
| `qcom-va-driver` | VA-API on Iris (Brave, mpv) | radxa-pkg, pinned |
| `hyprgrass` | Hyprland touch gestures, pinned (Lua config API) | upstream + wf-touch submodule |
| `hypr-osk-popup` | Hyprland plugin: GTK4 popovers (rename, search) survive the on-screen keyboard | this repo |
| `libcamera` | Arch's libcamera + sensor helpers (below) | Arch PKGBUILD + patches |
| `asphalt-slot` | **opt-in**: switch the A/B slot from Linux (power menu "To Android") | this repo |
| `asphalt-face` | **opt-in**: 2D face unlock for the asphalt-shell lock screen (`asphalt-face enroll`); a photo can fool it | this repo + opencv_zoo models (hyprland (or with greeter) only)|
| `asphalt-qtee-luks` | **opt-in**: hardware-bound LUKS2 key derivation via QTEE `CVMDeviceUniqueKey` (`/dev/tee0`) | this repo + pinned `qualcomm/quic-teec` (note: this is completely optional)|
| `asphalt-gatekeeper` | **opt-in**: hardware-enforced PIN throttling via `keymaster64` + UFS RPMB (`/dev/qseecom_lite`) | this repo (note: this is completely optional, and highly against to use)|

Build them all on aarch64 Arch Linux ARM (the tablet, or a clean ALARM chroot) as root:

```
sudo scripts/build-packages.sh --kernel ../bringup-artifacts/<build>   # all, in dependency order
sudo scripts/build-packages.sh sensh hexagonrpc                         # just these
```

Notes:
- **`asphalt-slot` is opt-in**: never built by default or installed into the image. Build it by
  name (`build-packages.sh asphalt-slot`), then `pacman -U out/opt-in/asphalt-slot-*`. It makes
  the same GPT edits as `fastboot --set-active`, however, this tool come with risks,
  as it only tested on ZUI 17.0.373, so if you're unsure or didn't want to take the risk **DO NOT** use it
  see [Readme](./asphalt-slot/README.md) for more information
  `systemctl enable asphalt-slot-mark-successful` marks each good boot successful, so ABL
  stops counting down retries on the Linux slot.
- **Services aren't enabled on install** (Arch convention). The image enables the set in
  `/usr/lib/systemd/system-preset/80-asphalt.preset`; on an existing system run the
  `systemctl preset ...` line the package prints.
- **tuned-ppd** only reads `/etc/tuned/ppd.conf`, which belongs to `tuned-ppd`: the asphalt
  mapping ships as `/usr/share/asphalt/tuned-ppd.conf`; build-rootfs copies it over.
- **hyprgrass and hypr-osk-popup depend on the exact `hyprland` version it was built with**, so pacman refuses
  a Hyprland update until hyprgrass is rebuilt (`build-packages.sh hyprgrass`, then update
  both together). Its `/usr/lib/hyprgrass/libhyprgrass.json` records the ABI hash it was
  built for, to compare with `hyprctl version -j` before loading it.
- **linux-asphalt doesn't flash anything.** ABL boots the boot/vendor_boot partitions, so a
  new kernel still means flashing that build's `flash/*.img`; the package keeps the modules
  in step with it.

## libcamera

Arch's `libcamera` 0.7.2-4 split package plus the sensor helpers / sensor properties for
ov13b10, s5k4h7 and sc202cs (`../patches/libcamera`, symlinked here). Docs, qcam, tests,
python and gstreamer are left out to keep makedepends small; the package names match Arch's,
so `pipewire-libcamera` and friends stay happy.

```
cd pkgbuilds/libcamera
makepkg -sf            # ~3 min on the tablet
sudo pacman -U libcamera-*.pkg.tar.* libcamera-ipa-*.pkg.tar.* libcamera-tools-*.pkg.tar.*
cp *.pkg.tar.* ../out/
```

Notes:
- `pkgrel=4.1` sorts above Arch's `4`; an Arch rebuild to `-5` replaces it, so rebuild (or add
  the three names to `IgnorePkg`) after such an update.
- `-D werror=false`: GCC 16 trips `-Warray-bounds` inside libstdc++'s std::mutex.
- `-D rpi-awb-nn=disabled`: `arch-meson` enables every auto feature; this one needs tensorflow-lite.
- Colour tuning (CCMs) is separate: `rootfs/etc/libcamera/ipa/simple/*.yaml`, picked up by
  stock and patched libcamera alike.
