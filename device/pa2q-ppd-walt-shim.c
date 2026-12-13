/*
 * pa2q: LD_PRELOAD for power-profiles-daemon (Omarchy's build).
 * Its cpufreq driver handles the scmi policies of this SoC: power-saver caps
 * scaling_max_freq at 60% of the top frequency, balanced and performance are
 * uncapped. It also puts every policy on the schedutil governor, in every
 * profile and again after resume. This kernel's governor is Qualcomm's walt
 * (WALT's window-based load, hispeed and input/rtg boosts; what Android uses),
 * which pa2q-thermal.service selects at boot. Keep it: a write of "schedutil"
 * to a policy's scaling_governor becomes "walt" when that policy offers walt.
 * Nothing else is changed.
 *
 * Build: gcc -O2 -shared -fPIC -o pa2q-ppd-walt-shim.so pa2q-ppd-walt-shim.c -ldl
 * Install: /usr/local/lib/pa2q-ppd-walt-shim.so, used by
 * power-profiles-daemon.service.d/50-pa2q-walt.conf.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static const char tail[] = "/scaling_governor";

/* The policy directory of fd if it is a scaling_governor file, else 0. */
static int governor_dir(int fd, char *dir, size_t len)
{
	char link[64];
	ssize_t n;
	size_t t = sizeof(tail) - 1;

	snprintf(link, sizeof(link), "/proc/self/fd/%d", fd);
	n = readlink(link, dir, len - 1);
	if (n <= (ssize_t)t)
		return 0;
	dir[n] = 0;
	if (strcmp(dir + n - t, tail))
		return 0;
	dir[n - t] = 0;
	return 1;
}

static int offers_walt(const char *dir)
{
	char path[4096 + 64], buf[256], *w;
	ssize_t n;
	int fd;

	snprintf(path, sizeof(path), "%s/scaling_available_governors", dir);
	fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return 0;
	n = read(fd, buf, sizeof(buf) - 1);
	close(fd);
	if (n <= 0)
		return 0;
	buf[n] = 0;
	for (w = strtok(buf, " \n"); w; w = strtok(NULL, " \n"))
		if (!strcmp(w, "walt"))
			return 1;
	return 0;
}

ssize_t write(int fd, const void *buf, size_t count)
{
	static ssize_t (*real)(int, const void *, size_t);
	char dir[4096];

	if (!real)
		real = dlsym(RTLD_NEXT, "write");
	if ((count == 9 || (count == 10 && ((const char *)buf)[9] == '\n')) &&
	    !memcmp(buf, "schedutil", 9) && governor_dir(fd, dir, sizeof(dir)) &&
	    offers_walt(dir)) {
		ssize_t r = real(fd, "walt\n", 5);
		/* The caller wrote all it meant to: report its own length. */
		return r == 5 ? (ssize_t)count : r;
	}
	return real(fd, buf, count);
}
