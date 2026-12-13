/*
 * pa2q: LD_PRELOAD for ModemManager.
 * The downstream IPA driver (ipanetm/rmnet_ipa3) registers rmnet_ipa0 as a
 * virtual netdev with no parent device, so ModemManager finds no driver for
 * it. Without one, the qcom-soc plugin drops the port at boot ("couldn't
 * retrieve drivers") and the QMI data endpoint comes out as 'unknown', which
 * the modem rejects (WDA Get Data Format: InvalidArgument) and the modem is
 * never created. Report the upstream IPA driver name, "ipa", so MM uses the
 * embedded endpoint, interface 1, as it does for upstream IPA.
 *
 * MM also opens the modem's data port over DPM with the IPA endpoint ids it
 * reads from upstream IPA's sysfs (<net>/device/modem/{tx,rx}_endpoint_id).
 * Those files don't exist here; answer the reads from rmnet_ipa3's own
 * RMNET_IOCTL_GET_EP_PAIR (what Android's RIL uses): tx = IPA consumer pipe
 * (APPS_WAN_PROD), rx = IPA producer pipe (APPS_WAN_CONS). Without the DPM
 * open the modem rejects WDA Get Data Format with InvalidArgument.
 *
 * For a data connection MM adds an rmnet link (qmapmux0.N, rmnet_core's
 * "rmnet" type) on rmnet_ipa0 and waits for it as a link port of the modem,
 * which it recognises by the link's sysfs "lower_<dev>" entry. Qualcomm's
 * rmnet_core doesn't make one (no netdev_upper_dev_link), so MM timed out
 * ("Timed out waiting for link port 'net/qmapmux0.0'"). Add the entry it
 * looks for: a "lower_rmnet_ipa0" read from qmapmux* sysfs directories (GIO
 * enumerates them with readdir and statx()es each entry), a symlink that
 * realpath resolves to rmnet_ipa0.
 *
 * rmnet_ipa3 can open rmnet_ipa0 only once per boot: a second
 * ipa3_wwan_open() hits the BUG in napi_enable() (kernel panic), as close
 * leaves NAPI enabled. MM sets its data interface down and up when it sets
 * up the data format, which happens on the first connect after a
 * ModemManager restart. Keep rmnet_ipa0 up: a netlink "set down" for it,
 * while it is up, goes out as "set up", a no-op the kernel acks as usual.
 *
 * ModemManager 1.24.2 bug: mm-netlink.c transaction_complete() removes the
 * transaction from its hash table, which frees it (transaction_free ->
 * g_slice_free), then calls tr->completion_fn from the freed memory. When
 * the chunk has been reused, MM segfaults (pc 0x30) right after "bringing
 * main interface rmnet_ipa0 up". Delay the free of 40-byte slices
 * (sizeof (Transaction)) by 32 frees so that read stays valid.
 *
 * Build: gcc -O2 -shared -fPIC -o pa2q-mm-ipa-shim.so pa2q-mm-ipa-shim.c -ldl -lpthread
 * Install: /usr/local/lib/pa2q-mm-ipa-shim.so, used by
 * ModemManager.service.d/50-pa2q-modem.conf.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <sys/stat.h>
#include <syslog.h>
#include <net/if.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

typedef struct _GUdevDevice GUdevDevice;

const char *g_udev_device_get_driver(GUdevDevice *d)
{
	static const char *(*real)(GUdevDevice *);
	static const char *(*get_name)(GUdevDevice *);
	static const char *(*get_subsystem)(GUdevDevice *);
	const char *r, *name, *ss;

	if (!real) {
		real = dlsym(RTLD_NEXT, "g_udev_device_get_driver");
		get_name = dlsym(RTLD_DEFAULT, "g_udev_device_get_name");
		get_subsystem = dlsym(RTLD_DEFAULT, "g_udev_device_get_subsystem");
	}
	r = real ? real(d) : NULL;
	if (r || !get_name || !get_subsystem)
		return r;
	name = get_name(d);
	ss = get_subsystem(d);
	if (name && ss && !strcmp(ss, "net") && !strncmp(name, "rmnet_ipa", 9))
		return "ipa";
	return r;
}

#define RMNET_IOCTL_EXTENDED	0x89FD
#define RMNET_IOCTL_GET_EP_PAIR	0x0010

struct rmnet_ext {
	uint32_t cmd;
	union {
		struct { uint32_t consumer_pipe, producer_pipe; } ep;
		char pad[256];
	} u;
};

static int ipa_ep_pair(const char *ifname, uint32_t *cons, uint32_t *prod)
{
	struct rmnet_ext e;
	struct ifreq ifr;
	int s, r;

	/* ModemManager.service has RestrictAddressFamilies=AF_NETLINK AF_UNIX
	 * AF_QIPCRTR: no AF_INET socket. Any socket reaches the netdev ioctl. */
	s = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, 0);
	if (s < 0)
		return -1;
	memset(&ifr, 0, sizeof(ifr));
	memset(&e, 0, sizeof(e));
	snprintf(ifr.ifr_name, IFNAMSIZ, "%s", ifname);
	e.cmd = RMNET_IOCTL_GET_EP_PAIR;
	ifr.ifr_data = (void *)&e;
	r = ioctl(s, RMNET_IOCTL_EXTENDED, &ifr);
	close(s);
	if (r < 0)
		return -1;
	*cons = e.u.ep.consumer_pipe;
	*prod = e.u.ep.producer_pipe;
	return 0;
}

int g_file_get_contents(const char *filename, char **contents, size_t *length, void **error)
{
	static int (*real)(const char *, char **, size_t *, void **);
	char ifname[IFNAMSIZ], buf[16];
	const char *name, *rest;
	uint32_t cons, prod;
	size_t n;

	if (!real)
		real = dlsym(RTLD_NEXT, "g_file_get_contents");
	/* MM builds <net sysfs path>/device/modem/{tx,rx}_endpoint_id, with
	 * the net path as /sys/class/net/<if> or /sys/devices/virtual/net/<if>. */
	name = strstr(filename, "/net/rmnet_ipa");
	if (!name || strncmp(filename, "/sys/", 5))
		return real(filename, contents, length, error);
	name += 5;
	rest = strchr(name, '/');
	n = rest ? (size_t)(rest - name) : 0;
	if (!rest || n >= IFNAMSIZ ||
	    (strcmp(rest, "/device/modem/tx_endpoint_id") &&
	     strcmp(rest, "/device/modem/rx_endpoint_id")))
		return real(filename, contents, length, error);
	memcpy(ifname, name, n);
	ifname[n] = '\0';
	if (ipa_ep_pair(ifname, &cons, &prod) < 0)
		return real(filename, contents, length, error);
	snprintf(buf, sizeof(buf), "%u\n", rest[14] == 't' ? cons : prod);
	*contents = strdup(buf);	/* g_free() is free() */
	if (length)
		*length = strlen(buf);
	return 1;
}

/* qmapmux* sysfs directories get a "lower_rmnet_ipa0" entry. */
#define LINK_DIR	"/sys/devices/virtual/net/qmapmux"
#define LOWER		"lower_rmnet_ipa0"
#define LOWER_PATH	"/sys/devices/virtual/net/rmnet_ipa0"

static struct { DIR *d; int done; } links[16];
static pthread_mutex_t links_lock = PTHREAD_MUTEX_INITIALIZER;

static int is_link_dir(const char *path)
{
	const char *rest;

	if (strncmp(path, LINK_DIR, sizeof(LINK_DIR) - 1))
		return 0;
	rest = strchr(path + sizeof(LINK_DIR) - 1, '/');
	return !rest || !strcmp(rest, "/");
}

static DIR *track(DIR *d, const char *name)
{
	if (d && is_link_dir(name)) {
		pthread_mutex_lock(&links_lock);
		for (size_t i = 0; i < sizeof(links) / sizeof(links[0]); i++)
			if (!links[i].d) {
				links[i].d = d;
				links[i].done = 0;
				break;
			}
		pthread_mutex_unlock(&links_lock);
	}
	return d;
}

DIR *opendir(const char *name)
{
	static DIR *(*real)(const char *);

	if (!real)
		real = dlsym(RTLD_NEXT, "opendir");
	return track(real(name), name);
}

/* GIO's local enumerator opens the directory, then fdopendir()s it. */
DIR *fdopendir(int fd)
{
	static DIR *(*real)(int);
	char link[64], path[PATH_MAX];
	ssize_t n;
	DIR *d;

	if (!real)
		real = dlsym(RTLD_NEXT, "fdopendir");
	d = real(fd);
	snprintf(link, sizeof(link), "/proc/self/fd/%d", fd);
	n = readlink(link, path, sizeof(path) - 1);
	if (d && n > 0) {
		path[n] = 0;
		track(d, path);
	}
	return d;
}

/* After the directory's own entries: the lower link, once. */
static struct dirent *lower_entry(DIR *d)
{
	static struct dirent ent;
	struct dirent *r = NULL;

	pthread_mutex_lock(&links_lock);
	for (size_t i = 0; i < sizeof(links) / sizeof(links[0]); i++)
		if (links[i].d == d && !links[i].done) {
			links[i].done = 1;
			memset(&ent, 0, sizeof(ent));
			ent.d_ino = 1;
			ent.d_reclen = sizeof(ent);
			ent.d_type = DT_LNK;
			strcpy(ent.d_name, LOWER);
			r = &ent;
			break;
		}
	pthread_mutex_unlock(&links_lock);
	return r;
}

struct dirent *readdir(DIR *d)
{
	static struct dirent *(*real)(DIR *);
	struct dirent *r;

	if (!real)
		real = dlsym(RTLD_NEXT, "readdir");
	r = real(d);
	return r ? r : lower_entry(d);
}

struct dirent64 *readdir64(DIR *d)
{
	static struct dirent64 *(*real)(DIR *);
	struct dirent64 *r;

	if (!real)
		real = dlsym(RTLD_NEXT, "readdir64");
	r = real(d);
	/* 64-bit: struct dirent64 is struct dirent */
	return r ? r : (struct dirent64 *)lower_entry(d);
}

int closedir(DIR *d)
{
	static int (*real)(DIR *);

	if (!real)
		real = dlsym(RTLD_NEXT, "closedir");
	pthread_mutex_lock(&links_lock);
	for (size_t i = 0; i < sizeof(links) / sizeof(links[0]); i++)
		if (links[i].d == d)
			links[i].d = NULL;
	pthread_mutex_unlock(&links_lock);
	return real(d);
}

static int is_lower(const char *path)
{
	const char *slash = strrchr(path, '/');

	return slash && !strcmp(slash + 1, LOWER) &&
	       !strncmp(path, LINK_DIR, sizeof(LINK_DIR) - 1);
}

int statx(int dirfd, const char *path, int flags, unsigned int mask, struct statx *st)
{
	static int (*real)(int, const char *, int, unsigned int, struct statx *);
	int r;

	if (!real)
		real = dlsym(RTLD_NEXT, "statx");
	if (!path || path[0] != '/' || !is_lower(path))
		return real(dirfd, path, flags, mask, st);
	r = real(AT_FDCWD, LOWER_PATH, flags, mask, st);
	if (r == 0 && (flags & AT_SYMLINK_NOFOLLOW))
		st->stx_mode = S_IFLNK | 0777;
	return r;
}

int stat64(const char *path, struct stat64 *st)
{
	static int (*real)(const char *, struct stat64 *);

	if (!real)
		real = dlsym(RTLD_NEXT, "stat64");
	return real(is_lower(path) ? LOWER_PATH : path, st);
}

int lstat64(const char *path, struct stat64 *st)
{
	static int (*real)(const char *, struct stat64 *);
	int r;

	if (!real)
		real = dlsym(RTLD_NEXT, "lstat64");
	if (!is_lower(path))
		return real(path, st);
	r = real(LOWER_PATH, st);
	if (r == 0)
		st->st_mode = S_IFLNK | 0777;
	return r;
}

char *realpath(const char *path, char *resolved)
{
	static char *(*real)(const char *, char *);

	if (!real)
		real = dlsym(RTLD_NEXT, "realpath");
	if (is_lower(path)) {
		if (resolved) {
			snprintf(resolved, PATH_MAX, "%s", LOWER_PATH);
			return resolved;
		}
		return strdup(LOWER_PATH);
	}
	return real(path, resolved);
}

/* Keep rmnet_ipa0 up (see the top). */
#define PHYS "rmnet_ipa0"

static int phys_is_up(int index)
{
	struct ifreq ifr;
	int s, up = 0;

	/* No AF_INET socket in ModemManager's sandbox (see ipa_ep_pair). */
	s = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, 0);
	if (s < 0)
		return 0;
	memset(&ifr, 0, sizeof(ifr));
	strcpy(ifr.ifr_name, PHYS);
	if (ioctl(s, SIOCGIFINDEX, &ifr) == 0 && ifr.ifr_ifindex == index &&
	    ioctl(s, SIOCGIFFLAGS, &ifr) == 0)
		up = !!(ifr.ifr_flags & IFF_UP);
	close(s);
	return up;
}

/* A copy with IFF_UP set if buf is a "set rmnet_ipa0 down" while it is up. */
static void *keep_up(const void *buf, size_t len)
{
	const struct nlmsghdr *nh = buf;
	const struct ifinfomsg *ifi;
	struct ifinfomsg *out;
	void *copy;

	if (!buf || len < NLMSG_LENGTH(sizeof(*ifi)) || nh->nlmsg_len > len ||
	    (nh->nlmsg_type != RTM_SETLINK && nh->nlmsg_type != RTM_NEWLINK))
		return NULL;
	ifi = NLMSG_DATA(nh);
	if (!(ifi->ifi_change & IFF_UP) || (ifi->ifi_flags & IFF_UP) ||
	    ifi->ifi_index <= 0 || !phys_is_up(ifi->ifi_index))
		return NULL;
	copy = malloc(len);
	if (!copy)
		return NULL;
	memcpy(copy, buf, len);
	out = NLMSG_DATA((struct nlmsghdr *)copy);
	out->ifi_flags |= IFF_UP;
	/* MM's stderr is /dev/null; it logs through syslog too. */
	syslog(LOG_NOTICE, "pa2q: kept " PHYS " up");
	return copy;
}

ssize_t send(int fd, const void *buf, size_t len, int flags)
{
	static ssize_t (*real)(int, const void *, size_t, int);
	void *copy = keep_up(buf, len);
	ssize_t r;

	if (!real)
		real = dlsym(RTLD_NEXT, "send");
	r = real(fd, copy ? copy : buf, len, flags);
	free(copy);
	return r;
}

ssize_t sendto(int fd, const void *buf, size_t len, int flags,
	       const struct sockaddr *addr, socklen_t alen)
{
	static ssize_t (*real)(int, const void *, size_t, int, const struct sockaddr *, socklen_t);
	void *copy = keep_up(buf, len);
	ssize_t r;

	if (!real)
		real = dlsym(RTLD_NEXT, "sendto");
	r = real(fd, copy ? copy : buf, len, flags, addr, alen);
	free(copy);
	return r;
}

ssize_t sendmsg(int fd, const struct msghdr *msg, int flags)
{
	static ssize_t (*real)(int, const struct msghdr *, int);
	struct msghdr m;
	struct iovec iov;
	void *copy = NULL;
	ssize_t r;

	if (!real)
		real = dlsym(RTLD_NEXT, "sendmsg");
	if (msg && msg->msg_iovlen == 1)
		copy = keep_up(msg->msg_iov[0].iov_base, msg->msg_iov[0].iov_len);
	if (!copy)
		return real(fd, msg, flags);
	m = *msg;
	iov.iov_base = copy;
	iov.iov_len = msg->msg_iov[0].iov_len;
	m.msg_iov = &iov;
	r = real(fd, &m, flags);
	free(copy);
	return r;
}

/* Deferred g_slice_free1 for MM's netlink transactions (see the top). */
#define DEFER_SIZE 40
#define DEFER_N 32

void g_slice_free1(size_t size, void *mem)
{
	static void (*real)(size_t, void *);
	static void *held[DEFER_N];
	static unsigned pos;
	static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
	void *old;

	if (!real)
		real = dlsym(RTLD_NEXT, "g_slice_free1");
	if (size != DEFER_SIZE || !mem) {
		real(size, mem);
		return;
	}
	pthread_mutex_lock(&lock);
	old = held[pos];
	held[pos] = mem;
	pos = (pos + 1) % DEFER_N;
	pthread_mutex_unlock(&lock);
	if (old)
		real(DEFER_SIZE, old);
}
