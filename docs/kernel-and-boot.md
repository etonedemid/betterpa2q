# Kernel, boot and device facts

How the phone boots, the kernel build and the bring-up aids. Parts of this date from the postmarketOS (Alpine) period; the boot chain is the same for Arch.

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

- [`kernel/build-local.sh`](../kernel/build-local.sh) — stock defconfig build.
- [`kernel/build-pmos-local.sh`](../kernel/build-pmos-local.sh) — pmOS build; uses the
  pmaports config carrying the pmOS delta (`VT`, `DEVTMPFS_MOUNT`, `SPLASH_CONSOLE`,
  `rdinit=/pmos-init`, `PANIC_ON_OOPS` off).
- [`kernel/build-698-ns.sh`](../kernel/build-698-ns.sh) — the **k698** build that
  produces the running kernel and a usable `Module.symvers` for out-of-tree modules.

> **The single most important build fact:** vendor modules must be built
> **versioned against `out-698ns/Module.symvers`** (`module_layout 0x81972209`).
> Building against `msm-kernel/out_sun` gives `module_layout 0x630748eb` and every
> module fails to load (`disagrees about version of symbol module_layout`) or, if
> built unversioned, hangs the SoC. See [display-driver/FINDINGS.md](../display-driver/FINDINGS.md).

### `rdinit` is the only pmOS boot path

pmOS boots via `rdinit=` into the initramfs on internal storage; the display must
be grabbed early. `gh_wdt_tame` is required or the device resets ~20 s in.

---

## pmOS bring-up pieces

### Boot visibility with no UART — `splashcon`

The debug UART is behind a 619 kΩ USB-C SBU jig, so an early boot failure is
otherwise **completely silent**. [`kernel/splashcon.c`](../kernel/splashcon.c) renders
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
[`kernel/splashcon-logo/logo_thread.c`](../kernel/splashcon-logo/logo_thread.c)
is a new body for `log_thread()` (fill the visible 1440x3120 with `#1a1b26`,
draw the 80x19-block wordmark at 10 px per block, flush, then idle until
stopped), and
[`patch-image.py`](../kernel/splashcon-logo/patch-image.py)` KALLSYMS IN.img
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

If you *do* have the UART jig: [`kernel/EARLYCON.md`](../kernel/EARLYCON.md) documents
`earlycon=qcom_geni,0x00a9c000 keep_bootcon` (SM8750 uart7, 115200 8N1, **1.8 V**),
why `keep_bootcon` is required, the `CMDLINE_EXTEND` ordering, and the one real
bootloop risk (an unclocked SE MMIO read NoC-erroring).

### Taming the watchdog — `gh_wdt_tame`

XBL arms a Gunyah hypervisor watchdog before Linux starts. Android's
`gh_virt_wdt.ko` **warm-resets this device on probe** (deterministically), so it
can't be used — but then nothing pets the watchdog and the device resets ~20 s
into boot. [`kernel/gh_wdt_tame.c`](../kernel/gh_wdt_tame.c) talks to the watchdog via
the SMCCC IDs recovered from disassembling `gh_virt_wdt.ko` (`SMC 0x86000005` w1=2
disable / 3 enable, `SMC 0x86000007` pet): it tries to disable, and falls back to
petting on a timer. Bring-up aid — it leaves the device with no working watchdog.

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
