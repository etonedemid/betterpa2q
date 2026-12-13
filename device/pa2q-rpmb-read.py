#!/usr/bin/python3
"""Read-only RPMB access over the UFS RPMB well-known LU (SCSI generic, bsg).

Sends only two request frame types: 0x0002 (read the write counter) and
0x0004 (authenticated data read). send_req() refuses every other type before
any ioctl, so this tool cannot write RPMB or program its key.

usage: rpmb-read.py counter
       rpmb-read.py dump OUT.bin [blocks_per_read]
"""
import ctypes
import fcntl
import os
import struct
import sys

DEV = "/dev/bsg/0:0:0:49476"
SG_IO = 0x2285
ALLOWED = {0x0002, 0x0004}
RESULTS = {0: "ok", 1: "general failure", 2: "auth failure", 3: "counter failure",
           4: "address failure", 5: "write failure", 6: "read failure",
           7: "key not programmed"}


def sg_io(fd, cdb, dout=None, din_len=0):
    cdb_b = ctypes.create_string_buffer(bytes(cdb), len(cdb))
    sense = ctypes.create_string_buffer(64)
    dout_b = ctypes.create_string_buffer(bytes(dout), len(dout)) if dout else None
    din_b = ctypes.create_string_buffer(din_len) if din_len else None
    hdr = bytearray(160)  # struct sg_io_v4
    struct.pack_into("<iIIIQ", hdr, 0, ord("Q"), 0, 0, len(cdb), ctypes.addressof(cdb_b))
    struct.pack_into("<IQ", hdr, 44, 64, ctypes.addressof(sense))
    if dout_b:
        struct.pack_into("<I", hdr, 60, len(dout))
        struct.pack_into("<Q", hdr, 72, ctypes.addressof(dout_b))
    if din_b:
        struct.pack_into("<I", hdr, 68, din_len)
        struct.pack_into("<Q", hdr, 80, ctypes.addressof(din_b))
    struct.pack_into("<I", hdr, 88, 10000)  # timeout, ms
    fcntl.ioctl(fd, SG_IO, hdr, True)
    drv, trn, dev = struct.unpack_from("<III", hdr, 108)
    if drv or trn or dev:
        n = struct.unpack_from("<I", hdr, 132)[0]
        raise OSError(f"SG_IO status driver={drv} transport={trn} device={dev} "
                      f"sense={sense.raw[:n].hex()}")
    return din_b.raw if din_b else None


def cdb(op, length):
    # SECURITY PROTOCOL OUT (0xB5) / IN (0xA2), protocol 0xEC (UFS), 0x0001 RPMB
    return bytes([op, 0xEC, 0x00, 0x01, 0, 0]) + struct.pack(">I", length) + bytes(2)


def frame(typ, nonce, addr=0, blocks=0):
    f = bytearray(512)
    f[484:500] = nonce
    struct.pack_into(">H", f, 504, addr)
    struct.pack_into(">H", f, 506, blocks)
    struct.pack_into(">H", f, 510, typ)
    return bytes(f)


def send_req(fd, f):
    typ = struct.unpack_from(">H", f, 510)[0]
    if len(f) != 512 or typ not in ALLOWED:
        raise SystemExit(f"refusing to send RPMB frame type {typ:#06x}")
    try:
        sg_io(fd, cdb(0xB5, 512), dout=f)
    except OSError as e:
        # Unit Attention 0x29 (power on / reset) on the first command: retry once.
        if "sense=70000600000000" not in str(e) or "0000002900" not in str(e):
            raise
        print("unit attention (reset occurred), retrying", file=sys.stderr)
        sg_io(fd, cdb(0xB5, 512), dout=f)


def read_resp(fd, n):
    return sg_io(fd, cdb(0xA2, 512 * n), din_len=512 * n)


def parse(r):
    typ, = struct.unpack_from(">H", r, 510)
    res, = struct.unpack_from(">H", r, 508)
    cnt, = struct.unpack_from(">I", r, 500)
    addr, = struct.unpack_from(">H", r, 504)
    return typ, res, cnt, addr


def counter(fd):
    nonce = os.urandom(16)
    send_req(fd, frame(0x0002, nonce))
    r = read_resp(fd, 1)
    typ, res, cnt, _ = parse(r)
    if typ != 0x0200 or r[484:500] != nonce:
        raise SystemExit(f"unexpected counter response type {typ:#06x}")
    return cnt, res


def main():
    fd = os.open(DEV, os.O_RDWR)  # bsg needs a writable fd for SG_IO
    cnt, res = counter(fd)
    print(f"write counter {cnt} (result {res:#06x} {RESULTS.get(res & 0x7f, '?')}"
          f"{', counter expired' if res & 0x80 else ''})")
    if sys.argv[1:2] != ["dump"]:
        return
    out, per = sys.argv[2], int(sys.argv[3]) if len(sys.argv) > 3 else 1
    blocks = 0
    with open(out, "wb") as o:
        while blocks < 65536:
            n = min(per, 65536 - blocks)
            nonce = os.urandom(16)
            send_req(fd, frame(0x0004, nonce, blocks, n))
            r = read_resp(fd, n)
            stop = False
            for i in range(n):
                f = r[512 * i:512 * (i + 1)]
                typ, res, _, addr = parse(f)
                if typ != 0x0400:
                    raise SystemExit(f"block {blocks}: response type {typ:#06x}")
                if res & 0x7f:
                    print(f"block {blocks}: {RESULTS.get(res & 0x7f, hex(res))}")
                    stop = True
                    break
                o.write(f[228:484])
                blocks += 1
            if stop:
                break
            if blocks % 4096 == 0:
                print(f"{blocks} blocks", flush=True)
    print(f"read {blocks} blocks ({blocks * 256} bytes) into {out}")
    cnt2, _ = counter(fd)
    print(f"write counter after: {cnt2} ({'unchanged' if cnt2 == cnt else 'CHANGED'})")


main()
