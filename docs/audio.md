# Audio

Speaker and desktop microphone through the vendor AudioReach stack. Call audio is in [telephony.md](telephony.md).

### Audio — load order matters (the 2026-10-03/04 "boot loops")

`pmos-audio` → [`device/vendor-up.sh`](../device/vendor-up.sh) `audio` brings up the
ADSP, the LPASS macros and `machine_dlkm`, then
[`device/pmos-audio-card.sh`](../device/pmos-audio-card.sh) burns through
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
([`device/pa2q-agm-server`](../device/pa2q-agm-server)), not in `start_pre`, so a
missing card no longer holds the default runlevel (and sshd) for 120 s.

### Audio - desktop sound (PipeWire) goes through the vendor agmplay

Verified by ear 2026-10-31. **The native AudioReach stack is silent**: the
open-source `agm_server` + libagm/gsl/acdb runs the whole graph (amp reaches
`TAS_POWER_ACTIVE`, data flows, no errors) but nothing comes out, with the same
ACDB, card-defs and KVs that work for the vendor `agmplay` in `/opt/adroot`.
Root cause unknown; `agm_server` and `pa2q-spkprot` are out of the default
runlevel so the two stacks don't fight over the DSP.

- [`device/50-pa2q-speaker.conf`](../device/50-pa2q-speaker.conf)
  (`/etc/pipewire/pipewire.conf.d/`): the "Speaker" sink is a `pipe-tunnel`
  writing S16LE/48k/stereo into `/run/pa2q-speaker.fifo`. It never suspends:
  agmplay starved of data for a while stays silent afterwards.
- [`device/pa2q-speaker-bridge`](../device/pa2q-speaker-bridge) (+ `.initd`, before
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
  kernel log. [`kernel/pa2q-dmic-routes`](../kernel/pa2q-dmic-routes) is a
  20-line module that adds the 18 routes to the running card
  (`snd_soc_dapm_add_routes`); see its `build.sh`.
- **A second vendor process captures nothing while agmplay plays.**
  `libagmclient` runs AGM in-process, so each tool has its own stack on the
  one DSP channel. [`device/pa2q-mic-shim.c`](../device/pa2q-mic-shim.c),
  LD_PRELOADed into the bridge's agmplay from `/opt/adroot/pa2q-mic-shim.so`,
  records from a thread inside that process instead. It makes the vendor
  `agmcap`'s calls (read from its disassembly): `CODEC_DMA-LPAIF_RXTX-TX-3`,
  DEVICETX HANDSETMIC `0xA3000004`, STREAMTX PCM_RECORD `0xB1000001`,
  instance 1, AGM PCM 101, 48 kHz mono S16.
- [`device/50-pa2q-mic.conf`](../device/50-pa2q-mic.conf): the "Microphone"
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
