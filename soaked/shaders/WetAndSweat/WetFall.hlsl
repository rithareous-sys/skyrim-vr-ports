// SPDX-License-Identifier: GPL-3.0-or-later
// Wet and Sweat, L4 in the game: the drops that came off the skin, falling through the air and hopping where they hit the
// ground (WetFluid.hlsl moves them: CSFall). They are drawn into Community Shaders' G-buffer (deferred) right before the actor's
// skin, as small round beads of water: the game lights them, mirrors the surroundings in them, and TAA keeps them steady because
// they carry their own motion. (WetSim draws the same drops its own way: VSFall / PSFall in Character.hlsl.)
// The plugin compiles this file when the water starts (Data\Shaders\WetAndSweat\WetFall.hlsl).

struct Fall
{
    float3 pos;    // world, relative to the water's origin near the actor
    float size;    // radius, game units
    float3 vel;
    float life;    // seconds left (0 = gone)
};
StructuredBuffer<Fall> Falls : register(t0);

cbuffer WetFallCB : register(b10)
{
    row_major float4x4 ViewProj;                // the camera's, jittered (as the scene is drawn)
    row_major float4x4 ViewProjUnjittered;      // .. for the motion vectors (as Community Shaders' GetSSMotionVector)
    row_major float4x4 PrevViewProjUnjittered;
    row_major float4x4 View;                    // world -> view (the G-buffer keeps view-space normals)
    float4 ToCam;      // xyz: added to a drop's position gives it relative to the camera (the game's posAdjust); w: the frame's time step
    float4 ToCamPrev;  // xyz: the same for last frame's camera
    float4 Look;       // x: sun glint, y: share of the surroundings' diffuse light, z: reflections, w: size
    float4 Look2;      // x: direct diffuse; the strands' blended drawing: y 1 = a plain colour (test), z how far the world behind is bent, w highlights
    float4 Eye;        // xyz: the camera's own place in the same space as ToCam's (posAdjust is not always the eye)
    float4 Bead;       // (VSBead) x: game units per texel of this atlas, y: the atlas's size (texels), z: the smallest base radius drawn
                       // round (game units), w: the bead's height over its base radius
    float4 BeadSkin;   // (VSBead) rgb: the skin's colour (linear), a: 1 when known
    float4 Tune;       // (2026-12-09) the control file's fallTuneA..D, for tuning the look in the game (0 = as shipped). The beads:
                       // x the sun point's strength (0 = 5), y its sharpness (0 = 600), z a check view (1 where the sun is
                       // taken to reach, 2 how big on screen, 3 the skin's light over the room's), w the sun share at which the point is half (0 = 0.5)
    float4 Tune2;      // (test 91) fallTuneE..H. The beads: x the sun gathered onto the skin under it (0 = none), y the edge's darkness (0 = 0.30)
    float4 Shape;      // (test 92) x: how far the beads' shapes vary (the control file's fluidShape; 0 = round)
                       // (test 94) y: how far the drops' sizes spread (fluidSizeSpread): the small beads keep a point of the sun
                       // (test 96 probe) z: the game's own light (fluidRealLight: 0 = the guess as before, 1 = the sun's shadow from the
                       // game's shadow mask, 2 = also a point of each lamp near it); w: what the DLL could keep from the skin draw
                       // (1 the shadow mask, 2 Community Shaders' list of lights, 4 the lights kept for her own draw)
    float4 Glint;      // (test 99, the user: "too glittery, every drop lit the same, the point in the same place on every drop")
                       // x: the point softer and weaker (fluidGlintSoft, 0 = as before .. 1), y: a point widened for a small bead
                       // weaker by as much (fluidGlintArea, 0 = as before .. 1 = keeps its light's amount), z: each bead's surface its
                       // own: tilted, sagging, its height, wobbling (fluidGlintVary, 0 = as before), w: seconds (the wobble)
    float4 Trial;      // (test 105, the user 12-11: "the drops move choppily") x: a bead's place and normal blended between the four
                       // texels round it, not snapped to its texel (fluidBeadLerp, 0 = as before .. 1)
                       // (VR port) y: 0 flat, 1 the left eye, 2 the right one; z, w: that eye's first pixel column and the one past its last
};

// the direct light of the draw the drops go with (BSLightingShader's per-geometry constants of the actor's skin, still bound)
cbuffer PerGeometry : register(b2)
{
    float3 DirLightDirection : packoffset(c0);
#if defined(WET_VR)
    float3 DirLightColor : packoffset(c13);   // (VR port) the VR layout of BSLightingShader's constants
    row_major float3x4 DirectionalAmbient : packoffset(c23);
#else
    float3 DirLightColor : packoffset(c1);
    row_major float3x4 DirectionalAmbient : packoffset(c11);   // (the blended drawing of the strands: a copy of the skin draw's own)
#endif
};
// (12-10 review) the sun's direction, safe when the copy of b2 is all 0 (normalize gave NaN, which TAA and bloom spread into black squares)
float3 WetDirL()
{
    float3 d = DirLightDirection;
    return d * rsqrt(max(dot(d, d), 1e-8));
}

struct VSOut
{
    float4 pos : SV_Position;
    float2 q : TEXCOORD0;        // -1..1 across the drop
    float3 side : TEXCOORD1;     // world directions of the quad
    float3 along : TEXCOORD2;
    float3 view : TEXCOORD3;     // camera -> drop
    float4 cur : TEXCOORD4;      // unjittered clip position now ..
    float4 prev : TEXCOORD5;     // .. and last frame
    nointerpolation float4 own : TEXCOORD6;   // (12-10 review) xy where its bright spot sits, z its point's strength (0.6..1.4), w unused
};

VSOut VSFall(uint vid : SV_VertexID)
{
    Fall f = Falls[vid / 6];
    static const float2 corner[6] = { float2(-1, -1), float2(1, -1), float2(-1, 1), float2(-1, 1), float2(1, -1), float2(1, 1) };
    float2 c = corner[vid % 6];
    VSOut o = (VSOut)0;
    o.q = c;
    float3 p = f.pos + ToCam.xyz;   // relative to the camera
    float3 view = normalize(p);
    float speed = length(f.vel);
    float3 along = speed > 5.0 ? f.vel / speed : float3(0, 0, 1);
    float3 side = cross(along, view);
    side = dot(side, side) > 1e-8 ? normalize(side) : float3(1, 0, 0);
    float r = f.size * 1.7 * Look.w;
    // a fast drop is a short streak (what the eye sees of it in a frame), a slow one a bead
    float3 w = p + side * c.x * r * (1.0 - min(speed * 0.0008, 0.3)) + along * c.y * r * (1.0 + min(speed * 0.006, 2.0));
    o.side = side;
    o.along = along;
    o.view = view;
    o.pos = f.life > 0 ? mul(ViewProj, float4(w, 1)) : float4(2, 2, 2, 1);   // (a gone drop lies outside the view)
    o.cur = mul(ViewProjUnjittered, float4(w, 1));
    // last frame: back along its path, seen from last frame's camera
    float3 wPrev = w - f.vel * ToCam.w + (ToCamPrev.xyz - ToCam.xyz);
    o.prev = mul(PrevViewProjUnjittered, float4(wPrev, 1));
    // (12-10 review) each drop its own spot (the same on every drop before)
    uint hv = vid / 6;
    hv ^= hv >> 16; hv *= 0x7feb352du; hv ^= hv >> 15; hv *= 0x846ca68bu; hv ^= hv >> 16;
    float ang = (hv & 0xFFFFu) / 65535.0 * 6.2831853;
    float rad = 0.25 + 0.3 * ((hv >> 16) & 0xFFu) / 255.0;
    o.own = float4(cos(ang) * rad, sin(ang) * rad, 0.6 + 0.8 * ((hv >> 24) & 0xFFu) / 255.0, 0);
    return o;
}

// Community Shaders' G-buffer, as Lighting.hlsl writes it in its deferred pass
struct PSOut
{
    float4 Diffuse : SV_Target0;            // direct light (diffuse)
    float4 MotionVectors : SV_Target1;
    float4 NormalGlossiness : SV_Target2;   // view-space normal (octahedral), glossiness, coverage
    float4 Albedo : SV_Target3;             // what the surroundings' diffuse light is multiplied with
    float4 Specular : SV_Target4;           // direct light (specular)
    float4 Reflectance : SV_Target5;        // what the surroundings' reflections are multiplied with
    float4 Masks : SV_Target6;              // skin (subsurface), not a beast race, ..
    float4 Masks2 : SV_Target7;             // 1 - vertex AO
};

float2 WetFallOctWrap(float2 v)
{
    return (1.0 - abs(v.yx)) * (v.xy >= 0.0 ? 1.0 : -1.0);
}

float2 WetFallEncodeNormal(float3 n)   // = GBuffer::EncodeNormal
{
    n = -n;
    n /= (abs(n.x) + abs(n.y) + abs(n.z));
    n.xy = n.z >= 0.0 ? n.xy : WetFallOctWrap(n.xy);
    return n.xy * 0.5 + 0.5;
}

PSOut PSFall(VSOut i)
{
    float d = dot(i.q, i.q);
    if (d > 1.0) discard;
    float h = sqrt(1.0 - d);   // 1 in the middle, 0 at the rim
    float3 V = -normalize(i.view);
    // the surface of a round drop (a streak is a stretched one: its normal leans less along the motion)
    float3 N = normalize(normalize(i.side) * i.q.x + normalize(i.along) * i.q.y * 0.6 + V * h);
    float NoV = saturate(dot(N, V));
    float F = 0.02 + 0.98 * pow(1.0 - NoV, 5.0);
    float3 L = WetDirL();
    float3 H = normalize(L + V);
    float NoH = saturate(dot(N, H));
    // the sun in the drop: a tiny, very bright point (the drop is a curved mirror), and a faint wider sheen
    float glint = pow(NoH, 900.0) * 40.0 + pow(NoH, 60.0) * 0.4;
    // a drop is clear: what lies behind it is seen through it, upside down. A clear middle, a darker rim (light is bent away
    // there); the surroundings' diffuse light stands in for what is seen through it
    float clear = lerp(0.35, 1.0, smoothstep(0.15, 0.7, h));

    PSOut o;
    o.Diffuse = float4(DirLightColor * saturate(dot(N, L)) * Look2.x * clear, 1);
    o.Specular = float4(DirLightColor * glint * Look.x, 1);
    o.Albedo = float4((Look.y * clear).xxx, 1);
    o.Reflectance = float4((F * Look.z).xxx, 1);
    float3 nV = normalize(mul((float3x3)View, N));
    o.NormalGlossiness = float4(WetFallEncodeNormal(nV), 0.97, 1);
    float2 cur = i.cur.xy / i.cur.w, prev = i.prev.xy / i.prev.w;
    o.MotionVectors = float4(float2(-0.5, 0.5) * (cur - prev), 0, 1);
    o.Masks = float4(0, 1, 0, 1);
    o.Masks2 = float4(0, 0, 0, 1);
    return o;
}

// ---------------------------------------------------------------- beads sitting on the skin (2026-12-07)
// The bigger drops of the water on the skin (WetFluid.hlsl's Drops: they live in the skin's UV space) drawn as real round beads:
// a piece of a sphere standing on the skin, so a bead has a side, an outline and its own shading against the light, as the user
// asked ("make the drops solid"). The smaller ones stay as the skin shader's relief. Drawn into the G-buffer right before the
// skin, with their own depth: where a bead stands, the skin's draw (depth EQUAL) leaves it.
struct WetBeadDrop
{
    float2 pos;    // texels
    float2 vel;
    float vol;     // texels^3 (0 = dead)
    float age;
    uint flags;    // 8: the white liquid (not drawn here)
    float pad;
};
StructuredBuffer<WetBeadDrop> BeadDrops : register(t0);
Texture2D<float4> BeadPos : register(t1);   // the skin's place per texel (relative to the water's origin), w > 0 inside the skin
Texture2D<float4> BeadNrm : register(t2);   // its normal
Texture2D<float4> BeadVel : register(t3);   // its velocity (game units / s)
Texture2D<float4> BeadDu : register(t7);    // (12-10 review, VSBead) dP/du; w: how much cloth covers the skin there
// (test 96 probe) the game's own shadow of the sun (Community Shaders' shadow mask t14, kept by the DLL); read by VSBead too since
// the 12-10 review (once a bead), so declared here
Texture2D<float4> GameShadowMask : register(t4);

struct BeadOut
{
    float4 pos : SV_Position;
    float3 at : TEXCOORD0;       // this corner of the quad, relative to the camera's space (ToCam)
    float3 centre : TEXCOORD1;   // the sphere's middle
    float3 base : TEXCOORD2;     // the middle of the bead's foot on the skin
    float3 n : TEXCOORD3;        // the skin's normal under it
    float4 vel : TEXCOORD4;      // xyz the skin's velocity there; w the sphere's radius
    nointerpolation float4 ax : TEXCOORD5;   // (test 92) xyz the bead's long way (on the skin; 0 = round), w how far it reaches in front
    nointerpolation float sB : TEXCOORD6;    // .. and behind (over the sphere)
    nointerpolation float4 rnd : TEXCOORD7;  // (test 99) xyz how its surface leans (on the skin), w its own phase (the wobble)
    nointerpolation float sunV : TEXCOORD8;  // (12-10 review) the game's shadow of the sun at its foot, once a bead (-1 = not read)
};

// (test 92, the user: "the drops are all about the same size and shape; think of real water and how liquid moves") a drop's
// outline on the skin. The same here (VSBead) and in WetFluid.hlsl (CSSplat), so a round bead stands on its own relief: keep the two equal.
// A drop at rest is not a circle: its edge holds where it first touched, so each is a little oval its own way, and a big one sags
// along the slope it creeps down. A running drop is a tear: a round head and a long tail. dir is the long way (UV, unit); sF / sB
// how far it reaches in front / behind over a round drop of the same water; rag the ragged edge (the relief only).
struct WetDropShape
{
    float2 dir;
    float sF, sB;
    float4 rag;   // x, z: how ragged (twice / three times round), y, w: where
};
uint WetShapeHash(uint x) { x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16; return x; }
WetDropShape WetShapeOf(uint id, float2 vel, float vol, float vary)
{
    WetDropShape o;
    uint h1 = WetShapeHash(id * 0x9E3779B9u + 0x5bd1e995u);
    uint h2 = WetShapeHash(h1 ^ 0x68e31da4u);
    float u1 = (h1 & 0xFFFFu) / 65535.0, u2 = (h1 >> 16) / 65535.0;
    float u3 = (h2 & 0xFFFFu) / 65535.0, u4 = (h2 >> 16) / 65535.0;
    float sp = length(vel);
    float r = pow(max(vol, 0.0), 1.0 / 3.0);
    float ang = u1 * 6.2831853;
    o.dir = sp > 0.3 ? vel / sp : float2(cos(ang), sin(ang));
    float sag = sp > 0.3 ? saturate((r - 1.6) / 3.0) : 0.0;     // a big one creeping down hangs long
    float run = saturate((sp - 1.0) / 10.0);                     // 0 held .. 1 running
    float asp = 1.0 + vary * (0.05 + 0.30 * u2 * u2 + 0.35 * sag);
    float tail = 1.0 + vary * min(sp * 0.08, 2.4) * (0.8 + 0.4 * u3);
    o.sF = lerp(asp, 1.0 + 0.1 * vary, run);
    o.sB = lerp(asp, tail, run);
    o.rag = saturate(vary) * float4(0.04 + 0.07 * u3, u4 * 6.2831853, 0.03 + 0.05 * u2, u1 * 13.0) * (1.0 - 0.6 * run);
    return o;
}

// (test 92) the eye's ray against a bead: a cap of a sphere, stretched along ax.xyz by ax.w in front of its middle and by sB behind
// (two halves of an ellipsoid that meet smoothly across the long way). ax.xyz = 0 is the round cap as before.
bool WetBeadHit(float3 ro, float3 rd, float3 c, float R, float3 base, float3 n, float4 ax, float sB, out float3 hit, out float3 N)
{
    float bestT = 1e30;
    hit = 0;
    N = n;
    float3 u = ax.xyz;
    [unroll] for (int k = 0; k < 2; ++k) {
        float ki = 1.0 / max(k == 0 ? ax.w : sB, 1e-3) - 1.0;   // in the sphere's own space the long way is shrunk by this
        float3 o = ro - c;
        o += ki * dot(o, u) * u;
        float3 d = rd + ki * dot(rd, u) * u;
        float a = dot(d, d), b = dot(o, d), cc = dot(o, o) - R * R;
        float disc = b * b - a * cc;
        if (disc < 0) continue;
        float t = (-b - sqrt(disc)) / a;
        float3 h = ro + rd * t;
        if ((k == 0) != (dot(h - base, u) >= 0)) continue;   // this half's own side only
        if (dot(h - base, n) < 0) continue;                  // under the skin: not the bead
        if (t < bestT) {
            bestT = t;
            hit = h;
            float3 x = o + d * t;
            N = normalize(x + ki * dot(x, u) * u);
        }
    }
    return bestT < 1e29;
}

BeadOut VSBead(uint vid : SV_VertexID)
{
    WetBeadDrop d = BeadDrops[vid / 6];
    static const float2 corner[6] = { float2(-1, -1), float2(1, -1), float2(-1, 1), float2(-1, 1), float2(1, -1), float2(1, 1) };
    float2 c = corner[vid % 6];
    BeadOut o = (BeadOut)0;
    // the foot's radius as the skin shader's relief has it (WetFluid.hlsl CSSplat: DropBase x 1.1), in game units
    float a = 1.485 * pow(max(d.vol, 0.0), 1.0 / 3.0) * Bead.x;
    int n = (int)Bead.y;
    int2 t = clamp(int2(d.pos), 0, n - 1);
    float4 P = BeadPos.Load(int3(t, 0));
    float3 nrm = BeadNrm.Load(int3(t, 0)).xyz;
    bool show = d.vol > 0 && (d.flags & 8u) == 0 && a >= Bead.z && P.w > 0.75 && dot(nrm, nrm) > 1e-6;
    // (12-10 review) not where cloth covers the skin: the bead stood a hair proud of a tight cloth and showed on it (test 94's marks
    // on the robe). Its relief in the skin shader stays (hidden by the cloth)
    show = show && BeadDu.Load(int3(t, 0)).w < 0.5;
    if (!show) {
        o.pos = float4(2, 2, 2, 1);   // (outside the view)
        return o;
    }
    [branch] if (Trial.x > 0) {
        // (test 105) between the texels: a sliding bead moved a whole texel at a time (0 to 2 a frame, a creeping one a jump
        // every third of a second), so it went in steps. The four texels round it, each by how near it is (only skin ones)
        float2 q = d.pos - 0.5;
        int2 b0 = int2(floor(q));
        float2 fr = q - float2(b0);
        float4 sp = 0;
        float3 sn = 0;
        float sw = 0;
        [unroll] for (int j = 0; j < 2; ++j)
        [unroll] for (int i = 0; i < 2; ++i) {
            int2 tq = clamp(b0 + int2(i, j), 0, n - 1);
            float4 Pq = BeadPos.Load(int3(tq, 0));
            float wq = (i ? fr.x : 1 - fr.x) * (j ? fr.y : 1 - fr.y);
            if (Pq.w > 0.75 && wq > 0) {
                sp.xyz += Pq.xyz * wq;
                sn += BeadNrm.Load(int3(tq, 0)).xyz * wq;
                sw += wq;
            }
        }
        if (sw > 1e-4 && dot(sn, sn) > 1e-8) {
            float k = saturate(Trial.x);
            P.xyz = lerp(P.xyz, sp.xyz / sw, k);
            nrm = lerp(normalize(nrm), normalize(sn), k);
        }
    }
    nrm = normalize(nrm);
    // (test 92) its own outline (WetShapeOf, as its relief): the long way on the skin, taken from the skin's place a few texels along it
    float3 ax = 0;
    float sF = 1, sB = 1;
    if (Shape.x > 0) {
        WetDropShape sh = WetShapeOf(vid / 6, d.vel, d.vol, Shape.x);
        int2 t2 = clamp(int2(d.pos + sh.dir * 3.0), 0, n - 1);
        float4 P2 = BeadPos.Load(int3(t2, 0));
        float sgn = 1;
        if (P2.w <= 0.75) {   // (the edge of a UV island that way: look the other way)
            t2 = clamp(int2(d.pos - sh.dir * 3.0), 0, n - 1);
            P2 = BeadPos.Load(int3(t2, 0));
            sgn = -1;
        }
        float3 along = (P2.xyz - P.xyz) * sgn;
        along -= nrm * dot(along, nrm);
        if (P2.w > 0.75 && dot(along, along) > 1e-8) {
            ax = normalize(along);
            sF = sh.sF;
            sB = sh.sB;
            a *= rsqrt(0.5 * (sF + sB));   // across: narrower as it gets longer (the same water)
        }
    }
    // a cap of height h on a foot of radius a: a piece of a sphere of radius R
    float h = a * Bead.w;
    // (test 99) each bead its own: a real drop is not a perfect cap, so the point of a light sits somewhere else on each. Its height
    // (how much it holds up: flatter puts the point further from the middle), a lean of its surface (a sag down the skin under its
    // own weight, and some of its own way), and a phase for the wobble (PSBeadFwd)
    [branch] if (Glint.z > 0) {
        uint hv = WetShapeHash((vid / 6) * 0x2C1B3C6Du + 0x297A2D39u);
        uint hw = WetShapeHash(hv ^ 0x6A09E667u);
        float v1 = (hv & 0xFFFFu) / 65535.0, v2 = (hv >> 16) / 65535.0;
        float v3 = (hw & 0xFFFFu) / 65535.0, v4 = (hw >> 16) / 65535.0;
        const float gv = Glint.z;
        h *= clamp(1.0 + gv * 0.45 * (v1 * 2.0 - 1.0), 0.45, 1.6);
        float3 tg = normalize(cross(nrm, abs(nrm.z) < 0.95 ? float3(0, 0, 1) : float3(1, 0, 0)));
        float3 bt = cross(nrm, tg);
        float ang = v2 * 6.2831853;
        float3 own = (tg * cos(ang) + bt * sin(ang)) * (0.10 + 0.22 * v3);
        float3 dn = float3(0, 0, -1) - nrm * dot(float3(0, 0, -1), nrm);   // down the skin (0 where the skin faces up or down)
        float3 sag = -dn * (0.12 + 0.20 * v4) * saturate(a / max(Bead.x * 3.0, 1e-4));   // a bigger one sags more
        o.rnd = float4((own + sag) * gv, v1 * 6.2831853);
    }
    float R = (a * a + h * h) / (2 * h);
    float3 base = P.xyz + ToCam.xyz;
    float3 centre = base + nrm * (h - R);
    // a quad turned to the camera round the cap's middle, big enough for its outline
    float3 mid = base + nrm * (h * 0.5);
    float3 view = normalize(mid - Eye.xyz);
    float3 side = cross(view, abs(view.z) < 0.95 ? float3(0, 0, 1) : float3(1, 0, 0));
    side = normalize(side);
    float3 up = cross(side, view);
    float aL = a * max(sF, sB);
    float B = sqrt(aL * aL + h * h * 0.25) * 1.15;
    o.ax = float4(ax, sF);
    o.sB = sB;
    float3 w = mid + (side * c.x + up * c.y) * B;
    o.at = w;
    o.centre = centre;
    o.base = base;
    o.n = nrm;
    o.vel = float4(BeadVel.Load(int3(t, 0)).xyz, R);
    o.pos = mul(ViewProj, float4(w, 1));
    // (12-10 review) in the sun or not: read once a bead, at its foot (and four points round it), so a whole bead is lit or not. Read
    // per pixel, a bead on the shadow's soft, noisy edge had its point come and go within it from pixel to pixel and frame to frame
    o.sunV = -1.0;
    [branch] if (Shape.z >= 0.5 && (((uint)(Shape.w + 0.5)) & 1u)) {
        float4 cb = mul(ViewProj, float4(base + nrm * (h * 0.5), 1));
        if (cb.w > 1e-4) {
            uint mw, mh;
            GameShadowMask.GetDimensions(mw, mh);
            float2 uv = float2(cb.x / cb.w * 0.5 + 0.5, 0.5 - cb.y / cb.w * 0.5);
            if (Trial.y > 0.5) uv.x = (saturate(uv.x) + (Trial.y - 1.0)) * 0.5;   // (VR port) both eyes side by side
            int2 mp = int2(uv * float2(mw, mh));
            int2 lim = int2(mw, mh) - 1;
            float acc = GameShadowMask.Load(int3(clamp(mp, 0, lim), 0)).x * 2.0;
            acc += GameShadowMask.Load(int3(clamp(mp + int2(3, 0), 0, lim), 0)).x;
            acc += GameShadowMask.Load(int3(clamp(mp - int2(3, 0), 0, lim), 0)).x;
            acc += GameShadowMask.Load(int3(clamp(mp + int2(0, 3), 0, lim), 0)).x;
            acc += GameShadowMask.Load(int3(clamp(mp - int2(0, 3), 0, lim), 0)).x;
            o.sunV = saturate(acc / 6.0);
        }
    }
    return o;
}

struct PSOutBead
{
    float4 Diffuse : SV_Target0;
    float4 MotionVectors : SV_Target1;
    float4 NormalGlossiness : SV_Target2;
    float4 Albedo : SV_Target3;
    float4 Specular : SV_Target4;
    float4 Reflectance : SV_Target5;
    float4 Masks : SV_Target6;
    float4 Masks2 : SV_Target7;
    float Depth : SV_Depth;
};

PSOutBead PSBead(BeadOut i)
{
    // the ray from the eye through this pixel, against the sphere; only the part above the skin is the bead
    float3 ro = Eye.xyz;
    float3 rd = normalize(i.at - ro);
    float R = i.vel.w;
    float3 hit, N;
    if (!WetBeadHit(ro, rd, i.centre, R, i.base, i.n, i.ax, i.sB, hit, N)) discard;   // (test 92: its own shape)
    float above = dot(hit - i.base, i.n);
    float3 V = -rd;
    float NoV = saturate(dot(N, V));
    float F = 0.02 + 0.98 * pow(1.0 - NoV, 5.0);
    float3 L = WetDirL();
    float3 H = normalize(L + V);
    float NoH = saturate(dot(N, H));
    float lit = saturate(dot(i.n, L) * 4.0);   // (the skin under it faces the light: the sun shows in the bead only then)
    float glint = pow(NoH, 600.0) * 5.0 * lit;   // (2026-12-09: as PSBeadFwd, a small point a few times the sun, no wide glow)
    // the skin is seen through the bead: its colour, a little darker towards the rim where the light is bent away
    float rim = lerp(0.55, 1.0, smoothstep(0.0, 0.6, dot(N, i.n)));
    float3 skin = BeadSkin.a > 0.5 ? BeadSkin.rgb : float3(0.42, 0.29, 0.23);

    PSOutBead o;
    o.Diffuse = float4(DirLightColor * saturate(dot(i.n, L)) * skin * rim * 0.35, 1);
    o.Specular = float4(DirLightColor * glint * Look.x, 1);
    o.Albedo = float4(skin * rim, 1);
    o.Reflectance = float4((F * Look.z).xxx, 1);
    float3 nV = normalize(mul((float3x3)View, N));
    o.NormalGlossiness = float4(WetFallEncodeNormal(nV), 0.97, 1);
    float4 cur = mul(ViewProjUnjittered, float4(hit, 1));
    float3 hitPrev = hit - i.vel.xyz * ToCam.w + (ToCamPrev.xyz - ToCam.xyz);
    float4 prev = mul(PrevViewProjUnjittered, float4(hitPrev, 1));
    o.MotionVectors = float4(float2(-0.5, 0.5) * (cur.xy / cur.w - prev.xy / prev.w), 0, 1);
    o.Masks = float4(0, 1, 0, 1);
    o.Masks2 = float4(0, 0, 0, 1);
    float4 clip = mul(ViewProj, float4(hit, 1));
    o.Depth = clip.z / clip.w;
    return o;
}

// ---------------------------------------------------------------- strands of slick (shared/core/Strands.cpp; WetSim: Character.hlsl)
// 6 vertices each: kind 0 a piece of strand (a ribbon from a to b turned to the camera, round across, its radius from ra to rb),
// kind 1 a drop at b (a tear: its tail toward a), kind 2 a bead stuck on a surface at b (flattened along b -> a, the normal).
// Positions are relative to the strands' own origin (ToCam carries it).
struct StrandP
{
    float3 a;
    float ra;
    float3 b;
    float rb;
    float3 vb;   // b's velocity
    float kind;
};
StructuredBuffer<StrandP> StrandIn : register(t0);

struct StrandOut
{
    float4 pos : SV_Position;
    float2 q : TEXCOORD0;
    float3 side : TEXCOORD1;
    float3 along : TEXCOORD2;
    float3 view : TEXCOORD3;
    float4 cur : TEXCOORD4;
    float4 prev : TEXCOORD5;
    nointerpolation float kind : TEXCOORD6;
};

StrandOut VSStrand(uint vid : SV_VertexID)
{
    StrandP s = StrandIn[vid / 6];
    static const float2 corner[6] = { float2(-1, -1), float2(1, -1), float2(-1, 1), float2(-1, 1), float2(1, -1), float2(1, 1) };
    float2 c = corner[vid % 6];
    StrandOut o = (StrandOut)0;
    o.q = c;
    o.kind = s.kind;
    float3 A = s.a + ToCam.xyz, B = s.b + ToCam.xyz;   // relative to the camera
    float3 ab = B - A;
    float len = length(ab);
    float3 along = len > 1e-4 ? ab / len : float3(0, 0, -1);
    float3 view = normalize(s.kind > 0.5 ? B : (A + B) * 0.5);
    float3 side = cross(along, view);
    side = dot(side, side) > 1e-8 ? normalize(side) : float3(1, 0, 0);
    float3 w;
    bool none;
    float moveShare = 1;   // how much of b's motion this vertex has (a strand's upper end moves with the body)
    if (s.kind > 1.5) {
        float3 nrm = -along;
        float3 t1 = cross(nrm, view);
        t1 = dot(t1, t1) > 1e-8 ? normalize(t1) : side;
        float3 t2 = normalize(cross(view, t1));
        w = B + t1 * c.x * s.rb * 1.3 + t2 * c.y * s.rb * lerp(1.3, 0.45, abs(dot(t2, nrm)));
        side = t1;
        along = t2;
        none = s.rb <= 0.005;
    } else if (s.kind > 0.5) {
        w = B + side * c.x * s.rb + along * c.y * s.rb * max(s.ra, 1.0);   // (round; a hanging one a little long, a falling one longer)
        none = s.rb <= 0.005;
    } else {
        float t = c.y * 0.5 + 0.5;
        w = lerp(A, B, t) + side * c.x * lerp(s.ra, s.rb, t);
        moveShare = t;
        none = (s.ra <= 0 && s.rb <= 0) || len < 1e-4;
    }
    o.side = side;
    o.along = along;
    o.view = view;
    o.pos = none ? float4(2, 2, 2, 1) : mul(ViewProj, float4(w, 1));
    o.cur = mul(ViewProjUnjittered, float4(w, 1));
    float3 wPrev = w - s.vb * ToCam.w * moveShare + (ToCamPrev.xyz - ToCam.xyz);
    o.prev = mul(PrevViewProjUnjittered, float4(wPrev, 1));
    return o;
}

PSOut PSStrand(StrandOut i)
{
    float3 V = -normalize(i.view);
    float3 N;
    float h;
    if (i.kind > 0.5) {
        float d = dot(i.q, i.q);
        if (d > 1.0) discard;
        h = sqrt(1.0 - d);
        N = normalize(normalize(i.side) * i.q.x + normalize(i.along) * i.q.y * 0.7 + V * h);
    } else {
        h = sqrt(saturate(1.0 - i.q.x * i.q.x));
        N = normalize(normalize(i.side) * i.q.x + V * h);
    }
    float NoV = saturate(dot(N, V));
    float F = 0.03 + 0.97 * pow(1.0 - NoV, 5.0);
    float3 L = WetDirL();
    float NoH = saturate(dot(N, normalize(L + V)));
    float glint = pow(NoH, 400.0) * 20.0 + pow(NoH, 40.0) * 0.3;
    // clear with a faint milky cast: what is behind shows through a pale middle, the rim is darker, the far side gathers light
    float clear = lerp(0.4, 1.0, smoothstep(0.15, 0.7, h));
    float caustic = pow(saturate(dot(N, -L) * 0.5 + 0.5), 6.0) * 0.4 * h;
    PSOut o;
    o.Diffuse = float4(DirLightColor * (saturate(dot(N, L)) * 0.08 * clear + caustic * 0.1), 1);
    o.Specular = float4(DirLightColor * glint * Look.x, 1);
    o.Albedo = float4(float3(0.42, 0.41, 0.39) * clear, 1);
    o.Reflectance = float4((F * Look.z).xxx, 1);
    float3 nV = normalize(mul((float3x3)View, N));
    o.NormalGlossiness = float4(WetFallEncodeNormal(nV), 0.95, 1);
    float2 cur = i.cur.xy / i.cur.w, prev = i.prev.xy / i.prev.w;
    o.MotionVectors = float4(float2(-0.5, 0.5) * (cur - prev), 0, 1);
    o.Masks = float4(0, 1, 0, 1);
    o.Masks2 = float4(0, 0, 0, 1);
    return o;
}

// The strands over the lit scene (the blended pass right after the G-buffer is lit, as the steam): water you see through.
// Test 39: only letting the scene through (and mirroring the room's ambient) left them all but invisible indoors, a faint dark
// rim and one speck of glint. Water shows itself by bending what is behind: a copy of the lit scene (t1) is read through the
// thread, flipped across it as a cylinder of water does (a drop: upside down and squeezed), darker toward the rim where the
// light is bent away, and what is in front of the camera mirrored at grazing angles with a bright line along the side.
// Premultiplied: rgb is the colour times the coverage, alpha the coverage (a soft one-pixel edge).
Texture2D<float4> WetScene : register(t1);

float3 WetSceneAt(float2 p)
{
    uint w, hh;
    WetScene.GetDimensions(w, hh);
    int2 q = clamp(int2(p), int2(0, 0), int2(w, hh) - 1);
    if (Trial.y > 0.5) q.x = clamp(q.x, int(Trial.z), int(Trial.w) - 1);   // (VR port) never the other eye's picture
    return WetScene.Load(int3(q, 0)).rgb;
}

float4 PSStrandFwd(StrandOut i) : SV_Target0
{
    if (Look2.y > 0.5) {
        return float4(1, 0, 1, 1);   // test: a plain colour where the strands land
    }
    // pixels per unit of q (q runs -1..1 across the quad): from its screen gradient, taken before any pixel is discarded
    float2 gx = float2(ddx(i.q.x), ddy(i.q.x));
    float2 gy = float2(ddx(i.q.y), ddy(i.q.y));
    float lx = max(length(gx), 1e-4), ly = max(length(gy), 1e-4);
    float2 stepX = gx / (lx * lx);   // the screen offset (pixels) of one unit of q.x
    float2 stepY = gy / (ly * ly);
    float3 V = -normalize(i.view);
    float3 N;
    float h;
    float2 bend;
    float edgePx;
    float2 spot;
    if (i.kind > 0.5) {
        float d = dot(i.q, i.q);
        if (d > 1.0) discard;
        h = sqrt(1.0 - d);
        N = normalize(normalize(i.side) * i.q.x + normalize(i.along) * i.q.y * 0.7 + V * h);
        bend = -(i.q.x * stepX + i.q.y * stepY) * 1.4;   // a bead: the world behind upside down
        edgePx = (1.0 - sqrt(d)) / max(lx, ly);
        spot = i.q - float2(-0.35, 0.4);
    } else {
        h = sqrt(saturate(1.0 - i.q.x * i.q.x));
        N = normalize(normalize(i.side) * i.q.x + V * h);
        bend = -i.q.x * stepX * 1.6;   // a thread: the world behind flipped across it
        edgePx = (1.0 - abs(i.q.x)) / lx;
        spot = float2(i.q.x + 0.45, 0);
    }
    float cover = saturate(edgePx + 0.5);
    float NoV = saturate(dot(N, V));
    float F = 0.02 + 0.98 * pow(1.0 - NoV, 5.0);
    float rim = 1.0 - h;   // 0 in the middle, 1 at the edge
    float3 behind = WetSceneAt(i.pos.xy + bend * Look2.z);
    float3 through = behind * (1.0 - F) * lerp(0.97, 0.30, rim * rim);   // darker toward the rim: the light bent away
    // the mirror: what is in front of the camera (the scene, read toward the reflection), and the room's ambient below it
    float3 R = reflect(-V, N);
    float3 Rv = mul((float3x3)View, R);
    uint sw, sh;
    WetScene.GetDimensions(sw, sh);
    float3 seen = WetSceneAt(i.pos.xy + float2(Rv.x, -Rv.y) * (sh * 0.2));
    float3 room = max(0, mul(DirectionalAmbient, float4(R, 1.0)));
    float3 env = max(seen, room);
    float lum = dot(env, float3(0.3, 0.59, 0.11));
    float bright = pow(saturate(1.0 - length(spot) * 3.5), 2.0);   // the bright line (a bead: a spot) of the brightest of what is mirrored
    float3 L = WetDirL();
    float NoH = saturate(dot(N, normalize(L + V)));
    float3 sun = DirLightColor * (pow(NoH, 400.0) * 20.0 + pow(NoH, 40.0) * 0.3) * Look.x;
    float3 shine = env * (F * Look.z * 2.0 + bright * (0.6 + 1.5 * saturate(lum))) * Look2.w + sun;
    float3 amb = max(0, mul(DirectionalAmbient, float4(N, 1.0)));
    float3 rgb = through + shine + amb * 0.03 * Look.y;
    return float4(rgb * cover, cover);
}

// ---------------------------------------------------------------- the white liquid as smooth bodies (C2 / C3; WetSim: Character.hlsl
// VSChain / PSChain). Strands::FillChains and Spurts::FillChains give each run of it (a hanging strand and its drop, a falling drop, a
// rope of a spurt in the air, what lies on the floor or a leg) as nodes: round cones between them, joined smoothly, ray-marched here
// into the G-buffer (it writes its own depth). Positions are relative to the strands' origin (ToCam carries it). 240 bytes each.
struct ChainP
{
    float4 node[12];   // xyz, w radius
    float3 vel;        // units / s
    float count;
    float3 center;     // a sphere round all of it
    float bound;
    float white;       // 1 a hanging / falling drip, 2 a spurt's rope
    float3 pad;        // x: how much of the sun reaches it (the plugin: open sky, and her own body in the way)
};
StructuredBuffer<ChainP> ChainIn : register(t0);

struct ChainOut
{
    float4 pos : SV_Position;
    float3 p : TEXCOORD0;                 // relative to the camera
    nointerpolation uint id : TEXCOORD1;
};

ChainOut VSChain(uint vid : SV_VertexID)
{
    ChainP s = ChainIn[vid / 6];
    static const float2 corner[6] = { float2(-1, -1), float2(1, -1), float2(-1, 1), float2(-1, 1), float2(1, -1), float2(1, 1) };
    float2 c = corner[vid % 6];
    float3 C = s.center + ToCam.xyz;
    float3 view = normalize(C - Eye.xyz);
    float3 up0 = abs(view.z) < 0.95 ? float3(0, 0, 1) : float3(1, 0, 0);
    float3 side = normalize(cross(up0, view));
    float3 up = cross(view, side);
    float d = max(length(C - Eye.xyz), s.bound * 1.05);
    float grow = d / sqrt(max(d * d - s.bound * s.bound, 1e-4));
    float3 w = C - view * s.bound + (side * c.x + up * c.y) * s.bound * grow * 1.05;
    ChainOut o;
    o.p = w;
    o.pos = s.count >= 2 ? mul(ViewProj, float4(w, 1)) : float4(2, 2, 2, 1);
    o.id = vid / 6;
    return o;
}

float WetChainRoundCone(float3 p, float3 a, float3 b, float r1, float r2)
{
    // (Inigo Quilez's exact round cone: two spheres joined by the cone tangent to both)
    float3 ba = b - a;
    float l2 = dot(ba, ba);
    if (l2 < 1e-8) return length(p - a) - max(r1, r2);
    float rr = r1 - r2;
    float a2 = l2 - rr * rr;
    float il2 = 1.0 / l2;
    float3 pa = p - a;
    float y = dot(pa, ba);
    float z = y - l2;
    float3 xv = pa * l2 - ba * y;
    float x2 = dot(xv, xv);
    float y2 = y * y * l2;
    float z2 = z * z * l2;
    float k = sign(rr) * rr * rr * x2;
    if (a2 <= 0) return (r1 > r2 ? length(pa) - r1 : length(p - b) - r2);
    if (sign(z) * a2 * z2 > k) return sqrt(x2 + z2) * il2 - r2;
    if (sign(y) * a2 * y2 < k) return sqrt(x2 + y2) * il2 - r1;
    return (sqrt(x2 * a2 * il2) + y * rr) * il2 - r1;
}

float WetChainSdf(ChainP s, float3 p, float minR)   // p relative to the camera; minR: no node thinner than that
{
    int n = (int)s.count;
    float d = 1e9;
    [loop] for (int i = 0; i + 1 < n; ++i) {
        float4 a = s.node[i], b = s.node[i + 1];
        a.w = max(a.w, minR);
        b.w = max(b.w, minR);
        float di = WetChainRoundCone(p, a.xyz + ToCam.xyz, b.xyz + ToCam.xyz, a.w, b.w);
        float k = max(0.25 * min(a.w, b.w), 0.004);
        float h = max(k - abs(d - di), 0.0) / k;
        d = min(d, di) - h * h * k * 0.25;
    }
    return d;
}

struct ChainHit
{
    float3 p;      // relative to the camera
    float3 N;
    float3 rd;     // the ray, from the eye
    float rmin;    // its thinnest node
};

// the ray through this pixel of the square (pq: the square's point, relative to the camera) onto the smooth body
bool WetChainMarch(ChainP s, float3 pq, float minR, out ChainHit h)
{
    h = (ChainHit)0;
    float3 ro = Eye.xyz;          // (the camera's own place)
    float3 rd = normalize(pq - ro);
    float3 C = s.center + ToCam.xyz;
    float3 oc = ro - C;
    float b = dot(oc, rd);
    float cc = dot(oc, oc) - s.bound * s.bound;
    float disc = b * b - cc;
    if (disc <= 0) return false;
    float sq = sqrt(disc);
    float t = max(-b - sq, 0.0), t1 = -b + sq;
    float rmin = 1e9;
    [loop] for (int k = 0; k < (int)s.count; ++k) rmin = min(rmin, max(s.node[k].w, minR));
    float eps = max(rmin * 0.02, 0.0005);
    bool hit = false;
    float best = 1e9, bestT = t;
    [loop] for (int st = 0; st < 110; ++st) {
        float d = WetChainSdf(s, ro + rd * t, minR);
        if (d < best) { best = d; bestT = t; }
        if (d < eps) { hit = true; break; }
        t += d * 0.7;
        if (t > t1) break;
    }
    if (!hit && best < eps * 6) { hit = true; t = bestT; }
    if (!hit) return false;
    float3 p = ro + rd * t;
    float e = max(rmin * 0.08, 0.0008);
    float2 kk = float2(1, -1);
    h.N = normalize(kk.xyy * WetChainSdf(s, p + kk.xyy * e, minR) + kk.yyx * WetChainSdf(s, p + kk.yyx * e, minR) +
                    kk.yxy * WetChainSdf(s, p + kk.yxy * e, minR) + kk.xxx * WetChainSdf(s, p + kk.xxx * e, minR));
    h.p = p;
    h.rd = rd;
    h.rmin = rmin;
    return true;
}

struct PSOutChain
{
    float4 Diffuse : SV_Target0;
    float4 MotionVectors : SV_Target1;
    float4 NormalGlossiness : SV_Target2;
    float4 Albedo : SV_Target3;
    float4 Specular : SV_Target4;
    float4 Reflectance : SV_Target5;
    float4 Masks : SV_Target6;
    float4 Masks2 : SV_Target7;
    float Depth : SV_Depth;
};

PSOutChain PSChain(ChainOut i)
{
    ChainP s = ChainIn[i.id];
    [branch] if (Look2.y > 0.5) {
        // (a check: the square it is ray-marched in, plain magenta)
        PSOutChain d;
        d.Diffuse = float4(1, 0, 1, 1);
        d.Specular = float4(0, 0, 0, 1);
        d.Albedo = float4(1, 0, 1, 1);
        d.Reflectance = float4(0, 0, 0, 1);
        d.NormalGlossiness = float4(0.5, 0.5, 0.2, 1);
        d.MotionVectors = float4(0, 0, 0, 1);
        d.Masks = float4(0, 1, 0, 1);
        d.Masks2 = float4(0, 0, 0, 1);
        float4 cq = mul(ViewProj, float4(i.p, 1));
        d.Depth = cq.z / cq.w;
        return d;
    }
    if (s.white < -1.5) discard;   // (a wet patch on the floor: only in the blended pass, it darkens what is under it)
    ChainHit hh;
    if (!WetChainMarch(s, i.p, 0.0, hh)) discard;
    float3 p = hh.p;
    float3 N = hh.N;
    float3 V = -hh.rd;
    float NoV = saturate(dot(N, V));
    float F = 0.03 + 0.97 * pow(1.0 - NoV, 5.0);
    float3 L = WetDirL();
    float NoH = saturate(dot(N, normalize(L + V)));
    float sun = saturate(s.pad.x);
    float glint = (pow(NoH, 300.0) * 6.0 + pow(NoH, 40.0) * 0.25) * sun;
    // the same cloudy off-white as on the skin (WetShading WetMilkSkin); light wraps round a thin rope; a drip's thin edge darker
    float thick = smoothstep(0.05, 0.8, NoV);
    float3 base = float3(0.60, 0.59, 0.555);
    if (s.white < 1.5) base = lerp(float3(0.50, 0.50, 0.48), float3(0.66, 0.64, 0.58), thick);
    if (s.white < -0.5) base = float3(0.04, 0.04, 0.045);   // (clear water, in the G-buffer only when the blended pass is not there: a dark glassy body, its gloss does the rest)
    float wrap = saturate((dot(N, L) + 0.35) / 1.35);
    float back = s.white < 1.5 && s.white > -0.5 ? pow(saturate(dot(-V, L)), 3.0) * (1.0 - thick * 0.6) * 0.25 : 0.0;
    PSOutChain o;
    o.Diffuse = float4(DirLightColor * base * (wrap * 0.85 + back) * sun * Look2.x, 1);
    o.Specular = float4(DirLightColor * glint * 1.3 * Look.x, 1);
    o.Albedo = float4(base * Look.y, 1);
    o.Reflectance = float4((F * 0.7 * Look.z).xxx, 1);
    float3 nV = normalize(mul((float3x3)View, N));
    o.NormalGlossiness = float4(WetFallEncodeNormal(nV), 0.9, 1);
    float4 clip = mul(ViewProj, float4(p, 1));
    o.Depth = clip.z / clip.w;
    float4 cur = mul(ViewProjUnjittered, float4(p, 1));
    float4 prev = mul(PrevViewProjUnjittered, float4(p - s.vel * ToCam.w + (ToCamPrev.xyz - ToCam.xyz), 1));
    o.MotionVectors = float4(float2(-0.5, 0.5) * (cur.xy / cur.w - prev.xy / prev.w), 0, 1);
    o.Masks = float4(0, 1, 0, 1);
    o.Masks2 = float4(0, 0, 0, 1);
    return o;
}

// The white liquid over the lit scene (test 45: in the G-buffer a white body came out as a thin dark line, as the strands of slick
// did in test 38; the plugin now draws it here, in the blended pass right after the G-buffer is lit, and into the G-buffer only
// when that pass is not there). Lit here: the game's directional light and ambient (a copy of her skin draw's b2), and the lit
// scene round it, which carries the torches and candles that copy does not (what lies round a rope is lit by them too). Opaque;
// its own depth, tested against the scene's (not written).
struct PSOutChainFwd
{
    float4 Color : SV_Target0;   // premultiplied (alpha 1: opaque)
    float4 Mask : SV_Target1;    // the G-buffer's masks (x: the skin's scattering), times 1 - alpha: none under the white liquid
    float Depth : SV_Depth;
};

PSOutChainFwd PSChainFwd(ChainOut i)
{
    ChainP s = ChainIn[i.id];
    PSOutChainFwd o;
    // how big a pixel is where it is: no part of it thinner than about one pixel across (test 46: the thin tail of a rope in the air,
    // a pixel or less wide, was all rim, mirror and edge, and came out a violet line). A part thinner than that is drawn that wide,
    // but faint by as much (its coverage), as a thread that thin is seen.
    uint sw, sh;
    WetScene.GetDimensions(sw, sh);
    float3 Cc = s.center + ToCam.xyz;
    float3 vc = normalize(Cc - Eye.xyz);
    float3 sdc = normalize(cross(abs(vc.z) < 0.95 ? float3(0, 0, 1) : float3(1, 0, 0), vc));
    float3 upc = cross(vc, sdc);
    float4 q0 = mul(ViewProj, float4(Cc, 1));
    float4 q1 = mul(ViewProj, float4(Cc + upc, 1));
    float pxPerUnit = length((q1.xy / q1.w - q0.xy / q0.w) * float2(0.5, 0.5) * float2(sw, sh));
    float minR = min(0.65 / max(pxPerUnit, 1e-4), s.bound * 0.05);
    ChainHit hh;
    if (!WetChainMarch(s, i.p, minR, hh)) discard;
    float3 p = hh.p;
    float3 N = hh.N;
    float3 V = -hh.rd;
    // how much of this pixel the true body covers: how far its own surface lies inside the widened one
    float cover = saturate(1.0 - WetChainSdf(s, p, 0.0) / max(minR, 1e-5));
    float rPx = hh.rmin * pxPerUnit;   // its thinnest part, in pixels across (half)
    float wide = saturate((rPx - 0.65) / 2.5);   // 0: a thread about a pixel wide, 1: a rope a few pixels wide
    float NoV = saturate(dot(N, V));
    [branch] if (s.white < -1.5) {
        // a squirt's water on the floor (white -2 fresh .. -3 dry): the floor under it darker (wet ground) and a faint mirror of
        // what is above it, soft at its rim (where the sunk sphere's cap meets the floor), lighter as it dries
        const float3 Yp = float3(0.2126, 0.7152, 0.0722);
        float dry = saturate(-2.0 - s.white);
        float rimP = saturate((N.z - 0.9) / 0.06);
        float wetP = (1.0 - smoothstep(0.35, 1.0, dry)) * rimP * cover * (Look2.w > 0.0 ? saturate(Look2.w) : 1.0);
        float Fp = 0.02 + 0.98 * pow(1.0 - NoV, 5.0);
        float3 Rp = reflect(-V, N);
        float3 Rpv = mul((float3x3)View, Rp);
        uint pw, ph;
        WetScene.GetDimensions(pw, ph);
        float3 under = WetSceneAt(i.pos.xy);
        float3 seenP = WetSceneAt(i.pos.xy + float2(Rpv.x, -Rpv.y) * (ph * 0.2));
        float3 rgbP = under * 0.55 + seenP * Fp * 0.6 * Look.z;   // (wet ground: about half as bright)
        o.Color = float4(rgbP * wetP, wetP);
        o.Mask = float4(0, 0, 0, 0);
        float4 clipP = mul(ViewProj, float4(p, 1));
        o.Depth = clipP.z / clipP.w;
        return o;
    }
    [branch] if (s.white < -0.5) {
        // clear water (a squirt, PLAN_NEXT_STAGES.md D; WetSim Character.hlsl WaterColor): what is behind it, bent a little through
        // it (the scene a few pixels off along its normal), darker toward its edge where the light bends away, the scene round it
        // mirrored at grazing angles, and the sun a small sharp point. No colour of its own
        uint tw, th;
        WetScene.GetDimensions(tw, th);
        const float3 Yw = float3(0.2126, 0.7152, 0.0722);
        float3 Nv = mul((float3x3)View, N);
        float bend = clamp(rPx * 1.6, 1.0, 24.0);
        float3 behind = WetSceneAt(i.pos.xy + float2(Nv.x, -Nv.y) * bend);
        float edgeW = 1.0 - smoothstep(0.1, 0.6, NoV);
        float Fw = 0.02 + 0.98 * pow(1.0 - NoV, 5.0);
        float3 Rw = reflect(-V, N);
        float3 Rwv = mul((float3x3)View, Rw);
        float3 seenW = WetSceneAt(i.pos.xy + float2(Rwv.x, -Rwv.y) * (th * 0.2));
        float3 Lw = WetDirL();
        float NoHw = saturate(dot(N, normalize(Lw + V)));
        float glintW = pow(NoHw, 400.0) * 5.0 * saturate(s.pad.x) * dot(DirLightColor, Yw) * Look.x;
        float3 rgbW = behind * (1.0 - 0.45 * edgeW) + seenW * Fw * 0.8 * Look.z + glintW.xxx;
        // (how much it shows: a thread a pixel wide only faintly; Look2.w: the squirt's strength from the settings, 0 = as 1)
        float showW = cover * lerp(0.55, 1.0, wide) * (Look2.w > 0.0 ? saturate(Look2.w) : 1.0);
        o.Color = float4(rgbW * showW, showW);
        o.Mask = float4(0, 0, 0, saturate(showW * 2.0));
        float4 clipW = mul(ViewProj, float4(p, 1));
        o.Depth = clipW.z / clipW.w;
        return o;
    }
    // (milk: a cloudy body, not a mirror; and on a thread a pixel wide every pixel is its rim, so its mirror is mostly put out)
    float F = min(0.03 + 0.97 * pow(1.0 - NoV, 5.0), 0.45) * lerp(0.2, 1.0, wide);
    float3 L = WetDirL();
    float NoH = saturate(dot(N, normalize(L + V)));
    float sun = saturate(s.pad.x);
    // the same cloudy off-white as on the skin (WetShading WetMilkSkin); light wraps round a thin rope; a drip's thin edge darker
    float thick = smoothstep(0.05, 0.8, NoV);
    float3 base = float3(0.60, 0.59, 0.555);
    if (s.white < 1.5) base = lerp(float3(0.50, 0.50, 0.48), float3(0.66, 0.64, 0.58), thick);
    float wrap = saturate((dot(N, L) + 0.35) / 1.35);
    float back = s.white < 1.5 ? pow(saturate(dot(-V, L)), 3.0) * (1.0 - thick * 0.6) * 0.25 : 0.0;
    const float3 Y = float3(0.2126, 0.7152, 0.0722);
    // (test 47, plain white in its place came out white: nothing after this pass tints it, its own light did. The copied light (b2)
    // is not this place's light in colour, a strong blue here indoors: from it only how bright, the colour from the scene round it)
    const float sunY = dot(DirLightColor, Y);
    float3 direct = (sunY * (wrap * 0.85 + back) * sun * Look2.x).xxx;
    float3 ambRaw = max(0, mul(DirectionalAmbient, float4(N, 1.0))) * Look.y;
    // (test 47: the thin tail still came out a dark blue-violet, and its colour was the shader's own, not a blend or a smear: the
    // copied ambient, read along a thin rope's sideways normals, is strongly tinted. It gives only how bright, no colour of its own)
    float3 amb = dot(ambRaw, Y).xxx;
    // the scene round it: a ring a few of its radii out (past its own edge), on the screen
    float3 vw = normalize(p - Eye.xyz);
    float3 sd = normalize(cross(abs(vw.z) < 0.95 ? float3(0, 0, 1) : float3(1, 0, 0), vw));
    float3 up = cross(vw, sd);
    float4 c0 = mul(ViewProj, float4(p, 1));
    float4 c1 = mul(ViewProj, float4(p + up * hh.rmin, 1));
    float2 px0 = (c0.xy / c0.w * float2(0.5, -0.5) + 0.5) * float2(sw, sh);
    float2 px1 = (c1.xy / c1.w * float2(0.5, -0.5) + 0.5) * float2(sw, sh);
    float ring = clamp(length(px1 - px0) * 3.0, 6.0, 80.0);
    float3 around = 0;
    [unroll] for (int k = 0; k < 8; ++k) {
        float a = k * 0.785398 + 0.39;
        around += WetSceneAt(i.pos.xy + float2(cos(a), sin(a)) * ring);
    }
    around *= 0.125;
    // (what is round it is mostly her lit skin, about 0.4 of the light it gets: that much light reaches the rope too). Mixed by
    // brightness, not channel by channel (test 46: the max of each channel of two differently tinted lights is a third colour,
    // violet); the tint is a soft mix of the two, and the brighter of the two sets how bright
    // (what is round it is her lit skin, which sends back about 0.4 of the light it gets: the light there is about 2.5 times what
    // is seen of the skin. Test 47: at the skin's own brightness a white rope came out darker than the skin round it)
    float3 own = direct + amb;
    float3 near = around * Look2.z * 2.3;
    float lo = dot(own, Y), ln = dot(near, Y);
    float3 tint = ln > 1e-5 ? near / ln : float3(1, 1, 1);
    // (most of the warm light off her skin, none of the copied light's colour. Test 48: at half, a rope in the air came out a pale
    // grey-rose, R:G:B 1:0.8:0.75, beside the same white landed on her skin, 1:0.69:0.40; at 0.85 they match)
    tint = lerp(float3(1, 1, 1), tint, 0.85);
    float3 lit = tint * max(lo, ln);
    float3 rgb = base * lit;
    // its gloss: the sun's glint, and what is in front of it mirrored at grazing angles
    float glint = (pow(NoH, 300.0) * 6.0 + pow(NoH, 40.0) * 0.25) * sun;
    float3 R = reflect(-V, N);
    float3 Rv = mul((float3x3)View, R);
    float3 seen = WetSceneAt(i.pos.xy + float2(Rv.x, -Rv.y) * (sh * 0.2));
    float3 room = max(0, mul(DirectionalAmbient, float4(R, 1.0)));
    float3 mirror = dot(seen, Y) > dot(room, Y) ? seen : room;   // (the brighter one whole, not a mix of channels)
    mirror = dot(mirror, Y).xxx * lerp(float3(1, 1, 1), tint, 0.5);   // (only how bright; the tint of the light round it)
    rgb += (sunY * glint * 1.3 * Look.x * lerp(0.4, 1.0, wide)).xxx + mirror * F * 0.7 * Look.z;
    o.Color = float4(rgb * cover, cover);   // premultiplied
    // (the skin's scattering mark under it: gone wherever it covers even a quarter of the pixel. Test 47: kept in proportion, a thin
    // rope, all edge pixels, was still scattered with her skin, its red spread away, a faint lavender; the plain white check, which
    // cleared it whole, came out white)
    o.Mask = float4(0, 0, 0, saturate(cover * 4.0));
    [branch] if (Look2.y > 0.5) {
        // (a check, climaxDebug 1: plain opaque white, to see whether what comes after this pass changes its colour)
        o.Color = float4(1, 1, 1, 1);
        o.Mask = float4(0, 0, 0, 1);
    }
    float4 clip = mul(ViewProj, float4(p, 1));
    o.Depth = clip.z / clip.w;
    return o;
}

// ---------------------------------------------------------------- beads on the skin over the lit scene (2026-12-08, test 85)
// In the G-buffer (PSBead) a bead's own colour stood in for the skin under it, lit by the sun alone: indoors, where the light is the
// candles' and torches' (the G-buffer's lighting adds them; the bead had none), every bead came out a black dot. Drawn here instead,
// in the blended pass right after the G-buffer is lit (the same pass as the white liquid): the lit skin is read through the bead
// from the copy of the lit scene, a little magnified as a lens on the skin does, darker toward its rim where the light is bent away,
// the room mirrored at grazing angles and the sun a small sharp point. Opaque but for its foot, which fades into the skin; its own
// depth, tested against the scene's (not written). Look2.z: how far it bends what is under it (the "fluidRefract" setting).
// (test 96 probe) the game's own shadow and lights, as her skin draw had them bound (Community Shaders: the shadow mask t14, Light
// Limit Fix's lights t35 and the draw's own lights b3), kept by the DLL and bound here; positions relative to posAdjust as ours
struct WetGameLight
{
    float3 color;
    float fade;
    float radius;
    float invRadius;
    float fadeZone;
    float sizeBias;
#if defined(WET_VR)
    float4 positionWS2[2];   // (VR port) one for each eye
#else
    float4 positionWS;
#endif
    uint4 roomFlags;
    uint lightFlags;
    uint shadowLightIndex;
    uint lpad0;
    uint lpad1;
};
float3 WetLightPos(WetGameLight l)
{
#if defined(WET_VR)
    return l.positionWS2[Trial.y > 1.5 ? 1 : 0].xyz;
#else
    return l.positionWS.xyz;
#endif
}
StructuredBuffer<WetGameLight> GameLights : register(t5);
StructuredBuffer<uint> GameLightUsed : register(t6);   // (test 100) 1 for each light some cluster names this frame (CSLightUsed)
cbuffer GameStrictLights : register(b3)
{
    uint GameNumStrict;
    int GameRoomIndex;
    uint GameShadowBits;
    uint gslPad;
#if defined(WET_VR)
    float4 gslEye;   // (VR port) Open Shaders: WorldEyePosition
#endif
    WetGameLight GameStrict[15];
};

struct PSOutBeadFwd
{
    float4 Color : SV_Target0;   // premultiplied
    float Depth : SV_Depth;
};

PSOutBeadFwd PSBeadFwd(BeadOut i)
{
    float3 ro = Eye.xyz;
    float3 rd = normalize(i.at - ro);
    float R = i.vel.w;
    float3 hit, N;
    if (!WetBeadHit(ro, rd, i.centre, R, i.base, i.n, i.ax, i.sB, hit, N)) discard;   // (test 92: its own shape)
    float above = dot(hit - i.base, i.n);
    float capH = max(R - dot(i.base - i.centre, i.n), 1e-4);   // the cap's height over its foot
    // (test 99) its surface its own (the lean from VSBead) and a slow wobble over it, more while the skin under it moves
    [branch] if (Glint.z > 0) {
        float3 tg = normalize(cross(i.n, abs(i.n.z) < 0.95 ? float3(0, 0, 1) : float3(1, 0, 0)));
        float3 bt = cross(i.n, tg);
        float fr = sqrt(max(R * R - (R - capH) * (R - capH), 1e-8));
        float2 q = float2(dot(hit - i.base, tg), dot(hit - i.base, bt)) / fr;
        float mv = saturate(length(i.vel.xyz) / 60.0);
        float t = Glint.w;
        float ph = i.rnd.w;
        float amp = Glint.z * (0.05 + 0.12 * mv);
        float3 wob = tg * sin(3.1 * q.x + 1.7 * q.y + t * (1.3 + 4.0 * mv) + ph) + bt * sin(2.3 * q.y - 2.9 * q.x + t * (1.1 + 3.5 * mv) + ph * 1.7);
        float3 lean = i.rnd.xyz * saturate(above / (capH * 0.3));   // (its foot stays on the skin: the lean only over the cap)
        N = normalize(N + lean + wob * amp);
        // (12-10 review) leaned and wobbled near its outline, the normal could turn away from the eye (an all-mirror pixel, changing
        // every frame): brought back toward the eye there, as the white liquid's (WetGame.hlsli)
        N = normalize(N - rd * max(0.0, 0.2 - dot(N, -rd)));
    }
    float3 V = -rd;
    float NoV = saturate(dot(N, V));
    float F = 0.02 + 0.98 * pow(1.0 - NoV, 5.0);
    uint sw, sh;
    WetScene.GetDimensions(sw, sh);
    // the foot's radius in pixels: the bend stays inside it, so what is read through the bead is the skin round it
    float footR = sqrt(max(R * R - (R - capH) * (R - capH), 0.0));
    float3 vw = normalize(i.base - Eye.xyz);
    float3 sd = normalize(cross(abs(vw.z) < 0.95 ? float3(0, 0, 1) : float3(1, 0, 0), vw));
    float4 c0 = mul(ViewProj, float4(i.base, 1));
    float4 c1 = mul(ViewProj, float4(i.base + sd * footR, 1));
    float footPx = length((c1.xy / c1.w - c0.xy / c0.w) * float2(0.5, 0.5) * float2(sw, sh));
    // a drop on the skin magnifies what is under it: toward its middle the skin is read from nearer the middle
    float3 Nv = mul((float3x3)View, N);
    float2 bend = -float2(Nv.x, -Nv.y) * footPx * 0.45 * min(Look2.z, 2.0);
    float3 underB = WetSceneAt(i.pos.xy + bend);
    // (2026-12-08, test 86) at a neckline the bend reached past the skin onto the cloth and the bead came out dark: where what it
    // reads is much darker than what lies straight under it, it leans back to the straight read
    float3 under0 = WetSceneAt(i.pos.xy);
    float lum0 = dot(under0, float3(0.2126, 0.7152, 0.0722));
    float lumB = dot(underB, float3(0.2126, 0.7152, 0.0722));
    float3 under = lerp(under0, underB, saturate(lumB / max(lum0 * 0.8, 1e-5)));
    float tilt = saturate(dot(N, i.n));   // 1 on top, 0 at the side
    // the mirror: what is in front of the camera (the scene, read toward the reflection), and the room's ambient below it
    float3 Rr = reflect(-V, N);
    float3 Rv = mul((float3x3)View, Rr);
    float3 seen = WetSceneAt(i.pos.xy + float2(Rv.x, -Rv.y) * (sh * 0.2));
    float3 room = max(0, mul(DirectionalAmbient, float4(Rr, 1.0)));
    float3 L = WetDirL();
    float NoH = saturate(dot(N, normalize(L + V)));
    float lit = saturate(dot(i.n, L) * 4.0);   // (the skin under it faces the light: the sun shows in the bead only then)
    // (2026-12-09, after test 89: the user saw the beads as "balls of light": every bead had a sun point 40 times the sun and a wide
    // soft glow, under the hood and in the trees' shade too, and TAA and bloom spread each into a round white ball. Now: a small
    // point only (the wide glow gone), a few times the sun, only where the sun reaches the skin under it, and only on beads big
    // enough on screen to hold one.)
    // where the sun reaches: no shadow map here, so the lit skin under the bead stands in for it. What lights the skin there is
    // about its seen brightness over its colour; less the room's ambient, the rest is the sun's share of what it would be in full sun
    const float3 Yl = float3(0.2126, 0.7152, 0.0722);
    float albedoY = BeadSkin.a > 0.5 ? max(dot(BeadSkin.rgb, Yl), 0.05) : 0.3;
    float ambY = dot(max(0, mul(DirectionalAmbient, float4(i.n, 1.0))), Yl);
    float sunFull = dot(DirLightColor, Yl) * saturate(dot(i.n, L));
    float sunShare = saturate((lum0 / albedoY - ambY) / max(sunFull, 1e-3));
    const float half = Tune.w > 0 ? Tune.w : 0.5;
    float inSun = smoothstep(half - 0.25, half + 0.25, sunShare);
    // (test 96 probe) the game's own shadow of the sun where the bead stands, when the DLL kept the shadow mask
    const int realMode = (int)(Shape.z + 0.5);
    const uint have = (uint)(Shape.w + 0.5);
    float realSun = -1.0;
    [branch] if (have & 1u) {
        uint mw, mh;
        GameShadowMask.GetDimensions(mw, mh);
        int2 mp = int2(i.pos.xy * float2(mw, mh) / float2(sw, sh));
        realSun = i.sunV >= 0 ? i.sunV : GameShadowMask.Load(int3(mp, 0)).x;   // (12-10 review: once a bead, from VSBead)
        if (realMode >= 1) inSun = saturate(realSun);
    }
    // how big it is on screen: one of a few pixels shows no point of its own (it only flickers into a speck under TAA)
    float sizeK = smoothstep(2.0, 8.0, footPx);
    float sunK = Tune.x > 0 ? Tune.x : 0.03;   // (12-11, the user's choice after test 104: 1.0 -> 0.03; before 12-10: 5)
    float sunP = Tune.y > 0 ? Tune.y : 600.0;
    // (test 99) softer and weaker: a wider point (the sun's own disc and the water's small ripples spread it) at a third of the
    // brightness, so it no longer reads as a speck of glitter; the light it gives back about the same
    sunP *= lerp(1.0, 0.3, Glint.x);
    sunK *= lerp(1.0, 0.3, Glint.x);
    const float sunP0 = sunP;
    // (test 94, the user's choice) with many small drops (fluidSizeSpread) the small ones caught no light: their point of the sun
    // was far under a pixel. Now a small bead keeps one point at least a pixel or so across: the point widens as the bead gets
    // smaller on screen (its sharpness about the foot's pixels squared), and the size cut-off goes down to a pixel or two
    [branch] if (Shape.y > 0) {
        float sp = saturate(Shape.y);
        sizeK = lerp(sizeK, smoothstep(0.6, 1.8, footPx), sp);
        sunP = lerp(sunP, min(sunP, max(footPx * footPx * 1.5, 6.0)), sp);
    }
    // (test 99) a point widened for a small bead is weaker by as much: a small drop's point is really smaller than a pixel and
    // gives that pixel only a share of its light (1 = all of that, 0.5 = halfway on the log scale, 0 = as bright as a big one's)
    sunK *= pow(saturate(sunP / max(sunP0, 1e-3)), Glint.y);
    float3 sun = DirLightColor * pow(NoH, sunP) * sunK * lit * inSun * sizeK * Look.x;
    // (2026-12-09, test 90: N1, the user's choice) the beads read as milky bubbles, "balls of light": what they mirrored was the
    // room's ambient light along the reflection, in the hood's shade and the trees' too (no shadow there), and the scene a fifth of
    // the screen away (often her own lit skin). With no mirror at all they read as clear water: a thin dark edge, the skin through
    // them, a small point of the sun. So: the sky only as much as it reaches the skin there (the skin's light over the room's
    // ambient), no read of the screen, a darker band toward the foot (the light bent away), and the mirror's strength a setting
    // (Look.z, "fluidBeadMirror", 0.25).
    float skyVis = saturate(lum0 / albedoY / max(ambY, 1e-3));
    const float edgeLo = Tune2.y > 0 ? Tune2.y : 0.85;   // (test 91, the user's choice: 0.30 -> 0.85)
    float edge = lerp(edgeLo, 1.0, smoothstep(0.0, 0.9, tilt));
    float3 env = room * skyVis;
    float envS = Look.z;
    // trials for the game (fallTuneC; 0 = the above): 4 the edge before N1 and no mirror, 5 no mirror, 6.xx the mirror at xx,
    // 7 the mirror capped by the skin round it (0.35), 8 the mirror on the sky side only (0.5), 9 the look before N1 (test 90's A)
    const int vz = (int)floor(Tune.z + 0.001);
    [branch] if (vz >= 4) {
        if (vz == 4) { edge = lerp(0.62, 1.0, smoothstep(0.0, 0.75, tilt)); envS = 0; }
        if (vz == 5) envS = 0;
        if (vz == 6) envS = frac(Tune.z + 0.001) > 0.01 ? frac(Tune.z + 0.001) : 0.25;
        if (vz == 7) { env = min(max(seen, room * skyVis), under0); envS = 0.35; }
        if (vz == 8) { env = room * skyVis * saturate(Rr.z * 2.0); envS = 0.5; }
        if (vz == 9) { edge = lerp(0.62, 1.0, smoothstep(0.0, 0.75, tilt)); env = max(seen, room); envS = 1.0; }
    }
    float3 through = under * (1.0 - F) * edge;
    float3 rgb = through + env * F * envS + sun;
    // (test 91 trial, fallTuneE: its strength, 0 = none) the sun gathered by the drop onto the skin on its far side: a small bright
    // crescent inside its foot, away from the sun
    [branch] if (Tune2.x > 0) {
        float3 offP = hit - i.base;
        offP -= i.n * dot(offP, i.n);
        float rr = length(offP) / max(footR, 1e-4);
        float3 Lt = L - i.n * dot(L, i.n);
        float away = dot(offP, -Lt) / max(length(offP) * length(Lt), 1e-5);
        float caustic = smoothstep(0.25, 0.55, rr) * (1.0 - smoothstep(0.7, 0.95, rr)) * smoothstep(0.2, 0.9, away) * lit * inSun * sizeK;
        rgb += under * caustic * Tune2.x;
    }
    // (12-10 review, a trial: fallTuneH its strength, 0 = none) the sky gathered by the drop onto the skin on its lower side: a soft
    // bright crescent inside its foot, away from the sky. In the shade and indoors a bead then still reads as clear water by light,
    // not by its point of the sun (test 101: with the point weak the beads were hardly seen in the shade)
    [branch] if (Tune2.w > 0) {
        float3 offP = hit - i.base;
        offP -= i.n * dot(offP, i.n);
        float rr = length(offP) / max(footR, 1e-4);
        float3 upT = float3(0, 0, 1) - i.n * i.n.z;
        float away = dot(offP, -upT) / max(length(offP) * length(upT), 1e-5);
        float upLen = saturate(length(upT) * 3.0);   // (a bead on skin facing straight up or down has no "lower side")
        float caustic = smoothstep(0.25, 0.55, rr) * (1.0 - smoothstep(0.7, 0.95, rr)) * smoothstep(0.2, 0.9, away) * upLen * sizeK;
        rgb += under * caustic * skyVis * Tune2.w;
    }
    // (test 96 probe) a point of each lamp near it (candles, fires, torches, magelight): as the sun's, from the lamp's direction
    float lampN = 0;
    [branch] if (realMode >= 2 && (have & 6u)) {
        uint nAll = 0, stride = 0, nList = 0, nUsed = 0, sUsed = 0;
        // (test 100) Light Limit Fix's list is a container of 1,024 that keeps stale lights past the ones in use (test 99: two golden
        // points on every bead at noon outside). Read it only through the list of the lights in use (have 16; CSLightUsed); without
        // it, only the draw's own lights (b3)
        if ((have & 2u) && (have & 16u)) {
            GameLights.GetDimensions(nAll, stride);
            GameLightUsed.GetDimensions(nUsed, sUsed);
            nList = min(min(GameLightUsed[0], (nUsed - 1) / 2), 1024u);
        }
        const uint nStrict = (have & 4u) ? min(GameNumStrict, 15u) : 0u;
        const uint n = nStrict + nList;
        [loop] for (uint k = 0; k < n; ++k) {
            WetGameLight lt;
            if (k < nStrict) lt = GameStrict[k];
            else {
                const uint li = GameLightUsed[1 + (k - nStrict)];
                if (li >= nAll) continue;
                lt = GameLights[li];
            }
            if ((lt.lightFlags & (1u << 9)) || lt.radius <= 0) continue;   // disabled
            // as Light Limit Fix's IsLightIgnored: a shadowed light not cast this frame, a portal-strict light of another room
            if (lt.lightFlags & 2u) {
                if (!(GameShadowBits & (1u << lt.shadowLightIndex))) continue;
            } else if ((lt.lightFlags & 1u) && GameRoomIndex >= 0) {
                uint ri = (uint)GameRoomIndex;
                uint word = ri >> 5;
                uint bits = word == 0 ? lt.roomFlags.x : (word == 1 ? lt.roomFlags.y : (word == 2 ? lt.roomFlags.z : lt.roomFlags.w));
                if (word > 3 || ((bits >> (ri & 31u)) & 1u) == 0) continue;
            }
            float3 dl = WetLightPos(lt) - hit;
            float dist = length(dl);
            if (dist >= lt.radius) continue;
            float fi = dist / lt.radius;
            float3 Lp = dl / max(dist, 1e-3);
            float NoHp = saturate(dot(N, normalize(Lp + V)));
            float facing = saturate(dot(i.n, Lp) * 4.0);
            rgb += lt.color * ((1.0 - fi * fi) * lt.fade) * pow(NoHp, sunP) * sunK * facing * sizeK * Look.x;
            lampN += 1;
        }
    }
    [branch] if (Tune.z > 9.5 && Tune.z < 12.5) {
        // (test 96) check views: 10 the game's shadow (red = in the sun, green = no shadow mask kept), 11 how many lamps reach it
        // (red, 4 = full; green = no lights kept), 12 what was kept (red 1 shadow, green 2 lights, blue 4 her own lights)
        if (Tune.z < 10.5) rgb = (have & 1u) ? float3(saturate(realSun), 0.1, 1.0 - saturate(realSun)) : float3(0, 1, 0);
        else if (Tune.z < 11.5) rgb = (have & 6u) ? float3(saturate(lampN / 4.0), 0.1, 1.0 - saturate(lampN / 4.0)) : float3(0, 1, 0);
        else rgb = float3((have & 1u) ? 1 : 0, (have & 2u) ? 1 : 0, (have & 4u) ? 1 : 0);
    }
    [branch] if (Tune.z > 0.5 && Tune.z < 3.5) {
        // check views: red = 1
        float v = Tune.z < 1.5 ? inSun : (Tune.z < 2.5 ? sizeK : saturate(lum0 / albedoY / max(ambY * 4.0, 1e-3)));
        rgb = float3(v, 0.1, 1.0 - v);
    }
    // its foot fades into the skin over the lowest quarter of its height (no hard ring where it stands)
    float cover = saturate(above / (capH * 0.25));
    PSOutBeadFwd o;
    o.Color = float4(rgb * cover, cover);
    // (2026-12-08, test 86) its depth is the skin's under it, not its cap's: a bead near a neckline stood a little proud of the
    // cloth laid over the skin and showed on the cloth as a dark blot (the bend then read the cloth's dark texels). Tested at the
    // skin's own depth (the plane of its foot along this ray, pulled a hair toward the camera so the bare skin round it passes),
    // whatever lies over the skin there hides it.
    float dn = dot(rd, i.n);
    float3 dp = hit;
    if (abs(dn) > 0.05) {
        float tp = dot(i.base - ro, i.n) / dn;
        if (tp > 0) dp = ro + rd * tp;
    }
    dp -= rd * (0.02 + footR * 0.15);
    float4 clip = mul(ViewProj, float4(dp, 1));
    o.Depth = clip.z / clip.w;
    return o;
}
// ---------------------------------------------------------------- the falling drops over the lit scene (2026-12-08, after test 86)
// In the G-buffer (PSFall) a falling drop was lit by the sun alone, as the beads were before test 85: where the light is the candles'
// or the sun is weak or behind it, a drop came out a dark dot (test 86, beside the hand). Drawn here instead, in the same blended
// pass as the beads: the lit scene read through it (upside down, as a falling drop shows what is behind it), darker toward its rim,
// the room mirrored at grazing angles with a bright spot of the brightest of it, the sun a sharp point. Premultiplied, a soft
// one-pixel edge; tested against the scene's depth (not written). Look2: z how far it bends what is behind, w the highlights.
float4 PSFallFwd(VSOut i) : SV_Target0
{
    if (Look2.y > 0.5) {
        return float4(1, 0, 1, 1);   // test: a plain colour where the drops land
    }
    float2 gx = float2(ddx(i.q.x), ddy(i.q.x));
    float2 gy = float2(ddx(i.q.y), ddy(i.q.y));
    float lx = max(length(gx), 1e-4), ly = max(length(gy), 1e-4);
    float2 stepX = gx / (lx * lx);
    float2 stepY = gy / (ly * ly);
    float d = dot(i.q, i.q);
    if (d > 1.0) discard;
    float h = sqrt(1.0 - d);
    float3 V = -normalize(i.view);
    float3 N = normalize(normalize(i.side) * i.q.x + normalize(i.along) * i.q.y * 0.6 + V * h);
    float NoV = saturate(dot(N, V));
    float F = 0.02 + 0.98 * pow(1.0 - NoV, 5.0);
    float edgePx = (1.0 - sqrt(d)) / max(lx, ly);
    float cover = saturate(edgePx + 0.5);
    float rim = 1.0 - h;
    float2 bend = -(i.q.x * stepX + i.q.y * stepY) * 1.4;
    float3 behind = WetSceneAt(i.pos.xy + bend * Look2.z);
    float3 through = behind * (1.0 - F) * lerp(0.97, 0.62, rim * rim);
    float3 R = reflect(-V, N);
    float3 Rv = mul((float3x3)View, R);
    uint sw, sh;
    WetScene.GetDimensions(sw, sh);
    float3 seen = WetSceneAt(i.pos.xy + float2(Rv.x, -Rv.y) * (sh * 0.2));
    float3 room = max(0, mul(DirectionalAmbient, float4(R, 1.0)));
    float3 L = WetDirL();
    float NoH = saturate(dot(N, normalize(L + V)));
    float3 rgb;
    [branch] if (Tune2.z >= 0.5) {
        // (fallTuneG 1) the look before the 12-10 review
        float3 env = max(seen, room);
        float lum = dot(env, float3(0.3, 0.59, 0.11));
        float bright = pow(saturate(1.0 - length(i.q - float2(-0.35, 0.4)) * 3.5), 2.0);
        float3 sun = DirLightColor * (pow(NoH, 900.0) * 40.0 + pow(NoH, 60.0) * 0.4) * Look.x;
        rgb = through + env * (F * Look.z * 2.0 + bright * (0.6 + 1.5 * saturate(lum))) * Look2.w + sun;
    } else {
        // (12-10 review) as the beads since tests 90-101: the mirror is the room's light on the sky side only (no read of the screen,
        // whose bright skin made "milky bubbles"), a spot of it in a place of each drop's own, and the sun a soft point of the
        // beads' strength (fallTuneA, 0.03 since 12-11) instead of 40 times the sun
        float3 env = room * saturate(R.z * 2.0);
        float lum = dot(env, float3(0.3, 0.59, 0.11));
        float bright = pow(saturate(1.0 - length(i.q - i.own.xy) * 3.5), 2.0);
        float sunK = (Tune.x > 0 ? Tune.x : 0.03) * 0.3 * i.own.z;
        float sunP = (Tune.y > 0 ? Tune.y : 600.0) * 0.3;
        float3 sun = DirLightColor * pow(NoH, sunP) * sunK * Look.x;
        rgb = through + env * (F * Look.z + bright * 0.4 * saturate(lum)) * Look2.w + sun;
    }
    return float4(rgb * cover, cover);
}

// ---------------------------------------------------------------- the lights in use (test 100)
// Light Limit Fix's clusters (t37: per cluster an offset and a count into t36's light indices) name every light in use this frame;
// its list of lights (t35) is a container that keeps stale lights past those. One thread per cluster marks the lights it names, and
// the beads (PSBeadFwd) read only the marked ones. The plugin clears the marks before this runs.
struct WetLightGrid
{
    uint offset;
    uint lightCount;
    uint pad0;
    uint pad1;
};
StructuredBuffer<uint> CsLightList : register(t0);
StructuredBuffer<WetLightGrid> CsLightGrid : register(t1);
RWStructuredBuffer<uint> CsLightUsed : register(u0);

[numthreads(64, 1, 1)]
void CSLightUsed(uint3 id : SV_DispatchThreadID)
{
    uint nG, sG, nL, sL, nU, sU;
    CsLightGrid.GetDimensions(nG, sG);
    CsLightList.GetDimensions(nL, sL);
    CsLightUsed.GetDimensions(nU, sU);
    if (id.x >= nG) return;
    WetLightGrid g = CsLightGrid[id.x];
    uint cnt = min(g.lightCount, 256u);   // (MAX_CLUSTER_LIGHTS)
    [loop] for (uint i = 0; i < cnt; ++i) {
        uint at = g.offset + i;
        if (at >= nL) break;
        uint k = CsLightList[at];
        // (12-10 review) a short list of the lights in use: [0] how many, [1..n] which; [n+1..2n] the marks (the first to mark a
        // light puts it on the list). The beads walk only the list (before: up to 1,024 a pixel, most of them read only to be skipped)
        uint nMax = (nU - 1) / 2;
        if (k < nMax) {
            uint was;
            InterlockedOr(CsLightUsed[1 + nMax + k], 1u, was);
            if (was == 0) {
                uint j;
                InterlockedAdd(CsLightUsed[0], 1u, j);
                if (j < nMax) CsLightUsed[1 + j] = k;
            }
        }
    }
}