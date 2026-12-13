# Retired setups

Plasma's crash recovery and the Steam gaming mode, kept for reference; neither runs on the phone now.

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
  [`device/pa2q-plasmashell-watchdog`](../device/pa2q-plasmashell-watchdog)
  (Plasma autostart, [`.desktop`](../device/pa2q-plasmashell-watchdog.desktop))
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
~15 GB (their files are not in this repository). SDDM autologins straight into
Plasma again (`Session=plasma.desktop`).

Plasma power button: `powerdevilrc` `PowerButtonAction=128` (toggle screen
on/off) and `LockBeforeTurnOffDisplay=false` in every profile, plus
`kscreenlockerrc` `Autolock=false`, `LockOnResume=false`: it wakes straight
to the desktop, no lock screen.
