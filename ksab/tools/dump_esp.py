import struct, sys
b = open(sys.argv[1], 'rb').read()
def subs(d):
    i, o = 0, []
    while i < len(d):
        t = d[i:i+4].decode(); n = struct.unpack_from('<H', d, i+4)[0]; o.append((t, d[i+6:i+6+n])); i += 6 + n
    assert i == len(d); return o
ts = struct.unpack_from('<I', b, 4)[0]
print('TES4 flags 0x%X' % struct.unpack_from('<I', b, 8)[0], 'HEDR', struct.unpack('<fiI', subs(b[24:24+ts])[0][1]))
p = 24 + ts; count = 0
while p < len(b):
    gs = struct.unpack_from('<I', b, p+4)[0]; lab = b[p+8:p+12].decode(); count += 1
    q = p + 24
    while q < p + gs:
        t = b[q:q+4].decode(); ds, fl, fid = struct.unpack_from('<III', b, q+4); count += 1
        ss = subs(b[q+24:q+24+ds])
        info = []
        for st, sd in ss:
            if st == 'EDID': info.append(sd.rstrip(b'\0').decode())
            if st == 'BOD2': info.append('slots=0x%08X type=%d' % struct.unpack('<II', sd))
            if st == 'MODL' and len(sd) == 4: info.append('MODL %08X' % struct.unpack('<I', sd)[0])
        print(f'  {lab} {t} {fid:08X} flags=0x{fl:X} size={ds}', ' '.join(info))
        q += 24 + ds
    assert q == p + gs
    p += gs
assert p == len(b); print('records+groups', count)
