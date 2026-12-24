# KSAB (review 2026-11-25): add three variants of KKTG_UnderBody (000800) to a copy of KSAB.esp.
# The under-body takes slots 50 (hands) / 51 (feet) / 61 (body); a worn outfit that also covers 50 or 51 (e.g. [ELLE] Viper
# "RGB" = 32 + 51) was pushed off whole when it was put on. The DLL puts on a variant without that part instead:
#   000808 KKTG_UnderBodyNoHands  slots 51 61   addons 000801 000803
#   000809 KKTG_UnderBodyNoFeet   slots 50 61   addons 000801 000802
#   00080A KKTG_UnderBodyOnly     slot  61      addon  000801
# Usage: python -I add_underbody_variants.py <source esp (read only)> <output esp>
import struct, sys

src, dst = sys.argv[1], sys.argv[2]
b = open(src, 'rb').read()

def subrecords(data):
    out, i = [], 0
    while i < len(data):
        t = data[i:i+4]; n = struct.unpack_from('<H', data, i+4)[0]
        out.append((t, data[i+6:i+6+n])); i += 6 + n
    assert i == len(data)
    return out

def pack_subs(subs):
    return b''.join(t + struct.pack('<H', len(d)) + d for t, d in subs)

# TES4
assert b[:4] == b'TES4'
tes4_size = struct.unpack_from('<I', b, 4)[0]
tes4_end = 24 + tes4_size
tes4 = bytearray(b[:tes4_end])
subs = subrecords(bytes(tes4[24:]))
assert subs[0][0] == b'HEDR'
ver, nrec, nextid = struct.unpack('<fiI', subs[0][1])

# find the ARMO group
pos = tes4_end
groups = []
while pos < len(b):
    assert b[pos:pos+4] == b'GRUP', b[pos:pos+4]
    gsize = struct.unpack_from('<I', b, pos+4)[0]
    groups.append((pos, gsize, b[pos+8:pos+12]))
    pos += gsize
assert pos == len(b)
armo = [g for g in groups if g[2] == b'ARMO'][0]
gpos, gsize, _ = armo
records = []
p = gpos + 24
while p < gpos + gsize:
    t = b[p:p+4]; ds, fl, fid = struct.unpack_from('<III', b, p+4)
    records.append((t, fl, fid, b[p+16:p+24], b[p+24:p+24+ds]))
    p += 24 + ds
assert p == gpos + gsize
base = [r for r in records if (r[2] & 0xFFFFFF) == 0x800][0]
assert base[1] & 0x40000 == 0, 'compressed record not handled'
bsubs = subrecords(base[4])
names = [t for t, _ in bsubs]
assert names == [b'EDID', b'OBND', b'BOD2', b'RNAM', b'MODL', b'MODL', b'MODL', b'DATA', b'DNAM'], names
existing = {r[2] & 0xFFFFFF for r in records}
master_idx = base[2] & 0xFF000000

variants = [
    (0x808, b'KKTG_UnderBodyNoHands', (1 << 21) | (1 << 31), [0x801, 0x803]),
    (0x809, b'KKTG_UnderBodyNoFeet', (1 << 20) | (1 << 31), [0x801, 0x802]),
    (0x80A, b'KKTG_UnderBodyOnly', (1 << 31), [0x801]),
]
new = b''
added = 0
for local, edid, mask, addons in variants:
    if local in existing:
        print('already there:', hex(local)); continue
    d = dict()
    out = []
    bod2 = bytearray(dict(bsubs)[b'BOD2'])
    struct.pack_into('<I', bod2, 0, mask)
    for t, v in bsubs:
        if t == b'EDID':
            out.append((t, edid + b'\0'))
        elif t == b'BOD2':
            out.append((t, bytes(bod2)))
        elif t == b'MODL':
            continue
        elif t == b'RNAM':
            out.append((t, v))
            for a in addons:
                out.append((b'MODL', struct.pack('<I', master_idx | a)))
        else:
            out.append((t, v))
    data = pack_subs(out)
    new += b'ARMO' + struct.pack('<III', len(data), base[1], master_idx | local) + base[3] + data
    added += 1
    nextid = max(nextid, local + 1)

grp = bytearray(b[gpos:gpos+gsize]) + new
struct.pack_into('<I', grp, 4, gsize + len(new))
hedr = struct.pack('<fiI', ver, nrec + added, nextid)
tes4_data = pack_subs([(b'HEDR', hedr)] + subs[1:])
assert len(tes4_data) == tes4_size
out = bytes(tes4[:24]) + tes4_data + b[tes4_end:gpos] + bytes(grp) + b[gpos+gsize:]
open(dst, 'wb').write(out)
print(f'records {nrec} -> {nrec + added}, next object id 0x{nextid:X}, {len(b)} -> {len(out)} bytes')
