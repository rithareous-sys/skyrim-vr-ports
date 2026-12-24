"""Replace the user and machine names the Papyrus compiler writes into a .pex header with neutral ones.
Skyrim .pex is big-endian: magic, major, minor, game id, compile time, then three length-prefixed strings
(source file, user, machine). Nothing later refers to byte offsets, so the strings can change length.
usage: python scrub_pex.py <in.pex> <out.pex>
"""
import struct
import sys

b = open(sys.argv[1], 'rb').read()
assert b[:4] == bytes.fromhex('FA57C0DE'), 'not a Skyrim .pex'
p = 4 + 1 + 1 + 2 + 8
fields = []
for _ in range(3):
    n = struct.unpack_from('>H', b, p)[0]
    fields.append(b[p + 2:p + 2 + n])
    p += 2 + n
src, user, machine = fields
out = b[:16]
for s in (src, b'user', b'build'):
    out += struct.pack('>H', len(s)) + s
out += b[p:]
open(sys.argv[2], 'wb').write(out)
print(f'{sys.argv[2]}: source={src.decode()} user/machine replaced')
