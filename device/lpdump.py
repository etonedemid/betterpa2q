#!/usr/bin/python3 -I
# Read-only dump of an Android dynamic-partition (liblp) "super" partition:
# every logical partition with its extents as byte offsets into super, and
# whether an erofs/ext4 superblock is at the first one. pa2q: Android's
# system/vendor live in /dev/sda31; pmos-adroot.sh mounts them from here.
#   lpdump.py [/dev/sda31] [--slot N]
import struct, sys

dev = sys.argv[1] if len(sys.argv) > 1 and not sys.argv[1].startswith('-') else '/dev/sda31'
slot = int(sys.argv[sys.argv.index('--slot') + 1]) if '--slot' in sys.argv else 0
f = open(dev, 'rb')

f.seek(4096)
g = f.read(4096)
magic, struct_size = struct.unpack_from('<II', g, 0)
assert magic == 0x616c4467, 'no liblp geometry'
metadata_max_size, metadata_slot_count, logical_block_size = struct.unpack_from('<III', g, 8 + 32)
print(f'geometry: metadata_max={metadata_max_size} slots={metadata_slot_count} block={logical_block_size}')

base = 4096 + 4096 * 2 + slot * metadata_max_size
f.seek(base)
h = f.read(256)
magic, major, minor, header_size = struct.unpack_from('<IHHI', h, 0)
assert magic == 0x414c5030, f'no metadata header at slot {slot}'
o = 12 + 32
tables_size, = struct.unpack_from('<I', h, o); o += 4 + 32
def desc(o):
    return struct.unpack_from('<III', h, o)
parts, exts, groups, bdevs = desc(o), desc(o + 12), desc(o + 24), desc(o + 36)
f.seek(base + header_size)
t = f.read(tables_size)
extents = []
for i in range(exts[1]):
    num_sectors, target_type, target_data, target_source = struct.unpack_from('<QIQI', t, exts[0] + i * exts[2])
    extents.append((num_sectors, target_type, target_data, target_source))
print(f'metadata v{major}.{minor}, {parts[1]} partitions')
for i in range(parts[1]):
    e = parts[0] + i * parts[2]
    name = t[e:e + 36].split(b'\0')[0].decode()
    attrs, first, n, group = struct.unpack_from('<IIII', t, e + 36)
    out = []
    size = 0
    for num_sectors, ttype, tdata, src in extents[first:first + n]:
        size += num_sectors * 512
        out.append(f'{"linear" if ttype == 0 else "zero"}@{tdata * 512}+{num_sectors * 512}')
    fs = ''
    if n and extents[first][1] == 0:
        off = extents[first][2] * 512
        f.seek(off + 1024)
        sb = f.read(4)
        f.seek(off + 1024 + 0x38)
        e4 = f.read(2)
        fs = 'erofs' if sb == b'\xe2\xe1\xf5\xe0' else 'ext4' if e4 == b'\x53\xef' else '?'
    print(f'{name:24} {size:>12} {fs:5} {" ".join(out)}')
