/*
 * LD_PRELOAD for the vendor TrustZone daemons (qseecomd, time_daemon; bionic,
 * run in /opt/adroot): keep them root, and away from the system clock.
 *
 * Before its listeners open /dev/smcinvoke, qseecomd sets PR_SET_KEEPCAPS,
 * switches to uid/gid 1000 (Android's "system") and keeps only
 * CAP_SYS_RAWIO and CAP_BLOCK_SUSPEND. Android's ueventd makes the node
 * system:system 0660; here it is root 0600, and uid 1000 is the desktop
 * user, so giving uid 1000 the node would hand TrustZone to the desktop
 * session. Making the drop a no-op instead leaves the daemon root, inside
 * the private mount namespace pa2q-qseecomd.service gives it.
 *
 * time_daemon (CAP_SYS_TIME on Android) keeps the modem's and TZ's time
 * offsets and would set the system clock from the RTC; Arch keeps its own
 * clock (NTP), so setting it is a no-op too.
 *
 * Build (no NDK sysroot needed):
 *   clang --target=aarch64-linux-android29 -shared -fPIC -nostdlib -O2 \
 *         -fno-stack-protector pa2q-qsee-root-shim.c -o pa2q-qsee-root-shim.so
 */
typedef unsigned int u32;

int setuid(u32 uid) { (void)uid; return 0; }
int setgid(u32 gid) { (void)gid; return 0; }
int setresuid(u32 r, u32 e, u32 s) { (void)r; (void)e; (void)s; return 0; }
int setresgid(u32 r, u32 e, u32 s) { (void)r; (void)e; (void)s; return 0; }
int setgroups(unsigned long n, const u32 *g) { (void)n; (void)g; return 0; }
int capset(void *hdr, const void *data) { (void)hdr; (void)data; return 0; }

struct timespec;
struct timeval;
struct timezone;
int clock_settime(int clk, const struct timespec *ts) { (void)clk; (void)ts; return 0; }
int settimeofday(const struct timeval *tv, const struct timezone *tz) { (void)tv; (void)tz; return 0; }
