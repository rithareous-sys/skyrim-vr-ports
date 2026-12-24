# KSAB 1.1.0: add the men's "genitals behind a torn-off body piece" carriers to a copy of KSAB.esp.
# TNG and SOS Full add slot 52 to every covering body armour, so the genitals (TNG: the skin's slot-52 addon; SOS: a
# slot-52 item) are hidden while the outfit is worn, also when KSAB only hides its torn-off 3D. Once the item holding
# slot 52 is torn off, the DLL puts one of these carriers on: an armour on spare slot 48 whose addon gets, at run time,
# the model, races, skin textures and data of the actor's own genital addon. Four carriers: one per genital addon in use.
#   00080B..00080E KSAB_UnderGenitals1..4    ARMO slot 48, non-playable, addon 00080F..000812
#   00080F..000812 KSAB_UnderGenitals1..4AA  ARMA slot 48, no model in the esp (set at run time)
# Usage: python -I add_genital_carriers.py <source esp (read only)> <output esp>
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

assert b[:4] == b'TES4'
tes4_size = struct.unpack_from('<I', b, 4)[0]
tes4_end = 24 + tes4_size
subs = subrecords(b[24:tes4_end])
assert subs[0][0] == b'HEDR'
ver, nrec, nextid = struct.unpack('<fiI', subs[0][1])

pos = tes4_end
groups = []
while pos < len(b):
    assert b[pos:pos+4] == b'GRUP', b[pos:pos+4]
    gsize = struct.unpack_from('<I', b, pos+4)[0]
    groups.append([pos, gsize, b[pos+8:pos+12]])
    pos += gsize
assert pos == len(b)

def records_of(g):
    gpos, gsize, _ = g
    out, p = [], gpos + 24
    while p < gpos + gsize:
        t = b[p:p+4]; ds, fl, fid = struct.unpack_from('<III', b, p+4)
        out.append((t, fl, fid, b[p+16:p+24], b[p+24:p+24+ds]))
        p += 24 + ds
    assert p == gpos + gsize
    return out

garmo = [g for g in groups if g[2] == b'ARMO'][0]
garma = [g for g in groups if g[2] == b'ARMA'][0]
armo_recs, arma_recs = records_of(garmo), records_of(garma)
existing = {r[2] & 0xFFFFFF for r in armo_recs + arma_recs}
master_idx = armo_recs[0][2] & 0xFF000000

t_armo = [r for r in armo_recs if (r[2] & 0xFFFFFF) == 0x80A][0]   # KKTG_UnderBodyOnly
t_arma = [r for r in arma_recs if (r[2] & 0xFFFFFF) == 0x802][0]   # KKTG_UnderHandsAA
for r in (t_armo, t_arma):
    assert r[1] & 0x40000 == 0, 'compressed record not handled'
SLOT48 = 1 << 18

new_armo, new_arma, added = b'', b'', 0
for i in range(4):
    lo_armo, lo_arma = 0x80B + i, 0x80F + i
    if lo_armo in existing or lo_arma in existing:
        print('already there:', hex(lo_armo), hex(lo_arma)); continue
    out = []
    for t, v in subrecords(t_arma[4]):
        if t == b'EDID':
            out.append((t, b'KSAB_UnderGenitals%dAA\0' % (i + 1)))
        elif t == b'BOD2':
            bod2 = bytearray(v); struct.pack_into('<I', bod2, 0, SLOT48); out.append((t, bytes(bod2)))
        elif t in (b'MOD2', b'MOD3', b'MO2T', b'MO3T', b'MO2S', b'MO3S'):
            continue  # no model in the esp: the DLL sets the actor's own genital model before it is put on
        else:
            out.append((t, v))
    data = pack_subs(out)
    new_arma += b'ARMA' + struct.pack('<III', len(data), t_arma[1], master_idx | lo_arma) + t_arma[3] + data
    out = []
    for t, v in subrecords(t_armo[4]):
        if t == b'EDID':
            out.append((t, b'KSAB_UnderGenitals%d\0' % (i + 1)))
        elif t == b'BOD2':
            bod2 = bytearray(v); struct.pack_into('<I', bod2, 0, SLOT48); out.append((t, bytes(bod2)))
        elif t == b'MODL':
            out.append((t, struct.pack('<I', master_idx | lo_arma)))
        else:
            out.append((t, v))
    data = pack_subs(out)
    new_armo += b'ARMO' + struct.pack('<III', len(data), t_armo[1], master_idx | lo_armo) + t_armo[3] + data
    added += 2
    nextid = max(nextid, lo_arma + 1)

parts = []
cur = tes4_end
for g in groups:
    gpos, gsize, lab = g
    parts.append(b[cur:gpos])
    grp = bytearray(b[gpos:gpos+gsize])
    extra = new_armo if lab == b'ARMO' else new_arma if lab == b'ARMA' else b''
    grp += extra
    struct.pack_into('<I', grp, 4, gsize + len(extra))
    parts.append(bytes(grp))
    cur = gpos + gsize
hedr = struct.pack('<fiI', ver, nrec + added, nextid)
tes4_data = pack_subs([(b'HEDR', hedr)] + subs[1:])
assert len(tes4_data) == tes4_size
out = b[:24] + tes4_data + b''.join(parts)
open(dst, 'wb').write(out)
print(f'records {nrec} -> {nrec + added}, next object id 0x{nextid:X}, {len(b)} -> {len(out)} bytes')
