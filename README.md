# betterpa2q

**Linux on the Samsung Galaxy S25+**: SM-S936B, codename *pa2q*, Snapdragon 8
Elite (SM8750, "sun").

The phone runs [omamobile](https://github.com/derekross/omamobile) (Omarchy
with Hyprland and a phone shell) on Arch Linux ARM, on Samsung's own kernel
and Qualcomm's vendor drivers. Wi-Fi, LTE data, sound, Bluetooth and incoming
calls work. The call microphone and the cameras don't work yet.

There is no image to flash. This repo has the kernel additions, the tools,
services and shims installed on the phone, and notes on how each part was
made to work, including what failed along the way. Android stays installed
next to Linux, and you switch between them from either side.

## Status

| Area | State |
|---|---|
| Display | Works: 1080x2340 at 120 Hz, screen off and on, boot logo from ~1 s |
| Touch | Works; a 4-finger double tap rotates (no auto-rotate) |
| GPU | Adreno 830: Turnip on KGSL, OpenGL ES 3.2 through zink |
| Wi-Fi, Bluetooth | Work |
| Sound | Speaker and internal mic, through the vendor DSP (PipeWire sink and source) |
| Mobile data | LTE, IPv4, connects at boot; Wi-Fi stays the default route |
| Calls | Incoming calls connect on LTE (CS fallback to 3G) and you hear the caller. Your mic doesn't reach them yet and nothing rings. Outgoing calls untested. No VoLTE |
| SMS | Receiving works; sending untested |
| Battery | Android's SoC tuning and power profiles; ~130 mA idle with the screen off |
| Charging | Works |
| Torch | Double press of the power key |
| USB-C docks | Picture and TV sound (checked under Plasma) |
| Cameras | No frame yet: the vendor HAL configures the rear camera, then crashes in Samsung's autofocus library |
| Sensors | No (accelerometer in progress) |

## How it works

- **Kernel:** Samsung's 6.6 GKI kernel, built from source (the
  `android_kernel_samsung_sm8750` fork, recipes in [`kernel/`](kernel/)) so
  that Samsung's prebuilt vendor modules load. Its `module_layout` CRC has to
  match theirs. Additions: `splashcon` (the boot logo, or the kernel log, on
  the panel before the display driver loads), `gh_wdt_tame` (the hypervisor
  watchdog), and a module that adds the digital mic routes the sound card
  lacks.
- **Boot:** Linux has its own `boot`, `vendor_boot` and `dtbo` images and its
  root on its own partition. There is no bootloader menu, so
  [`device/boot-switch`](device/boot-switch) on Linux and the
  [ELITa Manager](manager/README.md) app on Android (root needed) write the
  other system's images and reboot.
- **Android's vendor programs:** much of the hardware is only driven by
  Android binaries: the audio DSP graphs (AGM, PAL), the TrustZone services
  the modem needs, the camera HAL. [`device/pmos-adroot.sh`](device/pmos-adroot.sh)
  assembles a small bionic root at `/opt/adroot` from Android's own system and
  vendor partitions, mounted read-only, and those programs run there.
  Preloaded shims stand in for what Android's framework would provide
  (binder services, properties, the user IDs they expect, read-only RPMB)
  or work around their assumptions. Linux services connect them to PipeWire,
  ModemManager and NetworkManager.
- **Desktop:** omamobile, installed on the existing Arch system by
  [`device/omamobile-pa2q-setup`](device/omamobile-pa2q-setup), with a
  patched Settings app and Hyprland rebuilt from omamobile's package.

## Documentation

- [Kernel, boot and device facts](docs/kernel-and-boot.md): partitions,
  kernel build, boot logo, serial console, watchdog, safe module testing
- [Desktop: omamobile](docs/desktop.md): setup, packages, display, keyboard,
  browser, apps, Settings app
- [Modem and LTE data](docs/modem-and-data.md): licence and RF bring-up,
  IPA and rmnet, ModemManager fixes
- [Calls, SMS and call audio](docs/telephony.md): CS fallback, why there's
  no VoLTE, the PAL voice-call stream, where the uplink stands
- [Audio](docs/audio.md): speaker and mic through the vendor DSP
- [Power](docs/power.md): profiles, idle draw, thermal caps, torch
- [Wi-Fi, docks, Bluetooth, sensors, touch](docs/hardware.md)
- [Display and GPU](docs/display-gpu.md), with the full display
  investigation in [display-driver/FINDINGS.md](display-driver/FINDINGS.md)
- [Cameras](docs/cameras.md)
- [Retired setups](docs/history.md): Plasma crash recovery, Steam gaming mode
- [ELITa Manager](manager/README.md) and the
  [serial console](kernel/EARLYCON.md)

## Before you try any of this

- This works on the phone at a level that can brick it. Keep a known-good
  boot image and Download mode (Odin) recovery at hand.
- Back up the modem's partitions (EFS and friends) read-only first. Nothing
  can wind the RPMB write counter back, which is why the TrustZone service
  runs with a read-only RPMB shim here.
- Nothing here writes the bootloader, vbmeta or firmware partitions. Don't.
- Known ways to crash the phone, all in the docs: writing the modem
  remoteproc's `crash` file resets everything, and an rmnet link change
  without `IFLA_LINK` or a second open of `rmnet_ipa0` panics the kernel.
- `splashcon` and `gh_wdt_tame` are bring-up aids. A phone with no working
  watchdog can't recover from a hang by itself.
- Everything is specific to pa2q / SM8750: framebuffer address, panel
  geometry, partition offsets, SMCCC IDs.

## Repo layout

```
docs/            notes for each area (see Documentation)
kernel/          kernel additions and build recipes
  build-698-ns.sh           the running kernel's build (GKI, module-friendly)
  build-local.sh, build-pmos-local.sh   stock-config and pmOS-config builds
  splashcon.c, splashcon-logo/   panel output before msm_drm; the boot logo
  gh_wdt_tame.c             tames the Gunyah hypervisor watchdog (SMCCC)
  pa2q-dmic-routes/         adds the digital mic routes to the running card
  EARLYCON.md               serial console over the USB-C debug UART
  kconfig-hooks.diff, defconfig-*.patch   in-tree hooks and defconfig deltas
display-driver/  the display stack investigation and fixes (FINDINGS.md)
build/           display module build and deploy, symvers tools, boot watcher
manager/         ELITa Manager, the Android app that boots Linux
recovery/        loop-device helpers
device/          what is installed on the phone
  boot-switch               write the other OS's boot images and reboot
  pmos-adroot.sh            the bionic root for Android's vendor programs
  omamobile-pa2q-setup      omamobile on this Arch install
  omamobile-settings-pa2q.patch   Settings app: Wi-Fi, Bluetooth, mobile, sound, ...
  pa2q-cell-state           ModemManager's modem as omamobile's cellular state
  brave-origin-flags.conf   Brave flags that make pages draw correctly on this GPU
  pa2q-speaker-bridge       PipeWire sink and mic source through the vendor agmplay
  pa2q-mic-shim.c           mic capture inside the bridge's agmplay
  pa2q-ipa.c                IPA data pipes, mux channel and rmnet flags
  pa2q-mm-ipa-shim.c        ModemManager preload for rmnet_ipa0 and MM fixes
  tqftpserv-qrtr-node.patch tqftpserv fix for this kernel's QRTR name service
  pa2q-call-audio           call audio: ModemManager's calls -> PAL voice stream
  pa2q-callaudio-run, pa2q-callaudio.c   the voice stream in the vendor root
  pa2q-binder-shim.c        binder services in the vendor root
  pa2q-camtest.c            a frame from the vendor camera HAL (in progress)
  pa2q-qsee-root-shim.c, pa2q-rpmb-ro-shim.c   qseecomd: stays root, RPMB read-only
  pa2q-as-system-shim.c, pa2q-ssgtzd-run       ssgtzd and qwesd as Android's system user
  pa2q-rpmb-read.py         read-only RPMB reader
  pa2q-postboot             Android's post-boot SoC tuning
  pa2q-ppd-walt-shim.c      power-profiles-daemon keeps the WALT governor
  pmos-thermald             thermal caps
  pa2q-torch, pa2q-omamobile-keys   torch on a power key double press
  systemd/                  the units for all of the above
```

## Credits

- [omamobile](https://github.com/derekross/omamobile) by Derek Ross, on
  [Omarchy](https://omarchy.org); Mesa's Turnip; ModemManager,
  NetworkManager, rmtfs and tqftpserv; postmarketOS, where this started.
- Samsung's and Qualcomm's binaries are not in this repo. They're read from
  the phone's own partitions.
- Not legal, financial or warranty advice.
