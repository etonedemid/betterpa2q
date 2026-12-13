/*
 * pa2q: LD_PRELOAD for the vendor qms (QWES/QMS, pa2q-qms.service).
 * qms takes Android wake locks through libhardware_legacy's
 * acquire_wake_lock(), which asks binder's service manager for the
 * SystemSuspend service. Getting the service manager first waits for the
 * property servicemanager.ready (WaitForProperty, no timeout). The chroot has
 * no property service: bionic's __system_property_wait returns at once, so
 * the wait spins on __system_property_find for good: one core at 100%, a
 * warm phone and ~1 W gone at idle (2026-12-13).
 *
 * That thread never gets past the wait, with or without this shim: the
 * licence chain works as it is. Letting it through instead (wake locks as
 * no-ops) is worse: qms then opens /dev/binder as uid 1001 and aborts. So
 * keep the wait and make it sleep: at most 1 s per round, a shorter timeout
 * honoured, then "maybe changed" so the caller looks again (and keeps its
 * own deadline).
 *
 * Build (no NDK sysroot needed):
 *   clang --target=aarch64-linux-android29 -shared -fPIC -nostdlib -O2 \
 *         -fno-stack-protector pa2q-qms-wakelock-shim.c -o pa2q-qms-wakelock-shim.so
 * Install: /opt/adroot/pa2q-qms-wakelock-shim.so (vendor-up.sh qms).
 */
#include <stdbool.h>
#include <stdint.h>
#include <time.h>

struct prop_info;

int nanosleep(const struct timespec *req, struct timespec *rem);

bool __system_property_wait(const struct prop_info *pi, uint32_t old_serial,
			    uint32_t *new_serial, const struct timespec *timeout)
{
	struct timespec ts = { 1, 0 };
	bool more = true;

	(void)pi;
	if (timeout && (timeout->tv_sec < 1 ||
			(timeout->tv_sec == 1 && timeout->tv_nsec == 0))) {
		ts = *timeout;
		more = false; /* the caller's time is up after this */
	}
	while (nanosleep(&ts, &ts) == -1)
		;
	if (new_serial)
		*new_serial = old_serial;
	return more;
}
