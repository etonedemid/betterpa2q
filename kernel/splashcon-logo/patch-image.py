#!/usr/bin/env python3
"""Write logo_thread.c over splashcon's log_thread in a built boot image.

usage: patch-image.py KALLSYMS IN_BOOT.img OUT_BOOT.img

KALLSYMS is /proc/kallsyms from the phone running IN_BOOT.img's kernel (any
KASLR offset: everything is taken relative to _text, which is where the Image
starts). The kernel must be an uncompressed Image in a v3/v4 boot image. Only
the bytes of log_thread change; the image size and header stay the same.
"""
import os
import struct
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
PACIASP = 0xd503233f
BRK = 0xd4200000
NEEDED = ["splash_fb", "memstart_addr", "kthread_should_stop", "msleep",
          "dcache_clean_poc"]


def die(msg):
    sys.exit("patch-image: " + msg)


def kallsyms(path):
    syms = []
    for line in open(path):
        f = line.split()
        if len(f) >= 3 and len(f) == 3:      # built-in symbols only
            syms.append((int(f[0], 16), f[1], f[2]))
    by = {}
    for a, t, n in syms:
        by.setdefault(n, a)
    text = by.get("_text") or die("no _text")
    lt = [a for a, t, n in syms if n == "log_thread" and t in "tT"]
    if len(lt) != 1:
        die("expected one log_thread, found %d" % len(lt))
    start = lt[0]
    end = min(a for a, t, n in syms if a > start and t in "tTwW")
    for n in NEEDED:
        if n not in by:
            die("symbol %s missing" % n)
    return text, start, end, {n: by[n] - text for n in NEEDED}


def run(*cmd):
    subprocess.run(cmd, check=True)


def main():
    if len(sys.argv) != 4:
        die(__doc__)
    ks, src, dst = sys.argv[1:]
    text, start, end, off = kallsyms(ks)
    # The 4 bytes before the next function can be its kCFI type hash: keep them.
    lt_off, lt_end = start - text, end - text - 4
    room = lt_end - lt_off
    print("log_thread at Image+%#x, %d bytes before the next function's hash" % (lt_off, room))

    boot = bytearray(open(src, "rb").read())
    if boot[:8] != b"ANDROID!":
        die("not an Android boot image")
    ksize, = struct.unpack_from("<I", boot, 8)
    hver, = struct.unpack_from("<I", boot, 40)
    if hver not in (3, 4):
        die("boot header v%d, expected 3 or 4" % hver)
    kbase = 4096
    img = boot[kbase:kbase + ksize]
    if img[0x38:0x3c] != b"ARMd":
        die("kernel is not an uncompressed arm64 Image")
    if lt_end > len(img):
        die("log_thread is past the end of the Image")
    if struct.unpack_from("<I", img, lt_off)[0] != PACIASP:
        die("no paciasp at log_thread: wrong kernel or already patched")
    cfi_hash = bytes(img[lt_off - 4:lt_off])

    with tempfile.TemporaryDirectory() as t:
        obj, elf, blob, lds = (os.path.join(t, n) for n in
                               ("l.o", "l.elf", "l.bin", "l.lds"))
        run("clang", "--target=aarch64-linux-gnu", "-O2", "-ffreestanding",
            "-fno-builtin", "-nostdlib", "-mgeneral-regs-only", "-ffixed-x18",
            "-fno-stack-protector", "-mbranch-protection=pac-ret", "-fno-pic",
            "-fno-pie", "-mcmodel=small", "-fno-asynchronous-unwind-tables",
            "-fno-unwind-tables", "-ffunction-sections", "-fdata-sections",
            "-Wall", "-Werror", "-c", os.path.join(HERE, "logo_thread.c"), "-o", obj)
        with open(lds, "w") as f:
            f.write("SECTIONS {\n  . = %#x;\n" % lt_off)
            f.write("  .text : { *(.text.log_thread) *(.text*) *(.rodata*) }\n")
            f.write("  /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) *(.data*) *(.bss*) }\n}\n")
            for n, o in off.items():
                f.write("%s = %#x;\n" % (n, o))
        run("ld.lld", "-T", lds, "--no-undefined", "-o", elf, obj)
        nm = subprocess.run(["llvm-nm", elf], check=True, capture_output=True,
                            text=True).stdout
        entry = [l for l in nm.splitlines() if l.endswith(" log_thread")]
        if not entry or int(entry[0].split()[0], 16) != lt_off:
            die("log_thread did not land at %#x: %s" % (lt_off, entry))
        run("llvm-objcopy", "-O", "binary", "--only-section=.text", elf, blob)
        code = open(blob, "rb").read()
        dis = subprocess.run(["llvm-objdump", "-d", "--no-show-raw-insn", elf],
                             check=True, capture_output=True, text=True).stdout

    if len(code) > room:
        die("new code is %d bytes, only %d fit" % (len(code), room))
    if struct.unpack_from("<I", code, 0)[0] != PACIASP:
        die("new code does not start with paciasp")
    print("new log_thread: %d of %d bytes" % (len(code), room))
    for line in dis.splitlines():
        if "\tbl\t" in line or "\tadrp\t" in line:
            print("  ", line.strip())

    pad = room - len(code)
    img[lt_off:lt_end] = code + struct.pack("<I", BRK) * (pad // 4) + b"\0" * (pad % 4)
    assert bytes(img[lt_off - 4:lt_off]) == cfi_hash
    boot[kbase:kbase + ksize] = img
    open(dst, "wb").write(boot)
    changed = sum(1 for a, b in zip(open(src, "rb").read(), boot) if a != b)
    print("wrote %s: %d bytes differ from %s" % (dst, changed, src))


if __name__ == "__main__":
    main()
