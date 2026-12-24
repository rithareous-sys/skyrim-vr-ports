# SPDX-License-Identifier: GPL-3.0-or-later
"""Wet and Sweat: the womb wall's textures, made from scratch (plain Python, no game asset in them).

UV of the wall (make_womb.py, revolve): u round the canal (0..1, wraps), v along it (0 the entrance .. 1 the womb's far end).
  v 0 .. 8/22      the vaginal canal: crosswise folds (rugae)
  v 8/22 .. 10/22  the neck (cervix)
  v 10/22 .. 1     the womb's sac, seen from inside: soft folds, a mottled lining and blood vessels

Womb_d.dds  colour (a reddish, fleshy pink; darker in the folds; the vessels dark red)
Womb_n.dds  tangent-space normal (from the height of the folds and vessels); alpha = gloss (wet: high on the folds, lower
            in the grooves)
Both 256 x 256, uncompressed BGRA with mipmaps.
"""
import math
import random
import struct

SIZE = 256
V_CANAL = 8.0 / 22.0
V_NECK = 10.0 / 22.0


def _hash(i, j, seed):
    h = (i * 374761393 + j * 668265263 + seed * 2147483647) & 0xFFFFFFFF
    h = ((h ^ (h >> 13)) * 1274126177) & 0xFFFFFFFF
    return ((h ^ (h >> 16)) & 0xFFFF) / 65535.0


def _fade(t):
    return t * t * (3 - 2 * t)


def vnoise(u, v, gu, gv, seed):
    """Value noise, periodic in u (gu cells round), not in v."""
    x, y = u * gu, v * gv
    i0, j0 = int(math.floor(x)), int(math.floor(y))
    fx, fy = _fade(x - i0), _fade(y - j0)
    a = _hash(i0 % gu, j0, seed)
    b = _hash((i0 + 1) % gu, j0, seed)
    c = _hash(i0 % gu, j0 + 1, seed)
    d = _hash((i0 + 1) % gu, j0 + 1, seed)
    return (a + (b - a) * fx) + ((c + (d - c) * fx) - (a + (b - a) * fx)) * fy


def fbm(u, v, gu, gv, seed, octaves=4):
    s, amp, tot = 0.0, 1.0, 0.0
    for o in range(octaves):
        s += amp * vnoise(u, v, gu << o, gv << o, seed + o * 17)
        tot += amp
        amp *= 0.5
    return s / tot


def smooth(e0, e1, x):
    t = min(max((x - e0) / (e1 - e0), 0.0), 1.0)
    return t * t * (3 - 2 * t)


def vessels(rng):
    """Branching blood vessels on the sac: polylines in (u, v), u may run past 0..1 (it wraps)."""
    lines = []

    def grow(u, v, ang, width, steps, depth):
        pts = [(u, v)]
        for _ in range(steps):
            ang += rng.uniform(-0.45, 0.45)
            u += math.cos(ang) * 0.012
            v += math.sin(ang) * 0.012 * 1.6
            if v < V_NECK + 0.02 or v > 0.985:
                break
            pts.append((u, v))
            if depth < 2 and rng.random() < 0.07:
                grow(u, v, ang + rng.choice((-1, 1)) * rng.uniform(0.6, 1.1), width * 0.65, int(steps * 0.6), depth + 1)
        lines.append((pts, width))

    for k in range(7):
        u0 = k / 7.0 + rng.uniform(-0.03, 0.03)
        grow(u0, V_NECK + 0.03, math.pi / 2 + rng.uniform(-0.5, 0.5), rng.uniform(0.0028, 0.0042), 46, 0)
    return lines


def vessel_mask(lines):
    m = [[0.0] * SIZE for _ in range(SIZE)]
    for pts, width in lines:
        for (u0, v0), (u1, v1) in zip(pts, pts[1:]):
            minu, maxu = min(u0, u1) - width * 2, max(u0, u1) + width * 2
            minv, maxv = min(v0, v1) - width * 2, max(v0, v1) + width * 2
            du, dv = u1 - u0, v1 - v0
            ll = du * du + dv * dv or 1e-9
            for py in range(max(0, int(minv * SIZE)), min(SIZE, int(maxv * SIZE) + 2)):
                v = (py + 0.5) / SIZE
                for px in range(int(math.floor(minu * SIZE)), int(math.ceil(maxu * SIZE)) + 1):
                    u = (px + 0.5) / SIZE
                    t = min(max(((u - u0) * du + (v - v0) * dv) / ll, 0.0), 1.0)
                    d = math.hypot(u - (u0 + du * t), (v - (v0 + dv * t)) / 1.6)
                    a = 1.0 - smooth(width * 0.5, width * 1.3, d)
                    if a > 0:
                        row = m[py]
                        x = px % SIZE
                        row[x] = max(row[x], a)
    return m


def build(seed=7):
    rng = random.Random(seed)
    vm = vessel_mask(vessels(rng))
    height = [[0.0] * SIZE for _ in range(SIZE)]
    col = [[None] * SIZE for _ in range(SIZE)]
    gloss = [[0] * SIZE for _ in range(SIZE)]
    for py in range(SIZE):
        v = (py + 0.5) / SIZE
        canal = 1.0 - smooth(V_CANAL - 0.02, V_CANAL + 0.03, v)
        sac = smooth(V_NECK - 0.02, V_NECK + 0.03, v)
        for px in range(SIZE):
            u = (px + 0.5) / SIZE
            n1 = fbm(u, v, 8, 6, 11)
            n2 = fbm(u, v, 16, 12, 23, 3)
            # canal: crosswise folds, wavy
            r = 0.5 + 0.5 * math.sin(2 * math.pi * (v * 30.0 + 0.9 * n1 + 0.12 * math.sin(2 * math.pi * u * 3)))
            rug = (r ** 1.6) * (0.35 + 0.9 * fbm(u, v, 5, 9, 57, 2))   # broken, uneven folds
            # sac: soft, ridged folds and a mottled lining
            ridge = 1.0 - abs(2.0 * fbm(u, v, 6, 5, 41) - 1.0)
            folds = ridge ** 2.2
            ves = vm[py][px] * sac * (0.45 + 0.35 * n2)   # faint, under the lining
            h = canal * (0.75 * rug + 0.25 * n2) + sac * (0.55 * folds + 0.3 * n2) + (1 - canal - sac) * 0.4 * n2 + 0.35 * ves
            height[py][px] = h
            # colour (linear-ish 0..1)
            groove = canal * (1.0 - rug) + sac * (1.0 - folds) * 0.7
            base_c = (0.80, 0.40, 0.42)      # canal: a moist pink-red
            base_s = (0.66, 0.27, 0.32)      # the lining: darker, a little purple
            base = tuple(base_c[i] * (1 - sac) + base_s[i] * sac for i in range(3))
            mott = 0.88 + 0.24 * n1
            c = [base[i] * mott * (1.0 - 0.32 * groove) for i in range(3)]
            # a slight blush on the fold tops, the vessels dark red
            c[0] += 0.05 * (1 - groove)
            vc = (0.40, 0.07, 0.15)
            c = [c[i] * (1 - 0.85 * ves) + vc[i] * 0.85 * ves for i in range(3)]
            col[py][px] = tuple(min(255, max(0, int(round(x * 255)))) for x in c)
            gloss[py][px] = int(round(150 + 95 * (1 - groove) + 10 * n2))
    # normal from the height (u wraps; v clamps)
    k = 2.2
    nrm = [[None] * SIZE for _ in range(SIZE)]
    for py in range(SIZE):
        for px in range(SIZE):
            hl = height[py][(px - 1) % SIZE]
            hr = height[py][(px + 1) % SIZE]
            hd = height[max(py - 1, 0)][px]
            hu = height[min(py + 1, SIZE - 1)][px]
            nx, ny, nz = -(hr - hl) * k, -(hu - hd) * k, 1.0
            l = math.sqrt(nx * nx + ny * ny + nz * nz)
            nrm[py][px] = (nx / l, ny / l, nz / l)
    return col, nrm, gloss


def _mips(img, combine):
    levels = [img]
    while len(levels[-1]) > 1:
        src = levels[-1]
        n = len(src) // 2
        levels.append([[combine(src[2 * y][2 * x], src[2 * y][2 * x + 1], src[2 * y + 1][2 * x], src[2 * y + 1][2 * x + 1])
                        for x in range(n)] for y in range(n)])
    return levels


def write_dds(path, levels):
    """levels: list of square images of (r, g, b, a) bytes, largest first."""
    w = len(levels[0])
    hdr = struct.pack('<4sI', b'DDS ', 124)
    flags = 0x1 | 0x2 | 0x4 | 0x1000 | 0x8 | 0x20000
    hdr += struct.pack('<IIIII', flags, w, w, w * 4, 0) + struct.pack('<I', len(levels)) + b'\0' * 44
    hdr += struct.pack('<II4sIIIII', 32, 0x41, b'\0\0\0\0', 32, 0x00FF0000, 0x0000FF00, 0x000000FF, 0xFF000000)
    hdr += struct.pack('<IIIII', 0x1000 | 0x8 | 0x400000, 0, 0, 0, 0)
    out = bytearray(hdr)
    for img in levels:
        for row in img:
            for r, g, b, a in row:
                out += bytes((b, g, r, a))
    open(path, 'wb').write(out)


def write(dpath, npath, seed=7):
    col, nrm, gloss = build(seed)
    d = [[(col[y][x][0], col[y][x][1], col[y][x][2], 255) for x in range(SIZE)] for y in range(SIZE)]

    def avg4(a, b, c, e):
        return tuple((a[i] + b[i] + c[i] + e[i] + 2) // 4 for i in range(4))

    write_dds(dpath, _mips(d, avg4))
    n = [[(nrm[y][x], gloss[y][x]) for x in range(SIZE)] for y in range(SIZE)]

    def navg(a, b, c, e):
        x = sum(t[0][0] for t in (a, b, c, e))
        y = sum(t[0][1] for t in (a, b, c, e))
        z = sum(t[0][2] for t in (a, b, c, e))
        l = math.sqrt(x * x + y * y + z * z) or 1.0
        return ((x / l, y / l, z / l), (a[1] + b[1] + c[1] + e[1] + 2) // 4)

    levels = _mips(n, navg)
    out = []
    for lvl in levels:
        out.append([[tuple(int(round((c * 0.5 + 0.5) * 255)) for c in px[0]) + (min(255, max(0, px[1])),) for px in row]
                    for row in lvl])
    write_dds(npath, out)
    return d


if __name__ == '__main__':
    import sys
    write(sys.argv[1], sys.argv[2])
