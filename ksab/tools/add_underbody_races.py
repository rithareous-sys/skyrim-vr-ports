# KSAB (review 2026-11-25): the under-body's addons (000801 body, 000802 hands, 000803 feet, 000806 soft body)
# listed only DefaultRace + Breton / Imperial / Nord / Orc / Redguard (and their vampires), like vanilla NakedTorso. Vanilla
# gives the elves and the elderly their own naked ARMAs (NakedTorsoHighElf / WoodElf / DarkElf / Old), so the women of those
# races never got the under-body. Their races are appended to the Additional Races (MODL) of each addon; all are in
# Skyrim.esm (master 00), so no master is added. The female textures of the elves' ARMAs are the same files as the human
# ones (SkinBodyFemaleHighElf / DarkElf = FemaleBody_1.dds / _msn / _S); the elderly differ only in the normal map.
# Usage: python -I add_underbody_races.py <esp in> <esp out>
import struct, sys

RACES = {  # Skyrim.esm
    0x013743: 'HighElfRace', 0x088840: 'HighElfRaceVampire',
    0x013749: 'WoodElfRace', 0x088884: 'WoodElfRaceVampire',
    0x013742: 'DarkElfRace', 0x08883D: 'DarkElfRaceVampire',
    0x067CD8: 'ElderRace', 0x0A82BA: 'ElderRaceVampire',
}
ADDONS = {0x801, 0x802, 0x803, 0x806}

src, dst = sys.argv[1], sys.argv[2]
b = open(src, 'rb').read()

def subrecords(d):
    out, i = [], 0
    while i < len(d):
        t = d[i:i+4]; n = struct.unpack_from('<H', d, i+4)[0]
        out.append((t, d[i+6:i+6+n])); i += 6 + n
    assert i == len(d)
    return out

def pack(subs):
    return b''.join(t + struct.pack('<H', len(v)) + v for t, v in subs)

ts = struct.unpack_from('<I', b, 4)[0]
tes4 = b[:24 + ts]
masters = [v.rstrip(b'\0').decode() for t, v in subrecords(b[24:24 + ts]) if t == b'MAST']
assert masters == ['Skyrim.esm'], masters  # race FormIDs below use master index 00 = Skyrim.esm
out = bytearray(tes4)
p = 24 + ts
while p < len(b):
    gsize = struct.unpack_from('<I', b, p+4)[0]
    label = b[p+8:p+12]
    body = bytearray()
    q = p + 24
    while q < p + gsize:
        t = b[q:q+4]; ds, fl, fid = struct.unpack_from('<III', b, q+4)
        data = b[q+24:q+24+ds]
        if t == b'ARMA' and (fid & 0xFFFFFF) in ADDONS:
            assert fl & 0x40000 == 0
            subs = subrecords(data)
            have = {struct.unpack('<I', v)[0] for st, v in subs if st == b'MODL' and len(v) == 4}
            last = max(i for i, (st, _) in enumerate(subs) if st == b'MODL')
            add = [(b'MODL', struct.pack('<I', r)) for r in RACES if r not in have]
            subs[last+1:last+1] = add
            data = pack(subs)
            print(f'{fid:08X}: +{len(add)} race(s)')
        body += t + struct.pack('<III', len(data), fl, fid) + b[q+16:q+24] + data
        q += 24 + ds
    assert q == p + gsize
    out += b'GRUP' + struct.pack('<I', 24 + len(body)) + b[p+8:p+24] + body
    p += gsize
open(dst, 'wb').write(bytes(out))
print(len(b), '->', len(out), 'bytes')
