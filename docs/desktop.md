# Desktop: omamobile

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
  buffer out until Hyprland's first frame (see "`splashcon`: the logo build" in
  [kernel-and-boot.md](kernel-and-boot.md)). Nothing else may draw in between, so Plymouth's boot splash is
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
  ([`device/brave-origin-flags.conf`](../device/brave-origin-flags.conf)) has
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
  [`device/pa2q-sni-watcher`](../device/pa2q-sni-watcher) (systemd user unit +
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
- **Not done yet:** the call mic and ringing ([telephony.md](telephony.md)), cameras ([cameras.md](cameras.md)).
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
