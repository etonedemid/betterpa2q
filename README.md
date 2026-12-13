# pa2q-pmos — postmarketOS on the Galaxy S25+ (SM-S936B / SM8750 "sun")

Bring-up work-product and findings for running **postmarketOS** on the Samsung
Galaxy S25+ — codename **pa2q**, SoC **SM8750 / "sun"**, panel
**PA2_S6E3HAF_AMB666FM03**: KDE Plasma on Samsung's own kernel and vendor drivers.

This repo is **not** the kernel tree. It collects the source changes, build
recipes, on-device tools, and the investigation notes that
together make the device boot pmOS. The kernel source itself lives in the
`android_kernel_samsung_sm8750` fork; the pmOS-specific additions are mirrored
here under [`kernel/`](kernel/) so the whole picture is in one place.

---

## Status at a glance

- Wi-Fi - yes
- Display - yes, omamobile (Omarchy + Hyprland) since 2026-12-12, KDE Plasma before; autologin, screen off/on works (needs `debugcc_sun`, see below)
- GPU - yes, Adreno 830 via turnip (KGSL), OpenGL ES 3.2 via zink
- Audio - speaker yes (vendor AGM bridge to a PipeWire sink)
- USB dock - yes, HDMI too in gaming mode: plug and play, TV resolution, TV sound, touch off while docked (see below)
- Charging - yes, full support
- Power - Omarchy's power profiles (battery saver tile), Android's SoC post-boot tuning; screen-off idle ~130 mA (see Power below)
- Torch - double press of the power key (`pa2q-torch`, omamobile-keys wrapper; no lock)
- Boot screen - the Omarchy logo from ~1 s until Hyprland draws (splashcon, logo build); the kernel-log build is kept for debugging, and `/proc/last_kmsg` has the previous boot's log; no UART needed
- Bluetooth - yes (`pa2q-bt`, see below)
- Sensors / auto-rotate - no (4-finger double tap rotates)
- Cellular - LTE registers, no licence crash (opt-in, see the modem section); mobile data works (IPv4, autoconnects, Wi-Fi stays the default route)
- Calls - on LTE through CS fallback: an incoming call connects and the caller is heard in the earpiece; the mic doesn't reach them yet, nothing rings (see Telephony); SMS receive works
- Camera - no frame yet: the vendor HAL configures the rear camera in a chroot test, then crashes in Samsung's autofocus library (see Cameras)

---

## Repo layout

```
kernel/          pmOS-specific kernel additions + build recipes
  build-local.sh            stock-config kernel build (24-core host)
  build-pmos-local.sh       pmOS-config kernel build (rdinit, VT, devtmpfs, splash)
  build-698-ns.sh           k698 GKI "module-friendly" build (the running kernel)
  splashcon.c               kernel log on the panel before msm_drm (cont-splash FB)
  gh_wdt_tame.c             tame the Gunyah hypervisor watchdog (SMCCC)
  EARLYCON.md               serial console bring-up over the USB-C debug UART
  kconfig-hooks.diff        the in-tree Kconfig/Makefile hooks for the above
  defconfig-namespaces.patch, defconfig-sysvipc.patch   defconfig deltas

display-driver/  the display stack work
  sde_cesta.c               cesta mode2 non-fatal source change
  msm_gem_prime.c           the vmid-import path (candidate pmOS fix, documented)
  config/                   gki_sundisp.conf, gki_sundispconf.h (GKI-external config)
  FINDINGS.md               full display investigation + real root cause
  msm_drm-cesta-mode2.patch.md   the 4-byte binary patch of the stock module

build/           display module build/deploy scripts
  build-msmdrm.sh, deploy-msmdrm.sh

device/          on-device tools
  pa2q-gpu.sh               GPU env for Plasma (turnip KGSL ICD, zink)
  turnip-kgsl-*.patch       turnip fixes for KGSL presentation
  pa2q-speaker-bridge       PipeWire sink -> vendor agmplay
  pa2q-mic-shim.c           mic capture inside the bridge's agmplay
  pa2q-qsee-root-shim.c     keeps the vendor qseecomd root (no uid 1000 drop)
  pa2q-rpmb-ro-shim.c       qseecomd preload: RPMB and UFS queries read-only
  pa2q-as-system-shim.c     ssgtzd/qwesd preload: report uid 1000 (Android's system)
  pa2q-ssgtzd-run           start the vendor ssgtzd with its init sockets
  pa2q-rpmb-read.py         read-only RPMB reader: write counter, data dump
  pa2q-qms-wakelock-shim.c  qms preload: its property wait sleeps instead of spinning
  pa2q-ppd-walt-shim.c      power-profiles-daemon preload: keep the walt governor
  pa2q-postboot             Android's post-boot SoC tuning (deep idle, core_ctl, WALT)
  pa2q-wlan-ini             Wi-Fi ini without the firmware log stream
  pa2q-wifi-powersave.conf  NetworkManager: Wi-Fi power save on
  pmos-thermald             thermal caps through msm_performance's QoS request
  pa2q-torch                torch on/off/toggle (flash LED class + switch LED)
  pa2q-omamobile-keys       /usr/local/bin/omamobile-keys: power double press = torch, no lock
  79-pa2q-torch.rules       udev: group video may write the torch LEDs
  pa2q-ipa.c                IPA data pipes, mux channel and rmnet flags (netmgrd's job)
  systemd/pa2q-ipa.service  pa2q-ipa init once per boot, before ModemManager
  80-pa2q-qmapmux.rules     pa2q-ipa link on each new MM data link (qmapmux*)
  pa2q-rmnet.conf           modules-load.d: rmnet_core for MM's data links
  pa2q-mm-ipa-shim.c        ModemManager preload: rmnet_ipa0 driver/endpoints, qmapmux lower link,
                            keeps rmnet_ipa0 up, works around MM's netlink use-after-free
  tqftpserv-qrtr-node.patch tqftpserv fix for this kernel's QRTR name service
  pa2q-rotate-gesture       4-finger double tap rotates the screen
  pa2q-gamepad-desktop      gamepad as mouse/keys in Plasma
  dispcap                   capture the panel framebuffer
  00-pa2q-no-passwords.conf sshd drop-in: key logins only
  pa2q-call-audio           call audio: ModemManager's calls -> vendor PAL voice-call stream
  systemd/pa2q-call-audio.service
  pa2q-callaudio-run        runs pa2q-callaudio.so in the vendor chroot (own namespace, binderfs)
  pa2q-callaudio.c          the PAL voice-call stream; capture/tone tests, live control file
  pa2q-binder-shim.c        binder services in the vendor chroot (private binderfs, servicemanager)
  pa2q-camtest.c            a frame from the vendor camera HAL in the chroot (in progress)
  pa2q-cell-state           ModemManager's modem as omamobile's cellular quick-settings state
  brave-origin-flags.conf   Brave flags that make pages draw correctly on this GPU
```

---

## Device facts

- **SoC:** Qualcomm SM8750 "sun". **Panel:** PA2_S6E3HAF_AMB666FM03, 1440×3120,
  command-mode DSI, 120 Hz.
- **Running kernel:** `6.6.98-pd6ff1cd-abogkiS9380ZHUBCZF1-4k` (GKI 2.0), built
  from `k698` / `out-698ns`. `module_layout` CRC **`0x81972209`** — remember this
  number, it decides whether any vendor module will load.
- `CONFIG_MODVERSIONS=y`; `CONFIG_MODULE_SIG_PROTECT=y` but `SIG_FORCE` off, so
  foreign-signed / foreign-vermagic Samsung prebuilts load (GKI gates on
  `module_layout` + KMI CRCs, not the release string).
- **Partitions** (4K-logical GPT): `boot_a`=sda26, `vendor_boot_a`=sda28,
  `dtbo_a`=sda36, **`pmOS_root`=sda60**.
- **USB networking (pmOS):** CDC-NCM gadget, device `172.16.42.1`, host
  `172.16.42.2/24`. SSH in as `root`.
- **SSH hardening:** turn off password logins and update openssh, because of the
  [musl password bypass](https://alpinelinux.org/posts/2026-11-05-openssh-password-authentication-bypass/)
  (fixed in Alpine edge `10.6_p2-r0`). Your key must already be in
  `/root/.ssh/authorized_keys`. This updates only openssh, not the whole edge
  system:

  ```sh
  scp device/00-pa2q-no-passwords.conf root@172.16.42.1:/etc/ssh/sshd_config.d/
  ssh root@172.16.42.1 'apk upgrade -U $(apk info | grep ^openssh); sshd -t && rc-service sshd restart; sshd -T | grep -E "^(usepam|passwordauthentication) "'
  ```

  The last command should print `passwordauthentication no`.

### Boot

- pmOS boots from its own **`boot` / `vendor_boot` / `dtbo`** images; Samsung
  ignores the AOSP slot / BCB boot control, so slots are not used.
- **Boot trace:** until `boot-ok` (60 s into the default runlevel), a sysinit
  service rewrites `/var/log/boot-trace.log` every 2 s (dmesg + which OpenRC
  services are starting); the previous boot's is `boot-trace.log.prev`.
  `/proc/last_kmsg` only reaches ~0.7 s on this kernel, so this is where a hard
  hang shows up. A boot not confirmed by 240 s uptime stops petting the
  watchdog, so a hung phone resets itself.
- **Hang watcher (host):** `build/pmos-watch.sh --boot`; exits with a desktop
  alert on HUNG / RESET / DOWNLOAD.

---

## Kernel build

Toolchain is **mandatory**: AOSP **clang r510928** at `~/Desktop/Projects/phone-pmos/toolchains/clang-r510928`.
A distro clang silently drops `CFI_CLANG` / `SHADOW_CALL_STACK` and flips
`KASAN_HW_TAGS`→`KASAN_GENERIC`, which **breaks the GKI KMI** and stops Samsung's
prebuilt vendor modules from loading. The build scripts assert these configs are
present and abort otherwise.

- [`kernel/build-local.sh`](kernel/build-local.sh) — stock defconfig build.
- [`kernel/build-pmos-local.sh`](kernel/build-pmos-local.sh) — pmOS build; uses the
  pmaports config carrying the pmOS delta (`VT`, `DEVTMPFS_MOUNT`, `SPLASH_CONSOLE`,
  `rdinit=/pmos-init`, `PANIC_ON_OOPS` off).
- [`kernel/build-698-ns.sh`](kernel/build-698-ns.sh) — the **k698** build that
  produces the running kernel and a usable `Module.symvers` for out-of-tree modules.

> **The single most important build fact:** vendor modules must be built
> **versioned against `out-698ns/Module.symvers`** (`module_layout 0x81972209`).
> Building against `msm-kernel/out_sun` gives `module_layout 0x630748eb` and every
> module fails to load (`disagrees about version of symbol module_layout`) or, if
> built unversioned, hangs the SoC. See [display-driver/FINDINGS.md](display-driver/FINDINGS.md).

### `rdinit` is the only pmOS boot path

pmOS boots via `rdinit=` into the initramfs on internal storage; the display must
be grabbed early. `gh_wdt_tame` is required or the device resets ~20 s in.

---

## pmOS bring-up pieces

### Boot visibility with no UART — `splashcon`

The debug UART is behind a 619 kΩ USB-C SBU jig, so an early boot failure is
otherwise **completely silent**. [`kernel/splashcon.c`](kernel/splashcon.c) renders
the kernel log straight into the **bootloader's continuous-splash framebuffer**
(addr from the dtbo `cont_splash_region`, `0xfc800000`). The region has no
`no-map`, so it stays in the linear map — `ioremap()` WARNs and returns NULL — so
splashcon uses `phys_to_virt()` + `dcache_clean_poc()` after every update so the
display controller sees the stores. Enable with `CONFIG_SPLASH_CONSOLE`
(pa2q-specific; do not enable elsewhere).

#### `splashcon`: the logo build (since 2026-12-12)

The downstream tree, clang r510928 and the KMI baseline that built the running
kernel were lost with the old disk, so the logo is a patch of the existing
Image rather than a rebuild:
[`kernel/splashcon-logo/logo_thread.c`](kernel/splashcon-logo/logo_thread.c)
is a new body for `log_thread()` (fill the visible 1440x3120 with `#1a1b26`,
draw the 80x19-block wordmark at 10 px per block, flush, then idle until
stopped), and
[`patch-image.py`](kernel/splashcon-logo/patch-image.py)` KALLSYMS IN.img
OUT.img` compiles it, links it at `log_thread`'s address against the
kernel's own symbols (`/proc/kallsyms`, relative to `_text`) and writes it over
the old body in the boot image. Only those bytes change (1314 of them). It
keeps the entry address and the kCFI type hash before it (kthread() calls the
thread indirectly), is built with pac-ret like the kernel (the CPU has PAC, so
the boot-time PAC-to-SCS rewrite never runs), leaves x18 alone, and refuses an
Image whose `log_thread` doesn't start with `paciasp` or a body that doesn't
fit (630 of 1400 bytes). The region check is the original's, as compiled:
64-byte `struct page`, vmemmap base `0xfffffffe00000000`, `PG_reserved` = bit
14. `kernel/splashcon.c` (the text version) is unchanged, and so is its init:
it clears the buffer and starts the thread.

On the phone: `/var/lib/dualboot/pmos/boot-ns-heap.img` is now this build
(sha256 `ae389c20...`), so both `boot-switch pmos` and the Android side's
`pa2qctl.sh switch` (which hard-codes that name) write it;
`boot-ns-heap-text.img` next to it is the text-log kernel, for debugging a
boot. Recovery if a patched kernel
doesn't boot: Download mode, `heimdall flash --BOOT_A
backups/2026-12-12-arch/boot_a.img`.

### Serial console — `EARLYCON.md`

If you *do* have the UART jig: [`kernel/EARLYCON.md`](kernel/EARLYCON.md) documents
`earlycon=qcom_geni,0x00a9c000 keep_bootcon` (SM8750 uart7, 115200 8N1, **1.8 V**),
why `keep_bootcon` is required, the `CMDLINE_EXTEND` ordering, and the one real
bootloop risk (an unclocked SE MMIO read NoC-erroring).

### Taming the watchdog — `gh_wdt_tame`

XBL arms a Gunyah hypervisor watchdog before Linux starts. Android's
`gh_virt_wdt.ko` **warm-resets this device on probe** (deterministically), so it
can't be used — but then nothing pets the watchdog and the device resets ~20 s
into boot. [`kernel/gh_wdt_tame.c`](kernel/gh_wdt_tame.c) talks to the watchdog via
the SMCCC IDs recovered from disassembling `gh_virt_wdt.ko` (`SMC 0x86000005` w1=2
disable / 3 enable, `SMC 0x86000007` pet): it tries to disable, and falls back to
petting on a timer. Bring-up aid — it leaves the device with no working watchdog.

### Wi-Fi

Working: **CBC disabled in the dtbo**, MAC read from `/efs`, a `/vendor` symlink so
firmware paths resolve, and the modem brought up. (dtbo variant
`dtbo-noidlepc-nocbc.img`.)

### Audio — load order matters (the 2026-10-03/04 "boot loops")

`pmos-audio` → [`device/vendor-up.sh`](device/vendor-up.sh) `audio` brings up the
ADSP, the LPASS macros and `machine_dlkm`, then
[`device/pmos-audio-card.sh`](device/pmos-audio-card.sh) burns through
`qcom,max_defer_count` so the card registers with the missing codecs dummied.

**`wcd9xxx_dlkm` must be loaded, and `soc:vote_lpass_{core,audio}_hw` bound,
before any LPASS macro.** It carries `audio-ext-clk-up` (`qcom,audio-ref-clk`),
the provider of lpass-cdc's `lpass_core_hw_vote`/`lpass_audio_hw_vote` clocks.
`lpass_cdc_probe()` takes them once and treats *any* error, -EPROBE_DEFER
included, as "no vote". With modules.alias disabled, nothing loaded
`wcd9xxx_dlkm` until `machine_dlkm` pulled it in, so whenever fw_devlink had
stopped holding lpass-cdc back (its deferred-probe timeout fires ~25 s into
boot) lpass-cdc probed unvoted. The first VA-macro register access during card
registration then hit unpowered LPASS and **warm-reset the SoC** — every boot,
~41 s in, with the last log line `lpass_cdc_runtime_resume ... hw_vote 0,
audio_vote 0, core_clk_vote 0`. The same bring-up run by hand minutes later
usually survived, which is why it looked random. `vendor-up.sh` now loads it
first and refuses to register the card if the votes aren't bound.

`agm_server` waits for the card inside its supervised process
([`device/pa2q-agm-server`](device/pa2q-agm-server)), not in `start_pre`, so a
missing card no longer holds the default runlevel (and sshd) for 120 s.

### Audio - desktop sound (PipeWire) goes through the vendor agmplay

Verified by ear 2026-10-31. **The native AudioReach stack is silent**: the
open-source `agm_server` + libagm/gsl/acdb runs the whole graph (amp reaches
`TAS_POWER_ACTIVE`, data flows, no errors) but nothing comes out, with the same
ACDB, card-defs and KVs that work for the vendor `agmplay` in `/opt/adroot`.
Root cause unknown; `agm_server` and `pa2q-spkprot` are out of the default
runlevel so the two stacks don't fight over the DSP.

- [`device/50-pa2q-speaker.conf`](device/50-pa2q-speaker.conf)
  (`/etc/pipewire/pipewire.conf.d/`): the "Speaker" sink is a `pipe-tunnel`
  writing S16LE/48k/stereo into `/run/pa2q-speaker.fifo`. It never suspends:
  agmplay starved of data for a while stays silent afterwards.
- [`device/pa2q-speaker-bridge`](device/pa2q-speaker-bridge) (+ `.initd`, before
  sddm): prepends an endless WAV header and feeds the stream to the vendor
  `agmplay` (LL graph, MBDRC, ikv 1).
- **The speaker backend must run at 24 bit.** The vendor `backend_conf.xml`
  says 16; the TAS25xx tuning blob only configures the amps' TDM receiver for
  24 bit, so at 16 they play nothing - unless a 24-bit run earlier in the boot
  already set them up, which made this look intermittent. The bridge
  bind-mounts a copy with `bits="24" format="PCM_FORMAT_S24_LE"` (the explicit
  format is required, else the open fails with -EIO).
- No TI speaker-protection params / VI feedback on this path: keep volume
  moderate.
- Latency: the relay shrinks both FIFOs to 8 KiB (`F_SETPIPE_SZ`); with the
  default 64 KiB pipes the never-suspending sink kept them full and audio lagged
  by up to ~0.7 s.

### Audio - internal microphone (2026-12-12)

Two separate faults kept the mic silent:

- **The kernel card lacks the DMIC routes.** The DT's `qcom,audio-routing` has
  `TX DMICn <- Digital Micn`, `VA DMICn <- Digital Micn` and
  `Digital Micn <- VA MIC BIAS` (n = 0..5; `qcom,wcd-disabled`, so digital mics
  only), but the card that `pmos-audio-card.sh` forces up has none of them:
  the "Digital Mic" widgets on lpass-cdc have no paths. So DAPM never powers
  TX DMIC -> DEC -> TX_AIF1, the codec DMA delivers nothing, and every capture
  ends in `graph_read` -131 ("Captured 0 frames"). No error appears in the
  kernel log. [`kernel/pa2q-dmic-routes`](kernel/pa2q-dmic-routes) is a
  20-line module that adds the 18 routes to the running card
  (`snd_soc_dapm_add_routes`); see its `build.sh`.
- **A second vendor process captures nothing while agmplay plays.**
  `libagmclient` runs AGM in-process, so each tool has its own stack on the
  one DSP channel. [`device/pa2q-mic-shim.c`](device/pa2q-mic-shim.c),
  LD_PRELOADed into the bridge's agmplay from `/opt/adroot/pa2q-mic-shim.so`,
  records from a thread inside that process instead. It makes the vendor
  `agmcap`'s calls (read from its disassembly): `CODEC_DMA-LPAIF_RXTX-TX-3`,
  DEVICETX HANDSETMIC `0xA3000004`, STREAMTX PCM_RECORD `0xB1000001`,
  instance 1, AGM PCM 101, 48 kHz mono S16.
- [`device/50-pa2q-mic.conf`](device/50-pa2q-mic.conf): the "Microphone"
  source is a `pipe-tunnel` reading `/run/pa2q-mic.fifo`. The bridge
  bind-mounts that FIFO to `/opt/adroot/tmp/pa2q-mic.fifo`.
- **On demand:** pipe-tunnel reads its FIFO only while the source runs. The
  shim keeps the idle pipe full of silence and starts the DSP capture when
  the fill level drops. When the pipe stays full for 0.5 s (the app stopped),
  it stops the capture and the mic bias turns off. Its log is
  `/opt/adroot/tmp/pa2q-mic.log`.
- The bridge, after the card is up: `insmod
  /usr/local/lib/pa2q/pa2q_dmic_routes.ko`, then the handset-mic route from
  `mixer_paths.xml` (`TX DMIC MUX0` = DMIC1, `TX_AIF1_CAP Mixer DEC0` on,
  `TX_DEC0 Volume` 84 = 0 dB). The other mics: DMIC3 (DEC1) and DMIC5 (DEC2).
- No echo cancellation in the DSP (plain PCM_RECORD). Telegram and browsers
  run WebRTC's own AEC.
- Installed and tested 2026-12-12: with the speaker playing a 1 kHz tone
  (-12 dBFS, sink volume 0.85) the handset mic records it at RMS ~400
  (about -38 dBFS); at rest the floor is RMS 5. Two launch bugs on the way:
  the chroot's toybox `env` segfaults, so the bridge sets `LD_PRELOAD`
  through `/system/bin/sh -c`; and `get_device_media_config()` zeroes its
  config struct before copying the interface name in, so the name argument
  must not point into that struct.

### HDMI / USB-C docks - picture works (2026-11-08)

The kernel side always worked (alt mode via max77775, link training, HPD).
What blocked it: the bootloader's cmdline carries `video=DP-1:d`, which makes
DRM force DP-1 off. Probes always say "disconnected" and `drm_get_edid()`
returns nothing, so even a forced mode came up as 640x480 failsafe.
`sde-no-panic` now writes `detect` to `/sys/class/drm/card0-DP-1/status` at
boot, which clears the force. Gamescope 3.17 then switches by itself: plug a
dock and it moves to the TV at its EDID mode, unplug and it goes back to DSI-1.
Tested with a Nintendo Switch dock (057e:2003) on a Philips TV at 1080p60.

Docked mode, in `pa2q-gamescope-session` (polls DP-1 every 2 s):
- Gamescope keeps rendering at the phone's 1560x720 on the TV (letterboxed, a
  phone-shaped picture); Steam never asks for the TV size. The loop sets
  `GAMESCOPE_XWAYLAND_MODE_CONTROL` to the TV's preferred mode, and back to
  1560x720 on unplug.
- `pa2q-touch-rotate dock|undock` sets the touchscreen's input `inhibited`.

Unity games minimize (a 160x34 box in the corner) when the Steam guide opens:
Proton hides that focus loss only when Steam's gameoverlayrenderer.so is loaded,
and there is none for ARM. Launch option `WINE_IGNORE_FOCUS_HACK=1 %command%`
fixes it (set for Slime Rancher, 2026-11-08).

TV sound, in `pa2q-speaker-bridge`: while DP-1 is connected agmplay plays the
Speaker sink on `DISPLAY_PORT-RX-0` (DEVICERX HDMI_RX 0xA2000006, backend 24-bit
S24_3LE in the backend_conf overlay) instead of the speaker; a plug/unplug
kills agmplay and the loop restarts it on the other backend. The vendor
agmplay has no DisplayPort code, so it never sends
`PARAM_ID_DISPLAY_PORT_INTF_CFG` and the DSP fails `graph_start` (-131, seen
through a logdw socket in the chroot). [`device/pa2q-dp-shim.c`](device/pa2q-dp-shim.c),
LD_PRELOADed from `/opt/adroot/pa2q-dp-shim.so`, sends it before `pcm_open`
with the vendor libagmmixer's own helpers (build line in the file; Android
clang from `toolchains/`, no NDK).

### Bluetooth - works (2026-11-08)

BT is a WCN7850-class "kiwi" on **`ttyHS0`** (`898000.qcom,qup_uart`, the
4-wire UART with a wakeup byte). `ttyHS5` (`a9c000`) is an unrelated 2-wire
port. `btpower` (`soc:bt_kiwi`) powers the chip; firmware is
`hmtbtfw20.tlv`/`hmtnv20.bin` (board ID 0) in `/lib/firmware/qca`.
[`device/pa2q-bt`](device/pa2q-bt) (OpenRC service `pa2q-bt`, before
`bluetooth`) does the bring-up:

- The DT has no serdev node, so `btattach -P qca` is the only path. `hci_qca`
  needed two no-serdev fixes in `drivers/bluetooth/hci_qca.c`: chip type
  WCN7850, and a NULL `serdev` dereference in `qca_setup()`. That oops, with
  `panic_on_oops=1`, was the old "attaching hangs the SoC" (it was a panic and
  watchdog reboot, not the chip being off). Oper speed is 3.2M like Samsung's NVM.
- It holds the `msm_geni_serial` clock vote (ioctl `0x54ED`, as Android's HAL
  does). Without it the port autosuspends while the chip applies the NVM and
  the last NVM ack is lost (`QCA Failed to download NVM (-110)`).
- It power-cycles the chip via the `bt_power` rfkill first, so it starts in
  ROM at 115200.
- It sets the public address from EFS (`efs` partition,
  `bluetooth/bt_addr`, read-only mount). The NVM only has a placeholder, and
  without it the controller stays "unconfigured" (not in `btmgmt info`).

Rebuild the module: `make O=out-698ns ... M=drivers/bluetooth
KBUILD_EXTRA_SYMBOLS=$PWD/out-698ns/net/bluetooth/Module.symvers modules` in
`k698` (same flags as `kernel/build-local.sh`).

---

## Power - profiles, idle draw, torch (2026-12-13)

Battery draw went from ~1.34 A (screen off, 65 C, "4.9 h left") to ~130 mA
(37 C, ~30 h) in one night. The steps, in order of size:

- **qms spun a core at 100%** (since the licence chain, 2026-12-12): its
  first Android wake lock asks binder's service manager, which waits for the
  property `servicemanager.ready`; there's no property service in the
  chroot and bionic's wait returns at once. `pa2q-qms-wakelock-shim.so`
  makes that wait sleep (1 s rounds). Letting the thread through instead
  (no-op wake locks) makes qms open `/dev/binder` as uid 1001 and abort.
- **The SoC's post-boot tuning never ran.** Android's init runs
  `init.kernel.post_boot-sun_default_6_2.sh` after boot; Arch didn't, so the
  kernel's boot defaults stayed: `qcom_lpm` `sleep_disabled=1` (cores never
  power-collapse: 0% in the deep idle state, 88% after) and `walt`
  `sched_boost=1`. [`device/pa2q-postboot`](device/pa2q-postboot)
  (`pa2q-postboot.service`) applies the script's values unchanged (core_ctl,
  WALT, walt governor, bus/LLCC/DDR monitors), minus its Android-only parts.
  313 -> 195 mA.
- **Wi-Fi power save** was off (Omarchy's `omarchy-wifi-powersave.conf`, for
  laptops): `pa2q-wifi-powersave.conf` turns it back on. 195 -> 126 mA;
  gateway pings 20-55 ms.
- **Wi-Fi firmware log stream:** the firmware sent its debug log to the host
  for Android's `cnss_diag`; with no listener every message failed and logged
  "send msg to cld80211 fails" (~20 lines/s, 81k a boot).
  [`device/pa2q-wlan-ini`](device/pa2q-wlan-ini) replaces the
  `/lib/firmware/.../WCNSS_qcom_cfg.ini` link with a copy plus
  `gEnablefwlog=0`. The driver's own log forwarding (app ids 28 and 17,
  ~5 lines/s) is still there.
- `pa2q-gamepad-desktop` scanned every process once a second even with no
  pad; now only while a pad is connected. ModemManager runs without `--debug`.

**Power profiles:** Omarchy's `omarchy-power-profiles-daemon` (its cpufreq
driver handles this SoC's `scmi` policies): power-saver caps both clusters at
60% (2.23 / 2.65 GHz), balanced and performance are uncapped (the same here).
The quick-settings Battery saver tile and Omarchy's menu use it. Its driver
puts every policy on `schedutil`; [`device/pa2q-ppd-walt-shim.c`](device/pa2q-ppd-walt-shim.c)
(drop-in `power-profiles-daemon.service.d/50-pa2q-walt.conf`) turns those
writes into `walt`, Qualcomm's governor that Android uses. Who writes what:
`scaling_max_freq` is the profiles'; `pmos-thermald` caps through
msm_performance's `cpu_max_freq`, a QoS request of its own (the kernel takes
the lower; "no limit" there is 2147483647, **0 caps at the minimum**);
`pa2q-clockd` touches CPU limits only while a game runs and puts them back.
`pa2q-sim.service` and ModemManager have `DefaultDependencies=no`: as
ordinary units multi-user.target waited ~70 s for the SIM, and the daemon
started after Omarchy's login step had given up on it.

Known: UPower says "on AC" on battery. Samsung's internal charger ICs
(`sec-direct-charger`, `max77775-charger`: type Unknown, always online) look
like line power to it, and it reads the scope only from sysfs, which they
lack (a udev `POWER_SUPPLY_SCOPE` does nothing). Omarchy then keeps one
profile choice (its "ac" one) instead of one per source.

**Torch:** [`device/pa2q-torch`](device/pa2q-torch) `on|off|toggle|status`.
Samsung's `/sys/class/camera/flash/rear_flash` (what Android's torch tile
uses) does nothing here: its camera flash controller isn't set up
("g_flash_ctrl handle is NULL"). So the LED class directly: `led:torch_2`
and `led:torch_3` to 250 mA, then `led:switch_2` to 1, because Qualcomm's
flash driver lights channels only through a switch LED. The driver runs the
four channels as one symmetric group and spreads the total over the switch's
mask (0xf): 125 mA each, 500 mA in all, as Samsung's.

The double press: [`device/pa2q-omamobile-keys`](device/pa2q-omamobile-keys)
is installed as `/usr/local/bin/omamobile-keys`, ahead of the packaged one in
Hyprland's PATH (phone.lua's binds run it by name). Everything but the power
key goes straight through. A short press's release waits until 450 ms after
its key-down before omamobile-keys acts on it, so a single press locks up to
~0.35 s later. A second press in that time cancels it and runs `pa2q-torch
toggle`, so a double press doesn't lock or touch the screen. The first press's
long-press timer is disarmed at its release. `79-pa2q-torch.rules` lets group
video write the three LEDs. The earlier evdev daemon (`pa2q-torch.service`)
is gone: two places deciding "double" could disagree.

**Panel:** dark, it really is off: omamobile-keys disables DPMS (DSI-1
`dpms` Off, connector disabled) and the backlight reports `bl_power` 4, at
~112 mA for the whole phone idle. Lit, nothing adapts: Hyprland runs
`1080x2340@120` all the time (`~/.config/hypr/monitors.lua`). The connector
has no `vrr_capable`, only Qualcomm's own AVR/qsync properties
(`avr_step_state`, `autorefresh`) that Android's composer drives, and the
LTPO low rates (80/60/48/30/24/10 Hz) are modes at 1440x3120 only (1080x2340
has 120 and 60).

---

## Desktop - omamobile (Omarchy + Hyprland), since 2026-12-12

Plasma and Steam are gone (full rootfs backup first:
`/var/backups/pre-omamobile-20261212.tar.zst`, plus
`backups/2026-12-12-arch/` on the PC). The phone runs
[omamobile](https://github.com/derekross/omamobile): Omarchy 4.5 with
Hyprland and the omamobile-shell, set up on this existing Arch install the
way omamobile's `tools/r8q-install` does it, by `device/omamobile-pa2q-setup
USER`. Everything it replaces goes to `/var/backups/pa2q-omamobile-setup/`.

- **Repos:** `[omamobile]` and `[omarchy]` before `[core]`, keys locally
  signed. Hyprland comes from neither: both builds needed the old
  `libhyprgraphics.so=6`. The phone runs omamobile's own Hyprland PKGBUILD
  rebuilt on the phone at 0.57.2 (`hyprland 0.57.2-4.1`, all six patches
  apply cleanly; Arch's `0.57.2-4` stays in the pacman cache). Its DPMS-retry
  patch is what makes the power key fast: with stock Hyprland the DPMS-off
  commit was refused while the lock screen was drawing, and the panel stayed
  lit 3.7 s; now it is off 1 s after the press.
- **Display:** DSI-1 at 1080x2340@120 (FHD+, a native panel mode), scale 2.25
  (`~/.config/hypr/monitors.lua`). Same one-compositor rule as before:
  never change mode, scale or rotation at runtime.
- **Hostname:** `ELITa` (since 2026-12-12; was `samsung-pa2q`). Reachable
  over Wi-Fi, or over the USB link at 172.16.42.1.
- **SSH:** sshd listens on USB and Wi-Fi with no firewall, so keys only
  (`00-pa2q-no-passwords.conf`, installed by `omamobile-pa2q-setup`; before
  2026-12-12 Arch accepted passwords).
- **GPU:** the KWin variables (zink on KGSL turnip via kmsro) in
  `~/.config/uwsm/env.d/50-pa2q-gpu`.
- **Login:** SDDM autologin into `omarchy.desktop`, no greeter. PIN lock pad (`~/.config/omamobile/credential` =
  `pin`, toggle `lock-keypad`). Lock-on-start is not enabled.
- **Boot logo:** the kernel draws it. `splashcon` in boot_a now puts the
  Omarchy logo (800 px wide, on `#1a1b26`, portrait) into the bootloader's
  splash buffer instead of the kernel log, and msm_drm keeps scanning that
  buffer out until Hyprland's first frame (see "`splashcon`: the logo build"
  below). Nothing else may draw in between, so Plymouth's boot splash is
  masked and `pa2q-bootlog` is disabled. Plymouth (omarchy theme) still shows
  the logo on reboot and power-off: plymouthd gets a faked `splash` command
  line, `--graphical-boot` and `plymouth.force-scale=1`, because the boot
  image's command line has `nosplash` and `console=null`. The vendor_boot
  ramdisk's `init_2nd.sh` renames `/usr/bin/plymouthd` to
  `plymouthd.disabled` on every boot (an old guard from when Plymouth held the
  panel with no way in), so the units run a copy at
  `/usr/local/lib/pa2q/plymouthd`, refreshed by
  `/etc/pacman.d/hooks/90-pa2q-plymouthd.hook`.
- **Omarchy migrations:** `omarchy-provision-user --first-install` marks all
  ~218 shipped migrations as applied in its last step. Its first run here
  stopped on a missing `mise`, so the shell later reported ~206 pending
  migrations (all upgrades for older installs). The setup script now marks
  them, and `finalize-user`, itself.
- **Packages Omarchy expects but an existing-Arch install skips** (they come
  from `/usr/share/omarchy/install/omarchy-base.packages`, not dependencies):
  `socat` (without it every `omarchy-shell` call failed with "not
  responding": no volume popup, lock checks timing out and slowing the power
  key), `qt6-imageformats` and `imagemagick` (WebP wallpapers), `mise`,
  `wl-clipboard`, `grim`/`slurp`, `starship`/`zoxide` and the rest of the
  CLI set. Left out on purpose: Docker, LibreOffice, printing, `ufw`,
  `fcitx5` (would compete with squeekboard), `wireless-regdb` (conflicts
  with the regulatory.db the Wi-Fi setup installs).
- **Brightness:** two backlight devices; Samsung's virtual lcd `panel` has
  max 0 and sorts first. `/usr/share/omarchy-platform/displays.conf` skips it
  for Omarchy, and `device/brightnessctl-wrapper` (as
  `/usr/local/bin/brightnessctl`) points device-less calls, such as the
  quick-settings slider's `--class=backlight`, at `panel0-backlight`.
- **Home swipe:** omamobile sent any swipe over 120 px to recent apps, and a
  thumb swipe here is 230-520 px, so nothing went home.
  `device/omamobile-swipe-patch` (re-applied after every omamobile-shell
  upgrade by `device/90-pa2q-omamobile-swipe.hook`): release goes home;
  pausing, or a slide past 400 px (~40% of the screen), opens recents.
- **Sound:** Android rewrote `system_a` inside super as ext4 (same offset),
  so `pmos-adroot.sh`'s `mount -t erofs` failed and the vendor audio root
  never came up. It now mounts erofs or ext4 (`ro,noload`).
  `device/lpdump.py` dumps super's partition layout to check offsets.
- **USB network:** dnsmasq on usb0 now offers .2-.9 with leases kept in memory
  (`device/pa2q-usbnet-10-dhcp-range.conf`): the PC's gadget MAC changes
  every boot and the single saved lease blocked it for an hour.
- **Browser and agents:** Brave Origin (same version as the PC) with the PC
  profile copied and its "Brave Safe Storage" key moved from KWallet to the
  phone's gnome-keyring, so logins carry over; it is Omarchy's default
  browser, which the web apps (Google Messages, YouTube) use.
  Claude Code from `[omarchy]` with the PC's login, set as the default agent.
  opencode talks to a model self-hosted on the PC over HTTPS (its Caddy
  internal CA trusted on the phone, `NODE_EXTRA_CA_CERTS` in uwsm env).
  **Rendering (2026-12-13):** with Chromium's defaults on this GPU, pages
  drew with missing or smeared text (GPU rasterization's glyph cache); with
  text on the CPU, ANGLE on desktop GL (through zink) dropped layer
  backgrounds and ANGLE on Vulkan left magenta blocks. ANGLE on GLES draws
  everything: `~/.config/brave-origin-flags.conf`
  ([`device/brave-origin-flags.conf`](device/brave-origin-flags.conf)) has
  `--disable-gpu-rasterization --use-angle=gles-egl`. Checked on YouTube
  (header, filter chips, titles, side menu).
- **Discord Phoenix:** not possible here. Discord ships no ARM64 Linux build
  (its download API returns x64 for `arch=arm64`), and Phoenix is a switch
  inside that app. The Discord web app in Brave was unusable on the phone, so
  Discord is **Dissent** (`so.libdb.dissent` from Flathub, GTK4/libadwaita,
  fits the screen); the web app's launcher is kept in
  `~/.local/share/pa2q-hidden-apps/`. Its login is a Secret Service item
  (service `so.libdb.dissent.secrets`, username `account`) that go-keyring
  always puts in the **login** collection, not Omarchy's passwordless
  default one; SDDM autologin can't unlock that collection, so after a boot
  Dissent asks for the login keyring's password once. The PC's token went in
  with `secret-tool store --collection=/org/freedesktop/secrets/collection/login`
  (stdin, never on a command line).
- **Chat apps in the background:** Telegram and Dissent start hidden at login
  (`device/autostart-chat.lua`, appended to `~/.config/hypr/autostart.lua`)
  and stay connected with their window closed; the launcher shows them
  again. omamobile's bar has no tray, so nothing owned
  `org.kde.StatusNotifierWatcher` and Telegram quit on close;
  [`device/pa2q-sni-watcher`](device/pa2q-sni-watcher) (systemd user unit +
  D-Bus activation) owns it with no visible tray. Dissent runs as a
  GApplication service (`--gapplication-service`) and holds itself while
  logged in; its own "Start on Login" needs the Background portal, which only
  GNOME's portal backend provides.
- **Flatpak GPU:** Flathub's Mesa has no KGSL Turnip and the sandbox has no
  `/dev/kgsl-3d0`, so Dissent first rendered on lavapipe (CPU) and was slow.
  Setup copies the host's KGSL Turnip and the two SPIRV-Tools libraries it
  needs (everything else is in the GNOME 51 runtime) to `/opt/pa2q-vk`, with
  an `$ORIGIN` rpath and its own ICD JSON, and gives Dissent `devices=all`,
  that folder read-only and the same `VK_*`/`TU_*` variables as host apps
  (`flatpak override`, `/var/lib/flatpak/overrides/so.libdb.dissent`). Rerun
  setup after rebuilding Turnip; other Flatpak apps need the same override.
- **Telegram:** `telegram-desktop` from ALARM. 7.4.1-2 was built against
  libjxl 0.12 while the repo ships 0.13, so it wouldn't start; setup copies
  the 0.12 libraries from pacman's cache (signature checked) to
  `/usr/local/lib/pa2q-compat` (`/etc/ld.so.conf.d/pa2q-compat.conf`). Drop
  both once ALARM rebuilds telegram-desktop.
- **Keyboard:** squeekboard with omamobile's layouts plus a 1-0 row the same
  height as the letter keys (US and Russian; `device/squeekboard-numrow`
  writes the user's own copies, so omamobile updates to those two layouts
  don't reach them), and 1.4x taller in portrait
  (`sm.puri.Squeekboard scale-in-vertical-screen-orientation`).
- **Not done yet:** the call mic and ringing (see Telephony below), cameras.
- **Settings app (2026-12-12):** a local build, `omamobile-settings
  0.1.4-1.1`, adds Wi-Fi, Bluetooth, Mobile network, Sound,
  Notifications, Appearance, Battery, Storage, Keyboard and language,
  Date and time, Security and System pages to upstream's Display and About.
  The change is `device/omamobile-settings-pa2q.patch`, against
  derekross/omamobile e698a36 (`packages/omamobile-settings`). Build it on
  the phone as the desktop user with `makepkg` (about a minute, tests
  included), then `pacman -U` the package.
  - Each page has a bash backend in `/usr/lib/omamobile-settings/backends`.
    Free text such as a Wi-Fi password or a PIN reaches the backend on
    stdin, never on a command line. A new secured Wi-Fi network is added
    through NetworkManager's D-Bus API.
  - What this phone declares, in `device/omamobile/` (installed by
    `omamobile-pa2q-setup` into `/usr/share/omamobile/`):
    - `charge-limit.conf`: the charge limit writes Samsung's
      `batt_full_capacity` (Android's "Protect battery"; 0 means no
      limit). `omamobile-charge-limit-apply.service` reapplies the saved
      value at boot.
    - `boot-ok.conf`: Restart and Power off are refused until
      `/run/pmos-boot-ok` exists, so the boot counter never sees an
      unfinished boot.
    - `other-os.conf`: "Restart into Android" runs
      `pkexec boot-switch android`, the same action as the desktop icon.
  - Testing backends over SSH: run them through the user's systemd
    manager (`systemd-run --machine=etonedemid@.host --user --pipe --wait`).
    polkit counts that as the active session. `sudo -u` from an SSH shell
    is not, so NetworkManager and timedated changes get refused.
- **Modem (in progress):** EFS read-only backup in
  `backups/2026-12-12-efs/` on the PC (modemst1/2, fsg, fsc; rmtfs serves
  copies in `/var/lib/rmtfs`, never the partitions). This rmtfs build only
  knows `*-mpss-pas` / `*-mss-pil` remoteproc names, so `-s` exited ("Failed
  to get rprocfd") before the modem was ever started; `vendor-up.sh` now runs
  it without `-s` and starts `4080000.remoteproc-mss` through sysfs: the modem
  comes up with ~73 QMI services (DMS, NAS, WDS, UIM...). ModemManager finds
  it (`qcom-soc` plugin) but drops it: "Failed to find a net port", because
  data goes through IPA and `rmnet_ipa0` only exists once `ipanetm` (IPA late
  init) is loaded. `ipanetm` loaded after the modem is up hits a BUG() in
  `ipa3_q6_clnt_svc_arrive` (panic); for the order that works see "Arch,
  2026-12-12" below. ModemManager runs with `--debug` for now
  (`/etc/systemd/system/ModemManager.service.d/90-pa2q-debug.conf`).
- **Android's bring-up (captured 2026-12-12)**, Evolution X GSI on the stock
  6.6.77 kernel, LTE data working (logs in `backups/2026-12-12-android-lte/`
  on the PC; the boot start came from a temporary KernelSU post-fs-data script
  that copied `dmesg` and `/proc/sec_log` at ~8 s, because both rings wrap by
  then):
  - 3.19 s: `ipam` probes, and **loads the IPA firmware itself**:
    `request_firmware("ipa_fws.mdt")` (DT `firmware-names = "ipa_fws"`,
    `pas-ids = 0xf`) → `qcom_mdt_load` into `ipa_fw_region` → PAS auth.
    3.22 s "IPA FW loaded successfully", "IPA driver initialization was
    successful", then `ipanetm`'s `rmnet_ipa` finishes. Android's
    `firmware_class.path` is `/vendor/firmware_mnt/image` = **apnhlos_a**
    (sda22, vfat), which holds `ipa_fws.mdt` + `.b00`-`.b04`.
  - 3.6 s / 8.6 s: `ipacm` (holds `/dev/ipa`; it does not trigger the load).
  - 8.5 s: pd-mapper, pm-service, rmt_storage, tftp_server; 8.73 s pm-service
    powers the modem (IPA gets BEFORE_POWERUP), 10.19 s modem up, rmt_storage
    serves modem_fs1/fs2/fsg (and writes fs1), 10.53 s
    `QMI_IPA_INIT_MODEM_DRIVER_REQ`, 10.56 s response: handshake done.
  - The modem writes `server_check.txt` over TFTP each boot.
- **Arch, 2026-12-12 (after the capture):** IPA firmware was never the
  problem: Arch loads `ipa_fws` at ~17 s like Android. What it took, in order:
  - **rmtfs must outlive boot:** started in the background from
    `vendor-up.sh`, it died with `pa2q-wifi.service`'s cgroup at ~32 s. Now
    its own unit, `pa2q-rmtfs.service`.
  - **`ipanetm` before the modem's first start** (`vendor-up.sh modem`), as
    on Android: IPA sees the power-up and `QMI_IPA_INIT_MODEM_DRIVER` gets its
    response; `rmnet_ipa0` appears. Never test this with a modem stop/start:
    a restarted modem stalled ("DOG detects stalled initialization") twice.
    The old panic after that crash was a failed recovery: `modem.mdt` was
    only findable while `firmware_class.path` pointed at `modem-only/`. The
    modem files are now linked into `/lib/firmware`; a later modem crash
    recovered on its own (`remoteproc1: recovering`, no panic).
  - **TFTP server:** the modem reads its RF calibration and carrier config
    over TFTP while it starts (`/readonly/firmware/image/modem_pr/mcfg/...`,
    `modem_pr/so/rffe_*.mbn`, `modem_oem/qdsp6_oemsw.mbn`, from the modem_a
    partition). Without them it boots in **`offline`** for good and MM's
    enable fails ("Invalid transition"). `tqftpserv` is built on the phone
    from linux-msm/tqftpserv with
    [`device/tqftpserv-qrtr-node.patch`](device/tqftpserv-qrtr-node.patch):
    this kernel's QRTR name service drops announcements whose node field is
    0, which is what libqrtr's `qrtr_publish()` sends from an unbound socket
    (rmtfs only works because it binds port 14). Unit
    `pa2q-tqftpserv.service`. With the files served, the modem boots `online`.
  - **ModemManager:** `78-pa2q-mm-rmnet-ipa.rules` tags `rmnet_ipa0` (a
    virtual netdev, so the stock `DRIVERS=="ipa"` rule never matches);
    `ModemManager.service.d/50-pa2q-modem.conf` waits for the modem
    (`vendor-up.sh mm-wait`; probed alone first, `rmnet_ipa0` is dropped for
    good) and preloads [`device/pa2q-mm-ipa-shim.c`](device/pa2q-mm-ipa-shim.c),
    which reports driver `ipa` for `rmnet_ipa*` (data endpoint: embedded,
    interface 1) and answers MM's upstream-IPA sysfs reads
    `device/modem/{tx,rx}_endpoint_id` from rmnet_ipa3's
    `RMNET_IOCTL_GET_EP_PAIR` (consumer pipe 2, producer 24; MM's unit allows
    no AF_INET socket, so it uses netlink). MM then opens the DPM port, WDA
    answers, and the modem object is created (Android's RIL logs: ep_type 4,
    EPID 1, QMAPv5 aggregation, `rmnet_data*` on `rmnet_ipa0`). The shim
    also keeps `rmnet_ipa0` up and works around a ModemManager bug; see
    "Mobile data" below.
  - **SIM provisioning:** with the modem online the USIM shows `detected`
    but no primary GW session; MM started then fails the modem for good
    (`sim-missing`, "GW primary session index unknown"). On Android the RIL
    activates it. Here `pa2q-sim.service` (`vendor-up.sh sim`, ModemManager
    starts after it) does, once the licence chain below runs: `qmicli
    --uim-change-provisioning-session=...` with the card's own USIM AID.
  - **Licences (fixed 2026-12-12):** seconds after provisioning the modem
    used to crash, and again after every recovery (online mode and the
    session survive it): `rtsar_framework.c:3534: Smart Transmit License
    Check Failure Code (1, 1, 1)`. The licences are in TrustZone's PFM, whose
    store (persist `data/pfm/licenses/store_*`) is **rollback-protected by
    RPMB**: every QWES call made TZ read RPMB through qseecomd's RPMB
    listener, which had no device, and failed with error 20
    (`qwes_cli listfids` too). The licence chain, each daemon a unit in the
    vendor chroot with `PrivateMounts=yes`, in Android's order:
    `pa2q-timed` (time_daemon, `@time_genoff`; seeds the `ats_*` offsets) ->
    `pa2q-qseecomd` (listeners, **read-only RPMB**) -> `pa2q-ssgtzd`
    (QWES/sec_channel, the modem's MinkModemOpener; init sockets from
    `device/pa2q-ssgtzd-run`) -> `pa2q-qwesd` -> `pa2q-qms`, then
    `pa2q-sim`. Each `vendor-up.sh` case waits for the chroot and the
    previous daemon. With it: `listfids` lists 8 feature IDs, qwesd logs
    "Secure check license success", and after a cold boot the modem stays
    online and registers on LTE with no licence crash (soaked 5 min).
  - **Read-only RPMB:** qseecomd's namespace alone gets the RPMB well-known
    LU (`/dev/bsg/0:0:0:49476` bound at `/dev/0:0:0:49476`) and the UFS bsg
    node (`ufs-bsg0`, mknod'd there: the kernel has it, `/dev` doesn't;
    librpmb fails without it), `/dev/block/bootdevice` points at
    `1d84000.ufshc` so librpmb picks UFS, and
    [`device/pa2q-rpmb-ro-shim.c`](device/pa2q-rpmb-ro-shim.c) is preloaded:
    RPMB counter/data/config reads and UFS query reads pass; RPMB key
    programming, data write, result read and config write frames and UFS
    query writes (descriptor, attribute, flags) fail with EPERM before the
    ioctl; anything it can't identify latches it (every later SG_IO
    refused); block devices only open read-only. Log:
    `/run/pa2q-rpmb/shim.log`. It has a self-test against `/dev/null`
    (`PA2Q_RPMB_SELFTEST=1`); build line in its header, installed as
    `/opt/adroot/pa2q-rpmb-ro-shim.so` (qseecomd won't start without it). Seen so far: only data reads (type 0x0004) and
    3 descriptor reads, plus, once, 32 refused data writes to block 1560 (TZ's
    own area, not PFM's ~36182-37465) when qseecomd was restarted mid-boot.
    The RPMB write counter ([`device/pa2q-rpmb-read.py`](device/pa2q-rpmb-read.py) `counter`, read-only
    SG_IO) goes up ~9 per boot with nothing passing the shim: the boot
    firmware's own records (low blocks 16-1550), not this. Backups taken
    before RPMB was exposed: `backups/2026-12-12-pre-rpmb/` (persist, EFS,
    modemst, qweslicstore, storsec, ssd, ... images, the licence files, the
    16 MiB RPMB data and the counter, 19411; `SHA256SUMS`). No backup can
    wind the RPMB counter back.
  - **Restarting the modem:** never write the remoteproc debugfs `crash`
    file (`echo 2 > .../remoteproc1/crash` reset the whole phone);
    `qmicli --dms-set-operating-mode=reset` is accepted and does nothing.
    To load the RF configs, reboot with `/etc/pa2q-modem-online`.
  - **Opt-in:** `touch /etc/pa2q-modem-online` links the RF configs and
    enables the chain and `pa2q-sim`; without it the modem stays offline (RF
    off, stable, Wi-Fi fine).
  - **Mobile data (works since 2026-12-13).** Tuenti's APN is `tuenti.web`
    (user and password `internet`, from the modem's stored profile 1);
    NetworkManager connection `Tuenti`, autoconnect on. Wi-Fi stays the
    default route (metric 600, LTE 800). IPv4 only (IPv6: CallFailed, the
    APN's). After a reboot: ping and a 5 MB download (~46 Mbit/s) over
    `qmapmux0.0` with nothing done by hand. No IPACM and no netmgrd.
    - **Link:** `rmnet_core` (vendor module, `pa2q-rmnet.conf` in
      modules-load.d) gives MM its `rmnet` link type. MM adds `qmapmux0.N`
      on `rmnet_ipa0` and waits for it as the bearer's link port, which it
      recognises by a sysfs `lower_<dev>` entry. Qualcomm's rmnet_core makes
      none, so `pa2q-mm-ipa-shim.so` adds `lower_rmnet_ipa0` to qmapmux*
      directories (GIO reads them with opendir/readdir64 and statx()es each
      entry; realpath resolves it), and `78-pa2q-mm-rmnet-ipa.rules` tags
      `qmapmux*` like `rmnet_ipa0` so MM's filter lets it in ("virtual
      device" otherwise).
    - **IPA pipes:** [`device/pa2q-ipa.c`](device/pa2q-ipa.c) does
      netmgrd's part, with the values from the vendor's `netmgr_config.xml`
      (listitem "pakala" = SM8750) and the v2 ioctl structs from Qualcomm's
      uapi `msm_rmnet.h` (SM8650 kernel source):
      - `pa2q-ipa init` (`pa2q-ipa.service`, once per boot, after
        `pa2q-sim`, before ModemManager): hardware GRO on, then egress v2 (3
        pipes) and ingress v2 (4 pipes). Without it every uplink packet is
        dropped ("pipe is not valid"). The coalescing ingress pipe fails
        (status 1); the default WAN pipe is enough.
      - `pa2q-ipa link IFNAME` (`80-pa2q-qmapmux.rules`, when MM creates a
        link): ADD_MUX_CHANNEL, plus Qualcomm rmnet flags 0x31
        (deaggregation, coalescing, QMAPv5 downlink checksum header), set on
        the port (`rmnet_ipa0`).
      - **No uplink checksum header** (flag 0x40). The uplink pipe takes
        plain QMAP (`IPA_ENDP_INIT_HDR_2=0x200044`: 4-byte header, checksum
        offload off). With the v5 checksum header in front, IPA misreads
        every uplink packet, matches none of the modem's uplink rules, and
        routes it back to the AP's LAN pipe, where it is dropped. That looked
        like "uplink works, downlink doesn't": `hw_tx` counted every packet,
        and `lan_rx_excp[NONE]` in `/sys/kernel/debug/ipa/stats` rose by one
        for each, which I first took for replies. They were the uplink
        packets themselves (one LAN exception per TX packet, router
        solicitations included).
      - **Careful:** Qualcomm's `rmnet_changelink()` reads `IFLA_LINK`
        without checking for it. A flags change without one is a NULL
        dereference: the phone crashed and rebooted once (2026-12-13).
        pa2q-ipa sends it.
    - **`rmnet_ipa0` opens once per boot.** A second `ipa3_wwan_open()`
      hits the BUG in `napi_enable()` (closing leaves NAPI enabled), a
      kernel panic and reboot (twice on 2026-12-13). ModemManager sets its
      data interface down and up when it sets up the data format, on the
      first connect after a ModemManager restart. So `pa2q-mm-ipa-shim.so`
      turns a netlink "set `rmnet_ipa0` down" into "set up" while it is up
      (logged "pa2q: kept rmnet_ipa0 up"). MM's unit allows no AF_INET
      socket, so the check uses netlink. Never take `rmnet_ipa0` down by
      hand.
    - **ModemManager 1.24.2 bug:** `mm-netlink.c` `transaction_complete()`
      removes the transaction from its hash table, which frees it, then
      calls `tr->completion_fn` from the freed memory. MM segfaulted (pc
      0x30) right after "bringing main interface rmnet_ipa0 up" on some
      reconnects; the restarted MM then hit the panic above. The shim
      delays frees of 40-byte slices (`sizeof (Transaction)`) by 32, which
      keeps that read valid. Four connect cycles in a row passed after that.
    - Not needed: IPACM (it ran in the chroot, with a libbinder preload and
      a stub for its offload HAL registration, and sent the modem downlink
      filter rules; data didn't depend on it), and keeping a DPM client
      open (MM opens the port and releases the client at once; that's
      enough).
    - Not done: modem restart (SSR) recovery. The pipes would need
      `pa2q-ipa init` again.
- **Telephony (2026-12-13):** omamobile's `omatel` stack (Phone, Messages,
  `omatel-agent`) on ModemManager.
  - **Calls work on LTE through CS fallback**, as on an Android ROM without
    VoLTE: the modem is attached for circuit-switched service on LTE
    (`qmicli --nas-get-serving-system`: CS and PS attached) and drops to 3G
    for the call. The "Voice support: no" in `--nas-get-system-info` only
    means the network carries no voice on LTE itself. Tested with an
    incoming call: ringing-in, accepted, active in MM, the caller heard in
    the earpiece. Outgoing calls not tested yet.
  - **VoLTE is not possible here.** IMS lives in Samsung's Android IMS
    stack; the modem's QRTR services show only "IMS QMI Priv service" (77),
    no IMSA (`qmicli --imsa-*` fails with "Internal").
  - **SMS:** receiving works (a 2FA code arrived in Messages), but the stored
    sender was empty. Sending not tested.
  - **Contacts:** a Google Contacts vCard export, imported with
    `omaphone --import FILE.vcf` (a vdir in `~/.local/share/contacts/default/`).
  - Not done: ringing on an incoming call, the uplink (below), outgoing calls.
- **Call audio (2026-12-13; the caller hears nothing yet):**
  `pa2q-call-audio.service` ([`device/pa2q-call-audio`](device/pa2q-call-audio))
  watches ModemManager's calls. While one is active or held, it stops
  `pa2q-speaker-bridge` (its agmplay holds the DSP) and runs
  [`pa2q-callaudio-run`](device/pa2q-callaudio-run), which sets up the
  call's audio the way Android's audio HAL does: a `PAL_STREAM_VOICE_CALL`
  stream through the vendor PAL (`libar-pal.so`) in the vendor chroot. The
  ADSP then connects the modem's voice session to the earpiece and the mic;
  no call audio passes through Linux. The runner uses a private mount
  namespace (tmpfs `/data` and `/dev/socket`, a logd listener writing
  `/run/pa2q-callaudio.log`, a private binderfs with Android's
  servicemanager and `pa2q-binder-shim`) and preloads
  [`pa2q-callaudio.c`](device/pa2q-callaudio.c) into a bionic process.
  Earpiece by default; `speaker` in `/run/pa2q-call-audio/output` (mode
  0666) switches it, also during a call.
  - **Stream:** VSID `0x11C05000` (VOICEMMODE1), RX device 2 (handset), TX
    device 28 (handset mic), 48 kHz mono.
  - **Samsung's PAL is not Qualcomm's open-source one:** `struct pal_device`
    is 368 bytes (it already has the SM8850 header's trailing `addressV1`);
    with the SM8750 header's 348 bytes, PAL reads the second device from the
    wrong place ("Invalid num channels"). Device IDs are one higher than in
    the open-source enum (NONE 1, HANDSET 2, SPEAKER 3, IN_HANDSET_MIC 28,
    IN_TELEPHONY_RX 45), read from the library's name tables.
  - **Works:** the downlink, heard in the earpiece in a real call.
  - **Not yet: the uplink.** The other side hears nothing. What is known:
    - The mics work. A PAL deep-buffer capture of device 28 picks up a tone
      played on the speaker (RMS ~400, against ~3 in silence), and during
      the call the kernel log shows DMIC1/3/5, their decimators and the mic
      bias powered.
    - PAL builds the uplink graph Samsung's config gives a handset call with
      no custom key (`DeviceTX_Handset_Mic`, `DevicePP_Tx_Voice_ECNS`,
      `StreamTX_Voice_Call_Tx`).
    - Samsung's HAL never unmutes the call explicitly (it calls
      `pal_stream_set_mute(…, true)` only while the mic is muted). Its TX
      master mute and gain (`AudioEffect::SetVoiceTxControl`: module tag
      `0x0C000202`, param `0x08001036`, through `pal_gef_rw_param`) run in
      one mode only, and that module isn't in this graph.
    - Without a call, the in-call uplink capture
      (`PAL_STREAM_VOICE_CALL_RECORD`, device 45) reads exact zeros. That
      proves nothing: the voice graph only runs while the modem drives it.
    - Next: read the in-call uplink level during a real call
      (`PA2Q_REC=up` in a root-owned `/run/pa2q-call-audio/env` logs it)
      while the test tone plays, and change settings live.
  - **Test tools in `pa2q-callaudio.c`:** `PA2Q_REC=mic|up|down` logs a
    capture stream's level every half second, `PA2Q_TONE` plays a 1 kHz
    tone, `PA2Q_NOCALL=1` skips the call stream. Commands in
    `/run/pa2q-callaudio.d/ctl` (write a temporary file and `mv` it there)
    reach the running stream: `mute`, `vol`, `sp` (`pal_stream_set_param`),
    `gef` (`pal_gef_rw_param`), `tone`, `rec`. A SIGABRT handler logs a
    backtrace.
  - **Careful:** with PAL's info logging on (bit 1 of the exported
    `pal_log_lvl`, on by default), `ResourceManager::setParameter` looks up
    an effect's param ID in a name table that lacks Samsung's IDs, and
    `map::at` aborts the process; `pa2q-callaudio` clears the bit around
    `gef`. The vendor `pal_gef_rw_param` direction is 1 = write, 0 = read.
  - The speaker bridge and PAL can't share the DSP: with the bridge's
    agmplay running, a PAL capture fails.
- **Cameras (in progress):** [`pa2q-camtest.c`](device/pa2q-camtest.c) loads
  the vendor camera HAL (Qualcomm CamX, `camera.qcom.so`, HAL3) in the
  vendor chroot, without Android's camera provider or camera service.
  [`pa2q-binder-shim.c`](device/pa2q-binder-shim.c) gives it the binder
  services it looks up (a private binderfs, Android's servicemanager; the
  shim answers the property and SELinux calls). The CDSP has to run
  (`remoteproc2`, firmware from `apnhlos`). The rear camera (0) gets through
  stream configuration, then crashes in Samsung's phase-detect autofocus
  library (a null `pGetMetadata` callback); camera 1 aborts with "FORTIFY:
  fwrite: null FILE*". No frame yet.

## Display + GPU — how Plasma ran (before 2026-12-12)

- **`msm_drm` must load early** (`/etc/modules`, ~14 s): it adopts the
  bootloader's continuous splash (`cont_splash enabled in 1 of 1 display(s)`)
  and claims the panel rails. Loaded later, the regulator late-cleanup (~31 s)
  has already cut `panel_vci`/`panel_vdd3`, the adopted panel is dead, ESD
  recovery power-cycles it, and the broken panel-on sequence takes over. The
  module is the 6.6.98 from-source build from the BYI3 display source
  ([`build/build-msmdrm-byi3.sh`](build/build-msmdrm-byi3.sh)).
- [`device/sde-no-panic.initd`](device/sde-no-panic.initd) clears SDE's
  `panic_on_err` **before** sddm (it used to be a `local.d` script that ran
  after it).
- **One compositor, never a modeset:** SDDM autologins straight into Plasma
  (no greeter → session handover), and powerdevil's screen-off and
  auto-suspend are disabled (`TurnOffDisplayWhenIdle=false`,
  `AutoSuspendAction=0`). Don't change mode/rotation/scale at runtime.
- **GPU:** the display device has no GPU (the downstream SDE driver registers as
  DRM `msm` 1.4) and the Adreno is behind KGSL, which isn't DRM. Mesa's
  `kmsro` bridges them: scanout buffers are dumb buffers on `msm_drm` (so
  `msm_drm` never has to import a GPU buffer — the `vmid -22` issue below),
  rendering is **zink on turnip's KGSL backend**. The packaged turnip is built
  without KGSL, so a KGSL build (Mesa 26.1-devel +
  [`device/turnip-no-ubwc-modifier-on-kgsl.patch`](device/turnip-no-ubwc-modifier-on-kgsl.patch))
  is installed as its own ICD
  ([`device/freedreno_kgsl_icd.json`](device/freedreno_kgsl_icd.json)) and
  selected, with `MESA_LOADER_DRIVER_OVERRIDE=kmsro`, by
  [`device/pa2q-gpu.sh`](device/pa2q-gpu.sh) in
  `~/.config/plasma-workspace/env/`. KWin reports `zink Vulkan 1.4(Turnip
  Adreno (TM) 830)`, OpenGL ES 3.2.
- [`device/drmshot.py`](device/drmshot.py) screenshots whatever is being
  scanned out, straight from DRM (root; XR24/AR30/AB30 linear).

## Display - DPMS / wake: fixed by loading `debugcc_sun` (2026-10-31)

**Root cause of the black screen after any real panel off->on:** pmOS did not
load `debugcc_sun`, the driver for `soc:qcom,cc-debug`. That device is a
consumer of the display clock controller (`af00000`), and with
`fw_devlink.strict=1` a single unbound consumer blocks the controller's
`sync_state()` forever (`/sys/devices/platform/soc/af00000.clock-controller/state_synced`
stayed 0). Without `sync_state()` the clock driver never drops the votes it
took to keep the bootloader's splash clocks alive, so every DSI clock
(byte0/pclk0/esc0/mdp...) had one extra reference. At DPMS off they were never
really turned off (Android: 0, pmOS: 1, parked on XO), the PLL was then
reprogrammed underneath running RCGs, and the DSI could not put a single
packet on the link again: `dsi_ctrl_dma_cmd_wait_for_done Timeout`, panel
dead. The MDSS GDSC never collapsed for the same reason (`mode2 entry failed`).

Fix: `debugcc_sun` in `/etc/modules` (loaded at boot, like Android does). With
it, `gpu_cc`, `cam_cc` and `eva_cc` also finally reach `sync_state()`. No
driver change needed: the original `msm_drm.ko` survives repeated DPMS
cycles; the panel-on matches Android's timings (mafpc 20 ms, on-cmds 130 ms).
Debugging history: [display-driver/FINDINGS.md](display-driver/FINDINGS.md).

Check for the same trap elsewhere: any `.../state_synced` that is 0 on a
clock controller means some consumer never probed.

## GPU - A8xx community Turnip (built, not the default)

[`device/build-turnip-a8xx.sh`](device/build-turnip-a8xx.sh) builds the
Adreno 8xx Turnip the Android emulator drivers ship (Banners-Turnip A8xx
recipe: whitebelyash turnip/gen8 stack + WinNative A8xx fixes + Linux KGSL
patches, on Mesa main), natively for musl, plus our
[`turnip-no-ubwc-modifier-on-kgsl.patch`](device/turnip-no-ubwc-modifier-on-kgsl.patch)
and [`turnip-kgsl-khr-display-warn.patch`](device/turnip-kgsl-khr-display-warn.patch)
(upstream refuses the whole KGSL device if an app merely enables
VK_KHR_display; vulkaninfo does). Result: Mesa 27.0.0-devel, Adreno 830v1,
Vulkan 1.4.366. It is installed as `/etc/vulkan/icd.d/freedreno_a8xx_icd.json`
but the desktop was noticeably **slower** with it (2026-10-31), so
`pa2q-gpu.sh` keeps the Mesa 26.1 KGSL build. Not caused by GMEM being
disabled (`disable_gmem = False` for the 830).

`pa2q-gpu.sh` also sets `TU_DEBUG=nocb`: with concurrent binning on, kwin
drops whole triangles while any second GPU client is busy (3-finger overview
showed half-drawn window quads, apps got black pixels). Every app in the
session inherits it.

It also sets `QSG_NO_DEPTH_BUFFER=1`: Qt Quick embedded in widgets
(QQuickWidget - every System Settings page, `kcmshell6`) rendered blank on
zink/KGSL. Its depth-tested opaque pass into the offscreen target rejects
everything; plain Qt Quick windows (Discover, plasmashell) were unaffected.
Same with Mesa 26.2.2, so not caused by the upgrade.

Every Vulkan *window* (vkcube, Vulkan games, Wayland or X11) crashed with
SIGBUS in `vkCreateSwapchainKHR` on all KGSL builds: Turnip says its WSI is a
DRM device, but a KGSL-only build has no libdrm, so Mesa's WSI code has the
DRM branch compiled out and misreads the image params (jumps to address 0x1).
[`turnip-kgsl-sw-wsi.patch`](device/turnip-kgsl-sw-wsi.patch) makes KGSL
present through the shm path. It is applied to the 26.1.6 build
(`freedreno_kgsl_drm_icd.json`) and the Steam container's
`/opt/turnip-kgsl`. The session default stays the older, faster 26.0.99
build (`freedreno_kgsl_icd.json`; 26.1.6 made kwin noticeably slower), fixed
in place with
[`turnip-kgsl-sw-wsi-binpatch.py`](device/turnip-kgsl-sw-wsi-binpatch.py)
(original at `/root/libvulkan_freedreno_kgsl.so.orig`). That build has no
X11 WSI, so Vulkan on Xwayland reports "platform not available" instead of
crashing.

Steam ARM's gamepad UI straight on KDE's Xwayland gives an empty,
transparent fullscreen window (the client fails to name the webhelper's
window pixmap: Composite BadMatch, "failed to create glx pixmap"). The
desktop "Steam ARM" icon therefore runs
[`steam-arm-gamescope`](device/steam-arm-gamescope) (`/usr/local/bin`),
which nests it in a fullscreen gamescope using the DRM-reporting KGSL ICD.

**Gaming mode (Steam without Plasma).** SDDM autologins into
[`pa2q.desktop`](device/pa2q.desktop) ->
[`pa2q-session`](device/pa2q-session), which starts Plasma or, when
`~/.config/pa2q-session` says `gamescope`,
[`pa2q-gamescope-session`](device/pa2q-gamescope-session): gamescope's DRM
backend straight on the panel (`--force-composition-rotation`: SDE's inline
rotator rejects the 1440-line panel), Steam with `-usepipewireaudio` (else
its "default" audio manager shows the volume popup and changes nothing).
Enter: "Gaming Mode" icon ([`pa2q-session-select`](device/pa2q-session-select)
gamescope). Leave: Steam > Power > Switch to Desktop (the container's
[`steamos-session-select`](device/steamos-session-select)). A gaming session
that dies within 30 s falls back to Plasma. At boot and after a relogin,
[`pa2q-greeter`](device/pa2q-greeter) shows two buttons, SteamOS / Plasma
(last choice preselected), drawn straight into a KMS dumb buffer with Pillow
(no compositor); gamepad D-pad/stick/A, touch, volume keys and power work.
Deliberate switches skip it once (`~/.config/pa2q-session.switch`). In
Plasma, [`pa2q-gamepad-desktop`](device/pa2q-gamepad-desktop) (autostart)
makes the pad a mouse/keyboard (left stick pointer, right stick scroll,
A/R2 click, X/L2 right click, B Esc, Y Enter, D-pad arrows, L1/R1
Shift+Tab/Tab, Start launcher, Select overview); it pauses while gamescope
runs. Key daemon in gaming mode: [`pa2q-keys`](device/pa2q-keys) (volume
+-5% via wpctl, short power press suspends). Log:
`~/.local/state/pa2q-gamescope.log` (+ `.prev`). Status: Steam displayed and
was usable, then the phone hung and rebooted once (cause not found yet).

Signed in, but stuck on "Loading user data" (client login state 4,
"loading library", progress -1): the Debian `steam` container lacked
`libnm0`, so `dlmopen steamclient.so` failed (`libnm.so.0: cannot open
shared object file`). Installed in the container, as DroidDeck's runtime
does, along with `libusb-1.0-0 libpci3 libpcsclite1 libsamplerate0
libvdpau1 dbus-x11 xdg-utils x11-utils util-linux-extra python3-gi
pulseaudio-utils`. The library then loads in ~60 s on a cold start.

Restarting the Plasma session cleanly: kill `kwin_wayland_wrapper` and
`startplasma-wayland` of the old session first, then `sddm` (its supervisor
respawns it and autologin starts a new session). Killing only sddm leaves the
old wrapper respawning a second kwin.

## Sensors - accelerometer (in progress, not working yet)

The accelerometer (STM LSM6DSV), light, proximity etc. live in the ADSP's
Snapdragon Sensor Core (QMI service 400, node 5). `libssc`/`ssccli` and
`iio-sensor-proxy` (built with libssc) reach it, but its `registry` sensor
stays unavailable: the sensors PD needs a CPU-side FastRPC file server.
Tried:
- `hexagonrpcd` 0.4.0 (`-f /dev/fastrpc-adsp-secure -d adsp -s -R <root>`,
  root layout `sensors/config/`, `sensors/registry/`, `sensors/sns_reg.conf`,
  `dsp/adsp/`): serves the files, but the SM8750 firmware also calls a
  `sns_registry` interface and wants to write its registry; 0.4.0 does
  neither.
- Qualcomm `quic/fastrpc` `adsprpcd sensorspd adsp`: listener calls fail with
  EINVAL on this 6.6 upstream `qcom,fastrpc` driver.
- Android `sscrpcd` in the `/opt/adroot` chroot: expects the downstream
  adsprpc ABI (`Error Creating map -77`).
Next: newer hexagonrpc (0.6, Rust) which SM8550-era ports use with a
writable registry. **Never read every file in `/sys/devices/soc0/`** - Samsung's
`crash` attribute there panics the phone on read.

## Crash recovery - kwin, plasmashell, session

Never upgrade only part of Plasma: pmOS tracks Alpine edge, and `apk add -u
<pkg>` can pull a new `kscreenlocker` while `kwin` stays old. On 2026-11-05 that
left `libkwin.so.6` with unresolved `ScreenLocker::KSldApp` symbols, so kwin
died at once and SDDM's `Relogin=true` restarted the session every ~2 s: a black
screen that looks like a boot hang, with SSH still fine. The log to read is
`~/.local/share/sddm/wayland-session.log`; the fix was `apk add -u kwin
kscreenlocker`.

The same upgrade left `networkmanager-wifi` on 1.58.1 and `networkmanager` on
1.58.0. Plugins load from a versioned directory, so the daemon never found the
Wi-Fi plugin and `nmcli` showed `wifi-hw: missing` with the driver up. With no
network, fetch the matching packages on another machine and `apk add
--no-network *.apk` them over USB.

kwin still crashes now and then, seemingly at random but often while media
plays (no message before it dies). Recovery is automatic at three levels:
- **kwin**: `kwin_wayland_wrapper` restarts it (stock behaviour).
- **plasmashell**: exits when kwin dies and nothing relaunched it (no systemd
  user units) - black desktop with a cursor.
  [`device/pa2q-plasmashell-watchdog`](device/pa2q-plasmashell-watchdog)
  (Plasma autostart, [`.desktop`](device/pa2q-plasmashell-watchdog.desktop))
  relaunches it within ~3 s.
- **whole session**: `/etc/sddm.conf.d/10-autologin.conf` has `Relogin=true`,
  so sddm autologins again instead of stopping at the greeter.

To catch the kwin crash: `echo /var/tmp/cores/core.%e.%p.%t >
/proc/sys/kernel/core_pattern` and `prlimit --core=unlimited` on
`kwin_wayland_wrapper` (its respawned kwin inherits it); `gdb` is installed.

## Steam / gaming - removed (2026-11-01)

Steam ARM (Debian distrobox), the gamescope gaming session, the two-button
greeter, the gaming-mode key daemon and their helpers were removed from the
phone (Steam data, podman storage, `gamescope distrobox podman`), freeing
~15 GB. The files are kept in [`device/removed-gaming/`](device/removed-gaming/)
and the notes below describe how they worked. SDDM autologins straight into
Plasma again (`Session=plasma.desktop`).

Plasma power button: `powerdevilrc` `PowerButtonAction=128` (toggle screen
on/off) and `LockBeforeTurnOffDisplay=false` in every profile, plus
`kscreenlockerrc` `Autolock=false`, `LockOnResume=false`: it wakes straight
to the desktop, no lock screen.

## Touch gestures - rotation

Rotation (a real modeset) works since the DPMS fix. Until the accelerometer
does, [`device/pa2q-rotate-gesture`](device/pa2q-rotate-gesture) (Plasma
autostart: [`pa2q-rotate-gesture.desktop`](device/pa2q-rotate-gesture.desktop)
in `~/.config/autostart`, script in `/usr/local/bin`) watches `sec_touchscreen`
and flips landscape <-> reverse landscape on a four-finger double tap (from
portrait it goes to landscape). Back to portrait: `kscreen-doctor
output.DSI-1.rotation.normal` or Display Settings.

While gamescope runs, the same daemon maps a **three-finger tap** to the Steam
button (main menu) and a **three-finger double tap** to the quick access menu,
by pressing the hotkeys Steam registers in gamescope (Shift+Tab,
Ctrl+Shift+Tab) on a uinput keyboard (`/dev/uinput` access:
[`60-pa2q-gamepad.rules`](device/60-pa2q-gamepad.rules)). Tap timing check:
`python3 device/pa2q-rotate-gesture-test.py`.

USB gamepads: the phone switches the USB-C port to host mode by itself (SSH
over USB networking is gone while one is plugged in; use Wi-Fi). The kernel
binds them with `hid-generic`; `60-pa2q-gamepad.rules` gives the seat user
the `hidraw` nodes (Steam reads controllers there), which the rootless Steam
container can only use through that per-user ACL.

Installing a Windows game from Steam ARM pulls in Valve's ARM64 Proton (app
4427310) mid-install, and the client segfaulted doing that. DroidDeck
installs 4427310 on its own before any game; do the same. Forwarding
`steam://install/4427310` to a running client did nothing; passing it as a
startup argument works: `steam-arm-gamescope steam://install/4427310`
(about 500 MB download, 2 GB installed). With it in place, game installs
work (verified 2026-11-01).

## Display - earlier analysis (superseded)

Full write-up: **[display-driver/FINDINGS.md](display-driver/FINDINGS.md)**. Summary:

- The stock `msm_drm.ko` (shipped on-device as `msm_drm.ko.prebuilt`, vermagic
  `6.6.77-…-BYI3`, `module_layout 0x81972209`) **loads and drives the panel** — the
  SDDM greeter comes up. This is the known-good baseline.
- **The greeter only works because of the bootloader continuous-splash handoff:**
  the kernel adopts the already-lit panel and never runs a real panel-on sequence.
- **The bug:** at login, kwin does the first **real DRM modeset** — a genuine panel
  off→on — and the panel-on / DSI init sequence **fails under pmOS**
  (`wait_for_tx_complete -110` → `no TE` → `panel_dead` → `dsi cmd rc=-22`,
  `display_on:0`). DPMS/power-button wake is the same off→on, so both fail.
- A secondary chronic issue: `msm_gem_prime_import: get vmid list failure ret:-22`
  — kwin's GBM buffers carry no `mem_buf` vmperm metadata, so imports fail. A
  candidate fix (return "non-secure" instead of `-EINVAL`) is noted in FINDINGS.

### The objtree lesson (what wasted the most time)

An earlier effort rebuilt the whole vendor module set against the **wrong** kernel
objtree (`msm-kernel/out_sun`, `module_layout 0x630748eb`). That mismatch — not any
"6.6.77 vs 6.6.98 skew" — caused every `Exec format error` and SoC hang. Build
against **`out-698ns`** (the running kernel, `0x81972209`).

### The cesta mode2 patch (real, but wrong target)

The first hypothesis was the `sde_cesta` mode2 GDSC power-collapse path. Because
from-source builds hang at init (config-gated struct drift vs the stock deps), the
fix was applied as a **4-byte binary patch of the known-good stock module** —
[display-driver/msm_drm-cesta-mode2.patch.md](display-driver/msm_drm-cesta-mode2.patch.md).
It loads cleanly but does **not** fix the black screen, because the failure is the
panel-on sequence, not mode2. Kept as a robustness improvement and a worked
example of ABI-safe binary patching.

### The blocker for a proper fix

Fixing the panel-on sequence needs a **from-source `msm_drm` that loads without
hanging**. Building against `out-698ns` gets `module_layout` right but hangs at
init from importer-side config-gated struct drift: the hand-made
`config/gki_sundispconf.h` doesn't match the config Samsung built the stock 6.6.77
deps with. Matching the exact production (bazel `sun_in_tree_modules`) display
config for a GKI-external build is the open problem.

---

## Safety net for module testing (never Download-mode again)

`msm_drm` auto-loads at boot from **`/etc/modules`** *and* via **udev coldplug**
(modalias). To fully stop boot-time loading you need **both**:

1. `/etc/modprobe.d/zz-test-msmdrm.conf` → `blacklist msm_drm` (stops coldplug)
2. comment `msm_drm` out of `/etc/modules` (stops explicit load)

Then boot always reaches SSH with no display; test with an explicit
`modprobe msm_drm` (blacklist doesn't block explicit loads). If it hangs the SoC,
the watchdog resets and it comes back clean (blacklisted) — no Download mode. Put
the `timeout` on the **remote** side of any test command; an orphaned poll left a
CPU busy and cooked the phone to 71 °C once.

---

## Credits & caveats

- The `gh_wdt_tame` and `splashcon` drivers are **bring-up aids**, not shipping
  configuration. A device with no working watchdog cannot self-recover from a hang.
- Everything here is specific to pa2q / SM8750. The compiled-in framebuffer
  address, panel geometry, partition offsets, and SMCCC IDs are **not** portable.
- Not legal/financial/warranty advice — this modifies a phone at a level that can
  brick it. Keep a known-good boot image and Download-mode/Odin recovery available.
