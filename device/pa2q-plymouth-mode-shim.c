/*
 * pa2q: LD_PRELOAD for plymouthd (reboot/power-off splash).
 * Plymouth's DRM renderer uses the connector's preferred mode, the panel's
 * native 1440x3120, while the desktop runs it at 1080x2340, so every
 * shutdown starts with a resolution switch, which this panel doesn't take
 * cleanly (the splash ended up in the top-left corner). Plymouth picks a
 * mode flagged DRM_MODE_TYPE_USERDEF (a video= mode) before the preferred
 * one, so flag the desktop's mode: no switch, full-screen splash.
 * PA2Q_PLYMOUTH_MODE=WxH overrides 1080x2340; the highest refresh wins.
 *
 * Build: gcc -O2 -shared -fPIC $(pkg-config --cflags --libs libdrm) \
 *            -o pa2q-plymouth-mode-shim.so pa2q-plymouth-mode-shim.c -ldl
 * Linked against libdrm on purpose: plymouthd itself doesn't use it, the
 * renderer plugin brings it in with RTLD_LOCAL, and RTLD_NEXT can't see a
 * library that isn't in the global scope (the first try crashed plymouthd).
 * Install: /usr/local/lib/pa2q/pa2q-plymouth-mode-shim.so, used by the
 * plymouth-{reboot,poweroff,halt,kexec}.service.d/90-pa2q.conf drop-ins.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <xf86drmMode.h>

static void *real_sym(const char *name)
{
	void *f = dlsym(RTLD_NEXT, name);
	void *h;

	if (!f && (h = dlopen("libdrm.so.2", RTLD_NOW | RTLD_NOLOAD)))
		f = dlsym(h, name);
	return f;
}

static void flag_mode(drmModeConnectorPtr c)
{
	const char *want = getenv("PA2Q_PLYMOUTH_MODE");
	unsigned int w, h;
	int i, best = -1;

	if (!c || !c->count_modes)
		return;
	if (!want || sscanf(want, "%ux%u", &w, &h) != 2) {
		w = 1080;
		h = 2340;
	}
	for (i = 0; i < c->count_modes; i++)
		if (c->modes[i].hdisplay == w && c->modes[i].vdisplay == h &&
		    (best < 0 || c->modes[i].vrefresh > c->modes[best].vrefresh))
			best = i;
	if (best < 0)
		return;
	for (i = 0; i < c->count_modes; i++)
		c->modes[i].type &= ~DRM_MODE_TYPE_USERDEF;
	c->modes[best].type |= DRM_MODE_TYPE_USERDEF;
}

drmModeConnectorPtr drmModeGetConnector(int fd, uint32_t id)
{
	static drmModeConnectorPtr (*real)(int, uint32_t);
	drmModeConnectorPtr c;

	if (!real)
		real = real_sym("drmModeGetConnector");
	if (!real)
		return NULL;
	c = real(fd, id);
	flag_mode(c);
	return c;
}

drmModeConnectorPtr drmModeGetConnectorCurrent(int fd, uint32_t id)
{
	static drmModeConnectorPtr (*real)(int, uint32_t);
	drmModeConnectorPtr c;

	if (!real)
		real = real_sym("drmModeGetConnectorCurrent");
	if (!real)
		return NULL;
	c = real(fd, id);
	flag_mode(c);
	return c;
}
