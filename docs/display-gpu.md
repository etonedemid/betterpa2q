# Display and GPU

The Plasma-era display stack, the DPMS fix that still matters, the community Turnip build, and the earlier (superseded) display analysis. The full investigation is in [display-driver/FINDINGS.md](../display-driver/FINDINGS.md).

## Display + GPU — how Plasma ran (before 2026-12-12)

- **`msm_drm` must load early** (`/etc/modules`, ~14 s): it adopts the
  bootloader's continuous splash (`cont_splash enabled in 1 of 1 display(s)`)
  and claims the panel rails. Loaded later, the regulator late-cleanup (~31 s)
  has already cut `panel_vci`/`panel_vdd3`, the adopted panel is dead, ESD
  recovery power-cycles it, and the broken panel-on sequence takes over. The
  module is the 6.6.98 from-source build from the BYI3 display source
  ([`build/build-msmdrm-byi3.sh`](../build/build-msmdrm-byi3.sh)).
- [`device/sde-no-panic.initd`](../device/sde-no-panic.initd) clears SDE's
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
  [`device/turnip-no-ubwc-modifier-on-kgsl.patch`](../device/turnip-no-ubwc-modifier-on-kgsl.patch))
  is installed as its own ICD
  ([`device/freedreno_kgsl_icd.json`](../device/freedreno_kgsl_icd.json)) and
  selected, with `MESA_LOADER_DRIVER_OVERRIDE=kmsro`, by
  [`device/pa2q-gpu.sh`](../device/pa2q-gpu.sh) in
  `~/.config/plasma-workspace/env/`. KWin reports `zink Vulkan 1.4(Turnip
  Adreno (TM) 830)`, OpenGL ES 3.2.
- [`device/drmshot.py`](../device/drmshot.py) screenshots whatever is being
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
Debugging history: [display-driver/FINDINGS.md](../display-driver/FINDINGS.md).

Check for the same trap elsewhere: any `.../state_synced` that is 0 on a
clock controller means some consumer never probed.

## GPU - A8xx community Turnip (built, not the default)

[`device/build-turnip-a8xx.sh`](../device/build-turnip-a8xx.sh) builds the
Adreno 8xx Turnip the Android emulator drivers ship (Banners-Turnip A8xx
recipe: whitebelyash turnip/gen8 stack + WinNative A8xx fixes + Linux KGSL
patches, on Mesa main), natively for musl, plus our
[`turnip-no-ubwc-modifier-on-kgsl.patch`](../device/turnip-no-ubwc-modifier-on-kgsl.patch)
and [`turnip-kgsl-khr-display-warn.patch`](../device/turnip-kgsl-khr-display-warn.patch)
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
[`turnip-kgsl-sw-wsi.patch`](../device/turnip-kgsl-sw-wsi.patch) makes KGSL
present through the shm path. It is applied to the 26.1.6 build
(`freedreno_kgsl_drm_icd.json`) and the Steam container's
`/opt/turnip-kgsl`. The session default stays the older, faster 26.0.99
build (`freedreno_kgsl_icd.json`; 26.1.6 made kwin noticeably slower), fixed
in place with
[`turnip-kgsl-sw-wsi-binpatch.py`](../device/turnip-kgsl-sw-wsi-binpatch.py)
(original at `/root/libvulkan_freedreno_kgsl.so.orig`). That build has no
X11 WSI, so Vulkan on Xwayland reports "platform not available" instead of
crashing.

Steam ARM's gamepad UI straight on KDE's Xwayland gives an empty,
transparent fullscreen window (the client fails to name the webhelper's
window pixmap: Composite BadMatch, "failed to create glx pixmap"). The
desktop "Steam ARM" icon therefore runs
[`steam-arm-gamescope`](../device/steam-arm-gamescope) (`/usr/local/bin`),
which nests it in a fullscreen gamescope using the DRM-reporting KGSL ICD.

**Gaming mode (Steam without Plasma).** SDDM autologins into
[`pa2q.desktop`](../device/pa2q.desktop) ->
[`pa2q-session`](../device/pa2q-session), which starts Plasma or, when
`~/.config/pa2q-session` says `gamescope`,
[`pa2q-gamescope-session`](../device/pa2q-gamescope-session): gamescope's DRM
backend straight on the panel (`--force-composition-rotation`: SDE's inline
rotator rejects the 1440-line panel), Steam with `-usepipewireaudio` (else
its "default" audio manager shows the volume popup and changes nothing).
Enter: "Gaming Mode" icon ([`pa2q-session-select`](../device/pa2q-session-select)
gamescope). Leave: Steam > Power > Switch to Desktop (the container's
[`steamos-session-select`](../device/steamos-session-select)). A gaming session
that dies within 30 s falls back to Plasma. At boot and after a relogin,
[`pa2q-greeter`](../device/pa2q-greeter) shows two buttons, SteamOS / Plasma
(last choice preselected), drawn straight into a KMS dumb buffer with Pillow
(no compositor); gamepad D-pad/stick/A, touch, volume keys and power work.
Deliberate switches skip it once (`~/.config/pa2q-session.switch`). In
Plasma, [`pa2q-gamepad-desktop`](../device/pa2q-gamepad-desktop) (autostart)
makes the pad a mouse/keyboard (left stick pointer, right stick scroll,
A/R2 click, X/L2 right click, B Esc, Y Enter, D-pad arrows, L1/R1
Shift+Tab/Tab, Start launcher, Select overview); it pauses while gamescope
runs. Key daemon in gaming mode: [`pa2q-keys`](../device/pa2q-keys) (volume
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

## Display - earlier analysis (superseded)

Full write-up: **[display-driver/FINDINGS.md](../display-driver/FINDINGS.md)**. Summary:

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
[display-driver/msm_drm-cesta-mode2.patch.md](../display-driver/msm_drm-cesta-mode2.patch.md).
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
