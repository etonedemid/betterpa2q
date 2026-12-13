# Modem and LTE data

The modem's support services, the licence and RF bring-up, and mobile data through IPA/rmnet and ModemManager.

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
    [`device/tqftpserv-qrtr-node.patch`](../device/tqftpserv-qrtr-node.patch):
    this kernel's QRTR name service drops announcements whose node field is
    0, which is what libqrtr's `qrtr_publish()` sends from an unbound socket
    (rmtfs only works because it binds port 14). Unit
    `pa2q-tqftpserv.service`. With the files served, the modem boots `online`.
  - **ModemManager:** `78-pa2q-mm-rmnet-ipa.rules` tags `rmnet_ipa0` (a
    virtual netdev, so the stock `DRIVERS=="ipa"` rule never matches);
    `ModemManager.service.d/50-pa2q-modem.conf` waits for the modem
    (`vendor-up.sh mm-wait`; probed alone first, `rmnet_ipa0` is dropped for
    good) and preloads [`device/pa2q-mm-ipa-shim.c`](../device/pa2q-mm-ipa-shim.c),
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
    [`device/pa2q-rpmb-ro-shim.c`](../device/pa2q-rpmb-ro-shim.c) is preloaded:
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
    The RPMB write counter ([`device/pa2q-rpmb-read.py`](../device/pa2q-rpmb-read.py) `counter`, read-only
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
    - **IPA pipes:** [`device/pa2q-ipa.c`](../device/pa2q-ipa.c) does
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
