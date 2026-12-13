# Calls, SMS and call audio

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
  `pa2q-call-audio.service` ([`device/pa2q-call-audio`](../device/pa2q-call-audio))
  watches ModemManager's calls. While one is active or held, it stops
  `pa2q-speaker-bridge` (its agmplay holds the DSP) and runs
  [`pa2q-callaudio-run`](../device/pa2q-callaudio-run), which sets up the
  call's audio the way Android's audio HAL does: a `PAL_STREAM_VOICE_CALL`
  stream through the vendor PAL (`libar-pal.so`) in the vendor chroot. The
  ADSP then connects the modem's voice session to the earpiece and the mic;
  no call audio passes through Linux. The runner uses a private mount
  namespace (tmpfs `/data` and `/dev/socket`, a logd listener writing
  `/run/pa2q-callaudio.log`, a private binderfs with Android's
  servicemanager and `pa2q-binder-shim`) and preloads
  [`pa2q-callaudio.c`](../device/pa2q-callaudio.c) into a bionic process.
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
