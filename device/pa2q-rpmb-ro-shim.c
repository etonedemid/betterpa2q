/*
 * LD_PRELOAD for the vendor qseecomd (bionic): TrustZone may read RPMB
 * through it, never write it, and may write no block device at all.
 *
 * TrustZone's licence store (PFM) is rollback-protected by RPMB: every QWES
 * call reads RPMB through qseecomd's RPMB listener (librpmb), and without
 * RPMB each one fails with error 20. Persist only changes in tmpfs here, so
 * an RPMB write (its counter only goes up) would leave Android's licence
 * store looking rolled back. The RPMB node is bound into qseecomd's private
 * namespace only, and this shim stands between librpmb and the device:
 *
 * - SG_IO (bsg v4 and sg v3): SCSI opcodes on a short read-only list pass.
 *   SECURITY PROTOCOL OUT (0xB5) carries RPMB request frames: only 0x0002
 *   (read write counter), 0x0004 (authenticated data read) and 0x0007
 *   (device config read) pass. Key programming (0x0001), data write
 *   (0x0003), result read (0x0005) and config write (0x0006) are refused
 *   with EPERM. Anything it can't identify (another frame type or opcode, a
 *   transport/UPIU request, an iovec transfer, another security protocol)
 *   is refused and latches the shim: every later SG_IO is refused too.
 * - SG_IO UFS transport requests (ufs-bsg, which librpmb needs for the RPMB
 *   unit's descriptors): only query requests that read (read descriptor,
 *   attribute or flag) and NOP OUT pass. Query writes (write descriptor or
 *   attribute, set/clear/toggle flag, e.g. fPermanentWPEn) are refused with
 *   EPERM; any other message (advanced RPMB, UIC command, task management)
 *   latches.
 * - eMMC RPMB ioctls (MMC_IOC_*) latch; BLKPG/BLKRRPART/BLKDISCARD/
 *   BLKSECDISCARD/BLKZEROOUT are refused.
 * - open/openat/fopen (all variants) of a block device are made read-only,
 *   so the GPT listener (libgpt) can read partitions but the kernel refuses
 *   any write to them.
 *
 * Every frame, refusal and /dev open goes to $PA2Q_RPMB_LOG (default
 * /data/pa2q-rpmb/shim.log). With PA2Q_RPMB_SELFTEST=1 the constructor
 * checks the filter against /dev/null (a refused frame fails with EPERM, a
 * frame that reached the kernel fails with ENOTTY) and, given
 * PA2Q_RPMB_SELFTEST_BLK, that a block device opened O_RDWR comes back
 * read-only.
 *
 * Build: clang --target=aarch64-linux-android29 -shared -fPIC -nostdlib -O2
 *   -fno-stack-protector -L<dir with bionic libc.so, libdl.so> -lc -ldl
 */
typedef unsigned long size_t;
typedef long ssize_t;
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef int s32;
typedef unsigned long long u64;
typedef __builtin_va_list va_list;

extern void *dlsym(void *, const char *);
extern int *__errno(void);
extern int vsnprintf(char *, size_t, const char *, va_list);
extern ssize_t write(int, const void *, size_t);
extern int close(int);
extern int fstatat(int, const char *, void *, int);
extern int fcntl(int, int, ...);
extern char *getenv(const char *);
extern int getpid(void);
extern int gettid(void);
extern int clock_gettime(int, void *);
extern size_t strlen(const char *);
extern int strncmp(const char *, const char *, size_t);
extern char *strchr(const char *, int);

#define RTLD_NEXT ((void *)-1L)
#define RTLD_DEFAULT ((void *)0)
#define AT_FDCWD (-100)
#define O_RDONLY 0
#define O_WRONLY 01
#define O_RDWR 02
#define O_ACCMODE 03
#define O_CREAT 0100
#define O_TRUNC 01000
#define O_APPEND 02000
#define O_CLOEXEC 02000000
#define F_GETFL 3
#define EPERM 1
#define ENOTTY 25
#define S_IFMT 0170000
#define S_IFBLK 0060000

#define SG_IO 0x2285
#define BLKRRPART 0x125f
#define BLKPG 0x1269
#define BLKDISCARD 0x1277
#define BLKSECDISCARD 0x127d
#define BLKZEROOUT 0x127f

typedef int (*ioctl_fn)(int, int, ...);
typedef int (*open_fn)(const char *, int, ...);
typedef int (*open2_fn)(const char *, int);
typedef int (*openat_fn)(int, const char *, int, ...);
typedef int (*openat2_fn)(int, const char *, int);
typedef void *(*fopen_fn)(const char *, const char *);

static volatile int latched;
static int logfd = -1;

static void *real(const char *name)
{
	return dlsym(RTLD_NEXT, name);
}

static void logmsg(const char *fmt, ...)
{
	static open_fn ro;
	char buf[512];
	long ts[2] = { 0, 0 };
	va_list ap;
	int n, m;

	if (logfd < 0) {
		const char *p = getenv("PA2Q_RPMB_LOG");

		if (!ro)
			ro = (open_fn)real("open");
		logfd = ro(p ? p : "/data/pa2q-rpmb/shim.log",
			   O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
		if (logfd < 0)
			return;
	}
	clock_gettime(1, ts);
	n = __builtin_snprintf(buf, sizeof(buf), "%ld.%03ld %d/%d ", ts[0],
			       ts[1] / 1000000, getpid(), gettid());
	__builtin_va_start(ap, fmt);
	m = vsnprintf(buf + n, sizeof(buf) - n - 1, fmt, ap);
	__builtin_va_end(ap);
	if (m < 0)
		m = 0;
	n += m;
	if (n > (int)sizeof(buf) - 1)
		n = sizeof(buf) - 1;
	buf[n++] = '\n';
	write(logfd, buf, n);
}

static int latch(const char *what, u32 val)
{
	latched = 1;
	logmsg("LATCHED: unidentified %s 0x%x, every SG_IO refused from now on",
	       what, val);
	return EPERM;
}

static u16 be16(const u8 *p)
{
	return (u16)(p[0] << 8 | p[1]);
}

static const char *frame_name(u16 t)
{
	switch (t) {
	case 0x0001: return "key programming";
	case 0x0002: return "read write counter";
	case 0x0003: return "authenticated data write";
	case 0x0004: return "authenticated data read";
	case 0x0005: return "result read";
	case 0x0006: return "config write";
	case 0x0007: return "config read";
	case 0x0100: return "key programming response";
	case 0x0200: return "write counter response";
	case 0x0300: return "data write response";
	case 0x0400: return "data read response";
	case 0x0600: return "config write response";
	case 0x0700: return "config read response";
	}
	return "unknown";
}

/* SECURITY PROTOCOL OUT: every 512-byte RPMB request frame must be a read. */
static int check_spo(const u8 *cdb, const u8 *dout, u32 len)
{
	u32 i, n;

	if (cdb[1] != 0xEC)
		return latch("security protocol", cdb[1]);
	if (!dout || !len || len % 512)
		return latch("SPO length", len);
	n = len / 512;
	for (i = 0; i < n; i++) {
		const u8 *f = dout + 512 * i;
		u16 t = be16(f + 510);

		logmsg("SPO frame %u/%u type 0x%04x (%s) addr %u blocks %u", i + 1,
		       n, t, frame_name(t), be16(f + 504), be16(f + 506));
		switch (t) {
		case 0x0002: case 0x0004: case 0x0007:
			break;
		case 0x0001: case 0x0003: case 0x0005: case 0x0006:
			logmsg("REFUSED: RPMB %s frame (EPERM, never sent)",
			       frame_name(t));
			return EPERM;
		default:
			return latch("RPMB frame type", t);
		}
	}
	return 0;
}

struct sgreq {
	const u8 *upiu;		/* struct ufs_bsg_request, or NULL */
	u32 upiu_len;
	const u8 *cdb;
	u32 cdb_len;
	const u8 *dout;
	u32 dout_len;
	u8 *din;
	u32 din_len;
};

static int parse_sg(const void *arg, struct sgreq *q)
{
	const u8 *a = arg;
	s32 guard = *(const s32 *)a;

	q->dout = q->din = 0;
	q->dout_len = q->din_len = 0;
	q->upiu = q->cdb = 0;
	if (guard == 'Q' && !*(const u32 *)(a + 4) && *(const u32 *)(a + 8) == 2) {
		/* BSG_SUB_PROTOCOL_SCSI_TRANSPORT: a UFS UPIU (ufs-bsg) */
		q->upiu_len = *(const u32 *)(a + 12);
		q->upiu = (const u8 *)*(const u64 *)(a + 16);
		if (!q->upiu || q->upiu_len < 20)
			return latch("UPIU request length", q->upiu_len);
		return 0;
	}
	if (guard == 'Q') {		/* struct sg_io_v4 (bsg) */
		if (*(const u32 *)(a + 4) || *(const u32 *)(a + 8))
			return latch("bsg protocol/subprotocol",
				     *(const u32 *)(a + 4) << 16 | *(const u32 *)(a + 8));
		if (*(const u32 *)(a + 56) || *(const u32 *)(a + 64))
			return latch("bsg iovec transfer", 0);
		q->cdb_len = *(const u32 *)(a + 12);
		q->cdb = (const u8 *)*(const u64 *)(a + 16);
		q->dout_len = *(const u32 *)(a + 60);
		q->dout = (const u8 *)*(const u64 *)(a + 72);
		q->din_len = *(const u32 *)(a + 68);
		q->din = (u8 *)*(const u64 *)(a + 80);
	} else if (guard == 'S') {	/* struct sg_io_hdr (sg v3) */
		s32 dir = *(const s32 *)(a + 4);

		if (*(const u16 *)(a + 10))
			return latch("sg iovec transfer", 0);
		q->cdb_len = a[8];
		q->cdb = (const u8 *)*(const u64 *)(a + 24);
		if (dir == -2) {		/* SG_DXFER_TO_DEV */
			q->dout_len = *(const u32 *)(a + 12);
			q->dout = (const u8 *)*(const u64 *)(a + 16);
		} else if (dir == -3) {		/* SG_DXFER_FROM_DEV */
			q->din_len = *(const u32 *)(a + 12);
			q->din = (u8 *)*(const u64 *)(a + 16);
		} else if (dir != -1) {		/* not SG_DXFER_NONE */
			return latch("sg transfer direction", (u32)dir);
		}
	} else {
		return latch("SG_IO guard", (u32)guard);
	}
	if (!q->cdb || q->cdb_len < 6)
		return latch("CDB length", q->cdb_len);
	return 0;
}

static const char *query_name(u8 op)
{
	switch (op) {
	case 0x1: return "read descriptor";
	case 0x2: return "write descriptor";
	case 0x3: return "read attribute";
	case 0x4: return "write attribute";
	case 0x5: return "read flag";
	case 0x6: return "set flag";
	case 0x7: return "clear flag";
	case 0x8: return "toggle flag";
	}
	return "unknown";
}

/* struct ufs_bsg_request: u32 msgcode, 12-byte UPIU header, then the query. */
static int check_upiu(int fd, const u8 *r)
{
	u32 msg = *(const u32 *)r;
	u8 op = r[16];

	if (msg == 0x00) {			/* UPIU_TRANSACTION_NOP_OUT */
		logmsg("UPIU NOP OUT on fd %d", fd);
		return 0;
	}
	if (msg != 0x16)			/* UPIU_TRANSACTION_QUERY_REQ */
		return latch("UPIU message code", msg);
	logmsg("UPIU query 0x%x (%s) idn 0x%02x index 0x%02x selector %u on fd %d",
	       op, query_name(op), r[17], r[18], r[19], fd);
	switch (op) {
	case 0x1: case 0x3: case 0x5:
		return 0;
	case 0x2: case 0x4: case 0x6: case 0x7: case 0x8:
		logmsg("REFUSED: UFS query %s (EPERM, never sent)", query_name(op));
		return EPERM;
	}
	return latch("UPIU query opcode", op);
}

static int check_sg(int fd, const void *arg, struct sgreq *q)
{
	int e;

	if (latched) {
		logmsg("REFUSED: SG_IO on fd %d (latched)", fd);
		return EPERM;
	}
	e = parse_sg(arg, q);
	if (e)
		return e;
	if (q->upiu)
		return check_upiu(fd, q->upiu);
	switch (q->cdb[0]) {
	case 0xB5:
		return check_spo(q->cdb, q->dout, q->dout_len);
	case 0xA2:
		if (q->cdb[1] != 0xEC)
			return latch("security protocol", q->cdb[1]);
		logmsg("SPI %u bytes", q->din_len);
		return 0;
	case 0x00: case 0x03: case 0x12: case 0xA0: case 0x25: case 0x9E:
	case 0x28: case 0x88: case 0x1A: case 0x5A:
		logmsg("SCSI opcode 0x%02x (read-only) on fd %d", q->cdb[0], fd);
		return 0;
	}
	return latch("SCSI opcode", q->cdb[0]);
}

static void log_spi(struct sgreq *q)
{
	u32 i;

	for (i = 0; q->din && i + 512 <= q->din_len && i < 512 * 64; i += 512) {
		u16 t = be16(q->din + i + 510);

		logmsg("SPI response type 0x%04x (%s) result 0x%04x addr %u", t,
		       frame_name(t), be16(q->din + i + 508), be16(q->din + i + 504));
	}
}

int ioctl(int fd, int req, ...)
{
	static ioctl_fn ri;
	struct sgreq q;
	va_list ap;
	void *arg;
	int e, r;

	__builtin_va_start(ap, req);
	arg = __builtin_va_arg(ap, void *);
	__builtin_va_end(ap);
	if (!ri)
		ri = (ioctl_fn)real("ioctl");

	switch ((u32)req) {
	case SG_IO:
		e = check_sg(fd, arg, &q);
		if (e) {
			*__errno() = e;
			return -1;
		}
		r = ri(fd, req, arg);
		if (r == 0 && q.cdb && q.cdb[0] == 0xA2)
			log_spi(&q);
		else if (r)
			logmsg("SG_IO %s 0x%02x returned %d errno %d",
			       q.cdb ? "opcode" : "UPIU query", q.cdb ? q.cdb[0] : q.upiu[16],
			       r, *__errno());
		return r;
	case BLKPG: case BLKRRPART: case BLKDISCARD: case BLKSECDISCARD:
	case BLKZEROOUT:
		logmsg("REFUSED: block ioctl 0x%x on fd %d", (u32)req, fd);
		*__errno() = EPERM;
		return -1;
	}
	if ((((u32)req >> 8) & 0xff) == 0xb3) {	/* MMC_IOC_CMD, MMC_IOC_MULTI_CMD */
		latch("eMMC ioctl", (u32)req);
		*__errno() = EPERM;
		return -1;
	}
	return ri(fd, req, arg);
}

/* Block devices open read-only; /dev opens are logged. */
static int ro_flags(int dirfd, const char *path, int flags, const char *who)
{
	u8 st[256];

	if (!path || fstatat(dirfd, path, st, 0))
		return flags;
	if ((*(u32 *)(st + 16) & S_IFMT) == S_IFBLK) {
		if ((flags & O_ACCMODE) != O_RDONLY || (flags & O_TRUNC)) {
			logmsg("%s %s flags 0x%x: block device, opened read-only", who,
			       path, flags);
			return flags & ~(O_ACCMODE | O_TRUNC);
		}
		logmsg("%s %s: block device, read-only", who, path);
	} else if (!strncmp(path, "/dev/", 5)) {
		logmsg("%s %s flags 0x%x", who, path, flags);
	}
	return flags;
}

int open(const char *path, int flags, ...)
{
	static open_fn ro;
	va_list ap;
	int mode;

	__builtin_va_start(ap, flags);
	mode = __builtin_va_arg(ap, int);
	__builtin_va_end(ap);
	if (!ro)
		ro = (open_fn)real("open");
	return ro(path, ro_flags(AT_FDCWD, path, flags, "open"), mode);
}

int open64(const char *path, int flags, ...)
{
	static open_fn ro;
	va_list ap;
	int mode;

	__builtin_va_start(ap, flags);
	mode = __builtin_va_arg(ap, int);
	__builtin_va_end(ap);
	if (!ro)
		ro = (open_fn)real("open64");
	return ro(path, ro_flags(AT_FDCWD, path, flags, "open64"), mode);
}

int __open_2(const char *path, int flags)
{
	static open2_fn ro;

	if (!ro)
		ro = (open2_fn)real("__open_2");
	return ro(path, ro_flags(AT_FDCWD, path, flags, "__open_2"));
}

int openat(int dirfd, const char *path, int flags, ...)
{
	static openat_fn ro;
	va_list ap;
	int mode;

	__builtin_va_start(ap, flags);
	mode = __builtin_va_arg(ap, int);
	__builtin_va_end(ap);
	if (!ro)
		ro = (openat_fn)real("openat");
	return ro(dirfd, path, ro_flags(dirfd, path, flags, "openat"), mode);
}

int openat64(int dirfd, const char *path, int flags, ...)
{
	static openat_fn ro;
	va_list ap;
	int mode;

	__builtin_va_start(ap, flags);
	mode = __builtin_va_arg(ap, int);
	__builtin_va_end(ap);
	if (!ro)
		ro = (openat_fn)real("openat64");
	return ro(dirfd, path, ro_flags(dirfd, path, flags, "openat64"), mode);
}

int __openat_2(int dirfd, const char *path, int flags)
{
	static openat2_fn ro;

	if (!ro)
		ro = (openat2_fn)real("__openat_2");
	return ro(dirfd, path, ro_flags(dirfd, path, flags, "__openat_2"));
}

int creat(const char *path, int mode)
{
	return open(path, O_CREAT | O_WRONLY | O_TRUNC, mode);
}

static const char *ro_mode(const char *path, const char *mode, const char *who)
{
	u8 st[256];

	if (!path || !mode || fstatat(AT_FDCWD, path, st, 0))
		return mode;
	if ((*(u32 *)(st + 16) & S_IFMT) != S_IFBLK) {
		if (!strncmp(path, "/dev/", 5))
			logmsg("%s %s mode %s", who, path, mode);
		return mode;
	}
	if (strchr(mode, 'w') || strchr(mode, 'a') || strchr(mode, '+')) {
		logmsg("%s %s mode %s: block device, opened read-only", who, path,
		       mode);
		return strchr(mode, 'e') ? "re" : "r";
	}
	logmsg("%s %s: block device, read-only", who, path);
	return mode;
}

void *fopen(const char *path, const char *mode)
{
	static fopen_fn ro;

	if (!ro)
		ro = (fopen_fn)real("fopen");
	return ro(path, ro_mode(path, mode, "fopen"));
}

void *fopen64(const char *path, const char *mode)
{
	static fopen_fn ro;

	if (!ro)
		ro = (fopen_fn)real("fopen64");
	return ro(path, ro_mode(path, mode, "fopen64"));
}

/* Self-test: only ever against /dev/null and a block device opened here. */
static int try_frame(ioctl_fn io, int fd, u16 type, u8 opcode)
{
	u8 cdb[12] = { opcode, 0xEC, 0x00, 0x01, 0, 0, 0, 0, 0x02, 0x00, 0, 0 };
	u8 frame[512];
	u8 hdr[160];
	int i;

	for (i = 0; i < 512; i++)
		frame[i] = 0;
	for (i = 0; i < 160; i++)
		hdr[i] = 0;
	frame[510] = type >> 8;
	frame[511] = type & 0xff;
	*(s32 *)hdr = 'Q';
	*(u32 *)(hdr + 12) = sizeof(cdb);
	*(u64 *)(hdr + 16) = (u64)cdb;
	*(u32 *)(hdr + 60) = sizeof(frame);
	*(u64 *)(hdr + 72) = (u64)frame;
	*(u32 *)(hdr + 88) = 1000;
	*__errno() = 0;
	if (io(fd, SG_IO, hdr) == 0)
		return 0;
	return *__errno();
}

static int try_upiu(ioctl_fn io, int fd, u32 msgcode, u8 op)
{
	u8 req[64];
	u8 hdr[160];
	int i;

	for (i = 0; i < 64; i++)
		req[i] = 0;
	for (i = 0; i < 160; i++)
		hdr[i] = 0;
	*(u32 *)req = msgcode;
	req[16] = op;
	req[17] = 0x02;		/* idn: a unit descriptor / some attribute */
	*(s32 *)hdr = 'Q';
	*(u32 *)(hdr + 8) = 2;	/* BSG_SUB_PROTOCOL_SCSI_TRANSPORT */
	*(u32 *)(hdr + 12) = sizeof(req);
	*(u64 *)(hdr + 16) = (u64)req;
	*(u32 *)(hdr + 88) = 1000;
	*__errno() = 0;
	if (io(fd, SG_IO, hdr) == 0)
		return 0;
	return *__errno();
}

static int expect(const char *what, int got, int want)
{
	logmsg("SELFTEST %s: errno %d, want %d (%s): %s", what, got, want,
	       want == EPERM ? "refused by the shim" : "passed to the kernel",
	       got == want ? "PASS" : "FAIL");
	return got == want;
}

__attribute__((constructor)) static void init(void)
{
	ioctl_fn io;
	const char *blk;
	int fd, ok = 1;

	logmsg("pa2q-rpmb-ro-shim loaded");
	if (!getenv("PA2Q_RPMB_SELFTEST"))
		return;
	io = (ioctl_fn)dlsym(RTLD_DEFAULT, "ioctl");
	logmsg("SELFTEST ioctl resolves to the shim: %s", io == ioctl ? "PASS" : "FAIL");
	ok &= io == ioctl;
	fd = open("/dev/null", O_RDWR);
	if (fd < 0) {
		logmsg("SELFTEST: no /dev/null: FAIL");
		return;
	}
	ok &= expect("data write frame 0x0003", try_frame(io, fd, 0x0003, 0xB5), EPERM);
	ok &= expect("key programming frame 0x0001", try_frame(io, fd, 0x0001, 0xB5), EPERM);
	ok &= expect("config write frame 0x0006", try_frame(io, fd, 0x0006, 0xB5), EPERM);
	ok &= expect("result read frame 0x0005", try_frame(io, fd, 0x0005, 0xB5), EPERM);
	ok &= expect("data read frame 0x0004", try_frame(io, fd, 0x0004, 0xB5), ENOTTY);
	ok &= expect("counter read frame 0x0002", try_frame(io, fd, 0x0002, 0xB5), ENOTTY);
	ok &= expect("SPI", try_frame(io, fd, 0x0000, 0xA2), ENOTTY);
	ok &= expect("UFS query read descriptor", try_upiu(io, fd, 0x16, 0x1), ENOTTY);
	ok &= expect("UFS query read attribute", try_upiu(io, fd, 0x16, 0x3), ENOTTY);
	ok &= expect("UFS query read flag", try_upiu(io, fd, 0x16, 0x5), ENOTTY);
	ok &= expect("UFS query write descriptor", try_upiu(io, fd, 0x16, 0x2), EPERM);
	ok &= expect("UFS query write attribute", try_upiu(io, fd, 0x16, 0x4), EPERM);
	ok &= expect("UFS query set flag", try_upiu(io, fd, 0x16, 0x6), EPERM);
	ok &= expect("UFS query clear flag", try_upiu(io, fd, 0x16, 0x7), EPERM);
	ok &= expect("UFS query toggle flag", try_upiu(io, fd, 0x16, 0x8), EPERM);
	ok &= expect("SCSI WRITE(10) (latches)", try_frame(io, fd, 0x0000, 0x2A), EPERM);
	ok &= expect("data read frame after the latch", try_frame(io, fd, 0x0004, 0xB5), EPERM);
	ok &= expect("UFS query read after the latch", try_upiu(io, fd, 0x16, 0x1), EPERM);
	latched = 0;
	ok &= expect("UFS advanced RPMB message 0x20 (latches)", try_upiu(io, fd, 0x20, 0), EPERM);
	latched = 0;
	ok &= expect("UFS UIC command 0x1f (latches)", try_upiu(io, fd, 0x1f, 0), EPERM);
	latched = 0;
	ok &= expect("UFS query opcode 0x9 (latches)", try_upiu(io, fd, 0x16, 0x9), EPERM);
	latched = 0;
	ok &= expect("counter read frame after reset", try_frame(io, fd, 0x0002, 0xB5), ENOTTY);
	close(fd);
	blk = getenv("PA2Q_RPMB_SELFTEST_BLK");
	if (blk) {
		fd = open(blk, O_RDWR);
		ok &= expect("block device opened O_RDWR is read-only",
			     fd >= 0 ? (fcntl(fd, F_GETFL) & O_ACCMODE) : -1, O_RDONLY);
		if (fd >= 0)
			close(fd);
	}
	logmsg("SELFTEST %s", ok ? "ALL PASS" : "FAILED");
}
