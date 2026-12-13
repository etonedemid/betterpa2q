# Power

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
  `sched_boost=1`. [`device/pa2q-postboot`](../device/pa2q-postboot)
  (`pa2q-postboot.service`) applies the script's values unchanged (core_ctl,
  WALT, walt governor, bus/LLCC/DDR monitors), minus its Android-only parts.
  313 -> 195 mA.
- **Wi-Fi power save** was off (Omarchy's `omarchy-wifi-powersave.conf`, for
  laptops): `pa2q-wifi-powersave.conf` turns it back on. 195 -> 126 mA;
  gateway pings 20-55 ms.
- **Wi-Fi firmware log stream:** the firmware sent its debug log to the host
  for Android's `cnss_diag`; with no listener every message failed and logged
  "send msg to cld80211 fails" (~20 lines/s, 81k a boot).
  [`device/pa2q-wlan-ini`](../device/pa2q-wlan-ini) replaces the
  `/lib/firmware/.../WCNSS_qcom_cfg.ini` link with a copy plus
  `gEnablefwlog=0`. The driver's own log forwarding (app ids 28 and 17,
  ~5 lines/s) is still there.
- `pa2q-gamepad-desktop` scanned every process once a second even with no
  pad; now only while a pad is connected. ModemManager runs without `--debug`.

**Power profiles:** Omarchy's `omarchy-power-profiles-daemon` (its cpufreq
driver handles this SoC's `scmi` policies): power-saver caps both clusters at
60% (2.23 / 2.65 GHz), balanced and performance are uncapped (the same here).
The quick-settings Battery saver tile and Omarchy's menu use it. Its driver
puts every policy on `schedutil`; [`device/pa2q-ppd-walt-shim.c`](../device/pa2q-ppd-walt-shim.c)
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

**Torch:** [`device/pa2q-torch`](../device/pa2q-torch) `on|off|toggle|status`.
Samsung's `/sys/class/camera/flash/rear_flash` (what Android's torch tile
uses) does nothing here: its camera flash controller isn't set up
("g_flash_ctrl handle is NULL"). So the LED class directly: `led:torch_2`
and `led:torch_3` to 250 mA, then `led:switch_2` to 1, because Qualcomm's
flash driver lights channels only through a switch LED. The driver runs the
four channels as one symmetric group and spreads the total over the switch's
mask (0xf): 125 mA each, 500 mA in all, as Samsung's.

The double press: [`device/pa2q-omamobile-keys`](../device/pa2q-omamobile-keys)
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
