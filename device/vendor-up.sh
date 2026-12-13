#!/bin/sh
# Bring up Android vendor subsystems under postmarketOS on pa2q.
#
#   vendor-up.sh gpu      - Adreno 830: Vulkan 1.4 + GLES 3.2 via kgsl
#   vendor-up.sh modem    - mss remoteproc + rmtfs (56 QMI services incl. DMS)
#   vendor-up.sh display  - msm_drm. WARNING: a modeset currently HANGS the
#                           device in sde_cesta. Loading the driver is safe;
#                           modetest -s is not.
#   vendor-up.sh wifi     - wlan0: vendor config, EFS MAC, qca_cld3 host driver
#                           (brings the modem up first - DMS must exist)
#   vendor-up.sh audio    - ADSP + q6/machine drivers. INCOMPLETE: no card yet,
#                           the ADSP audio service never becomes ready.
#   vendor-up.sh deadman  - arm a ~30s deadman timer before something risky.
#                           The watchdog resets UNCONDITIONALLY unless petted,
#                           so this is not "reset on hang" - it is "reset in
#                           30s no matter what". Run 'vendor-up.sh alive' as
#                           soon as you survive, or the phone reboots itself.
#   vendor-up.sh alive    - resume petting (cancel the deadman timer)
#   vendor-up.sh qseecomd - pa2q-qseecomd.service's ExecStart (see there)
#
# The module list in the initramfs already loads the transports (smp2p,
# qcom_q6v5_pas, msm_sharedmem, glink_probe, qrtr-smd, mhi, pci-msm-drv), so
# the remoteprocs are registered and offline at boot. Nothing here is enabled
# automatically: each subsystem is opt-in because each has bitten us.
set -u
log() { echo "vendor-up: $*"; echo "<3>vendor-up: $*" > /dev/kmsg 2>/dev/null; }

mount_vendor() {
	mountpoint -q /mnt/vendor && return 0
	OFF=$(lpdump /dev/disk/by-partlabel/super 2>/dev/null |
	      awk '/Name: vendor_a$/{f=1} f&&/linear super/{print $NF; exit}')
	mkdir -p /mnt/vendor
	losetup -r -o $(( ${OFF:-19603456} * 512 )) /dev/loop5 /dev/sda31 2>/dev/null
	mount -t erofs -o ro /dev/loop5 /mnt/vendor 2>/dev/null && log "vendor mounted"
}

# The TrustZone licence chain (time_daemon, qseecomd, ssgtzd, qwesd, qms) runs
# in the vendor chroot, which pa2q-audio.service assembles (pmos-adroot.sh)
# later than the modem starts. Host mounts propagate in, so wait for them.
wait_chroot() {
	R=/opt/adroot
	i=0
	until mountpoint -q $R/system && mountpoint -q $R/vendor &&
		mountpoint -q $R/dev && mountpoint -q $R/proc; do
		[ $i -lt 600 ] || { log "$1: no vendor chroot after 10 min"; exit 1; }
		sleep 1; i=$((i + 1))
	done
}

# after_daemon NAME SECONDS: wait for the chain's previous daemon, then give
# it SECONDS to set up (Android's init starts them in this order, too).
after_daemon() {
	i=0
	until pgrep -x "$1" >/dev/null; do
		[ $i -lt 300 ] || { log "no $1 after 5 min"; exit 1; }
		sleep 1; i=$((i + 1))
	done
	sleep "$2"
}

case "${1:-}" in
gpu)
	# The Adreno microcode is the whole ballgame: without it both Vulkan and
	# EGL report "no device" and never say why - only the kernel does
	# ("Direct firmware load for gen80000_sqe.fw failed"). Keep it in
	# /lib/firmware rather than moving firmware_class.path, which must never
	# point at a directory containing ipa_fws.mdt.
	if [ ! -f /lib/firmware/gen80000_sqe.fw ]; then
		mount_vendor
		cp -f /mnt/vendor/firmware/gen80000_sqe.fw \
		      /mnt/vendor/firmware/gen80000_aqe.fw \
		      /mnt/vendor/firmware/gen80000_gmu.bin \
		      /mnt/vendor/firmware/gen80000_zap.mbn /lib/firmware/ 2>/dev/null
		log "adreno firmware installed"
	fi
	modprobe msm_kgsl 2>/dev/null
	sleep 3
	[ -e /dev/kgsl-3d0 ] && log "gpu ready: $(cat /sys/class/kgsl/kgsl-3d0/gpu_model 2>/dev/null)" \
	                     || log "gpu FAILED - see dmesg | grep kgsl"
	;;
modem)
	mount_vendor
	mountpoint -q /mnt/fw || { mkdir -p /mnt/fw; mount -o ro /dev/disk/by-partlabel/modem_a /mnt/fw; }
	# Modem images only - never a directory containing ipa_fws.mdt.
	if [ ! -f /lib/firmware/modem-only/modem.mdt ]; then
		mkdir -p /lib/firmware/modem-only
		cp -f /mnt/fw/image/modem.* /mnt/fw/image/modem_dtb.* /lib/firmware/modem-only/ 2>/dev/null
	fi
	# Modem crash recovery reloads modem.mdt with firmware_class.path already
	# reset to "" (below), so it must also be findable in /lib/firmware:
	# without these links a modem crash ends in "failed to recover" -> panic.
	for f in /lib/firmware/modem-only/*; do
		[ -e "/lib/firmware/${f##*/}" ] || ln -s "modem-only/${f##*/}" "/lib/firmware/${f##*/}"
	done
	# While it initialises the modem asks over TFTP for its RF calibration
	# and carrier configs (/readonly/firmware/image/modem_pr/mcfg/...).
	# tqftpserv looks for them next to modem.mdt, i.e. in /lib/firmware.
	# Without the RF config the modem stays in 'offline' mode for good and
	# ModemManager cannot enable it ("Invalid transition").
	# Opt-in (touch /etc/pa2q-modem-online): once online with a provisioned
	# SIM the modem checks its feature licences, and without them crashes
	# ~9 s later with "rtsar_framework.c: Smart Transmit License Check
	# Failure" (then again after every recovery: online mode survives it).
	# The licences live in TrustZone's PFM, whose store is rollback-protected
	# by RPMB; the same flag starts the licence chain that serves them
	# (pa2q-timed, pa2q-qseecomd with read-only RPMB, pa2q-ssgtzd, pa2q-qwesd,
	# pa2q-qms; see the qseecomd case). With it (2026-12-12): LTE registers,
	# no licence crash. Offline (RF off) is stable and Wi-Fi does not need RF.
	for d in /mnt/fw/image/*/; do
		d=${d%/}
		if [ -e /etc/pa2q-modem-online ]; then
			[ -e "/lib/firmware/${d##*/}" ] || ln -s "$d" "/lib/firmware/${d##*/}"
		elif [ -L "/lib/firmware/${d##*/}" ]; then
			rm -f "/lib/firmware/${d##*/}"
		fi
	done
	# rmtfs needs the uio node from msm_sharedmem under the name it expects,
	# and serves file copies so the real EFS partitions are never written.
	ln -sf /dev/uio0 /dev/qcom_rmtfs_uio1
	ln -sf /dev/uio0 /dev/qcom_rmtfs_uio0
	mkdir -p /var/lib/rmtfs
	for p in modemst1 modemst2 fsg fsc; do
		[ -f /var/lib/rmtfs/$p ] || cp -f /root/efs-backup/$p.img /var/lib/rmtfs/$p 2>/dev/null
	done
	# rmtfs opens the basename of the requested path: modem_fs1, not modemst1.
	ln -sf modemst1 /var/lib/rmtfs/modem_fs1
	ln -sf modemst2 /var/lib/rmtfs/modem_fs2
	ln -sf fsg      /var/lib/rmtfs/modem_fsg
	ln -sf fsc      /var/lib/rmtfs/modem_fsc
	# No -s: this rmtfs finds the modem only as *-mpss-pas or *-mss-pil, and
	# here it is 4080000.remoteproc-mss, so -s exits ("Failed to get
	# rprocfd"). The modem is started through sysfs below instead.
	# rmtfs must outlive this script: started in the background here, it was
	# killed with pa2q-wifi.service's cgroup at the end of boot, and the modem
	# lost its EFS server (see pa2q-rmtfs.service).
	if [ -d /run/systemd/system ]; then
		systemctl start pa2q-rmtfs.service
		# The modem reads/writes files over TFTP while it initialises (as
		# Android's tftp_server serves them); it must be up before the start.
		systemctl start pa2q-tqftpserv.service 2>/dev/null
		sleep 1
	else
		pidof rmtfs >/dev/null 2>&1 || { /usr/local/bin/rmtfs -o /var/lib/rmtfs -v > /var/log/rmtfs.log 2>&1 & sleep 1; }
	fi
	pidof rmtfs >/dev/null 2>&1 || { log "rmtfs failed to start - see /var/log/rmtfs.log"; exit 1; }
	log "rmtfs running"
	mount -t debugfs none /sys/kernel/debug 2>/dev/null
	# Without this a modem crash takes the whole system down.
	echo enabled > /sys/kernel/debug/remoteproc/remoteproc1/recovery 2>/dev/null
	# Mobile data: the IPA WAN driver (ipanetm -> rmnet_ipa0) must be loaded
	# before the modem's FIRST start, as Android does. Then IPA sees the
	# power-up and the QMI_IPA_INIT_MODEM_DRIVER handshake completes. Loaded
	# while the modem runs, it BUG()s in ipa3_q6_clnt_svc_arrive (panic). Never
	# test this with a modem stop/start: a restarted modem stalls on its own
	# ("DOG detects stalled initialization") and the failed recovery panics.
	if [ "$(cat /sys/class/remoteproc/remoteproc1/state 2>/dev/null)" = offline ]; then
		modprobe ipanetm 2>/dev/null || log "ipanetm did not load: no mobile data"
	fi
	echo -n /lib/firmware/modem-only > /sys/module/firmware_class/parameters/path
	echo start > /sys/class/remoteproc/remoteproc1/state 2>/dev/null
	# firmware_class.path is a GLOBAL kernel parameter, not scoped to this
	# remoteproc load: leaving it pointed at modem-only starves every other
	# request_firmware() call for the rest of uptime of anything outside
	# that directory. This silently broke the TAS25XX speaker amp - its
	# codec_probe() calls request_firmware_nowait() for
	# tismartpa_driver_tuning.bin at ~48s (kernel-driven i2c probe, not
	# ordered against this script), found nothing under modem-only, and
	# took the driver's soft-fail path: -ENOENT is mapped to a successful
	# probe with the DSP profile never loaded. All the amp's mixer
	# controls, DAPM widgets and I2C power sequencing work fine because none
	# of that needs firmware - only the actual audio output stage silently
	# never gets configured. Reset it back to default now that the modem's
	# own load is done.
	echo "" > /sys/module/firmware_class/parameters/path
	# The desktop may start from here on: see pmos-wifi.
	touch /run/pmos-modem-loaded
	# The firmware loads in ~1 s. Wi-Fi needs DMS (QMI service 2), so wait for
	# that; 20 s is only the cap.
	i=0
	while [ $i -lt 40 ] && ! qrtr-lookup 2>/dev/null | awk '$1 == 2 { f = 1 } END { exit !f }'; do
		sleep 0.5; i=$((i + 1))
	done
	log "modem: $(cat /sys/class/remoteproc/remoteproc1/state), $(qrtr-lookup 2>/dev/null | tail -n +2 | wc -l) QMI services"
	;;
display)
	modprobe msm_drm 2>/dev/null
	sleep 8
	log "drm: $(ls /dev/dri 2>/dev/null | tr '\n' ' ')  DSI-1: $(cat /sys/class/drm/card0-DSI-1/status 2>/dev/null)"
	log "NOTE: do not run 'modetest -s' - the modeset hangs in sde_cesta"
	;;
wifi)
	# Four things must be in place before the host driver will probe. Any one
	# of them missing surfaces as the same unhelpful line:
	#   cnss: Failed to probe host driver, err = -1
	# See PORTING-NOTES "Wi-Fi". DMS answering err 16 ("not provisioned") is
	# expected and harmless once macloader has supplied the MAC.
	mount_vendor
	# WCNSS_qcom_cfg.ini is a symlink into /vendor/etc/wifi/kiwi_v2, but
	# mount_vendor puts the erofs at /mnt/vendor. Without this the driver has
	# no config and the probe fails.
	[ -e /vendor ] || ln -s /mnt/vendor /vendor
	# The real MAC is in EFS. wlan_mac.bin points at a persist path
	# (/mnt/vendor/persist/kiwi_v2) that does not exist on this device.
	mountpoint -q /mnt/efs || { mkdir -p /mnt/efs
		mount -o ro /dev/disk/by-partlabel/efs /mnt/efs; }
	MAC=$(tr -d ' \t\r\n' < /mnt/efs/wifi/.mac.info 2>/dev/null)
	[ -n "$MAC" ] || { log "wifi: no MAC in /mnt/efs/wifi/.mac.info"; exit 1; }
	# DMS lives on the modem, so the modem has to be running first.
	[ "$(cat /sys/class/remoteproc/remoteproc1/state 2>/dev/null)" = "running" ] ||
		"$0" modem
	# cnss2 brings up the WLAN platform driver and creates the write-only
	# macloader nodes under /sys/wifi. Nothing loads it automatically here:
	# modules.alias is shipped renamed to modules.alias.disabled, so udev never
	# matches the PCIe modalias. Load it explicitly and wait for the nodes,
	# rather than assuming something else got there first.
	if [ ! -e /sys/wifi/mac_addr ]; then
		modprobe rfkill 2>/dev/null
		modprobe cfg80211 2>/dev/null
		modprobe cnss2 2>/dev/null
		i=0
		while [ $i -lt 15 ] && [ ! -e /sys/wifi/mac_addr ]; do sleep 1; i=$((i + 1)); done
	fi
	[ -e /sys/wifi/mac_addr ] || { log "wifi: cnss2 did not create /sys/wifi/mac_addr"; exit 1; }

	# Both macloader nodes are write-only, and both must be written *before*
	# the host driver loads.
	printf '%s' "$MAC" > /sys/wifi/mac_addr 2>/dev/null ||
		log "wifi: macloader mac_addr not writable"
	echo 1 > /sys/wifi/ant 2>/dev/null
	modprobe qca_cld3_kiwi_v2 2>/dev/null
	i=0
	while [ $i -lt 25 ] && [ ! -e /sys/class/net/wlan0 ]; do sleep 1; i=$((i + 1)); done
	[ -e /sys/class/net/wlan0 ] || { log "wifi FAILED - dmesg | grep cnss"; exit 1; }
	# wlan0 appears with a random MAC even when macloader accepted ours.
	if [ "$(cat /sys/class/net/wlan0/address)" != "$(echo "$MAC" | tr 'A-F' 'a-f')" ]; then
		ip link set wlan0 down
		ip link set wlan0 address "$MAC"
	fi
	ip link set wlan0 up
	log "wifi ready: wlan0 $(cat /sys/class/net/wlan0/address)"
	;;
audio)
	# INCOMPLETE - still no sound card, but much further than before.
	#
	# Working now (all of this was missing after the sda60 migration):
	#   * ADSP firmware. adsp.* AND adsp_dtb.* both live in the apnhlos
	#     partition, not in vendor/firmware. Without adsp_dtb the remoteproc
	#     fails with "Failed to load program segments: -2" and stays offline.
	#   * pd-mapper (apk add soc-qcom-pd-mapper pd-mapper-openrc) plus the PD
	#     map files: it exits with "no pd maps available" until the *.jsn from
	#     apnhlos are copied into /lib/firmware.
	#   * the dsp partition mounted where the DSP expects it, /vendor/dsp.
	#
	# Result: ADSP boots and runs, appears on QRTR node 5, GPR attaches
	# ("gpr-lite probe success"), and the kernel registers a PDR lookup for
	# avs/audio (msm/adsp/audio_pd).
	#
	# Still blocked: that audio protection domain never comes up, so
	#   spf-core-platform: __spf_core_is_apm_ready: send_command ret
	#   gpr_send_pkt: q6 state is down
	# repeat forever and no card registers. Node 5 exposes servreg, subsys
	# control, CoreSight and SLIMbus - but no audio/APM service.
	#
	# Compared against Android (which has working audio): it runs
	# /vendor/bin/audioadsprpcd audiopd adsp, uses the same
	# /dev/fastrpc-adsp-secure node, also runs pd-mapper, and its card is
	# "sun-mtp-snd-card" - the same machine driver we load.
	#
	# Remaining blocker: adsp_loader still refuses -
	#   adsp-loader: adsp_load_fw: ADSP state = 0
	#   adsp-loader: adsp_load_fw: failed to read adsp state
	#   adsp-loader: adsp_load_fw: Q6 image loading failed
	# so the audio PD never starts and no card registers.
	mount_vendor
	[ -e /vendor ] || ln -s /mnt/vendor /vendor

	# ADSP firmware from apnhlos, if not already staged.
	if [ ! -f /lib/firmware/adsp.mdt ] || [ ! -f /lib/firmware/adsp_dtb.mdt ]; then
		mkdir -p /mnt/apn
		mountpoint -q /mnt/apn || mount -o ro /dev/disk/by-partlabel/apnhlos_a /mnt/apn
		cp -f /mnt/apn/image/adsp.* /mnt/apn/image/adsp_dtb.* /lib/firmware/ 2>/dev/null
		cp -f /mnt/apn/image/*.jsn /lib/firmware/ 2>/dev/null
		log "adsp firmware + pd maps installed"
	fi

	# The DSP looks for its modules under /vendor/dsp.
	mountpoint -q /mnt/vendor/dsp ||
		mount -o ro /dev/disk/by-partlabel/dsp_a /mnt/vendor/dsp 2>/dev/null

	# PDR needs pd-mapper serving the maps before the ADSP is asked for a PD.
	pidof pd-mapper >/dev/null 2>&1 || systemctl start pd-mapper >/dev/null 2>&1
	pidof pd-mapper >/dev/null 2>&1 || log "audio: pd-mapper not running"

	if [ "$(cat /sys/class/remoteproc/remoteproc0/state 2>/dev/null)" != "running" ]; then
		echo start > /sys/class/remoteproc/remoteproc0/state 2>/dev/null
		sleep 8
	fi
	log "adsp: $(cat /sys/class/remoteproc/remoteproc0/state 2>/dev/null)"

	# Start the audio protection domain. This is the piece Android provides as
	# /vendor/bin/audioadsprpcd audiopd adsp, and without it spf_core never
	# becomes ready. pmos-audiopd holds the fd, so it must keep running.
	if [ -e /dev/fastrpc-adsp-secure ]; then
		pidof pmos-audiopd >/dev/null 2>&1 ||
			systemctl start pmos-audiopd >/dev/null 2>&1
		sleep 2
	fi

	modprobe q6_dlkm 2>/dev/null

	# LPASS power votes FIRST. lpass-cdc takes its lpass_core_hw_vote /
	# lpass_audio_hw_vote clocks once, at probe, and silently runs without
	# them if the provider is not there yet (any devm_clk_get error, even
	# -EPROBE_DEFER, becomes "no vote"). The provider is audio-ext-clk-up in
	# wcd9xxx_dlkm (qcom,audio-ref-clk), which only got loaded later as a
	# machine_dlkm dependency - so whenever fw_devlink had already given up
	# waiting (deferred-probe timeout, ~25 s into boot) lpass-cdc probed
	# unvoted, and the first VA macro register access during card
	# registration reset the SoC (2026-10-03/04 boot loops).
	votes_bound() {
		[ -e /sys/bus/platform/devices/soc:vote_lpass_core_hw/driver ] &&
			[ -e /sys/bus/platform/devices/soc:vote_lpass_audio_hw/driver ]
	}
	if grep -q "^lpass_cdc_dlkm " /proc/modules && ! votes_bound; then
		log "audio: lpass_cdc probed before its LPASS vote clocks existed - NOT registering the card (it would reset the SoC); reboot"
		exit 1
	fi
	modprobe wcd9xxx_dlkm 2>/dev/null
	i=0
	until votes_bound || [ $i -ge 10 ]; do sleep 1; i=$((i + 1)); done
	if ! votes_bound; then
		log "audio: LPASS hw vote clocks not bound - NOT registering the card (it would reset the SoC)"
		exit 1
	fi
	log "audio: LPASS hw vote clocks bound"

	# The LPASS macros supply the DAIs the machine driver links against; the
	# module list does not pull them in on its own.
	for m in lpass_cdc_rx_macro_dlkm lpass_cdc_tx_macro_dlkm \
	         lpass_cdc_va_macro_dlkm swr_dmic_dlkm swr_haptics_dlkm; do
		modprobe "$m" 2>/dev/null
	done

	modprobe machine_dlkm 2>/dev/null

	# Ask the adsprpc driver to bring up the ADSP audio PD. This is what
	# postmarketOS's adsp-audio service does, and it is the mainline equivalent
	# of Android's /vendor/bin/audioadsprpcd audiopd adsp - without some such
	# request the PD is never started and PDR waits forever. It gets us as far
	# as msm_asoc_machine_probe() running and stops the endless
	# "gpr_send_pkt: q6 state is down".
	[ -e /sys/kernel/boot_adsp/boot ] && echo 1 > /sys/kernel/boot_adsp/boot 2>/dev/null
	sleep 5

	# The card will not register on its own: the DT sound node asks for BT
	# audio, whose btfmcodec_dev component we can never produce, so the
	# machine driver defers.  pmos-audio-card.sh drives it past
	# qcom,max_defer_count so it drops those links and registers anyway.
	/usr/local/bin/pmos-audio-card.sh 2>&1 | while read -r l; do log "$l"; done

	if [ -e /proc/asound/cards ] && ! grep -q "no soundcards" /proc/asound/cards; then
		log "audio ready: $(sed -n 1p /proc/asound/cards | tr -s \" \")"
	else
		log "audio INCOMPLETE - no sound card"
	fi
	;;
deadman)
	echo 0 > /sys/module/gh_wdt_tame/parameters/pet 2>/dev/null &&
		log "DEADMAN ARMED - reboots in ~30s unless 'vendor-up.sh alive' runs" ||
		log "no gh_wdt_tame pet parameter in this kernel"
	;;
alive)
	echo 1 > /sys/module/gh_wdt_tame/parameters/pet 2>/dev/null &&
		log "petting resumed" || log "no gh_wdt_tame pet parameter"
	;;
time_daemon)
	# pa2q-timed.service (PrivateMounts=yes: these mounts stay in its own
	# namespace). The vendor time_daemon serves @time_genoff (an abstract
	# socket, so every namespace reaches it), which qseecomd's time listener
	# asks when TrustZone wants the time (QWES licences check it).
	wait_chroot time_daemon
	mount -t tmpfs -o mode=0771 timed-data $R/data || exit 1
	mkdir -p $R/data/vendor/time $R/data/.p/lower $R/data/.p/upper $R/data/.p/work
	mount -o ro,noload /dev/disk/by-partlabel/persist $R/data/.p/lower || exit 1
	mount -t overlay -o lowerdir=$R/data/.p/lower,upperdir=$R/data/.p/upper,workdir=$R/data/.p/work \
		persist-ovl $R/mnt/vendor/persist || exit 1
	# Seed the offsets (Android keeps them on its encrypted /data): an int64
	# of ms from the RTC per time base. Without them TZ and the modem get
	# the bare RTC (1970). Bases: 1 TOD, 2 USER, 3 SECURE, 12 UTC, 13 (qwes).
	python3 - $R/data/vendor/time <<'PY' || exit 1
import struct, sys, time
rtc = int(open("/sys/class/rtc/rtc0/since_epoch").read())
off = int(time.time() * 1000) - rtc * 1000
for b in (1, 2, 3, 12, 13):
    open("%s/ats_%d" % (sys.argv[1], b), "wb").write(struct.pack("<q", off))
PY
	log "time_daemon: starting"
	exec chroot $R /system/bin/sh -c 'LD_PRELOAD=/system/lib64/libbinder.so:/pa2q-qsee-root-shim.so LD_LIBRARY_PATH=/vendor/lib64 exec /vendor/bin/time_daemon'
	;;
qseecomd)
	# pa2q-qseecomd.service runs this with PrivateMounts=yes: every mount
	# below stays in its own namespace. The vendor qseecomd serves
	# TrustZone's listeners (GP file system on persist, SSD, RPMB, GPT,
	# time, ...). TZ's licence store (PFM, which the modem's Smart Transmit
	# licence comes from) is rollback-protected by RPMB: without RPMB every
	# QWES call fails with error 20 and the modem crashes once online.
	# Nothing it can write is real:
	# - persist: read-only, noload (no journal replay);
	# - /data (tzstorage, misc/qsee): tmpfs;
	# - ssd: a tmpfs copy at /dev/block/bootdevice/by-name/ssd (all its
	#   listeners abort if it can't open one);
	# - RPMB: read-only. librpmb looks for /dev/0:0:0:49476 (the RPMB well-
	#   known LU) and /dev/ufs-bsg0 (UFS descriptor queries, fatal if
	#   missing), and picks UFS from where /dev/block/bootdevice points. Both
	#   nodes are bound in here only (empty placeholder files in the host
	#   /dev are the mount points; the kernel has ufs-bsg0 but /dev doesn't).
	#   pa2q-rpmb-ro-shim.so sits between librpmb and them: RPMB reads and
	#   UFS query reads pass, every write or key frame is refused, anything
	#   unknown latches it shut; it also makes any block device open
	#   read-only (the GPT listener finds UFS now, but no disk in here).
	#   Its log: /run/pa2q-rpmb/shim.log.
	wait_chroot qseecomd
	after_daemon time_daemon 4
	mkdir -p $R/mnt/vendor/persist $R/data /run/pa2q-rpmb
	mount -o ro,noload /dev/disk/by-partlabel/persist $R/mnt/vendor/persist || exit 1
	mount -t tmpfs -o mode=0771 qsee-data $R/data &&
		mkdir -p $R/data/vendor/tzstorage $R/data/misc/qsee $R/data/pa2q-rpmb $R/data/pa2q-dev &&
		mount --bind /run/pa2q-rpmb $R/data/pa2q-rpmb || exit 1
	U=platform/soc/1d84000.ufshc
	mount -t tmpfs -o mode=0755 qsee-block $R/dev/block &&
		mkdir -p $R/dev/block/$U/by-name &&
		ln -s $U $R/dev/block/bootdevice &&
		dd if=/dev/disk/by-partlabel/ssd of=$R/dev/block/$U/by-name/ssd \
			bs=8192 count=1 status=none || exit 1
	[ -f $R/pa2q-rpmb-ro-shim.so ] || { log "qseecomd: no RPMB shim, not starting"; exit 1; }
	mknod -m 600 $R/data/pa2q-dev/ufs-bsg0 c $(tr : ' ' < /sys/class/bsg/ufs-bsg0/dev) || exit 1
	for n in 0:0:0:49476 ufs-bsg0; do
		[ -e $R/dev/$n ] || : > $R/dev/$n
		chmod 600 $R/dev/$n
	done
	mount --bind /dev/bsg/0:0:0:49476 $R/dev/0:0:0:49476 &&
		mount --bind $R/data/pa2q-dev/ufs-bsg0 $R/dev/ufs-bsg0 || exit 1
	log "qseecomd: starting (persist ro, ssd copy, RPMB read-only)"
	# /vendor/lib64 first: the system libxml2 needs the i18n APEX. The
	# system libbinder for the system libbinder_ndk (libops, the HDCP
	# listener). pa2q-qsee-root-shim.so keeps it root: it would switch to
	# uid 1000, which is the desktop user here (see the shim).
	exec chroot $R /system/bin/sh -c 'PA2Q_RPMB_LOG=/data/pa2q-rpmb/shim.log LD_PRELOAD=/system/lib64/libbinder.so:/pa2q-qsee-root-shim.so:/pa2q-rpmb-ro-shim.so LD_LIBRARY_PATH=/vendor/lib64 exec /vendor/bin/qseecomd'
	;;
ssgtzd)
	# pa2q-ssgtzd.service. Qualcomm's SSG TZ daemon: hosts the QWES and
	# sec_channel services, the TZ side of qwesd and qms, and the modem's
	# MinkModemOpener (QRTR 5009/5013). Android runs it as system:
	# pa2q-as-system-shim.so reports uid 1000 while it stays root. Its init
	# sockets come from pa2q-ssgtzd-run.
	wait_chroot ssgtzd
	after_daemon qseecomd 8
	log "ssgtzd: starting"
	PA2Q_SSGTZD_PRELOAD=/system/lib64/libbinder.so:/pa2q-as-system-shim.so \
		exec /usr/local/lib/pa2q/pa2q-ssgtzd-run
	;;
qwesd)
	# pa2q-qwesd.service. The QWES licence daemon (Android: user system,
	# group system inet; /data/vendor/qwes, here tmpfs).
	wait_chroot qwesd
	after_daemon ssgtzd 10
	mount -t tmpfs -o mode=0771 qwesd-data $R/data && mkdir -p $R/data/vendor/qwes || exit 1
	log "qwesd: starting"
	exec chroot $R /system/bin/sh -c 'LD_PRELOAD=/system/lib64/libbinder.so:/pa2q-qsee-root-shim.so:/pa2q-as-system-shim.so LD_LIBRARY_PATH=/vendor/lib64 exec /vendor/bin/qwesd'
	;;
qms)
	# pa2q-qms.service. QWES/QMS (LicenseModule, a QMI ModemInterface). It
	# drops itself (minijail) to uid/gid 1001, Android's radio (qms.rc: radio
	# radio). /pa2q-lib holds libcom.android.tethering.connectivity_native.so
	# from com.android.tethering.capex, which it links.
	wait_chroot qms
	after_daemon qwesd 8
	mount -t tmpfs -o mode=0771 qms-data $R/data &&
		mkdir -p $R/data/vendor/qms/qhcp $R/data/vendor/qms_logs/main \
			$R/data/vendor/qms_logs/other $R/data/vendor/qms_logs/config &&
		chown -R 1001:1001 $R/data/vendor/qms $R/data/vendor/qms_logs || exit 1
	# pa2q-qms-wakelock-shim.so: its first wake lock waits for binder's
	# service manager for good; the shim makes that wait sleep instead of
	# spinning a core at 100% (see the shim).
	[ -e $R/pa2q-qms-wakelock-shim.so ] || { log "qms: no wake lock shim"; exit 1; }
	log "qms: starting"
	exec chroot $R /system/bin/sh -c 'LD_PRELOAD=/system/lib64/libbinder.so:/pa2q-qms-wakelock-shim.so LD_LIBRARY_PATH=/vendor/lib64:/pa2q-lib exec /vendor/bin/qms'
	;;
sim)
	# pa2q-sim.service, which ModemManager starts after. On Android the RIL
	# activates the SIM's primary GW provisioning session; nothing does here,
	# and ModemManager then fails the modem for good with "sim-missing" ("GW
	# primary session index unknown"). Once the session is active the modem
	# checks its feature licences (Smart Transmit) within seconds and crashes
	# without them, so the licence chain (up to qms) comes first. The AID is
	# the card's own USIM application (first slot that has one).
	after_daemon qms 15
	i=0
	while :; do
		st=$(qmicli -d qrtr://0 --uim-get-card-status 2>/dev/null)
		if printf '%s\n' "$st" | grep -q "Primary GW: *slot"; then
			log "sim: primary GW session already active"
			exit 0
		fi
		usim=$(printf '%s\n' "$st" | awk '
			/^Slot \[/ { slot = $2; gsub(/[^0-9]/, "", slot); u = 0 }
			/Application type:/ { u = ($0 ~ /usim/) }
			u && /Application ID:/ { getline; gsub(/[ \t]/, ""); print slot, $0; exit }')
		[ -n "$usim" ] && break
		[ $i -lt 60 ] || { log "sim: no USIM application after 2 min"; exit 1; }
		sleep 2; i=$((i + 1))
	done
	set -- $usim
	qmicli -d qrtr://0 --uim-change-provisioning-session="slot=$1,activate=yes,session-type=primary-gw-provisioning,aid=$2" >/dev/null &&
		log "sim: primary GW session activated (slot $1)" ||
		{ log "sim: provisioning failed"; exit 1; }
	;;
mm-wait)
	# ModemManager's ExecStartPre (ModemManager.service.d/50-pa2q-modem.conf).
	# MM must see the modem's QMI services (port qrtr0) before or together
	# with rmnet_ipa0: probed alone first, rmnet_ipa0 (a virtual netdev, no
	# driver) is dropped for good and the modem is never created ("Missing
	# net port"). Waits for DMS on the modem's node, 30 s at most.
	i=0
	while [ $i -lt 60 ] && ! { [ -e /sys/class/net/rmnet_ipa0 ] &&
		qrtr-lookup 2>/dev/null | awk '$1 == 2 && $4 == 0 { f = 1 } END { exit !f }'; }; do
		sleep 0.5; i=$((i + 1))
	done
	[ $i -lt 60 ] || log "mm-wait: no modem after 30 s, starting ModemManager anyway"
	;;
*)
	echo "usage: vendor-up.sh {gpu|modem|display|wifi|audio|mm-wait|deadman|alive|time_daemon|qseecomd|ssgtzd|qwesd|qms|sim}" >&2
	exit 2
	;;
esac
