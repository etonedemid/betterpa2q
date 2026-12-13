/*
 * pa2q-camtest: take a frame from a camera through the vendor camera HAL
 * (Qualcomm CamX, camera.qcom.so, HAL3) inside the vendor chroot, without
 * Android's camera provider or camera service: the HAL module is loaded in
 * this process and driven directly, the way the provider drives it.
 *
 * It is a preload library: its constructor starts a thread that does the
 * work and ends the process; the host program only has to stay alive. Run
 * it with camrun.sh (pa2q-camera), which sets up what CamX needs around it:
 * a private binderfs with Android's servicemanager and the vendor gralloc
 * allocator service (CamX and the Adreno OpenCL driver its GPU node loads
 * both use binder), pa2q-binder-shim.so preloaded everywhere, a tmpfs
 * /data, and CamX override settings.
 *
 * Output buffers are AHardwareBuffers (libnativewindow), so they come from
 * the allocator service and are the SnapAlloc handles CamX imports.
 *
 * Environment: PA2Q_CAM camera id (0), PA2Q_W/PA2Q_H output size (largest
 * YUV size up to 1920 wide), PA2Q_FRAMES frames to run before saving the
 * last one (30, so auto exposure settles), PA2Q_OUT file for the frame
 * (/tmp/pa2q-cam.yuv: planar I420, the size it prints), PA2Q_TIMEOUT
 * seconds before giving up (40), PA2Q_LIST=1 to only list the cameras.
 *
 * This CamX build's camera_module_t and camera3_device_ops_t are not
 * AOSP's (see below); they were mapped from the HMI wrappers and the jump
 * table they dispatch to, whose entries log their own names. Calling them
 * in AOSP's layout crashes it.
 *
 * No NDK, no headers: the structures are written from AOSP's camera3.h,
 * camera_common.h and AHardwareBuffer.h. Build:
 *   clang --target=aarch64-linux-android29 -shared -fPIC -nostdlib -O2 \
 *         -mno-outline-atomics -Wall pa2q-camtest.c -o pa2q-camtest.so \
 *         -L<dir with the chroot's bionic libc.so and libdl.so> -lc -ldl
 */
typedef unsigned long size_t;
typedef long ssize_t;
typedef unsigned long uint64_t;
typedef unsigned int uint32_t;
typedef unsigned short uint16_t;
typedef unsigned char uint8_t;
typedef int int32_t;

extern void *dlopen(const char *, int);
extern void *dlsym(void *, const char *);
extern char *dlerror(void);
extern int dprintf(int, const char *, ...);
extern char *getenv(const char *);
extern int atoi(const char *);
extern int pthread_create(void *, const void *, void *(*)(void *), void *);
extern int usleep(unsigned int);
extern int open(const char *, int, ...);
extern ssize_t write(int, const void *, size_t);
extern int close(int);
extern void *malloc(size_t);
extern void _exit(int);

#define RTLD_NOW 2
#define RTLD_GLOBAL 0x100
#define log(...) dprintf(2, "camtest: " __VA_ARGS__)

/* ---- hardware.h ---- */
struct hw_module_t;
struct hw_device_t;
typedef struct {
	int (*open)(const struct hw_module_t *, const char *, struct hw_device_t **);
} hw_module_methods_t;
typedef struct hw_module_t {
	uint32_t tag;
	uint16_t module_api_version, hal_api_version;
	const char *id, *name, *author;
	hw_module_methods_t *methods;
	void *dso;
	uint64_t reserved[32 - 7];
} hw_module_t;
typedef struct hw_device_t {
	uint32_t tag, version;
	hw_module_t *module;
	uint64_t reserved[12];
	int (*close)(struct hw_device_t *);
} hw_device_t;

/* ---- camera_common.h ---- */
typedef struct {
	int facing, orientation;
	uint32_t device_version;
	const void *static_camera_characteristics;
	int resource_cost;
	char **conflicting_devices;
	size_t conflicting_devices_length;
	uint64_t spare[8];
} camera_info_t;
typedef struct cmcb {
	void (*device_status)(const struct cmcb *, int, int);
	void (*torch_status)(const struct cmcb *, const char *, int);
} cmcb_t;
/* This build: two calls between get_camera_info and set_callbacks, torch
 * strength calls, and init further down than AOSP's. */
typedef struct {
	hw_module_t common;
	int (*get_number_of_cameras)(void);
	int (*get_camera_info)(int, camera_info_t *);
	void *get_session_characteristics;
	void *construct_default_request_settings;	/* module level */
	int (*set_callbacks)(const cmcb_t *);
	void (*get_vendor_tag_ops)(void *);
	void *open_legacy;
	void *set_torch_mode;
	void *turn_on_torch_with_strength_level;
	void *get_torch_strength_level;
	void *unknown;
	int (*init)(void);
} camera_module_t;

/* ---- camera3.h ---- */
typedef struct {
	int stream_type;
	uint32_t width, height;
	int format;
	uint32_t usage, max_buffers;
	void *priv;
	int data_space, rotation;
	const char *physical_camera_id;
	void *reserved[16];	/* AOSP has 6; newer fields read as zero */
} camera3_stream_t;
typedef struct {
	uint32_t num_streams;
	camera3_stream_t **streams;
	uint32_t operation_mode;
	const void *session_parameters;
	uint64_t spare[8];	/* stream_configuration_counter and later: zero */
} camera3_stream_configuration_t;
typedef struct {
	camera3_stream_t *stream;
	const void **buffer;	/* buffer_handle_t * */
	int status, acquire_fence, release_fence;
} camera3_stream_buffer_t;
typedef struct {
	uint32_t frame_number;
	const void *settings;
	camera3_stream_buffer_t *input_buffer;
	uint32_t num_output_buffers;
	const camera3_stream_buffer_t *output_buffers;
	uint32_t num_physcam_settings;
	const char **physcam_id;
	const void **physcam_settings;
	uint64_t spare[8];	/* input_width/height and later: zero */
} camera3_capture_request_t;
typedef struct {
	uint32_t frame_number;
	const void *result;
	uint32_t num_output_buffers;
	const camera3_stream_buffer_t *output_buffers;
	const camera3_stream_buffer_t *input_buffer;
	uint32_t partial_result;
} camera3_capture_result_t;
typedef struct {
	int type;
	union {
		struct { uint32_t frame_number; camera3_stream_t *stream; int code; } error;
		struct { uint32_t frame_number; uint64_t timestamp; } shutter;
		uint8_t generic[32];
	} m;
} camera3_notify_msg_t;
typedef struct cb_ops {
	void (*process_capture_result)(const struct cb_ops *, const camera3_capture_result_t *);
	void (*notify)(const struct cb_ops *, const camera3_notify_msg_t *);
	int (*request_stream_buffers)(const struct cb_ops *, uint32_t, const void *, uint32_t *, void *);
	void (*return_stream_buffers)(const struct cb_ops *, uint32_t, const camera3_stream_buffer_t *const *);
	void *spare[8];
} camera3_callback_ops_t;
struct camera3_device;
/* This build: construct_default_physical_request_settings sits before
 * process_capture_request. */
typedef struct {
	int (*initialize)(const struct camera3_device *, const camera3_callback_ops_t *);
	int (*configure_streams)(const struct camera3_device *, camera3_stream_configuration_t *);
	void *register_stream_buffers;
	const void *(*construct_default_request_settings)(const struct camera3_device *, int);
	void *construct_default_physical_request_settings;
	int (*process_capture_request)(const struct camera3_device *, camera3_capture_request_t *);
} camera3_device_ops_t;
typedef struct camera3_device {
	hw_device_t common;
	camera3_device_ops_t *ops;
	void *priv;
} camera3_device_t;

/* ---- camera_metadata.h ---- */
typedef struct {
	size_t index;
	uint32_t tag;
	uint8_t type;
	size_t count;
	const int32_t *i32;
} md_entry_t;
#define SCALER_AVAILABLE_STREAM_CONFIGURATIONS 0xd000a
#define HAL_PIXEL_FORMAT_YCbCr_420_888 0x23

/* ---- AHardwareBuffer.h ---- */
typedef struct {
	uint32_t width, height, layers, format;
	uint64_t usage;
	uint32_t stride, rfu0;
	uint64_t rfu1;
} ahb_desc_t;
typedef struct {
	uint32_t count;
	struct { uint8_t *data; uint32_t pixel_stride, row_stride; } p[4];
} ahb_planes_t;
#define USAGE_CPU_READ_OFTEN 0x3ul
#define USAGE_CAMERA_WRITE 0x20000ul

static int (*ahb_allocate)(const ahb_desc_t *, void **);
static const void *(*ahb_handle)(const void *);
static int (*ahb_lock_planes)(void *, uint64_t, int32_t, const void *, ahb_planes_t *);
static int (*ahb_unlock)(void *, int32_t *);

#define NBUF 6
static camera3_device_t *dev;
static camera3_stream_t stream;
static void *ahbs[NBUF];
static const void *handles[NBUF];
static volatile int busy[NBUF];
static volatile int inflight, done_frames, errors, saved = -1;
static int frames = 30;
static const char *out_path = "/tmp/pa2q-cam.yuv";

/* Write the frame as planar I420 (Y, then U, then V, no padding). */
static void save(int n, int release_fence)
{
	ahb_planes_t pl;
	uint32_t w = stream.width, h = stream.height, x, y, k;
	uint8_t *row;
	int fd, rc;

	__builtin_memset(&pl, 0, sizeof(pl));
	if ((rc = ahb_lock_planes(ahbs[n], USAGE_CPU_READ_OFTEN, release_fence, 0, &pl)) || pl.count < 3) {
		log("lock of the frame failed: %d (%u planes)\n", rc, pl.count);
		return;
	}
	fd = open(out_path, 01 | 0100 | 01000 /* WRONLY|CREAT|TRUNC */, 0644);
	row = malloc(w);
	if (fd >= 0 && row) {
		for (y = 0; y < h; y++)
			write(fd, pl.p[0].data + (size_t)y * pl.p[0].row_stride, w);
		for (k = 1; k <= 2; k++)
			for (y = 0; y < h / 2; y++) {
				const uint8_t *src = pl.p[k].data + (size_t)y * pl.p[k].row_stride;

				for (x = 0; x < w / 2; x++)
					row[x] = src[x * pl.p[k].pixel_stride];
				write(fd, row, w / 2);
			}
		close(fd);
		log("saved %s: %ux%u I420 (Y row stride %u, chroma pixel stride %u)\n",
		    out_path, w, h, pl.p[0].row_stride, pl.p[1].pixel_stride);
	}
	ahb_unlock(ahbs[n], 0);
}

static void on_result(const camera3_callback_ops_t *ops, const camera3_capture_result_t *r)
{
	uint32_t i;

	(void)ops;
	for (i = 0; i < r->num_output_buffers; i++) {
		const camera3_stream_buffer_t *b = &r->output_buffers[i];
		int n = (int)(b->buffer - handles);

		if (n < 0 || n >= NBUF)
			continue;
		if (b->status) {
			__atomic_add_fetch(&errors, 1, __ATOMIC_SEQ_CST);
			if (b->release_fence >= 0)
				close(b->release_fence);
		} else if ((int)r->frame_number == frames - 1 && saved < 0) {
			save(n, b->release_fence);	/* takes the fence */
			saved = r->frame_number;
		} else if (b->release_fence >= 0)
			close(b->release_fence);
		busy[n] = 0;
		__atomic_sub_fetch(&inflight, 1, __ATOMIC_SEQ_CST);
		__atomic_add_fetch(&done_frames, 1, __ATOMIC_SEQ_CST);
	}
}

static void on_notify(const camera3_callback_ops_t *ops, const camera3_notify_msg_t *m)
{
	(void)ops;
	if (m->type == 1)
		log("error: frame %u code %d\n", m->m.error.frame_number, m->m.error.code);
}

static int no_buffers(const camera3_callback_ops_t *o, uint32_t n, const void *r,
		      uint32_t *nr, void *ret)
{
	(void)o; (void)n; (void)r; (void)ret;
	log("HAL asked for buffers (HAL buffer management): not supported\n");
	*nr = 0;
	return 3;
}

static void returned(const camera3_callback_ops_t *o, uint32_t n,
		     const camera3_stream_buffer_t *const *b)
{
	(void)o; (void)n; (void)b;
}

static const camera3_callback_ops_t cb = { on_result, on_notify, no_buffers, returned, { 0 } };
static void dev_status(const cmcb_t *c, int id, int s) { (void)c; log("camera %d status %d\n", id, s); }
static void torch_status(const cmcb_t *c, const char *id, int s) { (void)c; (void)id; (void)s; }
static const cmcb_t module_cb = { dev_status, torch_status };

static void *watchdog(void *arg)
{
	int s = *(int *)arg;

	while (s-- > 0)
		usleep(1000000);
	log("timeout (%d frames done, %d in flight)\n", done_frames, inflight);
	_exit(3);
	return 0;
}

static void pick_size(const void *meta, int (*find)(const void *, uint32_t, md_entry_t *),
		      uint32_t *w, uint32_t *h)
{
	md_entry_t e;
	size_t i;

	if (find(meta, SCALER_AVAILABLE_STREAM_CONFIGURATIONS, &e))
		return;
	for (i = 0; i + 3 < e.count; i += 4) {
		const int32_t *c = &e.i32[i];

		if (c[0] != HAL_PIXEL_FORMAT_YCbCr_420_888 || c[3])
			continue;
		if (c[1] <= 1920 && (uint32_t)c[1] * c[2] > *w * *h) {
			*w = c[1];
			*h = c[2];
		}
	}
}

static int run(void)
{
	void *hal, *md, *nw;
	camera_module_t *mod;
	camera_info_t info;
	camera3_stream_t *list[1] = { &stream };
	camera3_stream_configuration_t conf;
	const void *settings;
	int (*find)(const void *, uint32_t, md_entry_t *);
	void (*set_vendor_ops)(const void *);
	static void *vendor_ops[16];
	const char *id = getenv("PA2Q_CAM") ? getenv("PA2Q_CAM") : "0";
	int n, i, rc, frame, nbuf;

	if (getenv("PA2Q_FRAMES"))
		frames = atoi(getenv("PA2Q_FRAMES"));
	if (getenv("PA2Q_OUT"))
		out_path = getenv("PA2Q_OUT");
	if (getenv("PA2Q_DLTEST")) {	/* debug: PA2Q_DLTEST=lib.so[:symbol] */
		static char name[256];
		char *sym = 0;
		void *h;

		for (i = 0; i < 255 && getenv("PA2Q_DLTEST")[i]; i++)
			name[i] = getenv("PA2Q_DLTEST")[i];
		for (n = 0; n < i; n++)
			if (name[n] == ':') {
				name[n] = 0;
				sym = name + n + 1;
			}
		h = dlopen(name, RTLD_NOW);
		log("dlopen %s: %p %s\n", name, h, h ? "" : dlerror());
		if (h && sym)
			log("dlsym %s: %p\n", sym, dlsym(h, sym));
		return 0;
	}
	md = dlopen("libcamera_metadata.so", RTLD_NOW);
	nw = dlopen("/system/lib64/libnativewindow.so", RTLD_NOW);
	hal = dlopen("/vendor/lib64/hw/camera.qcom.so", RTLD_NOW | RTLD_GLOBAL);
	if (!md || !nw || !hal) {
		log("dlopen: %s\n", dlerror());
		return 1;
	}
	find = dlsym(md, "find_camera_metadata_ro_entry");
	set_vendor_ops = dlsym(md, "set_camera_metadata_vendor_ops");
	ahb_allocate = dlsym(nw, "AHardwareBuffer_allocate");
	ahb_handle = dlsym(nw, "AHardwareBuffer_getNativeHandle");
	ahb_lock_planes = dlsym(nw, "AHardwareBuffer_lockPlanes");
	ahb_unlock = dlsym(nw, "AHardwareBuffer_unlock");
	mod = dlsym(hal, "HMI");
	if (!find || !set_vendor_ops || !ahb_allocate || !ahb_handle || !ahb_lock_planes ||
	    !ahb_unlock || !mod) {
		log("dlsym: %s\n", dlerror());
		return 1;
	}
	log("module %s (%s), api %x\n", mod->common.name, mod->common.author,
	    mod->common.module_api_version);

	/* The camera provider's order: init, callbacks, the cameras and their
	 * info, then the vendor tags. */
	if (mod->init && (rc = mod->init()))
		log("init: %d\n", rc);
	mod->set_callbacks(&module_cb);
	n = mod->get_number_of_cameras();
	log("%d cameras\n", n);
	for (i = 0; i < n; i++) {
		uint32_t w = 0, h = 0;

		__builtin_memset(&info, 0, sizeof(info));
		if ((rc = mod->get_camera_info(i, &info))) {
			log("camera %d: info %d\n", i, rc);
			continue;
		}
		pick_size(info.static_camera_characteristics, find, &w, &h);
		log("camera %d: %s, orientation %d, device %x, YUV up to %ux%u\n", i,
		    info.facing == 0 ? "back" : info.facing == 1 ? "front" : "external",
		    info.orientation, info.device_version, w, h);
	}
	mod->get_vendor_tag_ops(vendor_ops);
	set_vendor_ops(vendor_ops);
	if (getenv("PA2Q_LIST"))
		return 0;

	__builtin_memset(&info, 0, sizeof(info));
	rc = mod->get_camera_info(atoi(id), &info);
	stream.width = getenv("PA2Q_W") ? atoi(getenv("PA2Q_W")) : 0;
	stream.height = getenv("PA2Q_H") ? atoi(getenv("PA2Q_H")) : 0;
	if (!stream.width)
		pick_size(info.static_camera_characteristics, find, &stream.width, &stream.height);
	if (rc || !stream.width) {
		log("camera %s: no info or no YUV size\n", id);
		return 1;
	}
	stream.format = HAL_PIXEL_FORMAT_YCbCr_420_888;
	stream.usage = USAGE_CPU_READ_OFTEN;

	if ((rc = mod->common.methods->open(&mod->common, id, (hw_device_t **)&dev))) {
		log("open camera %s: %d\n", id, rc);
		return 1;
	}
	log("opened camera %s, device version %x\n", id, dev->common.version);
	if ((rc = dev->ops->initialize(dev, &cb))) {
		log("initialize: %d\n", rc);
		return 1;
	}
	__builtin_memset(&conf, 0, sizeof(conf));
	conf.num_streams = 1;
	conf.streams = list;
	if ((rc = dev->ops->configure_streams(dev, &conf))) {
		log("configure_streams %ux%u: %d\n", stream.width, stream.height, rc);
		return 1;
	}
	log("stream %ux%u, usage 0x%x, max buffers %u\n", stream.width, stream.height,
	    stream.usage, stream.max_buffers);

	nbuf = stream.max_buffers > 0 && stream.max_buffers < NBUF ? (int)stream.max_buffers : NBUF;
	for (i = 0; i < nbuf; i++) {
		ahb_desc_t d;

		__builtin_memset(&d, 0, sizeof(d));
		d.width = stream.width;
		d.height = stream.height;
		d.layers = 1;
		d.format = HAL_PIXEL_FORMAT_YCbCr_420_888;
		d.usage = (uint64_t)stream.usage | USAGE_CPU_READ_OFTEN | USAGE_CAMERA_WRITE;
		if ((rc = ahb_allocate(&d, &ahbs[i])) || !(handles[i] = ahb_handle(ahbs[i]))) {
			log("buffer %d: allocation failed: %d\n", i, rc);
			return 1;
		}
	}
	log("%d buffers allocated\n", nbuf);

	settings = dev->ops->construct_default_request_settings(dev, 1 /* PREVIEW */);
	if (!settings) {
		log("no default settings\n");
		return 1;
	}
	for (frame = 0; frame < frames; frame++) {
		camera3_stream_buffer_t ob;
		camera3_capture_request_t req;
		int b = -1;

		while (b < 0) {
			for (i = 0; i < nbuf; i++)
				if (!busy[i]) {
					b = i;
					break;
				}
			if (b < 0)
				usleep(2000);
		}
		busy[b] = 1;
		__atomic_add_fetch(&inflight, 1, __ATOMIC_SEQ_CST);
		ob = (camera3_stream_buffer_t){ &stream, &handles[b], 0, -1, -1 };
		__builtin_memset(&req, 0, sizeof(req));
		req.frame_number = frame;
		req.settings = frame == 0 ? settings : 0;
		req.num_output_buffers = 1;
		req.output_buffers = &ob;
		if ((rc = dev->ops->process_capture_request(dev, &req))) {
			log("request %d: %d\n", frame, rc);
			return 1;
		}
	}
	while (done_frames < frames)
		usleep(5000);
	log("%d frames, %d buffer errors\n", done_frames, errors);
	dev->common.close(&dev->common);
	return saved >= 0 ? 0 : 2;
}

static void *main_thread(void *arg)
{
	(void)arg;
	_exit(run());
	return 0;
}

__attribute__((constructor)) static void start(void)
{
	static int timeout = 40;
	long t;

	if (getenv("PA2Q_TIMEOUT"))
		timeout = atoi(getenv("PA2Q_TIMEOUT"));
	pthread_create(&t, 0, watchdog, &timeout);
	pthread_create(&t, 0, main_thread, 0);
}
