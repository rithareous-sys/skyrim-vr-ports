# SPDX-License-Identifier: GPL-3.0-or-later
"""Wet and Sweat: the inside shapes for Pseudo X-Ray (C5), written from scratch (no game asset in them).

Womb.nif (an art object model; the plugin moves its parts every frame):
  WetWomb (BSFadeNode)
    WetWombFrame         a plain node at the root's origin: the only bone of the wall's skin
    WetWombWall          the wall (skinned to WetWombFrame, so Pseudo X-Ray can read its mesh and open a window round it;
                         an unskinned shape opens none: "no skin data ... no fallback bones", test 49): a thin tube along the vaginal canal (x 0..1), a narrow neck, and the womb's pear-shaped sac
                         beyond it (x 1.1..1.95). Its name holds 'WetWomb', a window group of its own in Pseudo X-Ray
                         ([WindowGroups] Womb=1|WetWomb), so the window opens round it - also after the scene, when the
                         vagina's own window has shut.
    WetCreamBlobShapeC0..C3   the white liquid in the canal  (one lumpy unit ball each; the plugin places and sizes them)
    WetCreamBlobShapeW0..W4   the white liquid in the womb (the plugin pools them at the bottom, as gravity has it)
    WetCreamBlobShapeM0..M2   the white liquid in the mouth and throat (moved to the head by the plugin)
  'BlobShape' in their names: Pseudo X-Ray's FluidShapes, copied into its windows.
    WetCreamBoneC0.. / W0.. / M0..   one bone per clump (each clump is skinned to its own, weight 1): the plugin moves and
                         sizes the bones (test 55: X-Ray's copies of unskinned shapes never followed the shapes' moves)
Frame: x along the canal (0 the entrance, 1 its deep end), in units of the canal's length; the plugin scales the root.

Textures: the liquid: textures\\WetAndSweat\\Inside_d.dds (white; the colour is the vertex colour) and Inside_n.dds (flat;
alpha = gloss). The wall: Womb_d.dds / Womb_n.dds (make_womb_tex.py: folds, a mottled lining, blood vessels, wet gloss).

The wall is a cut-away (test 57): only one half of it round the canal, both faces; the plugin turns it so the open side faces
the camera, and the far inner wall is seen with the liquid in front of it.
"""
import math
import os
import struct
import sys

OUT = sys.argv[1] if len(sys.argv) > 1 else '.'
TEX_D = 'textures\\WetAndSweat\\Inside_d.dds'
TEX_N = 'textures\\WetAndSweat\\Inside_n.dds'
TEX_WD = 'textures\\WetAndSweat\\Womb_d.dds'
TEX_WN = 'textures\\WetAndSweat\\Womb_n.dds'

WALL_RGB = (255, 255, 255)     # the colour is in Womb_d.dds
CREAM_RGB = (252, 243, 224)    # a cloudy, warm off-white (with its own glow; test 58 looked blue-green, test 61 grey-blue)


# ---------------------------------------------------------------- geometry
def norm(v):
    l = math.sqrt(sum(c * c for c in v)) or 1.0
    return tuple(c / l for c in v)


def revolve(profile, segs, arc=2 * math.pi):
    """profile: [(x, r)], the surface of revolution round the x axis (over the angle arc, from +y towards +z); ends closed
    with a pole each."""
    verts, tris = [], []
    rings = []
    for i, (x, r) in enumerate(profile):
        # normal of the profile: from the slope
        x0, r0 = profile[max(i - 1, 0)]
        x1, r1 = profile[min(i + 1, len(profile) - 1)]
        dx, dr = x1 - x0, r1 - r0
        ring = []
        for s in range(segs + 1):   # (the last one repeats the first at u = 1: the texture's seam)
            a = arc * s / segs
            cy, cz = math.cos(a), math.sin(a)
            n = norm((-dr, dx * cy, dx * cz))
            du = (0.0, -cz, cy)                    # round the axis (u)
            dv = norm((dx, dr * cy, dr * cz))      # along the profile (v)
            ring.append(len(verts))
            # (Bethesda's "tangent" is the v direction, its "bitangent" the u direction)
            verts.append(((x, r * cy, r * cz), n, (s / segs * arc / (2 * math.pi), i / (len(profile) - 1)), (dv, du)))
        rings.append(ring)
    for i in range(len(rings) - 1):
        for s in range(segs):
            a, b = rings[i][s], rings[i][s + 1]
            c, d = rings[i + 1][s], rings[i + 1][s + 1]
            # (a front face: (v1 - v0) x (v2 - v0) along its normal, as in the game's own meshes - checked on three of them;
            # up to test 58 these were the other way round, so the liquid and the wall showed their back faces)
            tris += [(a, b, c), (b, d, c)]
    for end, ring, sign in ((profile[0], rings[0], -1), (profile[-1], rings[-1], 1)):
        pole = len(verts)
        verts.append(((end[0], 0.0, 0.0), (float(sign), 0.0, 0.0), (0.5, 0.5)))
        for s in range(segs):
            a, b = ring[s], ring[s + 1]
            tris.append((pole, b, a) if sign < 0 else (pole, a, b))
    return verts, tris


def wall():
    # (test 66: no canal of its own any more - the user, 12-04: X-Ray's copy of her own vagina and this tube went two ways.
    # The plugin puts x 1 at the deep end of her own vagina; the wall begins just short of it, with the neck (cervix))
    # (test 68: the plugin leans the womb up round x 1 (wombTilt, 20 deg); a neck reaching back into her canal (x 0.80..1.0) keeps
    # the two of X-Ray's windows joined seen from the front - without it skin showed between them, test 67)
    prof = [(0.80, 0.07), (0.86, 0.085), (0.92, 0.10), (0.97, 0.115), (1.04, 0.11), (1.09, 0.10)]
    # the sac: a pear, widest two thirds along
    for k in range(1, 13):
        t = k / 12.0
        x = 1.09 + 0.86 * t
        r = 0.10 + 0.34 * math.sin(math.pi * min(t / 0.7, 1.0) * 0.5) ** 1.2 if t < 0.7 else 0.44 * math.sqrt(max(0.0, 1 - ((t - 0.7) / 0.3) ** 2)) + 0.0
        prof.append((x, max(r, 0.015)))
    # A cut-away (test 57: the wall's near side hid the liquid inside - turned inside out, X-Ray still drew it): only the half
    # on +z (angles 0..pi round the canal). The plugin turns the wall's bone round the canal every frame, so the open side faces
    # the camera, and the far inner wall shows behind the liquid. Both faces of it (each with its own normals), so it shows
    # whichever way the copy is culled.
    verts, tris = revolve(prof, 16, math.pi)
    # (test 71, the user's C: the womb bends up gently - its neck along her canal, its fundus about 20 deg up, about 10 on
    # the whole - instead of leaning up as one stiff piece. The neck (x <= 1.0) stays on the wall's bone WetWombFrame; every
    # ring past it is on a bone of its own (WALL_RING_NAME: its x and radius in the name, so the plugin knows the sac's shape
    # for the pool too), which the plugin turns and moves along the bent line. Unplaced (identity) the wall is straight.)
    rings = [i for i, (x, r) in enumerate(prof) if x > 1.0 + 1e-6]
    segs1 = 16 + 1
    vb = []
    for i in range(len(prof)):
        vb += [0 if i not in rings else 1 + rings.index(i)] * segs1
    vb += [0, 1 + rings.index(len(prof) - 1)]   # the poles: the neck's end, the fundus
    assert len(vb) == len(verts)
    n = len(verts)
    inner = [(v[0], tuple(-c for c in v[1])) + tuple(v[2:]) for v in verts]
    verts = verts + inner
    vb = vb + vb
    tris = tris + [(a + n, c + n, b + n) for (a, b, c) in tris]
    return verts, tris, vb, [prof[i] for i in rings]


SLEEVE_RINGS = 7    # (test 73) WetSleeveBone0 (the entrance) .. 6 (the neck)


def sleeve():
    """(test 73, the user 12-05: the cross-section in a scene, and always while there is semen in her womb) The canal's own
    cut-away: a half tube of unit radius along x 0..1, open at both ends, both faces, each ring on a bone of its own
    (WetSleeveBone<k>), which the plugin lays along her vagina's middle line and sizes to it. Its name holds 'WetWomb' (X-Ray's
    WetWomb window group: it opens the window along her canal); not 'Canal', 'Vagina' or 'BlobShape' (other groups)."""
    segs = 16
    prof = [(k / (SLEEVE_RINGS - 1), 1.0) for k in range(SLEEVE_RINGS)]
    verts, tris = revolve(prof, segs, math.pi)
    verts, tris = verts[:-2], tris[:-2 * segs]    # (no end caps: open into the womb and at the entrance)
    vb = []
    for k in range(SLEEVE_RINGS):
        vb += [k] * (segs + 1)
    assert len(vb) == len(verts)
    n = len(verts)
    inner = [(v[0], tuple(-c for c in v[1])) + tuple(v[2:]) for v in verts]
    return verts + inner, tris + [(a + n, c + n, b + n) for (a, b, c) in tris], vb + vb


def wall_ring_name(x, r):
    return 'WetWombRing_%04d_%04d' % (round(x * 1000), round(r * 1000))


def blob(seed):
    """A lumpy unit ball (radius ~1): a liquid's soft clump, a little different each."""
    prof = []
    n = 12
    for k in range(n + 1):
        t = k / n
        x = -math.cos(math.pi * t)
        r = math.sin(math.pi * t)
        prof.append((x, r))
    verts, tris = revolve(prof[1:-1], 16)
    out = []
    for v in verts:
        p, nrm, uv = v[:3]
        x, y, z = p
        a = math.atan2(z, y)
        bump = 1.0 + 0.06 * math.sin(3 * a + seed * 1.7) * math.cos(2.5 * x + seed) + 0.04 * math.sin(5 * x + 2 * a + seed * 0.9)
        out.append(((x * bump, y * bump, z * bump), norm((x, y, z)), uv))
    return out, tris


# the pool's looks: (bone suffix, glossiness, specular, own glow, receives shadows, rosy rim, vertex colour, glow colour)
# Test 63: out of the body's shadow and with a glow of 0.30 (its look 2) the pool reads as a body of liquid at last - a lit
# surface over a darker bowl; in the shadow (looks 0, 1) it stayed a flat grey. But even its look 2 was a cold white.
# Test 64 compared warmer colours on it: the warmest, with a wetter shine (its look 2), read best - a cream pool with a lit
# surface over a darker bowl. That is the pool's one look now. (To compare looks again in one run: more entries here, bones
# suffixed _1.., and the control file poolLook; the plugin shows look 0 when the chosen one is missing.)
WARM_GLOW = (1.0, 0.88, 0.66)
POOL_LOOKS = (
    ('', 160.0, 1.5, 0.35, False, True, (236, 222, 190), (1.0, 0.85, 0.60)),
)
LIQUID_RGB = (242, 232, 206)   # the streak, the spurts, the mouth (test 64: as the pool's look 1)
POOL_RINGS = 6      # WetCreamBoneP0..P5 (P5 the rim of the surface) and PB (the bottom)
STREAK_RINGS = 12   # WetCreamBoneS0..S11: the liquid running along the canal's lower wall (test 72: S0, S1 the lip over the
                    # neck's rim from the pool, S2 at the neck, S11 the creeping front - the user's B, C, 12-05)
LUMP_RINGS = 5      # WetCreamBoneL0..L4 (test 72, the user's D): a lump pushed out of the womb with her waves, down the canal
LUMP_FLAT = 0.70
STREAK_FLAT = 0.45  # (test 71) its thickness off the wall over its width along it (the plugin knows it too: kStreakFlat)
JET_RINGS = 6       # WetCreamBoneJ0..J5: a spurt (J0 its back, J5 its head)


def _ring(r_segs, z_norm=None):
    """A unit ring in its bone's xy plane: [(position, normal)] (r_segs + 1, the last repeats the first: the texture's seam)."""
    out = []
    for s in range(r_segs + 1):
        a = 2 * math.pi * s / r_segs
        c, sn = math.cos(a), math.sin(a)
        n = (c, sn, 0.0) if z_norm is None else norm((c * z_norm[0], sn * z_norm[0], z_norm[1]))
        out.append(((c, sn, 0.0), n, s / r_segs))
    return out


def pool(rim_tint=False):
    """The womb's pool: a bowl whose rings each hang on a bone of their own (the plugin sets each ring's height and width, so
    the bowl is the part of the sac under the liquid's level), closed by a flat surface on the top ring. In each bone's frame
    a ring is the unit circle round z, z up (away from gravity). Returns verts, tris, each vertex's bone (0 = PB, 1.. = P0..),
    each vertex's shade (test 59: the pool was one flat white; the vertex colour now darkens the bowl toward its bottom and the
    surface toward its rim, so it reads as a body of liquid, whatever the light in X-Ray's window)."""
    segs = 24
    verts, tris, vb, sh = [], [], [], []
    rings = []
    for k in range(POOL_RINGS):
        # the side's normal as in a half-full round sac: the deeper the ring, the more it faces down
        f = (k + 1) / POOL_RINGS
        z = f            # height in the sac's radius (half full: the rim at 1)
        rho = math.sqrt(max(z * (2 - z), 0.0))
        ring = []
        for p, n, u in _ring(segs, (rho, z - 1.0)):
            ring.append(len(verts))
            verts.append((p, n, (u, 1.0 - f)))
            vb.append(1 + k)
            # (test 62: deeper toward the bottom - test 61, compiled, still read as a flat white disc in front)
            sh.append(0.50 + 0.32 * k / (POOL_RINGS - 1))
        rings.append(ring)
    bottom = len(verts)
    verts.append(((0.0, 0.0, 0.0), (0.0, 0.0, -1.0), (0.5, 1.0)))
    vb.append(0)
    sh.append(0.45)
    for s in range(segs):
        tris.append((bottom, rings[0][s + 1], rings[0][s]))
    for k in range(POOL_RINGS - 1):
        for s in range(segs):
            a, b = rings[k][s], rings[k][s + 1]
            c, d = rings[k + 1][s], rings[k + 1][s + 1]
            tris += [(a, b, c), (b, d, c)]
    # the surface: flat, its own vertices (a sharp edge at the rim), on the top ring's bone; two inner rings for the ripples'
    # light to spread smoothly (they are on the same bone: the surface is a flat disc)
    top = 1 + POOL_RINGS - 1
    surf = []
    # (a meniscus: the normals near the rim lean in, as a thick liquid climbs the wall, so the light runs across the surface.
    # Test 62: a thin darker line where it meets the wall, and a wider fall-off toward it - in test 61 its edge looked cut out)
    # (test 63, rim_tint: the thin edge lets the pink wall show through - a warmer, rosier rim instead of a grey line)
    rims = ((1.0, 0.60, (0.66 * 1.00, 0.66 * 0.84, 0.66 * 0.80) if rim_tint else 0.66),
            (0.90, 0.32, (0.86 * 1.00, 0.86 * 0.93, 0.86 * 0.91) if rim_tint else 0.84),
            (0.64, 0.12, 0.95), (0.32, 0.04, 1.0))
    for rr, tilt, shade in rims:
        ring = []
        for p, n, u in _ring(segs):
            ring.append(len(verts))
            verts.append(((p[0] * rr, p[1] * rr, 0.0), norm((-p[0] * tilt, -p[1] * tilt, 1.0)),
                          (0.5 + 0.5 * p[0] * rr, 0.5 + 0.5 * p[1] * rr)))
            vb.append(top)
            sh.append(shade)
        surf.append(ring)
    mid = len(verts)
    verts.append(((0.0, 0.0, 0.0), (0.0, 0.0, 1.0), (0.5, 0.5)))
    vb.append(top)
    sh.append(1.0)
    for k in range(len(surf) - 1):
        for s in range(segs):
            a, b = surf[k][s], surf[k][s + 1]
            c, d = surf[k + 1][s], surf[k + 1][s + 1]
            tris += [(a, b, c), (b, d, c)]
    for s in range(segs):
        tris.append((mid, surf[-1][s], surf[-1][s + 1]))
    return verts, tris, vb, sh


def tube(n_rings, segs=14, shaded=False, flat=1.0):
    """A soft rope of liquid: rings round z, each on a bone of its own (the plugin lays them along the way and sizes them),
    a round end at each side (the poles: on the first and last bone, one unit out along z - the bone's scale makes them as
    round as the ring). Returns verts, tris, each vertex's bone (0 .. n_rings - 1), and with shaded each vertex's shade:
    light on the bone's +x side (the plugin turns +x away from the wall it lies on), darker round to the wall - a round rope,
    not a flat white band (test 61).
    flat < 1 (test 71, the user's B): each ring an ellipse, flat across the bone's x (away from the wall): a ribbon of liquid
    lying on the wall rather than a rope across the canal."""
    verts, tris, vb, sh = [], [], [], []
    rings = []
    for k in range(n_rings):
        ring = []
        for p, n, u in _ring(segs):
            ring.append(len(verts))
            if flat != 1.0:
                p = (p[0] * flat, p[1], p[2])
                n = norm((n[0] / flat, n[1], n[2]))
            verts.append((p, n, (u, k / (n_rings - 1))))
            vb.append(k)
            sh.append(0.62 + 0.38 * (0.5 + 0.5 * p[0] / flat) ** 0.8)
        rings.append(ring)
    for k in range(n_rings - 1):
        for s in range(segs):
            a, b = rings[k][s], rings[k][s + 1]
            c, d = rings[k + 1][s], rings[k + 1][s + 1]
            tris += [(a, b, c), (b, d, c)]
    back = len(verts)
    verts.append(((0.0, 0.0, -1.0), (0.0, 0.0, -1.0), (0.5, 0.0)))
    vb.append(0)
    sh.append(0.82)
    head = len(verts)
    verts.append(((0.0, 0.0, 1.0), (0.0, 0.0, 1.0), (0.5, 1.0)))
    vb.append(n_rings - 1)
    sh.append(0.82)
    for s in range(segs):
        tris.append((back, rings[0][s + 1], rings[0][s]))
        tris.append((head, rings[-1][s], rings[-1][s + 1]))
    return (verts, tris, vb, sh) if shaded else (verts, tris, vb)


def ripples(size=128):
    """Inside_n.dds: the liquid's surface, gentle ripples (tangent-space normal; alpha = gloss, high: it is wet)."""
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import make_womb_tex as mt

    def h(u, v):
        t = 2 * math.pi
        return (0.5 * math.sin(t * (2 * u + 1 * v) + 0.7) + 0.35 * math.sin(t * (-1 * u + 3 * v) + 2.1)
                + 0.25 * math.sin(t * (4 * u - 2 * v) + 4.0) + 0.15 * math.sin(t * (5 * u + 5 * v)))

    levels = []
    n = size
    while n >= 1:
        img = []
        for y in range(n):
            row = []
            for x in range(n):
                u, v = (x + 0.5) / n, (y + 0.5) / n
                e = 1.0 / size
                k = 0.20 * min(1.0, n / size * 2.0)     # flatter in the small mips (they average the ripples away)
                nx, ny = -(h(u + e, v) - h(u - e, v)) / (2 * e) * k / size * 6, -(h(u, v + e) - h(u, v - e)) / (2 * e) * k / size * 6
                l = math.sqrt(nx * nx + ny * ny + 1.0)
                row.append(tuple(int(round((c / l * 0.5 + 0.5) * 255)) for c in (nx, ny, 1.0)) + (250,))
            img.append(row)
        levels.append(img)
        n //= 2
    return levels, mt


# ---------------------------------------------------------------- nif writing (Skyrim SE: 20.2.0.7, user 12, bsver 100)
def half(f):
    return struct.pack('<e', f)


def snorm8(v):
    return bytes(int(round((max(-1.0, min(1.0, c)) * 0.5 + 0.5) * 255)) for c in v)


def tangent_of(n):
    t = norm((-n[1], n[0], 0.0)) if abs(n[2]) < 0.9 else norm((0.0, -n[2], n[1]))
    b = (n[1] * t[2] - n[2] * t[1], n[2] * t[0] - n[0] * t[2], n[0] * t[1] - n[1] * t[0])
    return t, b


VDESC = 8 | (4 << 8) | (5 << 16) | (6 << 20) | (7 << 24) | (0x3B << 44)   # pos+bitX, uv, normal+bitY, tangent+bitZ, colour
# skinned: the same + 4 half weights and 4 byte bone indices at dword 8 (flag 0x40); laid out as BodySlide's own SSE output
VDESC_SKIN = 11 | (4 << 8) | (5 << 16) | (6 << 20) | (7 << 24) | (8 << 28) | (0x7B << 44)


class Writer:
    def __init__(self):
        self.blocks = []   # (type, bytes)
        self.strings = []

    def s(self, name):
        if name not in self.strings:
            self.strings.append(name)
        return self.strings.index(name)

    def add(self, typ, data=b''):
        self.blocks.append([typ, data])
        return len(self.blocks) - 1

    def save(self, path):
        types = []
        for t, _ in self.blocks:
            if t not in types:
                types.append(t)
        out = bytearray(b'Gamebryo File Format, Version 20.2.0.7\n')
        out += struct.pack('<IBII', 0x14020007, 1, 12, len(self.blocks))
        out += struct.pack('<I', 100)
        for txt in (b'Wet and Sweat', b'', b''):
            out += bytes([len(txt) + 1]) + txt + b'\0'
        out += struct.pack('<H', len(types))
        for t in types:
            out += struct.pack('<I', len(t)) + t.encode()
        out += struct.pack('<%dH' % len(self.blocks), *[types.index(t) for t, _ in self.blocks])
        out += struct.pack('<%dI' % len(self.blocks), *[len(d) for _, d in self.blocks])
        out += struct.pack('<II', len(self.strings), max(len(x) for x in self.strings))
        for x in self.strings:
            out += struct.pack('<I', len(x)) + x.encode('latin1')
        out += struct.pack('<I', 0)
        for _, d in self.blocks:
            out += d
        out += struct.pack('<Ii', 1, 0)
        open(path, 'wb').write(out)


def av(w, name, flags, t=(0, 0, 0), s=1.0):
    return struct.pack('<IIiI', w.s(name), 0, -1, flags) + struct.pack('<3f', *t) + struct.pack('<9f', 1, 0, 0, 0, 1, 0, 0, 0, 1) + struct.pack('<fi', s, -1)


def tri_shape(w, name, verts, tris, rgb, shader, t=(0, 0, 0)):
    cx = sum(v[0][0] for v in verts) / len(verts)
    cy = sum(v[0][1] for v in verts) / len(verts)
    cz = sum(v[0][2] for v in verts) / len(verts)
    rad = max(math.dist((cx, cy, cz), v[0]) for v in verts)
    d = bytearray(av(w, name, 0x0E, t))
    d += struct.pack('<4f', cx, cy, cz, rad)
    d += struct.pack('<iii', -1, shader, -1)
    d += struct.pack('<Q', VDESC)
    vdata = bytearray()
    for v in verts:
        p, n, uv = v[:3]
        tg, bt = v[3] if len(v) > 3 else tangent_of(n)
        vdata += struct.pack('<4f', p[0], p[1], p[2], bt[0])
        vdata += half(uv[0]) + half(uv[1])
        vdata += snorm8(n) + snorm8((bt[1],))
        vdata += snorm8(tg) + snorm8((bt[2],))
        vdata += bytes((rgb[0], rgb[1], rgb[2], 255))
    assert len(vdata) == 32 * len(verts)
    tdata = b''.join(struct.pack('<3H', *t3) for t3 in tris)
    d += struct.pack('<HHI', len(tris), len(verts), len(vdata) + len(tdata))
    d += vdata + tdata
    d += struct.pack('<I', 0)
    return bytes(d)


def vertex_bytes(verts, rgb, skinned, vbone=None, vshade=None):
    vdata = bytearray()
    for i, v in enumerate(verts):
        p, n, uv = v[:3]
        tg, bt = v[3] if len(v) > 3 else tangent_of(n)
        vdata += struct.pack('<4f', p[0], p[1], p[2], bt[0])
        vdata += half(uv[0]) + half(uv[1])
        vdata += snorm8(n) + snorm8((bt[1],))
        vdata += snorm8(tg) + snorm8((bt[2],))
        k = vshade[i] if vshade else 1.0
        k = k if isinstance(k, tuple) else (k, k, k)     # (a shade per channel: a tint)
        vdata += bytes(tuple(min(255, int(round(rgb[c] * k[c]))) for c in range(3)) + (255,))
        if skinned:
            vdata += half(1.0) + half(0.0) + half(0.0) + half(0.0) + bytes((vbone[i] if vbone else 0, 0, 0, 0))
    assert len(vdata) == (44 if skinned else 32) * len(verts)
    return bytes(vdata)


def skinned_shape(w, name, verts, tris, rgb, shader, bones, root, vbone=None, vshade=None):
    """A BSTriShape skinned with weight 1 per vertex: to one bone (bones an index) or, with vbone (each vertex's index into the
    list bones), to several (the bind pose of each: identity, so a vertex is given in its bone's own frame), as Skyrim SE keeps
    it: the vertices and triangles live in the NiSkinPartition, the shape itself holds none (BodySlide writes it so too).
    Returns the shape's block index."""
    if isinstance(bones, int):
        bones = [bones]
    nb = len(bones)
    vb = vbone or [0] * len(verts)
    cx = sum(v[0][0] for v in verts) / len(verts)
    cy = sum(v[0][1] for v in verts) / len(verts)
    cz = sum(v[0][2] for v in verts) / len(verts)
    rad = max(math.dist((cx, cy, cz), v[0]) for v in verts)
    shape = w.add('BSTriShape')
    inst = w.add('NiSkinInstance')
    data = w.add('NiSkinData')
    part = w.add('NiSkinPartition')
    d = bytearray(av(w, name, 0x0E))
    d += struct.pack('<4f', cx, cy, cz, rad)
    d += struct.pack('<iii', inst, shader, -1)
    d += struct.pack('<Q', VDESC_SKIN)
    d += struct.pack('<HHI', 0, 0, 0)
    d += struct.pack('<I', 0)
    w.blocks[shape][1] = bytes(d)
    w.blocks[inst][1] = struct.pack('<iiiI', data, part, root, nb) + struct.pack('<%di' % nb, *bones)
    sd = struct.pack('<9f3ff', 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1.0) + struct.pack('<IB', nb, 1)
    for b in range(nb):
        mine = [i for i in range(len(verts)) if vb[i] == b]
        pts = [verts[i][0] for i in mine] or [(0.0, 0.0, 0.0)]
        bx = sum(p[0] for p in pts) / len(pts)
        by = sum(p[1] for p in pts) / len(pts)
        bz = sum(p[2] for p in pts) / len(pts)
        br = max(math.dist((bx, by, bz), p) for p in pts)
        sd += struct.pack('<9f3ff', 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1.0) + struct.pack('<4f', bx, by, bz, br)
        sd += struct.pack('<H', len(mine)) + b''.join(struct.pack('<Hf', i, 1.0) for i in mine)
    w.blocks[data][1] = sd
    vdata = vertex_bytes(verts, rgb, True, vb, vshade)
    tdata = b''.join(struct.pack('<3H', *t3) for t3 in tris)
    nv, nt = len(verts), len(tris)
    pd = struct.pack('<III', 1, len(vdata), 44) + struct.pack('<Q', VDESC_SKIN) + vdata
    pd += struct.pack('<5H', nv, nt, nb, 0, 4) + struct.pack('<%dH' % nb, *range(nb))
    pd += b'' + struct.pack('<%dH' % nv, *range(nv))
    pd += b'' + struct.pack('<%df' % (nv * 4), *([1.0, 0.0, 0.0, 0.0] * nv))
    pd += b'' + tdata
    pd += b'' + b''.join(bytes((vb[i], 0, 0, 0)) for i in range(nv))
    pd += struct.pack('<H', 0) + struct.pack('<Q', VDESC_SKIN) + tdata
    w.blocks[part][1] = pd
    return shape


def lighting(w, texset, gloss, spec, skinned=False, emit=None, shadows=True):
    """emit: (r, g, b, multiple) a glow of its own (Own_Emit), so the liquid stays white in X-Ray's dim window (test 58: it
    looked a little blue-green there)."""
    d = struct.pack('<IIIi', 0, 0xFFFFFFFF, 0, -1)          # shader type default, no name, no extra data, no controller
    # Specular (+ Skinned) (+ Own_Emit), Receive shadows, Remappable, ZTest | ZWrite, Vertex colours, Env light fade
    # (shadows False: no Receive_Shadows - test 63: inside her the body's own shadow falls on the liquid, so only the dim
    # ambient light reached it and it read a flat grey-blue)
    d += struct.pack('<II', (0x82000101 if shadows else 0x82000001) | (0x2 if skinned else 0) | (0x400000 if emit else 0), 0x00008021)
    d += struct.pack('<4f', 0, 0, 1, 1)                       # uv offset, scale
    d += struct.pack('<i', texset)
    d += struct.pack('<3ff', *(emit or (0, 0, 0, 1.0)))       # emissive
    d += struct.pack('<If', 3, 1.0)                           # clamp, alpha
    d += struct.pack('<ff', 0.0, gloss)                       # refraction, glossiness
    d += struct.pack('<3ff', 1, 1, 1, spec)                   # specular colour, strength
    d += struct.pack('<ff', 0.3, 2.0)                         # lighting effects 1, 2
    assert len(d) == 100
    return d


def texture_set(d=TEX_D, n=TEX_N):
    tex = [d, n] + [''] * 7
    d = struct.pack('<I', 9)
    for t in tex:
        d += struct.pack('<I', len(t)) + t.encode('latin1')
    return d


def build(path):
    w = Writer()
    root = w.add('BSFadeNode')
    ts = w.add('BSShaderTextureSet', texture_set())
    ts_wall = w.add('BSShaderTextureSet', texture_set(TEX_WD, TEX_WN))
    sh_wall = w.add('BSLightingShaderProperty', lighting(w, ts_wall, 70.0, 0.7, skinned=True))   # wet (the normal map's alpha)
    frame = w.add('NiNode')
    kids = [frame]
    wv, wt, wb, wrings = wall()
    rbones = []
    for x, r in wrings:
        b = w.add('NiNode')
        w.blocks[b][1] = av(w, wall_ring_name(x, r), 0x0E) + struct.pack('<II', 0, 0)
        kids.append(b)
        rbones.append(b)
    kids.append(skinned_shape(w, 'WetWombWall', wv, wt, WALL_RGB, sh_wall, [frame] + rbones, root, wb))
    # (test 73) the canal's cut-away sleeve: a shader property of its own (test 51: shared ones froze the game with X-Ray)
    sh_sleeve = w.add('BSLightingShaderProperty', lighting(w, w.add('BSShaderTextureSet', texture_set(TEX_WD, TEX_WN)), 70.0, 0.7, skinned=True))
    slbones = []
    for k in range(SLEEVE_RINGS):
        b = w.add('NiNode')
        w.blocks[b][1] = av(w, 'WetSleeveBone%d' % k, 0x0E, (0.5, 0.0, 0.0), 0.001) + struct.pack('<II', 0, 0)   # (tiny until placed)
        kids.append(b)
        slbones.append(b)
    sv_, st_, sb_ = sleeve()
    kids.append(skinned_shape(w, 'WetWombSleeve', sv_, st_, WALL_RGB, sh_sleeve, slbones, root, sb_))
    # The white liquid (each shape's name holds 'BlobShape': Pseudo X-Ray's FluidShapes, copied into its windows). Each is skinned
    # to bones of its own (WetCreamBone..), and the plugin moves the bones, not the shape (test 55: the copies Pseudo X-Ray makes
    # of an unskinned shape kept the shape's transform from the moment they were made and never followed; a skinned copy follows
    # its bones, as the wall's does). The bones start tiny in the middle of the sac: nothing shows until the plugin has placed them.
    # One shader property per shape (test 51: with shapes sharing one, the game froze once Pseudo X-Ray had copied them).
    # (test 59: with its glow at 0.45 and a pin-point shine (gloss 260) the pool was one flat white. The glow is now low, just
    # enough to keep it from going blue-green in X-Ray's window; the shine is broad, so it slides across the surface)
    # (test 62: a warmer glow - in test 61, compiled, the liquid read a cool grey-blue in the window)
    # (test 64: no Receive_Shadows and a glow of 0.30 for all of the liquid - test 63, see POOL_LOOKS)
    def cream_shader(gloss=80.0, spec=1.1, glow=0.30, shadows=False, glow_rgb=WARM_GLOW):
        return w.add('BSLightingShaderProperty', lighting(w, ts, gloss, spec, skinned=True, emit=tuple(glow_rgb) + (glow,), shadows=shadows))

    def bones_for(names):
        out = []
        for nm in names:
            b = w.add('NiNode')
            w.blocks[b][1] = av(w, nm, 0x0E, (1.62, 0.0, 0.0), 0.001) + struct.pack('<II', 0, 0)
            kids.append(b)
            out.append(b)
        return out

    # The pool's looks (test 63: four to compare in one run; the control file poolLook picks the one the plugin shows, each on
    # bones of its own - the others stay tiny). 0 = test 62's.
    for look, (suffix, gloss, spec, glow, shadows, tint, rgb, glow_rgb) in enumerate(POOL_LOOKS):
        pv, pt, pb, ps = pool(tint)
        pbones = bones_for(['WetCreamBonePB' + suffix] + ['WetCreamBoneP%d%s' % (i, suffix) for i in range(POOL_RINGS)])
        name = 'WetCreamBlobShapePool' + (str(look) if look else '')
        kids.append(skinned_shape(w, name, pv, pt, rgb, cream_shader(gloss, spec, glow, shadows, glow_rgb), pbones, root, pb, ps))
    sv, st, sb, ss = tube(STREAK_RINGS, shaded=True, flat=STREAK_FLAT)
    sbones = bones_for(['WetCreamBoneS%d' % i for i in range(STREAK_RINGS)])
    kids.append(skinned_shape(w, 'WetCreamBlobShapeStreak', sv, st, LIQUID_RGB, cream_shader(), sbones, root, sb, ss))
    lv, lt, lb, ls = tube(LUMP_RINGS, shaded=True, flat=LUMP_FLAT)
    lbones = bones_for(['WetCreamBoneL%d' % i for i in range(LUMP_RINGS)])
    kids.append(skinned_shape(w, 'WetCreamBlobShapeLump', lv, lt, LIQUID_RGB, cream_shader(), lbones, root, lb, ls))
    jv, jt, jb = tube(JET_RINGS)
    jbones = bones_for(['WetCreamBoneJ%d' % i for i in range(JET_RINGS)])
    kids.append(skinned_shape(w, 'WetCreamBlobShapeJet', jv, jt, LIQUID_RGB, cream_shader(120.0, 1.3), jbones, root, jb))
    for i in range(3):
        bv, bt = blob(i + 1)
        bone = bones_for(['WetCreamBoneM%d' % i])[0]
        kids.append(skinned_shape(w, 'WetCreamBlobShapeM%d' % i, bv, bt, LIQUID_RGB, cream_shader(), bone, root))
    fd = bytearray(av(w, 'WetWombFrame', 0x0E))
    fd += struct.pack('<I', 0) + struct.pack('<I', 0)
    w.blocks[frame][1] = bytes(fd)
    rd = bytearray(av(w, 'WetWomb', 0x0E))
    rd += struct.pack('<I', len(kids)) + struct.pack('<%di' % len(kids), *kids)
    rd += struct.pack('<I', 0)
    w.blocks[root][1] = bytes(rd)
    w.save(path)
    return len(wv), len(wt)


def dds(path, w, h, rgba):
    """An uncompressed 32-bit BGRA DDS."""
    hdr = struct.pack('<4sI', b'DDS ', 124)
    flags = 0x1 | 0x2 | 0x4 | 0x1000 | 0x8
    hdr += struct.pack('<IIIII', flags, h, w, w * 4, 0) + struct.pack('<I', 1) + b'\0' * 44
    hdr += struct.pack('<II4sIIIII', 32, 0x41, b'\0\0\0\0', 32, 0x00FF0000, 0x0000FF00, 0x000000FF, 0xFF000000)
    hdr += struct.pack('<IIIII', 0x1000, 0, 0, 0, 0)
    px = bytes((rgba[2], rgba[1], rgba[0], rgba[3])) * (w * h)
    open(path, 'wb').write(hdr + px)


if __name__ == '__main__':
    mdir = os.path.join(OUT, 'meshes', 'WetAndSweat')
    tdir = os.path.join(OUT, 'textures', 'WetAndSweat')
    os.makedirs(mdir, exist_ok=True)
    os.makedirs(tdir, exist_ok=True)
    nv, nt = build(os.path.join(mdir, 'Womb.nif'))
    dds(os.path.join(tdir, 'Inside_d.dds'), 4, 4, (255, 255, 255, 255))
    lv, mt = ripples()
    mt.write_dds(os.path.join(tdir, 'Inside_n.dds'), lv)
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import make_womb_tex
    make_womb_tex.write(os.path.join(tdir, 'Womb_d.dds'), os.path.join(tdir, 'Womb_n.dds'))
    print('Womb.nif written (wall %d vertices, %d triangles), textures written' % (nv, nt))
