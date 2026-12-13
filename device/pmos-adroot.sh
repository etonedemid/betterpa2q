#!/bin/sh
# Assemble a minimal Android (bionic) root so we can run the vendor audio
# binaries -- agmplay and friends -- which is the only way to program the
# AudioReach graph on the ADSP. There is no musl port of AGM.
#
# /system/bin/linker64 and /system/lib64/libc.so are symlinks into
# /apex/com.android.runtime, which we cannot mount, so we satisfy those
# symlinks with the bootstrap bionic copies that Android ships as real files.
set -eu
R=/opt/adroot
VOFF=10036969472        # vendor_a inside super (erofs)
SOFF=1048576            # system_a inside super (erofs; ext4 since 2026-12)
# Offsets from the super partition's liblp metadata (device/lpdump.py).
# Android rewrote system_a as ext4 by 2026-12-12 (same offset and size), so
# the filesystem is detected rather than assumed: erofs, else ext4 mounted
# read-only with noload (the loop device is read-only, so a journal replay
# would fail the mount).

mnt_erofs() {  # <offset> <loopdev> <dir>
    mountpoint -q "$3" && return 0
    mkdir -p "$3"
    losetup -d "$2" 2>/dev/null || true
    losetup -r -o "$1" "$2" /dev/sda31
    mount -t erofs -o ro "$2" "$3" 2>/dev/null ||
        mount -t ext4 -o ro,noload "$2" "$3"
}

mnt_erofs "$VOFF" /dev/loop5 /mnt/vendor
mnt_erofs "$SOFF" /dev/loop6 /mnt/system

mkdir -p "$R"/system "$R"/vendor "$R"/dev "$R"/proc "$R"/sys "$R"/tmp \
         "$R"/apex/com.android.runtime/bin \
         "$R"/apex/com.android.runtime/lib64/bionic

# The bootstrap bionic is a real file, unlike everything under /apex.
# Refreshed whenever Android updates it: the linker and libc must come from
# the same build. With cp -n the copies stayed at an older build while
# processes loaded the current /system/lib64/bootstrap/libc.so; the two
# disagree on the thread struct, the linker wrote dlerror() text over libc's
# thread_local destructor list, and qms crashed at its first thread exit.
B=/mnt/system/system
upd() {  # <src> <dir>
    cmp -s "$1" "$2/${1##*/}" && return 0
    [ -e "$2/${1##*/}" ] && cp -f "$2/${1##*/}" "$2/${1##*/}.old"
    cp -f "$1" "$2/" 2>/dev/null || true
}
upd "$B"/bin/bootstrap/linker64 "$R"/apex/com.android.runtime/bin
for l in libc.so libdl.so libm.so; do
    upd "$B"/lib64/bootstrap/"$l" "$R"/apex/com.android.runtime/lib64/bionic
done
chmod 755 "$R"/apex/com.android.runtime/bin/linker64 2>/dev/null || true

mountpoint -q "$R"/system || mount --bind "$B"        "$R"/system
mountpoint -q "$R"/vendor || mount --bind /mnt/vendor "$R"/vendor
mountpoint -q "$R"/dev    || mount --bind /dev        "$R"/dev
mountpoint -q "$R"/proc   || mount -t proc none       "$R"/proc
mountpoint -q "$R"/sys    || mount -t sysfs none      "$R"/sys

# AGM talks to its service over binder.  A plain --bind of /dev does not carry
# submounts, so binderfs has to be mounted inside the chroot itself.
mkdir -p "$R"/dev/binderfs
mountpoint -q "$R"/dev/binderfs || mount -t binder binder "$R"/dev/binderfs
ln -sf /dev/binderfs/binder    /dev/binder
ln -sf /dev/binderfs/hwbinder  /dev/hwbinder
ln -sf /dev/binderfs/vndbinder /dev/vndbinder

# There is no AGM service to talk to: IAGM is registered inside
# audiohalservice.qti, which would drag in servicemanager, properties and the
# VNDK namespaces.  Every symbol libagmclient.so exports (49) is also exported
# by libagm.so (55), so we shadow the client with the implementation and the
# plugins call straight into AGM with no binder in the path.
# Built from shim/agmshim.c: DT_NEEDED libagm.so plus a constructor calling
# agm_init(), which the IPC-build plugins never call themselves.
mkdir -p "$R"/shim
if [ ! -e "$R"/shim/libagmclient.so ] && [ -e "$R"/shim/agmshim.c ]; then
    gcc -shared -fPIC -nostdlib -o "$R"/shim/libagmclient.so "$R"/shim/agmshim.c \
        /mnt/vendor/lib64/libagm.so -Wl,-soname,libagmclient.so
fi
mountpoint -q "$R"/vendor/lib64/libagmclient.so || \
    mount --bind "$R"/shim/libagmclient.so "$R"/vendor/lib64/libagmclient.so

# agmplay needs /vendor/etc/backend_conf.xml, which this device does not ship
# (Android gets the same information from PAL's resourcemanager.xml instead).
# /vendor is read-only erofs, so overlay just its etc/ rather than shadowing it.
mkdir -p "$R"/overlay/etc/upper "$R"/overlay/etc/work
if [ ! -e "$R"/overlay/etc/upper/backend_conf.xml ]; then
    cat > "$R"/overlay/etc/upper/backend_conf.xml <<'XEOF'
<?xml version="1.0" encoding="ISO-8859-1"?>
<!-- Speaker backend.  Name/rate/channels come from Android PAL config
     (vendor/etc/audio/sku_sun/resourcemanager.xml, PAL_DEVICE_OUT_SPEAKER).
     PAL says 24-bit, but the kernel backend caps PERIOD_BYTES at 8192 while
     AGM asks for a 1365-frame period: 1365*2*4 = 10920 fails hw_params, so
     16-bit (5460 bytes) is what actually configures. -->
<config>
    <device name="TDM-LPAIF-RX-PRIMARY" rate="48000" ch="2" bits="16" />
</config>
XEOF
fi
mountpoint -q "$R"/vendor/etc || mount -t overlay overlay \
    -o lowerdir=/mnt/vendor/etc,upperdir="$R"/overlay/etc/upper,workdir="$R"/overlay/etc/work \
    "$R"/vendor/etc

# card-defs.xml declares a purely-userspace virtual card 100
# ("sunvirtualsndcard") that has no backing kernel ALSA device - neither pmOS
# nor Android ever create /proc/asound/card100.  But snd_card_def_get_card()
# in libagm.so calls faccessat() on /proc/asound/card100/id before it will
# proceed, and if that fails the mixer/pcm plugins go on to dereference a
# NULL card_node a few calls later - SIGSEGV, fault addr 0x10, no error
# message at all because it never reaches an AGM_LOGE call.  Real Android
# never hits this because ROOT's actual /proc/asound never has a card100
# either - so this same check must be satisfied there some other way we have
# not identified; faking the file is the working shortcut.  $R/proc is a
# fresh procfs mount every time this script runs, so this has to be redone
# on every assembly, not just once.
#
# Mounting tmpfs over $R/proc/asound also hides the REAL entries agm_init()
# needs to find the actual hardware card (parse_snd_card() opens
# /proc/asound/pcm; without it: "no valid snd device found",
# session_obj_init fails with -19, agm_init exits with agm_initialized still
# 0 - and our shim does not check that return, so the mixer plugin proceeds
# against an uninitialised AGM and dies with -12 later).  So copy the real
# card0 entries in alongside the fake card100 rather than just replacing them.
if ! mountpoint -q "$R"/proc/asound; then
    mount -t tmpfs none "$R"/proc/asound
    cp -a /proc/asound/cards /proc/asound/devices /proc/asound/pcm \
          /proc/asound/version "$R"/proc/asound/ 2>/dev/null
    mkdir -p "$R"/proc/asound/card0
    cp -a /proc/asound/card0/id "$R"/proc/asound/card0/id 2>/dev/null
fi
mkdir -p "$R"/proc/asound/card100
[ -e "$R"/proc/asound/card100/id ] || printf 'sunvirtualsndcard\n' > "$R"/proc/asound/card100/id

echo "adroot ready at $R"
