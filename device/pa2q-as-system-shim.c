/*
 * LD_PRELOAD for the vendor ssgtzd (bionic, run in /opt/adroot): report
 * Android's "system" uid/gid (1000) to the process, which really stays root.
 *
 * On Android init starts ssgtzd as user system. libminkdescriptor builds the
 * credentials TrustZone sees for a client (TZCom_getClientEnvObject) in
 * userspace, as CBOR, from getuid(). Running it as real uid 1000 is not an
 * option here: uid 1000 is the desktop user, and /dev/smcinvoke stays root
 * 0600. So only the answers to these calls change.
 *
 * Build (no NDK sysroot needed):
 *   clang --target=aarch64-linux-android29 -shared -fPIC -nostdlib -O2 \
 *         -fno-stack-protector pa2q-as-system-shim.c -o pa2q-as-system-shim.so
 */
typedef unsigned int u32;

u32 getuid(void) { return 1000; }
u32 geteuid(void) { return 1000; }
u32 getgid(void) { return 1000; }
u32 getegid(void) { return 1000; }
