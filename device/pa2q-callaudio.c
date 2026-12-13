/*
 * pa2q-callaudio: route a cellular call's audio on the S25+ (pa2q) the way
 * Android's audio HAL does: open a PAL_STREAM_VOICE_CALL stream through the
 * vendor PAL (libar-pal.so) inside the vendor chroot. The ADSP then connects
 * the modem's voice session (VSID VOICEMMODE1) to the speaker or earpiece
 * and the microphone; no audio data passes through this process.
 *
 * It is a preload library, like pa2q-camtest: its constructor starts a
 * thread that opens and starts the stream, then holds it until the host
 * process gets SIGTERM/SIGINT (or PA2Q_SECS runs out), and closes it.
 * Run it with pa2q-callaudio-run.
 *
 * The PAL types below are the SM8750 ones from Qualcomm's open-source PAL
 * (arpal-lx, inc/PalDefs.h; enum values checked against the vendor
 * library's name tables), except struct pal_device, which is 368 bytes in
 * Samsung's build.
 *
 * Environment: PA2Q_RX output device (3 = speaker, 2 = earpiece),
 * PA2Q_TX input device (28 = handset mic), PA2Q_VSID (0x11C05000,
 * VOICEMMODE1), PA2Q_VOL voice volume 0..100 (80), PA2Q_SECS seconds to
 * hold the stream (0 = until signalled), PA2Q_MUTE (unset: leave the
 * uplink mute alone, 0/1: set it after start).
 *
 * Test mode, PA2Q_REC: open a capture stream next to the call stream and
 * log the level of what it reads every half second. PA2Q_REC=mic records
 * the handset mic directly (deep-buffer stream), PA2Q_REC=up the call's
 * processed uplink (incall record), PA2Q_REC=down its downlink;
 * PA2Q_NOCALL=1 skips the call stream (mic test only). PA2Q_TONE=amp plays
 * a 1 kHz tone on device PA2Q_TONE_DEV (3, speaker) from second 2 to 5 of
 * the test, so the mic has something to hear; without PA2Q_TONE the "tone"
 * control command turns it on and off (amplitude 8000).
 *
 * Build: clang --target=aarch64-linux-android29 -fuse-ld=lld -shared -fPIC
 *   -nostdlib -O2 -mno-outline-atomics -Wall pa2q-callaudio.c
 *   -o pa2q-callaudio.so -L<bionic> -lc -ldl
 */
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

typedef long ssize_t;
extern void *dlopen(const char *, int);
extern void *dlsym(void *, const char *);
extern char *dlerror(void);
extern int dprintf(int, const char *, ...);
extern char *getenv(const char *);
extern long strtol(const char *, char **, int);
extern int pthread_create(void *, const void *, void *(*)(void *), void *);
extern int usleep(unsigned int);
extern void *memset(void *, int, size_t);
extern int strcmp(const char *, const char *);
extern char *strchr(const char *, int);
extern void _exit(int);
extern int sigaction(int, const void *, void *);

#define RTLD_NOW 2
#define RTLD_GLOBAL 0x100
#define log(...) dprintf(2, "callaudio: " __VA_ARGS__)

/* PalDefs.h (SM8750) */
#define PAL_MAX_CHANNELS_SUPPORTED 64
#define PAL_STREAM_VOICE_CALL 14
#define PAL_AUDIO_INPUT_OUTPUT 3
#define PAL_AUDIO_INPUT 2
#define PAL_STREAM_DEEP_BUFFER 2
#define PAL_STREAM_VOICE_CALL_RECORD 11
#define PAL_DEVICE_IN_TELEPHONY_RX 45	/* vendor value (open-source PAL: 44) */
#define PAL_AUDIO_FMT_PCM_S16_LE 1
#define PAL_CHMAP_CHANNEL_FL 1

struct pal_channel_info {
	uint16_t channels;
	uint8_t ch_map[PAL_MAX_CHANNELS_SUPPORTED];
};

struct pal_media_config {
	uint32_t sample_rate;
	uint32_t bit_width;
	uint32_t aud_fmt_id;
	struct pal_channel_info ch_info;
};

struct pal_stream_info {		/* the union's largest member */
	int64_t version, size, duration_us;
	bool has_video, is_streaming;
	int32_t loopback_type, tx_proxy_type, rx_proxy_type, haptics_type;
};

struct pal_voice_call_info {
	uint32_t VSID;
	uint32_t tty_mode;
};

struct pal_voice_record_info {
	int64_t version, size;
	uint32_t record_direction;	/* 1 uplink, 2 downlink, 3 both */
};

struct pal_stream_attributes {
	uint32_t type;
	union {
		struct pal_stream_info opt_stream_info;
		struct pal_voice_record_info voice_rec_info;
		struct pal_voice_call_info voice_call_info;
	} info;
	uint32_t flags;
	uint32_t direction;
	struct pal_media_config in_media_config;
	struct pal_media_config out_media_config;
	uint8_t spare[256];	/* room for fields a newer PAL may read */
};

struct pal_device {
	uint32_t id;
	struct pal_media_config config;
	struct { int card_id, device_num; } address;
	char sndDevName[128];
	char custom_key[128];
	/* Samsung's build already has the newer trailing pal_address_type_t
	 * addressV1 (arpal-lx SM8850): its Stream::create copies the device
	 * array with a 0x170-byte stride. */
	uint8_t addressV1[20];
};

_Static_assert(sizeof(struct pal_device) == 368, "pal_device layout");

struct pal_buffer {
	uint8_t *buffer;
	size_t size, offset;
	void *ts;
	uint32_t flags;
	size_t metadata_size;
	uint8_t *metadata;
	struct { int handle; uint32_t size, offset; } alloc_info;
	uint64_t frame_index;
};

struct pal_buffer_config {
	size_t buf_count, buf_size, max_metadata_size;
};

struct pal_volume_data {
	uint32_t no_of_volpair;
	struct { uint32_t channel_mask; float vol; } volume_pair[1];
};

static int (*pal_init)(void);
static int (*pal_stream_open)(struct pal_stream_attributes *, uint32_t,
			      struct pal_device *, uint32_t, void *, void *,
			      uint64_t, void **);
static int (*pal_stream_start)(void *);
static int (*pal_stream_stop)(void *);
static int (*pal_stream_close)(void *);
static int (*pal_stream_set_volume)(void *, struct pal_volume_data *);
static int (*pal_stream_set_mute)(void *, bool);
static ssize_t (*pal_stream_read)(void *, struct pal_buffer *);
static ssize_t (*pal_stream_write)(void *, struct pal_buffer *);
static int (*pal_stream_set_buffer_size)(void *, struct pal_buffer_config *,
					 struct pal_buffer_config *);

static volatile int stop;

static long env(const char *name, long def)
{
	const char *v = getenv(name);

	return v && *v ? strtol(v, 0, 0) : def;
}

static void media(struct pal_media_config *m)
{
	m->sample_rate = 48000;
	m->bit_width = 16;
	m->aud_fmt_id = PAL_AUDIO_FMT_PCM_S16_LE;
	m->ch_info.channels = 1;
	m->ch_info.ch_map[0] = PAL_CHMAP_CHANNEL_FL;
}

/* PA2Q_REC test: read a capture stream and log its level. */
static void *record(const char *what)
{
	static struct pal_stream_attributes a;
	static struct pal_device d;
	struct pal_buffer_config cfg = { 4, 1920, 0 };	/* 20 ms mono 48 kHz */
	void *s = 0;
	int r;

	memset(&a, 0, sizeof(a));
	memset(&d, 0, sizeof(d));
	a.direction = PAL_AUDIO_INPUT;
	media(&a.in_media_config);
	media(&a.out_media_config);
	media(&d.config);
	if (what[0] == 'm') {
		a.type = PAL_STREAM_DEEP_BUFFER;
		d.id = env("PA2Q_TX", 28);
	} else {
		a.type = PAL_STREAM_VOICE_CALL_RECORD;
		a.info.voice_rec_info.record_direction = what[0] == 'u' ? 1 : 2;
		d.id = PAL_DEVICE_IN_TELEPHONY_RX;
	}
	r = pal_stream_open(&a, 1, &d, 0, 0, 0, 0, &s);
	log("rec %s: open (type %u, dev %u) %d\n", what, a.type, d.id, r);
	if (r || !s)
		return 0;
	if (pal_stream_set_buffer_size)
		log("rec %s: set_buffer_size %d\n", what,
		    pal_stream_set_buffer_size(s, &cfg, 0));
	r = pal_stream_start(s);
	log("rec %s: start %d\n", what, r);
	if (r) {
		pal_stream_close(s);
		return 0;
	}
	return s;
}

static void record_poll(void *s, const char *what, long tick)
{
	static int16_t pcm[960];
	static long sum2, n, peak;
	struct pal_buffer b;
	ssize_t got;
	long i, v;

	memset(&b, 0, sizeof(b));
	b.buffer = (uint8_t *)pcm;
	b.size = sizeof(pcm);
	got = pal_stream_read(s, &b);
	for (i = 0; i < got / 2; i++) {
		v = pcm[i] < 0 ? -pcm[i] : pcm[i];
		sum2 += v * v;
		if (v > peak)
			peak = v;
	}
	if (got > 0)
		n += got / 2;
	if (got < 0 || tick % 25 == 0) {
		long mean = n ? sum2 / n : 0, rms = 0;

		while ((rms + 1) * (rms + 1) <= mean)
			rms++;
		log("rec %s: read %ld, %ld samples, rms %ld, peak %ld\n", what,
		    (long)got, n, rms, peak);
		sum2 = n = peak = 0;
	}
}

/* PA2Q_TONE test: a playback stream for a 1 kHz tone. */
static void *tone_open(void)
{
	static struct pal_stream_attributes a;
	static struct pal_device d;
	struct pal_buffer_config cfg = { 4, 1920, 0 };
	void *s = 0;
	int r;

	memset(&a, 0, sizeof(a));
	memset(&d, 0, sizeof(d));
	a.type = PAL_STREAM_DEEP_BUFFER;
	a.direction = 1;			/* PAL_AUDIO_OUTPUT */
	media(&a.in_media_config);
	media(&a.out_media_config);
	media(&d.config);
	d.id = env("PA2Q_TONE_DEV", 3);
	r = pal_stream_open(&a, 1, &d, 0, 0, 0, 0, &s);
	log("tone: open (dev %u) %d\n", d.id, r);
	if (r || !s)
		return 0;
	if (pal_stream_set_buffer_size)
		pal_stream_set_buffer_size(s, 0, &cfg);
	r = pal_stream_start(s);
	log("tone: start %d\n", r);
	if (r) {
		pal_stream_close(s);
		return 0;
	}
	return s;
}

static void tone_write(void *s, bool on)
{
	/* one 20 ms period of 1 kHz at 48 kHz is 48 samples, 20 periods */
	static const int16_t sine[48] = {
		0, 4276, 8480, 12539, 16383, 19947, 23170, 25996, 28377, 30273,
		31650, 32487, 32767, 32487, 31650, 30273, 28377, 25996, 23170,
		19947, 16383, 12539, 8480, 4276, 0, -4276, -8480, -12539, -16383,
		-19947, -23170, -25996, -28377, -30273, -31650, -32487, -32767,
		-32487, -31650, -30273, -28377, -25996, -23170, -19947, -16383,
		-12539, -8480, -4276 };
	static int16_t pcm[960];
	struct pal_buffer b;
	long i, amp = env("PA2Q_TONE", 8000);

	for (i = 0; i < 960; i++)
		pcm[i] = on ? sine[i % 48] * amp / 32767 : 0;
	memset(&b, 0, sizeof(b));
	b.buffer = (uint8_t *)pcm;
	b.size = sizeof(pcm);
	pal_stream_write(s, &b);
}

/* Live control: the runner binds a host directory at /tmp/pa2q, so the
 * host can drop commands into its "ctl" file while a call is up. Each line
 * is one command; results go to the log.
 *   mute 0|1                     pal_stream_set_mute on the call stream
 *   vol 0..100                   call volume
 *   sp ID HEX                    pal_stream_set_param(call, ID, {len, HEX})
 *   gef ID DEV STYPE DIR HEX     pal_gef_rw_param (vendor DIR: 1 write,
 *                                0 read) and log the buffer afterwards
 *   tone 0|1                     1 kHz tone on PA2Q_TONE_DEV
 *   rec mic|up|down|off          capture stream whose level is logged
 */
static int (*pal_stream_set_param)(void *, uint32_t, void *);
static int (*pal_gef_rw_param)(uint32_t, void *, size_t, uint32_t, uint32_t,
			       unsigned int);
extern int open(const char *, int, ...);
extern ssize_t read(int, void *, size_t);
extern int close(int);
extern int unlink(const char *);

static void *call, *rec, *tone;
/* PAL's log mask; with info logging (bit 1) on, ResourceManager::setParameter
 * names the effect's param ID through a table that lacks Samsung's IDs and
 * throws, so effect calls run with it off. */
static uint32_t *pal_log_lvl;
static const char *rec_what;
static int tone_on;

static char *word(char **p)
{
	char *w;

	while (**p == ' ' || **p == '\t')
		(*p)++;
	w = *p;
	while (**p && **p != ' ' && **p != '\t')
		(*p)++;
	if (**p)
		*(*p)++ = 0;
	return w;
}

static size_t unhex(const char *h, uint8_t *out, size_t max)
{
	size_t n = 0;
	int hi = -1, v;

	for (; *h && n < max; h++) {
		v = *h >= '0' && *h <= '9' ? *h - '0' :
		    *h >= 'a' && *h <= 'f' ? *h - 'a' + 10 :
		    *h >= 'A' && *h <= 'F' ? *h - 'A' + 10 : -1;
		if (v < 0)
			continue;
		if (hi < 0) {
			hi = v;
		} else {
			out[n++] = hi << 4 | v;
			hi = -1;
		}
	}
	return n;
}

static void set_rec(const char *what)
{
	if (rec) {
		pal_stream_stop(rec);
		pal_stream_close(rec);
		rec = 0;
	}
	rec_what = what;
	if (what && what[0] != 'o' && pal_stream_read)
		rec = record(what);
}

static void command(char *line)
{
	static uint8_t buf[4 + 1024];
	static char hex[3 * 64 + 1];
	char *cmd = word(&line), *a1 = word(&line);
	long n, i;
	int r = -99;

	if (!*cmd)
		return;
	if (!strcmp(cmd, "mute") && call && pal_stream_set_mute) {
		r = pal_stream_set_mute(call, strtol(a1, 0, 0) != 0);
	} else if (!strcmp(cmd, "vol") && call && pal_stream_set_volume) {
		struct pal_volume_data v = { 1, { { 1, strtol(a1, 0, 0) / 100.0f } } };

		r = pal_stream_set_volume(call, &v);
	} else if (!strcmp(cmd, "sp") && call && pal_stream_set_param) {
		n = unhex(line, buf + 4, sizeof(buf) - 4);	/* rest of line */
		*(uint32_t *)buf = n;
		r = pal_stream_set_param(call, strtol(a1, 0, 0), buf);
	} else if (!strcmp(cmd, "gef") && pal_gef_rw_param) {
		long dev = strtol(word(&line), 0, 0);
		long st = strtol(word(&line), 0, 0);
		long dir = strtol(word(&line), 0, 0);

		uint32_t lvl = pal_log_lvl ? *pal_log_lvl : 0;

		n = unhex(line, buf, sizeof(buf));		/* rest of line */
		if (pal_log_lvl)
			*pal_log_lvl &= ~2u;
		r = pal_gef_rw_param(strtol(a1, 0, 0), buf, n, dev, st, dir);
		if (pal_log_lvl)
			*pal_log_lvl = lvl;
		for (i = 0; i < n && i < 64; i++) {
			hex[3 * i] = "0123456789abcdef"[buf[i] >> 4];
			hex[3 * i + 1] = "0123456789abcdef"[buf[i] & 15];
			hex[3 * i + 2] = ' ';
			hex[3 * i + 3] = 0;
		}
		log("gef dir %ld, %ld bytes, after: %s\n", dir, n, hex);
	} else if (!strcmp(cmd, "tone")) {
		if (!tone && pal_stream_write)
			tone = tone_open();
		tone_on = strtol(a1, 0, 0) != 0;
		r = tone ? 0 : -1;
	} else if (!strcmp(cmd, "rec")) {
		set_rec(a1[0] == 'm' ? "mic" : a1[0] == 'u' ? "up" :
			a1[0] == 'd' ? "down" : 0);
		r = rec || a1[0] == 'o' ? 0 : -1;
	}
	log("ctl: %s %s -> %d\n", cmd, a1, r);
}

static void control(void)
{
	static char buf[2048];
	char *p, *nl;
	ssize_t n;
	int fd = open("/tmp/pa2q/ctl", 0);

	if (fd < 0)
		return;
	n = read(fd, buf, sizeof(buf) - 1);
	close(fd);
	unlink("/tmp/pa2q/ctl");
	if (n <= 0)
		return;
	buf[n] = 0;
	for (p = buf; p && *p; p = nl) {
		nl = strchr(p, '\n');
		if (nl)
			*nl++ = 0;
		command(p);
	}
}

static int run(void)
{
	static struct pal_stream_attributes attr;
	static struct pal_device dev[2];
	struct pal_volume_data vol;
	void *h, *s = 0;
	long secs = env("PA2Q_SECS", 0), t;
	int r = 0, auto_tone = env("PA2Q_TONE", 0) != 0;

	h = dlopen("libar-pal.so", RTLD_NOW | RTLD_GLOBAL);
	if (!h) {
		log("dlopen libar-pal.so: %s\n", dlerror());
		return 2;
	}
	pal_init = dlsym(h, "pal_init");
	pal_stream_open = dlsym(h, "pal_stream_open");
	pal_stream_start = dlsym(h, "pal_stream_start");
	pal_stream_stop = dlsym(h, "pal_stream_stop");
	pal_stream_close = dlsym(h, "pal_stream_close");
	pal_stream_set_volume = dlsym(h, "pal_stream_set_volume");
	pal_stream_set_mute = dlsym(h, "pal_stream_set_mute");
	pal_stream_read = dlsym(h, "pal_stream_read");
	pal_stream_write = dlsym(h, "pal_stream_write");
	pal_stream_set_buffer_size = dlsym(h, "pal_stream_set_buffer_size");
	pal_stream_set_param = dlsym(h, "pal_stream_set_param");
	pal_gef_rw_param = dlsym(h, "pal_gef_rw_param");
	pal_log_lvl = dlsym(h, "pal_log_lvl");
	if (!pal_init || !pal_stream_open || !pal_stream_start ||
	    !pal_stream_stop || !pal_stream_close) {
		log("PAL symbols missing\n");
		return 2;
	}
	r = pal_init();
	log("pal_init %d\n", r);
	if (r)
		return 2;

	if (!env("PA2Q_NOCALL", 0)) {
		memset(&attr, 0, sizeof(attr));
		attr.type = env("PA2Q_TYPE", PAL_STREAM_VOICE_CALL);
		attr.info.voice_call_info.VSID = env("PA2Q_VSID", 0x11C05000);
		attr.direction = env("PA2Q_DIR", PAL_AUDIO_INPUT_OUTPUT);
		media(&attr.in_media_config);
		media(&attr.out_media_config);
		memset(dev, 0, sizeof(dev));
		dev[0].id = env("PA2Q_RX", 3);
		dev[1].id = env("PA2Q_TX", 28);
		media(&dev[0].config);
		media(&dev[1].config);
		r = pal_stream_open(&attr, env("PA2Q_NDEV", 2), dev, 0, 0, 0, 0,
				    &s);
		log("pal_stream_open (rx %u, tx %u, vsid 0x%x) %d\n", dev[0].id,
		    dev[1].id, attr.info.voice_call_info.VSID, r);
		if (r || !s)
			return 3;
		r = pal_stream_start(s);
		log("pal_stream_start %d\n", r);
		if (r) {
			pal_stream_close(s);
			return 4;
		}
		call = s;
		if (pal_stream_set_mute && getenv("PA2Q_MUTE"))
			log("pal_stream_set_mute %ld %d\n", env("PA2Q_MUTE", 0),
			    pal_stream_set_mute(s, env("PA2Q_MUTE", 0) != 0));
		if (pal_stream_set_volume) {
			vol.no_of_volpair = 1;
			vol.volume_pair[0].channel_mask = 1;
			vol.volume_pair[0].vol = env("PA2Q_VOL", 80) / 100.0f;
			log("pal_stream_set_volume %d\n",
			    pal_stream_set_volume(s, &vol));
		}
		log("voice path up\n");
	}

	if (auto_tone && pal_stream_write)
		tone = tone_open();
	set_rec(getenv("PA2Q_REC"));
	/* 20 ms ticks: a capture read or tone write paces the loop */
	for (t = 0; !stop && (!secs || t < secs * 50); t++) {
		if (t % 25 == 0)
			control();
		if (tone)
			tone_write(tone, auto_tone ? t >= 100 && t < 250 : tone_on);
		if (rec)
			record_poll(rec, rec_what, t);
		else if (!tone)
			usleep(20000);
	}
	log("stopping\n");
	set_rec(0);
	if (tone) {
		pal_stream_stop(tone);
		pal_stream_close(tone);
	}
	if (s) {
		pal_stream_stop(s);
		pal_stream_close(s);
	}
	log("closed\n");
	return 0;
}

static void on_signal(int sig)
{
	(void)sig;
	stop = 1;
}

/* SIGABRT (a vendor library threw): log where, as library + offset. */
extern int backtrace(void **, int);
struct dl_info { const char *fname; void *fbase; const char *sname; void *saddr; };
extern int dladdr(const void *, struct dl_info *);

static void on_abort(int sig)
{
	void *pc[48];
	struct dl_info di;
	int n = backtrace(pc, 48), i;

	(void)sig;
	for (i = 0; i < n; i++) {
		if (dladdr(pc[i], &di) && di.fname)
			log("abort #%d %s+0x%lx %s\n", i, di.fname,
			    (long)((char *)pc[i] - (char *)di.fbase),
			    di.sname ? di.sname : "");
	}
	_exit(134);
}

static void *main_thread(void *arg)
{
	(void)arg;
	_exit(run());
	return 0;
}

__attribute__((constructor)) static void start(void)
{
	/* struct sigaction on LP64 bionic: flags, handler, mask, restorer */
	struct { int flags; void (*h)(int); uint64_t mask; void *restorer; } sa;
	long t;

	memset(&sa, 0, sizeof(sa));
	sa.h = on_signal;
	sigaction(15, &sa, 0);	/* SIGTERM */
	sigaction(2, &sa, 0);	/* SIGINT */
	sa.h = on_abort;
	sigaction(6, &sa, 0);	/* SIGABRT */
	pthread_create(&t, 0, main_thread, 0);
}
