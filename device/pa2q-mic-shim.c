/*
 * pa2q-mic-shim: LD_PRELOAD for the speaker bridge's vendor agmplay (bionic,
 * /opt/adroot) that also records the internal microphone, from inside the
 * same process.
 *
 * Why inside agmplay: libagmclient here is a shim that runs AGM/GSL in-process,
 * so every vendor tool brings its own stack onto the one DSP (GPR) channel. A
 * separate agmcap works alone but captures 0 frames (graph_read -131) while the
 * bridge's agmplay is running. One process with two AGM sessions is what the
 * Android audio HAL does too.
 *
 * What it records: the handset (bottom) mic, CODEC_DMA-LPAIF_RXTX-TX-3, 48 kHz
 * mono S16LE, PCM_RECORD stream, no device post-processing: the same calls the
 * vendor agmcap makes (read from its disassembly), sent to AGM's virtual
 * PCM 101. The card0 routing (TX DMIC MUX0 = DMIC1 -> DEC0 -> TX_AIF1) and the
 * kernel's missing DMIC DAPM routes (pa2q_dmic_routes.ko) are set up by
 * pa2q-speaker-bridge.
 *
 * Where it goes: raw PCM into /tmp/pa2q-mic.fifo (the bridge bind-mounts
 * /run/pa2q-mic.fifo there), which PipeWire's pipe-tunnel turns into the
 * "Microphone" source (50-pa2q-mic.conf).
 *
 * When: only while an app records. pipe-tunnel's source mode reads the FIFO
 * only while its node runs; when it is idle or suspended it stops reading. So
 * while idle we keep the pipe full of silence and watch its fill level
 * (FIONREAD): a drop means PipeWire reads again, and the DSP capture starts.
 * During capture, a pipe that stays full for STALL_MS means nobody reads any
 * more, and the capture stops (the mic bias goes off with it).
 *
 * No NDK needed, no headers: build with
 *   clang --target=aarch64-linux-android29 -shared -fPIC -nostdlib -O2 \
 *         -fno-stack-protector pa2q-mic-shim.c -o pa2q-mic-shim.so
 * (the symbols resolve from libs agmplay already loads). It chains with
 * pa2q-dp-shim.so: that one hooks pcm_open, this one pcm_start/pcm_close.
 */
typedef unsigned int u32;
typedef unsigned long size_t;
typedef long ssize_t;
struct mixer;
struct pcm;

struct pcm_config {
	unsigned int channels, rate, period_size, period_count;
	int format; /* enum pcm_format, 0 = S16_LE */
	unsigned int start_threshold, stop_threshold, silence_threshold,
		silence_size, avail_min;
};

/* agmcap's device_config is 96 bytes; keep room in case it grew */
struct device_config {
	char name[80];
	unsigned int rate, ch, bits;
	int format;
	char spare[64];
};

extern struct mixer *mixer_open(unsigned int card);
extern void mixer_close(struct mixer *mixer);
extern int get_device_media_config(char *filename, char *intf_name,
				   struct device_config *config);
extern int get_pcm_bit_width(int fmt);
extern int set_agm_device_media_config(struct mixer *mixer, char *intf_name,
				       struct device_config *config);
extern int set_agm_audio_intf_metadata(struct mixer *mixer, char *intf_name,
				       u32 dkv, int dir, int rate, int bitwidth,
				       u32 stream_kv);
extern int set_agm_capture_stream_metadata(struct mixer *mixer, int device,
					   u32 val, int dir, int stype,
					   u32 instance_kv);
extern int agm_mixer_get_miid(struct mixer *mixer, int device, char *intf_name,
			      int stype, int tag_id, u32 *miid);
extern int configure_mfc(struct mixer *mixer, int device, char *intf_name,
			 int tag, int stype, unsigned int rate,
			 unsigned int channels, unsigned int bits, u32 miid);
extern int connect_agm_audio_intf_to_stream(struct mixer *mixer,
					    unsigned int device,
					    char *intf_name, int stype,
					    int connect);
extern struct pcm *pcm_open(unsigned int card, unsigned int device,
			    unsigned int flags, struct pcm_config *config);
extern int pcm_is_ready(struct pcm *pcm);
extern int pcm_read(struct pcm *pcm, void *data, unsigned int count);
extern int pcm_stop(struct pcm *pcm);
extern const char *pcm_get_error(struct pcm *pcm);

extern void *dlsym(void *handle, const char *symbol);
extern int pthread_create(unsigned long *thread, const void *attr,
			  void *(*fn)(void *), void *arg);
extern int pthread_join(unsigned long thread, void **ret);
extern int open(const char *path, int flags, ...);
extern int close(int fd);
extern ssize_t write(int fd, const void *buf, size_t n);
extern int ioctl(int fd, int req, ...);
extern int fcntl(int fd, int cmd, ...);
extern int usleep(unsigned int usec);
extern void *signal(int sig, void *handler);
extern int snprintf(char *buf, size_t n, const char *fmt, ...);
extern size_t strlen(const char *s);
extern char *strcpy(char *dst, const char *src);
extern void *memset(void *s, int c, size_t n);
extern int *__errno(void);
#define errno (*__errno())

#define RTLD_NEXT ((void *)-1L)
#define O_WRONLY 01
#define O_CREAT 0100
#define O_APPEND 02000
#define O_NONBLOCK 04000
#define O_CLOEXEC 02000000
#define F_SETPIPE_SZ 1031
#define FIONREAD 0x541B
#define SIGPIPE 13
#define SIG_IGN ((void *)1)
#define EAGAIN 11
#define EINTR 4

#define AGM_CARD 100
#define CAP_DEVICE 101
#define PCM_IN 0x10000000
#define CAPTURE 1
#define STREAM_PCM 0
#define TAG_STREAM_MFC 0xC000000B
#define DKV_HANDSET_MIC 0xA3000004
#define SKV_PCM_RECORD 0xB1000001
#define INSTANCE_KV 1
#define RATE 48000
#define CHANNELS 1
#define PERIOD 1024 /* frames, 21.3 ms */
#define PERIODS 4
#define PIPE_SIZE 8192 /* ~85 ms of mono S16 */
#define STALL_MS 500

static char fifo[] = "/tmp/pa2q-mic.fifo";
static char intf[] = "CODEC_DMA-LPAIF_RXTX-TX-3";
static char backend_conf[] = "/vendor/etc/backend_conf.xml";

static int (*real_start)(struct pcm *);
static int (*real_close)(struct pcm *);
static struct pcm *play_pcm;
static unsigned long thread;
static volatile int quit;

static void mlog(const char *fmt, long a, long b)
{
	char line[256];
	int fd = open("/tmp/pa2q-mic.log", O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);

	if (fd < 0)
		return;
	snprintf(line, sizeof(line), fmt, a, b);
	write(fd, line, strlen(line));
	close(fd);
}

/* The vendor agmcap's sequence, minus the USB and device-PP branches. */
static struct pcm *cap_open(struct mixer **mp)
{
	struct device_config dc;
	struct pcm_config pc;
	struct mixer *m;
	struct pcm *p;
	u32 miid = 0;

	/* It zeroes dc before copying the name in, so the name must not live
	 * in dc */
	memset(&dc, 0, sizeof(dc));
	if (get_device_media_config(backend_conf, intf, &dc)) {
		mlog("mic: no backend config for the TX interface\n", 0, 0);
		return 0;
	}
	if (dc.format != -1)
		dc.bits = get_pcm_bit_width(dc.format);

	m = mixer_open(AGM_CARD);
	if (!m) {
		mlog("mic: mixer_open failed\n", 0, 0);
		return 0;
	}
	if (set_agm_device_media_config(m, dc.name, &dc) ||
	    set_agm_audio_intf_metadata(m, dc.name, DKV_HANDSET_MIC, CAPTURE,
					dc.rate, dc.bits, SKV_PCM_RECORD) ||
	    set_agm_capture_stream_metadata(m, CAP_DEVICE, SKV_PCM_RECORD, CAPTURE,
					    STREAM_PCM, INSTANCE_KV)) {
		mlog("mic: setting AGM metadata failed\n", 0, 0);
		goto err;
	}
	if (!agm_mixer_get_miid(m, CAP_DEVICE, dc.name, STREAM_PCM,
				TAG_STREAM_MFC, &miid) &&
	    configure_mfc(m, CAP_DEVICE, dc.name, TAG_STREAM_MFC, STREAM_PCM,
			  RATE, CHANNELS, 16, miid)) {
		mlog("mic: configure_mfc failed\n", 0, 0);
		goto err;
	}
	if (connect_agm_audio_intf_to_stream(m, CAP_DEVICE, dc.name, STREAM_PCM, 1)) {
		mlog("mic: connecting the TX interface failed\n", 0, 0);
		goto err;
	}

	memset(&pc, 0, sizeof(pc));
	pc.channels = CHANNELS;
	pc.rate = RATE;
	pc.period_size = PERIOD;
	pc.period_count = PERIODS;
	p = pcm_open(AGM_CARD, CAP_DEVICE, PCM_IN, &pc);
	if (!p || !pcm_is_ready(p) || real_start(p) < 0) {
		mlog("mic: opening PCM 101 failed\n", 0, 0);
		if (p)
			real_close(p);
		connect_agm_audio_intf_to_stream(m, CAP_DEVICE, dc.name, STREAM_PCM, 0);
		goto err;
	}
	*mp = m;
	return p;
err:
	mixer_close(m);
	return 0;
}

static void cap_close(struct pcm *p, struct mixer *m)
{
	pcm_stop(p);
	connect_agm_audio_intf_to_stream(m, CAP_DEVICE, intf, STREAM_PCM, 0);
	real_close(p);
	mixer_close(m);
}

static void *mic_main(void *unused)
{
	static short buf[PERIOD * CHANNELS];
	static char zero[512];
	int fd = -1;

	while (!quit) {
		struct mixer *m;
		struct pcm *p;
		int full = 0, n, stalled = 0;

		if (fd < 0) {
			/* PipeWire holds the FIFO open O_RDWR, so this only fails
			 * before its first login */
			fd = open(fifo, O_WRONLY | O_NONBLOCK | O_CLOEXEC);
			if (fd < 0) {
				usleep(1000000);
				continue;
			}
			fcntl(fd, F_SETPIPE_SZ, PIPE_SIZE); /* EBUSY if full: fine */
		}

		/* idle: fill the pipe, wait for PipeWire to start draining it */
		while (write(fd, zero, sizeof(zero)) > 0)
			;
		if (errno != EAGAIN) {
			close(fd);
			fd = -1;
			continue;
		}
		ioctl(fd, FIONREAD, &full);
		while (!quit && ioctl(fd, FIONREAD, &n) == 0 && n >= full)
			usleep(50000);
		if (quit)
			break;

		p = cap_open(&m);
		if (!p) {
			usleep(2000000);
			continue;
		}
		mlog("mic: capture on\n", 0, 0);
		while (!quit) {
			if (pcm_read(p, buf, sizeof(buf))) {
				mlog("mic: pcm_read failed: %s\n", (long)pcm_get_error(p), 0);
				break;
			}
			if (write(fd, buf, sizeof(buf)) > 0) {
				stalled = 0;
			} else if (errno == EAGAIN) {
				/* nobody reads: the app stopped recording */
				stalled += PERIOD * 1000 / RATE;
				if (stalled >= STALL_MS)
					break;
			} else if (errno != EINTR) {
				close(fd);
				fd = -1;
				break;
			}
		}
		cap_close(p, m);
		mlog("mic: capture off\n", 0, 0);
	}
	if (fd >= 0)
		close(fd);
	return 0;
}

int pcm_start(struct pcm *pcm)
{
	int ret;

	if (!real_start) {
		real_start = dlsym(RTLD_NEXT, "pcm_start");
		real_close = dlsym(RTLD_NEXT, "pcm_close");
	}
	ret = real_start(pcm);
	/* agmplay starts its playback PCM once; AGM is up by then */
	if (ret == 0 && !play_pcm) {
		play_pcm = pcm;
		signal(SIGPIPE, SIG_IGN);
		if (pthread_create(&thread, 0, mic_main, 0))
			play_pcm = 0;
	}
	return ret;
}

int pcm_close(struct pcm *pcm)
{
	if (!real_close) {
		real_start = dlsym(RTLD_NEXT, "pcm_start");
		real_close = dlsym(RTLD_NEXT, "pcm_close");
	}
	/* agmplay is done: shut our capture down cleanly before it exits */
	if (pcm && pcm == play_pcm) {
		quit = 1;
		pthread_join(thread, 0);
		play_pcm = 0;
	}
	return real_close(pcm);
}
