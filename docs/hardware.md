# Wi-Fi, docks, Bluetooth, sensors, touch

### Wi-Fi

Working: **CBC disabled in the dtbo**, MAC read from `/efs`, a `/vendor` symlink so
firmware paths resolve, and the modem brought up. (dtbo variant
`dtbo-noidlepc-nocbc.img`.)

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
through a logdw socket in the chroot). [`device/pa2q-dp-shim.c`](../device/pa2q-dp-shim.c),
LD_PRELOADed from `/opt/adroot/pa2q-dp-shim.so`, sends it before `pcm_open`
with the vendor libagmmixer's own helpers (build line in the file; Android
clang from `toolchains/`, no NDK).

### Bluetooth - works (2026-11-08)

BT is a WCN7850-class "kiwi" on **`ttyHS0`** (`898000.qcom,qup_uart`, the
4-wire UART with a wakeup byte). `ttyHS5` (`a9c000`) is an unrelated 2-wire
port. `btpower` (`soc:bt_kiwi`) powers the chip; firmware is
`hmtbtfw20.tlv`/`hmtnv20.bin` (board ID 0) in `/lib/firmware/qca`.
[`device/pa2q-bt`](../device/pa2q-bt) (OpenRC service `pa2q-bt`, before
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

## Touch gestures - rotation

Rotation (a real modeset) works since the DPMS fix. Until the accelerometer
does, [`device/pa2q-rotate-gesture`](../device/pa2q-rotate-gesture) (Plasma
autostart: [`pa2q-rotate-gesture.desktop`](../device/pa2q-rotate-gesture.desktop)
in `~/.config/autostart`, script in `/usr/local/bin`) watches `sec_touchscreen`
and flips landscape <-> reverse landscape on a four-finger double tap (from
portrait it goes to landscape). Back to portrait: `kscreen-doctor
output.DSI-1.rotation.normal` or Display Settings.

While gamescope runs, the same daemon maps a **three-finger tap** to the Steam
button (main menu) and a **three-finger double tap** to the quick access menu,
by pressing the hotkeys Steam registers in gamescope (Shift+Tab,
Ctrl+Shift+Tab) on a uinput keyboard (`/dev/uinput` access:
[`60-pa2q-gamepad.rules`](../device/60-pa2q-gamepad.rules)). Tap timing check:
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
