"""Remove records (by local FormID) from an uncompressed plugin, dropping groups that become empty, and fix the
TES4 record count. Used for KSAB 1.0.0 to drop the unused ArtObject 000804 (it pointed to a mesh never shipped).
usage: python remove_records.py <in.esp> <out.esp> 0x804 [0x...]
"""
import struct
import sys

src, dst = sys.argv[1], sys.argv[2]
drop = {int(x, 16) for x in sys.argv[3:]}
b = open(src, 'rb').read()
ts = struct.unpack_from('<I', b, 4)[0]
tes4 = bytearray(b[:24 + ts])
out = bytearray()
removed = groups_removed = 0
p = 24 + ts
while p < len(b):
    gsize = struct.unpack_from('<I', b, p + 4)[0]
    body = bytearray()
    q = p + 24
    while q < p + gsize:
        ds, fl, fid = struct.unpack_from('<III', b, q + 4)
        if (fid & 0xFFFFFF) in drop:
            removed += 1
        else:
            body += b[q:q + 24 + ds]
        q += 24 + ds
    if body:
        out += b'GRUP' + struct.pack('<I', 24 + len(body)) + b[p + 8:p + 24] + body
    else:
        groups_removed += 1
    p += gsize
# HEDR is the first subrecord of TES4: float version, int32 number of records and groups, uint32 next object id
assert tes4[24:28] == b'HEDR'
ver, n, nxt = struct.unpack_from('<fiI', tes4, 30)
struct.pack_into('<fiI', tes4, 30, ver, n - removed - groups_removed, nxt)
open(dst, 'wb').write(bytes(tes4) + bytes(out))
print(f'removed {removed} record(s), {groups_removed} empty group(s); records+groups {n} -> {n - removed - groups_removed}')
