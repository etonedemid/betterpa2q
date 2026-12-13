/*
 * pa2q-binder-shim: LD_PRELOAD that lets Android binder services and their
 * clients run in the vendor chroot on a private binderfs, with Android's
 * own servicemanager (pa2q-camtest's camrun, the camera).
 *
 * Properties: the chroot has no property service, and libbinder's first
 * call to the service manager waits for servicemanager.ready = "true",
 * forever (bionic's wait returns at once, so it spins a core), and
 * libvintf picks the device manifest by ro.boot.product.vendor.sku (without
 * it servicemanager finds no manifest and refuses every AIDL HAL). Those
 * two answer here (props[]); everything else goes to libc.
 *
 * Services: waits for a service become a single look (see check_service).
 *
 * SELinux: the kernel has SELinux with no policy loaded (Arch loads none),
 * so nothing is enforced, but servicemanager's libselinux wants selinuxfs
 * (selinux_status_open aborts it without) and, with selinuxfs mounted,
 * denies every lookup because the kernel has no classes to check against.
 * Here the status is "unchanged" and every check is allowed, which is what
 * the kernel itself does without a policy.
 *
 * Build (no NDK, no headers):
 *   clang --target=aarch64-linux-android29 -shared -fPIC -nostdlib -O2 \
 *         -mno-outline-atomics pa2q-binder-shim.c -o pa2q-binder-shim.so
 */
typedef unsigned int uint32_t;

extern void *dlopen(const char *, int);
extern void *dlsym(void *, const char *);
extern int strcmp(const char *, const char *);
extern int dprintf(int, const char *, ...);
#define RTLD_NEXT ((void *)-1L)

/* The properties this shim answers; the rest go to libc (empty here). */
static const struct prop { const char *name, *value; } props[] = {
	/* libbinder: the service manager is up (camrun starts it first) */
	{ "servicemanager.ready", "true" },
	/* libvintf: the device manifest is vendor/etc/vintf/manifest_sun.xml */
	{ "ro.boot.product.vendor.sku", "sun" },
	/* QTI gralloc: SnapAlloc, not the deprecated gralloc4 path CamX
	 * refuses (not in vendor's build.prop; Android sets it elsewhere) */
	{ "vendor.gralloc.enable_snapalloc", "1" },
	/* Samsung CHI: no FastAEC session at camera open; it creates the PD
	 * library before the AF algorithm gives it its interface (a null call) */
	{ "persist.vendor.camera.fastaec.enable", "0" },
};
#define NPROPS (sizeof(props) / sizeof(props[0]))

const void *__system_property_find(const char *name)
{
	static const void *(*real)(const char *);
	unsigned i;

	for (i = 0; i < NPROPS; i++)
		if (!strcmp(name, props[i].name))
			return &props[i];
	if (!real)
		real = dlsym(RTLD_NEXT, "__system_property_find");
	return real(name);
}

void __system_property_read_callback(const void *pi,
		void (*cb)(void *, const char *, const char *, uint32_t), void *cookie)
{
	static void (*real)(const void *, void (*)(void *, const char *, const char *, uint32_t), void *);
	const struct prop *p = pi;

	if (p >= props && p < props + NPROPS) {
		cb(cookie, p->name, p->value, 1);
		return;
	}
	if (!real)
		real = dlsym(RTLD_NEXT, "__system_property_read_callback");
	real(pi, cb, cookie);
}

/* libcutils' property_get and old callers */
int __system_property_get(const char *name, char *value)
{
	static int (*real)(const char *, char *);
	unsigned i, n;

	for (i = 0; i < NPROPS; i++)
		if (!strcmp(name, props[i].name)) {
			for (n = 0; props[i].value[n]; n++)
				value[n] = props[i].value[n];
			value[n] = 0;
			return n;
		}
	if (!real)
		real = dlsym(RTLD_NEXT, "__system_property_get");
	return real(name, value);
}

/* Services: everything this chroot runs is registered before its clients
 * start, so binder's waits (waitForService forever, getService for
 * seconds per call) only ever wait for services that don't exist here,
 * such as Android's sensor service CamX asks for. Look once instead. */
static void *check_service(const char *name)
{
	static void *(*check)(const char *);
	void *b;

	/* not RTLD_NEXT: from a preload it doesn't reach libraries loaded
	 * later, and libbinder_ndk usually is */
	if (!check)
		check = dlsym(dlopen("libbinder_ndk.so", 2 /* RTLD_NOW */),
			      "AServiceManager_checkService");
	b = check ? check(name) : 0;
	if (!b)
		dprintf(2, "pa2q-binder-shim: no service %s\n", name);
	return b;
}
void *AServiceManager_waitForService(const char *name) { return check_service(name); }
void *AServiceManager_getService(const char *name) { return check_service(name); }

int selinux_status_open(int fallback) { (void)fallback; return 0; }
int selinux_status_updated(void) { return 0; }
int selinux_check_access(const char *scon, const char *tcon, const char *tclass,
			 const char *perm, void *aux)
{
	(void)scon; (void)tcon; (void)tclass; (void)perm; (void)aux;
	return 0;
}
