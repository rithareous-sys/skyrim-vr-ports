// SPDX-License-Identifier: GPL-3.0-or-later
// WetMod L3: water on the skin in the body's UV space (GPU). Shared by the game plugin and WetSim.
//
// Each frame:
//  1. VSAtlas / PSAtlas      the skinned body drawn into UV space: world position, dP/du, dP/dv, normal, cloth cover per texel
//  2. CSDilate               fills the texels just outside the UV islands (so lookups near an edge do not fall into nothing)
//  3. CSForce                gravity minus the texel's own acceleration (inertia), along the surface, in texels / s^2
//  4. CSFilmOut / CSFilmIn   the thin film: where it is thick enough it runs downhill (mass conserving gather), evaporates, fills under water
//  5. CSSpawn                new drops: rain on skin that faces the sky and is not covered, sweat where the zones sweat, film that beads up
//  6. CSDrops                every drop: sticks or slides (contact-line pinning), leaves a trail into the film, dries
//  7. CSMergeMark / CSMerge  drops that touch: the smaller gives its water to the bigger
//  8. CSSplat / CSCompose    drops as spherical caps + the film -> one height texture the skin shader reads
//
// Units: positions in game units (70 = 1 m), drop sizes and speeds in atlas texels.

cbuffer FluidCB : register(b0)
{
    float4 gravity;        // world acceleration (game units / s^2), xyz
    float dt;              // seconds this step
    float invDt;
    uint atlasSize;
    uint frame;

    float rain;            // 0..1 drops per second scale (already 0 when sheltered)
    float sweatRate;       // 0..1
    float waterZ;          // world height of the water surface / soak line (-1e6 none)
    float evaporate;       // film loss per second

    uint dropCount;        // size of the drop ring
    uint spawnCount;       // spawn candidates this step
    uint spawnSeed;
    float pinRadius;       // radius (texels) at which a drop starts to slide on a vertical surface

    float slideSpeed;      // texels / s per texel of radius above the pin radius (at 1 g)
    float wander;          // how much a drop strays from the straight way down (0 = none, 1 = default)
    float filmFlow;        // film flow speed scale
    float filmRest;        // film thinner than this stays (a damp trail)

    float beadThreshold;   // film thicker than this beads up into drops
    float inertia;         // 0..1 how much of the skin's own acceleration the water feels
    float detach;          // drops fall off when the pull away from the skin exceeds this (in g)
    float dropHeight;      // height of a drop cap per texel of radius (shading)

    uint blobCount;
    uint firstFrame;       // 1 = no history yet (no inertia)
    float sweatFastShare;  // share of sweat beads that run down faster than the rest (0..1)
    float sweatFastMul;    // .. and how much faster

    // rain and sweat each have their own drops (user setting: size range, how many at most, speed)
    float rainVolMin, rainVolMax, sweatVolMin, sweatVolMax;   // new drop size range (texels^3)
    uint rainMax, sweatMax;                                   // at most this many drops of each kind
    float rainPin, sweatPin;                                  // contact-line hold (texels of contact radius on a vertical surface)
    float rainSlide, sweatSlide;                              // sliding speed scale
    float rainTrail, sweatTrail;                              // water left behind per texel travelled
    float rainCreep, sweatCreep;                              // a held drop still creeps along a slope (texels / s at 1 g)
    float sweatGrow, stillDry;                                // sweat bead growth; a rain drop that does not move soaks into the film this fast

    uint fallCount;        // size of the ring of falling drops (L4)
    float floorZ;          // the ground (world)
    float texelWorld;      // game units per texel (a drop's real size)
    float fallMinRadius;   // drops smaller than this (texels) just vanish when they come off

    // the white liquid (semen, the user 2026-12-01): its own film and its own drops (flags 8). Thick and slow: it hangs on,
    // runs down late and leaves a white track; it fades over minutes, water and rain wash it off sooner
    float milkFlow, milkRest, milkFade, milkWash;   // film: flow speed, what stays put, fading per second, washing per second
    float milkPin, milkSlide, milkTrail, milkCreep; // drops: hold, sliding speed, track left per texel, creep while held
    uint splashCount;                               // white liquid put on the skin this step (Splashes)
    float milkVolMax;                               // a white drop grows no bigger than this (texels^3)
    float milkFilmShow;                             // how high the white film reads in the height map
    uint zoneBase;                                  // where this actor's zones start in WetZones (stage A, 12-06; 0 the player)

    // (test 92, the user: "the drops are all about the same size and shape; think of real water") 0 = as before, 1 = as real water
    float sizeSpread;      // new drops: many small, a few big (radius skewed to the small end, the range widened both ways)
    float shapeVary;       // drops not all round: each a little oval its own way, ragged at the edge; a running one a long tear
    float smallStay;       // (test 95) how long a small still drop stays with sizeSpread (0 = as fast as a big one, 1 = as long)
    float accFix;          // (test 105) the skin's own acceleration smoothed (about 0.12 s) and capped lower: 0 = as before, 1 = all
    float slipSoft;        // (test 105) held -> sliding without a step: 0 = as before, 1 = all
    float filmSplit;       // (test 105) 1 = the film runs the exact way down, split between the two nearest of its 8 neighbours
    float flowView;        // (test 105) check view in the height texture: 1 how much of the way down is sideways, 2 the film step's error
    float bigFlow;         // (12-18) a drop grown big on flat skin (lying down) runs off: 0 = as before, 1 = on
    float trailOn;         // (12-18) a running drop leaves a thin shining streak (TrailMark) that fades: 0 = off, 1 = on
    float trailFade;       // .. fading per second (1 / its seconds)
    float trailHeight;     // .. how high it stands over the film in the height map
    float sweatSeep;       // (12-18, the user: 「肌から染み出るような描写」「点から膨らむ」) a new sweat bead swells from a point over these seconds (0 = it appears at its size)
};

// ---------------------------------------------------------------- textures
Texture2D<float4> PosIn : register(t0);      // xyz world, w valid (1 inside an island, 0.5 dilated, 0 empty)
Texture2D<float4> DuIn : register(t1);       // dP/du per texel (xyz), w = cloth cover
Texture2D<float4> DvIn : register(t2);       // dP/dv per texel
Texture2D<float4> NrmIn : register(t3);      // world normal, w unused
Texture2D<float4> PrevPosIn : register(t4);
Texture2D<float4> PrevVelIn : register(t5);
Texture2D<float4> ForceIn : register(t6);    // xy texels/s^2 along the surface, z pull away from the skin (in g), w valid
Texture2D<float> FilmIn : register(t7);
Texture2D<float4> FilmOutIn : register(t8);  // xy target offset, z amount leaving, w unused
Texture2D<uint> TwinIn : register(t11);      // seam twins: (y << 16) | x of the texel across the seam, 0xFFFFFFFF none

RWTexture2D<float4> PosOut : register(u0);
RWTexture2D<float4> DuOut : register(u1);
RWTexture2D<float4> DvOut : register(u2);
RWTexture2D<float4> VelOut : register(u3);
RWTexture2D<float4> ForceOut : register(u4);
RWTexture2D<float> FilmOut : register(u5);
RWTexture2D<float4> FilmOutOut : register(u6);
RWTexture2D<uint> Deposit : register(u7);    // fixed point water left by drops this step
RWTexture2D<uint> TrailMark : register(u0);  // (drops pass; 12-18) where drops ran lately, 0..65535 (max-blended)
RWTexture2D<uint> TrailRW : register(u2);    // (compose pass) the same, faded there
RWTexture2D<uint> Occupancy : register(u7);  // (reused slot in the merge passes)
RWTexture2D<uint> SplatOut : register(u5);   // (reused slot in the splat pass): asuint(height), max-blended
RWTexture2D<float2> HeightOut : register(u0); // (reused slot in compose) x = the water's height, y = how much cloth covers the skin here

// the white liquid
Texture2D<float> MilkIn : register(t12);        // its film
Texture2D<uint> MilkSplatIn : register(t14);    // its drops' heights (compose)
RWTexture2D<uint> MilkDeposit : register(u5);   // (drops pass) the white track drops leave this step
RWTexture2D<uint> MilkSplat : register(u7);     // (splat pass; the occupancy texture reused) white drops' heights
RWTexture2D<float2> MilkHeightOut : register(u1);// (compose) x how much white liquid lies here (the skin shader whitens with it),
                                                // y how much the skin round a thick lump of it is in its shade (test 73)
struct Splash
{
    float4 at;   // xyz world, w radius (game units)
    float4 p;    // x film put at the middle, y chance per texel of a drop, z drop volume (texels^3), w seed
    float4 to;   // xyz the other end of a rope (world), w 1 = a rope from `at` to here, 0 = a round patch at `at`, 2 = a piece of a
                 // stream landing (C2: sets the film to at least its profile)
    float4 dir;  // xyz the way the jet travels (unit; 0 = none), w how far in front of / behind the line it still lands (game units)
};
StructuredBuffer<Splash> Splashes : register(t13);

struct Drop
{
    float2 pos;    // texels
    float2 vel;    // texels / s
    float vol;     // texels^3 (0 = dead)
    float age;
    uint flags;
    float pad;
};
RWStructuredBuffer<Drop> Drops : register(u1);
RWByteAddressBuffer Counter : register(u2);   // [0] spawn cursor
RWByteAddressBuffer Counts : register(u4);    // [0] rain drops alive, [1] sweat drops alive (counted every step)
ByteAddressBuffer CountsLast : register(t10); // last step's counts (spawn limits)
RWStructuredBuffer<uint> Gain : register(u3); // fixed point volume handed over by merged drops

// L4: drops that came off the skin, in the world
struct Fall
{
    float3 pos;
    float size;    // radius, game units
    float3 vel;
    float life;    // seconds left (0 = dead); <= 0.7 after the first bounce
};
RWStructuredBuffer<Fall> Falls : register(u6);

#define WET_ZONE_BASE zoneBase   // (stage A: the actor's own zones)
#include "WetShading.hlsli"   // zones (sweat per place)

static const float kDepositScale = 65536.0;

float Rand(uint2 seed) { return WetHash12(float2(seed) * 0.6180339 + 0.5); }
uint Hash(uint x) { x ^= x >> 16; x *= 0x7feb352d; x ^= x >> 15; x *= 0x846ca68b; x ^= x >> 16; return x; }
// 0..1 from any uint (Rand takes its seed through a float: a seed above ~2^24 loses its low bits and the result stops changing)
float RandU(uint x) { return float(Hash(x) >> 8) * (1.0 / 16777216.0); }

// ---------------------------------------------------------------- 1. the body drawn into UV space
struct BoneMat { float4 r0, r1, r2; };
StructuredBuffer<BoneMat> Bones : register(t20);
StructuredBuffer<float> Cover : register(t24);
cbuffer AtlasCB : register(b1) { float4 atlasParams; };  // x: 1 = this part writes cover

struct AVSIn
{
    float3 pos : POSITION;
    float3 nrm : NORMAL;
    float3 tan : TANGENT;
    float3 bit : BINORMAL;
    float2 uv : TEXCOORD0;
    uint4 bi : BLENDINDICES;
    float4 bw : BLENDWEIGHT;
    float skinDist : TEXCOORD1;
};
struct AVSOut
{
    float4 pos : SV_Position;
    float3 posW : POSW;
    float3 nW : NORMAL;
    float cover : COVER;
};
AVSOut VSAtlas(AVSIn i, uint vid : SV_VertexID)
{
    float4 r0 = 0, r1 = 0, r2 = 0;
    [unroll] for (int k = 0; k < 4; ++k) {
        BoneMat m = Bones[i.bi[k]];
        r0 += m.r0 * i.bw[k]; r1 += m.r1 * i.bw[k]; r2 += m.r2 * i.bw[k];
    }
    AVSOut o;
    o.posW = float3(dot(r0.xyz, i.pos) + r0.w, dot(r1.xyz, i.pos) + r1.w, dot(r2.xyz, i.pos) + r2.w);
    o.nW = normalize(float3(dot(r0.xyz, i.nrm), dot(r1.xyz, i.nrm), dot(r2.xyz, i.nrm)));
    float2 uv = frac(i.uv);   // feet and body share the atlas; tiling UVs wrap
    o.pos = float4(uv.x * 2 - 1, 1 - uv.y * 2, 0.5, 1);
    o.cover = Cover[vid];
    return o;
}
struct APSOut
{
    float4 pos : SV_Target0;
    float4 du : SV_Target1;
    float4 dv : SV_Target2;
    float4 nrm : SV_Target3;
};
APSOut PSAtlas(AVSOut i)
{
    APSOut o;
    o.pos = float4(i.posW, 1);
    o.du = float4(ddx(i.posW), i.cover);   // the screen is the atlas: one pixel = one texel
    o.dv = float4(ddy(i.posW), 0);
    o.nrm = float4(normalize(i.nW), 1);
    return o;
}

// ---------------------------------------------------------------- 2. dilate (two texels around the islands)
[numthreads(8, 8, 1)]
void CSDilate(uint3 id : SV_DispatchThreadID)
{
    float4 p = PosIn[id.xy];
    if (p.w > 0) { PosOut[id.xy] = p; DuOut[id.xy] = DuIn[id.xy]; DvOut[id.xy] = DvIn[id.xy]; return; }
    float4 sp = 0, sdu = 0, sdv = 0;
    float n = 0;
    [unroll] for (int y = -2; y <= 2; ++y)
    [unroll] for (int x = -2; x <= 2; ++x) {
        int2 q = int2(id.xy) + int2(x, y);
        float4 pq = PosIn[q];
        if (pq.w < 0.99) continue;
        float w = 1.0 / (1 + x * x + y * y);
        sp += pq * w; sdu += DuIn[q] * w; sdv += DvIn[q] * w; n += w;
    }
    if (n > 0) { PosOut[id.xy] = float4(sp.xyz / n, 0.5); DuOut[id.xy] = sdu / n; DvOut[id.xy] = sdv / n; }
    else { PosOut[id.xy] = 0; DuOut[id.xy] = 0; DvOut[id.xy] = 0; }
}

// ---------------------------------------------------------------- 3. force along the surface (texels / s^2)
[numthreads(8, 8, 1)]
void CSForce(uint3 id : SV_DispatchThreadID)
{
    float4 p = PosIn[id.xy];
    if (p.w <= 0) { ForceOut[id.xy] = 0; VelOut[id.xy] = 0; return; }
    float3 du = DuIn[id.xy].xyz, dv = DvIn[id.xy].xyz;
    float3 n = normalize(cross(du, dv));
    float3 nm = NrmIn[id.xy].xyz;
    if (dot(n, nm) < 0) n = -n;   // the UV layout may be mirrored: trust the mesh normal's side

    // the texel's own motion: velocity and acceleration from the last frames
    float3 vel = 0, acc = 0;
    float4 pp = PrevPosIn[id.xy];
    if (firstFrame == 0 && pp.w > 0) {
        vel = (p.xyz - pp.xyz) * invDt;
        // (12-19 review) no velocity last step (the first after a reset / no history): this one is taken as it is, no jolt of vel / dt
        float3 pv = PrevVelIn[id.xy].w > 0 ? PrevVelIn[id.xy].xyz : vel;
        // (test 105, the user: "the layer on the arm moves sideways") the velocity smoothed over about 0.12 s before its change is
        // taken as the acceleration: the frame-to-frame jitter of a walk was over 1 g sideways and pushed the water across the arm
        float k = saturate(accFix);
        if (k > 0 && PrevVelIn[id.xy].w > 0) vel = lerp(pv, vel, saturate(dt / max(0.12 * k, dt)));
        acc = (vel - pv) * invDt;
        float cap = lerp(6000.0, 1000.0, k);
        acc = clamp(acc, -cap, cap);   // teleports / pose snaps are not real motion
        float la = length(acc);
        if (k > 0 && la > cap) acc *= cap / la;
    }
    VelOut[id.xy] = float4(vel, (firstFrame == 0 && pp.w > 0) ? 1 : 0);   // w: a real velocity (from two positions)

    float3 a = gravity.xyz - acc * inertia;      // what the water feels, in the skin's frame
    float an = dot(a, n);                         // + = pulled away from the skin
    float3 at = a - n * an;
    // world vector -> texel coordinates: least squares on [du dv]
    float g11 = dot(du, du), g12 = dot(du, dv), g22 = dot(dv, dv);
    float det = g11 * g22 - g12 * g12;
    float2 f = 0;
    if (det > 1e-12) {
        float b1 = dot(du, at), b2 = dot(dv, at);
        f = float2(g22 * b1 - g12 * b2, -g12 * b1 + g11 * b2) / det;
    }
    float g = max(length(gravity.xyz), 1);
    ForceOut[id.xy] = float4(f, an / g, p.w);
}

// ---------------------------------------------------------------- 4. film flow (gather, mass conserving)
// out: each texel sends what is above the resting film towards its downhill neighbour
[numthreads(8, 8, 1)]
void CSFilmOut(uint3 id : SV_DispatchThreadID)
{
    float4 f = ForceIn[id.xy];
    float h = FilmIn[id.xy];
    if (f.w <= 0 || h <= filmRest) { FilmOutOut[id.xy] = 0; return; }
    float g = length(gravity.xyz) + 1;
    float2 a = f.xy;
    float la = length(a);
    if (la < 1e-3) { FilmOutOut[id.xy] = 0; return; }
    // thin film speed ~ h^2 * a; capped so it moves at most one texel per step
    float speed = filmFlow * (h - filmRest) * (h - filmRest) * la / g * 600.0;
    float frac = saturate(speed * dt);
    float2 dir = a / la;
    // a little jitter so the sheet does not always take the same texel columns
    float2 jit = (WetHash22(float2(id.xy) + float(frame % 256) * 0.37) - 0.5) * 0.9 * saturate(wander);
    // (one texel at most: a texel only gathers from its neighbours; the jitter could reach two texels and that water was lost)
    [branch] if (filmSplit > 0.5) {
        // (test 105, the user: "the layer on the arm runs sideways") the nearest of the 8 neighbours could be up to 22 degrees
        // off the way down, always to the same side, so on a long slope (an arm) the sheet ran across it. Now the water goes
        // to the two neighbours on either side of the way down, shared so that on average it goes exactly that way
        float2 dj = normalize(dir + jit * 0.5);
        float ang = atan2(dj.y, dj.x) / 0.785398;
        float i0 = floor(ang);
        float2 e0 = float2(round(cos(i0 * 0.785398)), round(sin(i0 * 0.785398)));
        float2 e1 = float2(round(cos((i0 + 1) * 0.785398)), round(sin((i0 + 1) * 0.785398)));
        float c0 = e0.x * dj.y - e0.y * dj.x, c1 = e1.x * dj.y - e1.y * dj.x;
        float w1 = saturate(c0 / max(c0 - c1, 1e-5));
        float code = (e0.x + 1) + 3 * (e0.y + 1) + 9 * (e1.x + 1) + 27 * (e1.y + 1);
        FilmOutOut[id.xy] = float4(code, w1, (h - filmRest) * frac, 1);
        return;
    }
    int2 off = clamp(int2(round(dir * 1.3 + jit)), -1, 1);
    if (off.x == 0 && off.y == 0) off = int2(round(dir * 1.4142));
    FilmOutOut[id.xy] = float4(off, (h - filmRest) * frac, 0);
}
[numthreads(8, 8, 1)]
void CSFilmIn(uint3 id : SV_DispatchThreadID)
{
    float4 p = PosIn[id.xy];
    float h = FilmIn[id.xy];
    if (p.w <= 0) { FilmOut[id.xy] = 0; return; }
    h -= FilmOutIn[id.xy].z;
    [unroll] for (int y = -1; y <= 1; ++y)
    [unroll] for (int x = -1; x <= 1; ++x) {
        if (x == 0 && y == 0) continue;
        int2 q = int2(id.xy) + int2(x, y);
        float4 o = FilmOutIn[q];
        if (o.z <= 0) continue;
        if (o.w > 0.5) {   // (test 105) split between two neighbours
            int code = (int)round(o.x);
            int2 e0 = int2(code % 3, (code / 3) % 3) - 1, e1 = int2((code / 9) % 3, (code / 27) % 3) - 1;
            if (all(e0 == -int2(x, y))) h += o.z * (1 - o.y);
            if (all(e1 == -int2(x, y))) h += o.z * o.y;
        }
        else if (all(int2(o.xy) == -int2(x, y))) h += o.z;
    }
    h += Deposit[id.xy] / kDepositScale;
    {
        float nb = 0, nn = 0;
        int2 o4[4] = { int2(1, 0), int2(-1, 0), int2(0, 1), int2(0, -1) };
        [unroll] for (int k = 0; k < 4; ++k) {
            int2 q = int2(id.xy) + o4[k];
            if (PosIn[q].w > 0) { nb += FilmIn[q]; nn += 1; }
        }
        if (nn > 0) h = lerp(h, nb / nn, 0.02);
    }
    h = max(0, h - evaporate * dt * (0.3 + h));
    if (p.z < waterZ) h = max(h, 1.2);   // under water: a full film
    FilmOut[id.xy] = h;
}

// ---------------------------------------------------------------- 4b. the white film: thick and slow, fades, washes off
// (the same gather as the water film; FilmOutOut / FilmOutIn / FilmOut / Deposit are bound to the white film's textures)
[numthreads(8, 8, 1)]
void CSMilkOut(uint3 id : SV_DispatchThreadID)
{
    float4 f = ForceIn[id.xy];
    float h = MilkIn[id.xy];
    if (f.w <= 0 || h <= milkRest) { FilmOutOut[id.xy] = 0; return; }
    float g = length(gravity.xyz) + 1;
    float la = length(f.xy);
    if (la < 1e-3) { FilmOutOut[id.xy] = 0; return; }
    // a thick liquid: a thin smear stays put, a rope sags slowly and its thickest swells run first (speed with the square of the
    // depth above what clings: the thick places pull ahead and the sag breaks up into drips instead of moving down as a sheet)
    // (la / g is in texels per game unit: about 9 on the body, so this is ~0.5 texel/s for a fresh rope on upright skin)
    float ex = h - milkRest;
    float speed = milkFlow * ex * ex * 10.0 * la / g * 600.0;
    float fr = saturate(speed * dt);
    float2 dir = f.xy / la;
    // which neighbour: each component rounded at random in proportion (on average exactly the way down; rounding to the nearest
    // of 8 directions drew a slanting flow as a staircase)
    float2 r2 = WetHash22(float2(id.xy) * 1.7 + float(frame % 256) * 0.53);
    int2 off = int2(r2.x < abs(dir.x) ? (dir.x > 0 ? 1 : -1) : 0, r2.y < abs(dir.y) ? (dir.y > 0 ? 1 : -1) : 0);
    if (off.x == 0 && off.y == 0) { FilmOutOut[id.xy] = 0; return; }
    // never into texels off the skin (the edge of a UV island): what runs there would be lost
    if (PosIn[int2(id.xy) + off].w <= 0) {
        off = int2(round(dir * 1.4142));
        if (PosIn[int2(id.xy) + off].w <= 0) { FilmOutOut[id.xy] = 0; return; }
    }
    FilmOutOut[id.xy] = float4(off, (h - milkRest) * fr, 0);
}
[numthreads(8, 8, 1)]
void CSMilkIn(uint3 id : SV_DispatchThreadID)
{
    float4 p = PosIn[id.xy];
    float h = MilkIn[id.xy];
    if (p.w <= 0) { FilmOut[id.xy] = 0; return; }
    h -= FilmOutIn[id.xy].z;
    [unroll] for (int y = -1; y <= 1; ++y)
    [unroll] for (int x = -1; x <= 1; ++x) {
        if (x == 0 && y == 0) continue;
        int2 q = int2(id.xy) + int2(x, y);
        float4 o = FilmOutIn[q];
        if (o.z > 0 && all(int2(o.xy) == -int2(x, y))) h += o.z;
    }
    h += Deposit[id.xy] / kDepositScale;
    {
        float nb = 0, nn = 0;
        int2 o4[4] = { int2(1, 0), int2(-1, 0), int2(0, 1), int2(0, -1) };
        [unroll] for (int k = 0; k < 4; ++k) {
            int2 q = int2(id.xy) + o4[k];
            if (PosIn[q].w > 0) { nb += MilkIn[q]; nn += 1; }
        }
        if (nn > 0) h = lerp(h, nb / nn, 0.01);
    }
    // it fades over minutes (soaks in, dries to a thin glaze that is gone); under water it washes off in seconds, rain takes longer
    float wash = (p.z < waterZ ? milkWash : 0.0) + rain * milkWash * 0.06;
    h -= h * saturate((milkFade + wash) * dt);
    // (only a trace is dropped: the front of a running stream takes in a little each step, and cutting that off at 0.004 deleted
    // every stream before it could run)
    if (h < 0.0002) h = 0;
    FilmOut[id.xy] = h;
}
// white liquid put on the skin: a lumpy patch of film around each point, and some thick drops in it. The same for clear water
// (a squirt, PLAN_NEXT_STAGES.md D): its splashes are marked to.w + 10, laid by CSWaterAdd on the water's film as water drops.
void AddSplashes(uint3 id, bool water)
{
    float4 p = PosIn[id.xy];
    if (p.w < 0.99 || splashCount == 0) return;
    float h = FilmOut[id.xy];
    float3 nrm = NrmIn[id.xy].xyz;
    // a stream that lands piece by piece (C2: each piece from where the last part of it landed to where this one did): the pieces
    // overlap at their joins, so they set the film to at least their profile instead of adding to it (added, every join was a knot)
    float chainH = 0;
    for (uint k = 0; k < splashCount; ++k) {
        Splash sp = Splashes[k];
        bool isWater = sp.to.w > 9.5;
        if (isWater != water) continue;
        if (isWater) sp.to.w -= 10.0;
        float3 D = sp.dir.xyz;
        bool jet = dot(D, D) > 0.5;
        // a jet only lands on skin that faces it (not on the far side of a breast, not on the back)
        if (jet && dot(nrm, D) > -0.05) continue;
        bool blob = sp.to.w > 2.5;   // (C2: a lump landing)
        bool rope = sp.to.w > 0.5 && !blob;
        bool chain = sp.to.w > 1.5 && !blob;
        float3 rel = p.xyz - sp.at.xyz;
        float3 ab = rope ? sp.to.xyz - sp.at.xyz : float3(0, 0, 0);
        float3 relP = rel, abP = ab;
        if (jet) {
            // a rope in the air lands where it meets the body: measured across the jet, so it drapes over the curve of a breast
            // instead of cutting through it (a straight line between two points on the skin runs under the skin in between,
            // and only its two ends were left: two blobs instead of one line)
            relP -= D * dot(rel, D);
            abP -= D * dot(ab, D);
        }
        float L = max(length(abP), 1e-3);
        float along = rope ? saturate(dot(relP, abP) / (L * L)) : 0;
        if (jet) {
            // .. near the first skin it meets only (not the arm or the belly far behind it)
            float depth = dot(rel - ab * along, D);
            if (abs(depth) > sp.dir.w) continue;
        }
        float3 q = relP - abP * along;
        // (12-19 review) out of reach before any noise: rr is at most 1.2 at.w and a rope's side wander at most 0.6 at.w
        if (dot(q, q) >= 3.24 * sp.at.w * sp.at.w) continue;
        float rr = sp.at.w;
        float n = WetValueNoise(float2(id.xy) * 0.07 + sp.p.w * 17.0);
        if (blob) {
            // a lump: nearly round, its edge only a little uneven (the ragged patch read as a smear, not a dollop)
            rr *= lerp(0.85, 1.1, WetValueNoise(float2(id.xy) * 0.06 + sp.p.w * 5.0));
        } else if (chain) {
            // (a piece of a landed stream: as thick as the stream was there; it swells a little along the skin, not per piece)
            rr *= lerp(0.85, 1.15, WetValueNoise(float2(id.xy) * 0.05 + 3.7));
        } else if (rope) {
            // a rope is thickest in the middle and thins to its ends, swells and narrows a little along its length (no knots:
            // those looked like paint), and wanders a little to the side
            float s = along * L;
            float swell = WetValueNoise(float2(s * 0.35, sp.p.w * 3.1));
            rr *= lerp(0.45, 1.0, sqrt(sin(3.14159 * along))) * lerp(0.75, 1.2, swell);
            float3 side = normalize(cross(abP, jet ? D : nrm) + 1e-5);
            q -= side * (WetValueNoise(float2(s * 0.12, sp.p.w * 5.7)) - 0.5) * sp.at.w * 1.2;
        } else rr *= lerp(0.55, 1.2, WetValueNoise(float2(id.xy) * 0.2 + sp.p.w * 9.0));   // a splash is never a clean disc
        float x = length(q) / max(rr, 1e-3);
        if (x >= 1) continue;
        // a round cross-section: a liquid rope is round on top (that draws a long highlight along it) and meets the skin at a
        // steep but finite angle (a profile that stands straight up at the edge left a jagged white rim on the texel grid)
        float w = 1 - x * x;
        // skin that the jet only grazes gets a wider but thinner smear (the same liquid over a longer patch); laid at full
        // thickness there, a rope across the top of the breasts became a sheet
        float facing = jet ? lerp(0.4, 1.0, saturate(-dot(nrm, D))) : 1.0;
        if (blob) h += sp.p.x * pow(w, 0.6) * facing;   // (a dome: it stands up from the skin with a fuller top)
        else if (chain) chainH = max(chainH, sp.p.x * w * facing);
        else h += sp.p.x * w * facing * (rope ? 1.0 : lerp(0.6, 1.2, n));
        uint hh = Hash(id.x * 73856093u ^ id.y * 19349663u ^ asuint(sp.p.w) ^ (frame * 83492791u) ^ (k * 2654435761u));
        // thick drops sit in the middle of it (where it lies thickest); on a slope they run down as slow drips
        if (w > 0.6 && RandU(hh) < sp.p.y) {
            uint s;
            Counter.InterlockedAdd(0, 1, s);
            Drop dr;
            dr.pos = float2(id.xy) + 0.5;
            dr.vel = 0;
            dr.vol = sp.p.z * lerp(0.4, 1.6, RandU(hh ^ 0x51ed27u));
            dr.age = 0;
            dr.flags = water ? 2u : 8u;   // (water: a drop like a raindrop; it runs fast and leaves a thin track)
            dr.pad = 1;
            Drops[s % dropCount] = dr;
        }
    }
    FilmOut[id.xy] = max(h, chainH);
}
[numthreads(8, 8, 1)]
void CSMilkAdd(uint3 id : SV_DispatchThreadID) { AddSplashes(id, false); }
[numthreads(8, 8, 1)]
void CSWaterAdd(uint3 id : SV_DispatchThreadID) { AddSplashes(id, true); }

// ---------------------------------------------------------------- 5. spawn
uint NextSlot() { uint s; Counter.InterlockedAdd(0, 1, s); return s % dropCount; }

[numthreads(64, 1, 1)]
void CSSpawn(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= spawnCount) return;
    uint h = Hash(id.x * 7919 + spawnSeed * 104729);
    uint2 t = uint2(h % atlasSize, (h / atlasSize) % atlasSize);
    float4 p = PosIn[t];
    if (p.w < 0.99) return;
    float3 n = NrmIn[t].xyz;
    float cover = DuIn[t].w;
    // (12-19 review) RandU: Rand took these 32-bit seeds through a float and gave 0 for 96 % of them, so every candidate spawned,
    // rain always won over sweat and every drop had the smallest size (h already holds spawnSeed)
    float r1 = RandU(h ^ 0xA511E9B3u), r2 = RandU(h ^ 0x9E3779B9u);
    float vol = 0;
    // rain: skin that faces the sky and is not under cloth
    float pRain = rain * saturate(n.z * 1.2 + 0.1) * (1 - cover);
    // sweat: where the zones are sweaty (L1), anywhere on the skin
    WetZoneValues z = WetSampleZones(p.xyz, blobCount, 0.7);
    float pSweat = sweatRate * saturate(z.sweat * 1.5) * 0.2;   // few seeds: sweat beads grow from them (CSDrops) instead of new specks everywhere
    // film that is thick beads up
    float film = FilmIn[t];
    float pBead = film > beadThreshold ? 0.6 : 0;
    float total = pRain + pSweat + pBead;
    if (r1 * 3.0 >= total) return;
    float pick = r2 * total;
    uint flags = 0;
    float r3 = RandU(h ^ 0x51ED27u);
    if (pick < pRain) {
        if (CountsLast.Load(0) >= rainMax) return;
        vol = lerp(rainVolMin, rainVolMax, r3);
        if (sizeSpread > 0) {
            // rain on skin is not one size: most of what lands is fine spray, now and then a big drop. The radius is skewed to the
            // small end (u^k) and the range opened both ways; at 1 the mean volume stays about the same (16.8 against 16), so the
            // skin gets as much water as before, but the median drop is a quarter of it and one in ten is over twice the old biggest
            float s = saturate(sizeSpread);
            float rLo = pow(rainVolMin, 1.0 / 3.0) * lerp(1.0, 0.55, s);
            float rHi = pow(rainVolMax, 1.0 / 3.0) * lerp(1.0, 1.6, s);
            float rr = lerp(rLo, rHi, pow(r3, lerp(1.0, 2.6, s)));
            vol = lerp(vol, rr * rr * rr, s);
        }
        flags = 2;
    } else if (pick < pRain + pSweat) {
        if (CountsLast.Load(4) >= sweatMax) return;
        vol = lerp(sweatVolMin, sweatVolMax, r3 * r3);
        if (sizeSpread > 0) {   // (test 92) sweat too: mostly fine beads, a few that grow big
            float s = saturate(sizeSpread);
            vol = lerp(vol, lerp(sweatVolMin * 0.5, sweatVolMax * 1.6, pow(r3, 3.0)), s);
        }
        flags = 1;
        if (RandU(h ^ 0x2F6B1Du) < sweatFastShare) flags |= 4;   // now and then one that runs
        // (12-18) it seeps out of the skin: it starts as a point and swells to its size (CSDrops); its size waits in flags' top bits
        if (sweatSeep > 0 && vol > 0.2) {
            flags |= min((uint)(vol * 1000.0), 65535u) << 16;
            vol = 0.18;
        }
    } else {
        if (CountsLast.Load(0) >= rainMax) return;
        vol = clamp(film * 18.0, rainVolMin, rainVolMax);
        vol *= lerp(1.0, lerp(0.5, 1.7, r3 * r3), saturate(sizeSpread));   // (test 92) a film does not bead up in one size either
        flags = 2;
    }
    uint s = NextSlot();
    Drop d;
    d.pos = float2(t) + 0.5;
    d.vel = 0;
    d.vol = vol;
    d.age = 0;
    d.flags = flags;
    d.pad = lerp(0.5, 1.5, r1 * 3.0 / max(total, 1e-3));   // how fast this bead grows
    Drops[s] = d;
}

// ---------------------------------------------------------------- 6. drops: stick or slide, leave a trail, dry
float DropRadius(float vol) { return pow(max(vol, 0), 1.0 / 3.0); }
// a drop on skin spreads: its contact patch is wider than a ball of the same water
float DropBase(float vol) { return 1.35 * DropRadius(vol); }

// (test 92, the user: "the drops are all about the same size and shape; think of real water and how liquid moves") a drop's
// outline on the skin. The same here and in WetFall.hlsl (VSBead), so a round bead stands on its own relief: keep the two equal.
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

[numthreads(64, 1, 1)]
void CSDrops(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= dropCount) return;
    // (12-19 review) the gain is taken (and cleared) before a dead drop returns: water merged into a drop that merged on itself in the
    // same pass sat in its slot and popped into the next drop born there. A drop born this step (age 0) does not take an old gain
    uint gain = Gain[id.x];
    Gain[id.x] = 0;
    Drop d = Drops[id.x];
    if (d.vol <= 0) return;
    if (d.age > 0) d.vol += gain / kDepositScale;
    int2 t = int2(d.pos);
    float4 f = ForceIn[t];
    if (f.w <= 0) { d.vol = 0; Drops[id.x] = d; return; }
    float r = DropRadius(d.vol);
    float g = length(gravity.xyz) + 1;
    float aT = length(f.xy) / g * length(DuIn[t].xyz) ;   // along the surface, in g (texel units back to world)
    bool milk = (d.flags & 8) != 0;   // the white liquid (it wins over the other kinds: a drop that took some in is white)
    bool sweaty = !milk && (d.flags & 1) != 0;
    float pin = milk ? milkPin : (sweaty ? sweatPin : rainPin);
    float speed = milk ? milkSlide : (sweaty ? sweatSlide : rainSlide);
    float creep = milk ? milkCreep : (sweaty ? sweatCreep : rainCreep);
    if (!milk && (d.flags & 4)) { speed *= sweatFastMul; pin *= 0.7; }
    // contact-line pinning: a drop slides when its weight along the surface beats the hold of its edge (~ contact radius);
    // a held drop on a slope still creeps slowly (it keeps being fed and its edge gives way bit by bit)
    // (12-18 the user: lying down in a scene the drops piled up on the chest and the belly - flat skin facing up has almost no
    // pull along it, so they stayed, sweat beads kept growing and the ones that touched merged. 「ある程度大きくなったら外側に流れやすくする」)
    // A drop past a size (sweat 3x its biggest new bead, rain 2x) holds less at its edge and feels at least some pull, so it runs
    // off the way the skin falls away (out to the side), leaving its trail; at twice that size fully
    float big = 0;
    [branch] if (bigFlow > 0 && !milk) {
        float vBig = sweaty ? sweatVolMax * 3.0 : rainVolMax * 2.0;
        big = saturate((d.vol - vBig) / max(vBig, 1e-3)) * saturate(bigFlow);
        pin *= 1.0 - 0.8 * big;
        aT = max(aT, 0.5 * big);
    }
    float slideBy = DropBase(d.vol) * saturate(aT) - pin;
    float2 target = 0;
    if (length(f.xy) > 1e-3 || big > 0) {
        // (on skin exactly level there is no way down: a big one goes its own way)
        float ra = Rand(uint2(id.x, 123)) * 6.2831853;
        float2 dir = length(f.xy) > 1e-3 ? normalize(f.xy) : float2(cos(ra), sin(ra));
        // no two drops take the same way down: each leans a little to one side and meanders as it goes
        // (skin is not even: pores, fine hair and dry patches turn a drop aside)
        float lean = Rand(uint2(id.x, 77)) - 0.5;
        float2 seed = float2(Rand(uint2(id.x, 3)), Rand(uint2(id.x, 11))) * 64.0;
        float mea = WetValueNoise(d.pos * 0.06 + seed) - 0.5 + 0.5 * (WetValueNoise(d.pos * 0.17 + seed.yx) - 0.5);
        float ang = (lean * 0.9 + mea * 1.9) * wander;
        // now and then one goes its own way: a wide swing to one side that changes slowly along the path
        if (Rand(uint2(id.x, 91)) < 0.12)
            ang += ((lean > 0 ? 0.55 : -0.55) + (WetValueNoise(d.pos * 0.02 + seed) - 0.5) * 1.8) * wander;
        ang = clamp(ang, -0.95, 0.95);   // at most about 55 degrees off the way down
        float sa, ca;
        sincos(ang, sa, ca);
        dir = float2(dir.x * ca - dir.y * sa, dir.x * sa + dir.y * ca);
        float creepV = creep * saturate(aT - 0.04) * saturate(DropBase(d.vol) / max(pin, 0.1));
        [branch] if (slipSoft > 0) {
            // (test 105, the user: "the drops move choppily") no step between held and sliding: the sliding speed grows smoothly
            // from the hold (a soft max of 0 and slideBy), and a drop never goes slower than its creep
            float w = 0.6 * saturate(slipSoft);
            float sb = w * log(1 + exp(clamp(slideBy / w, -20.0, 20.0)));
            target = dir * max(creepV, speed * sb * (0.4 + 0.6 * saturate(aT)));
        }
        else if (slideBy > 0) target = dir * speed * slideBy * (0.4 + 0.6 * saturate(aT));
        else target = dir * creepV;
    }
    d.vel = lerp(d.vel, target, saturate(dt * 8.0));
    float2 np = d.pos + d.vel * dt;
    float2 p0 = d.pos, p1 = np;   // this step's path (before a seam jump)
    float moved = length(np - d.pos);
    uint cool = (d.flags >> 8) & 0xFF;   // steps left before this drop may cross a seam again
    if (cool > 0) d.flags = (d.flags & ~0xFF00u) | ((cool - 1) << 8);
    float4 fn = ForceIn[int2(np)];
    if (fn.w <= 0) {
        // the edge of a UV island: carry on at the same place on the body, on the other side of the seam
        uint tw = 0xFFFFFFFF;
        float bestD = 1e9;
        if (cool == 0) {
            for (int sy = -2; sy <= 2; ++sy)
            for (int sx = -2; sx <= 2; ++sx) {
                int2 tq = int2(d.pos) + int2(sx, sy);
                if (any(tq < 0) || any(tq >= (int)atlasSize)) continue;   // (12-19 review: off the atlas reads 0, texel 0,0)
                uint c = TwinIn[tq];
                float dd = sx * sx + sy * sy;
                if (c != 0xFFFFFFFF && dd < bestD) { bestD = dd; tw = c; }
            }
        }
        if (tw != 0xFFFFFFFF) {
            int2 q = int2(tw & 0xFFFF, tw >> 16);
            float4 fq = ForceIn[q];
            float sp = length(d.vel);
            np = float2(q) + 0.5;
            d.vel = length(fq.xy) > 1e-3 ? normalize(fq.xy) * sp : float2(0, 0);
            d.flags = (d.flags & ~0xFF00u) | (30u << 8);
        } else { d.vel = 0; np = d.pos; moved = 0; }   // an open edge (neck, wrist): stop
    }
    d.pos = np;
    // a trail: a sliding drop leaves some water behind
    if (moved > 0 && slideBy > 0) {   // a creeping drop keeps its water; a sliding one leaves a trail
        float left = min(d.vol * 0.5, (milk ? milkTrail : (sweaty ? sweatTrail : rainTrail)) * moved * r);
        d.vol -= left;
        // laid down all along the path, a few texels wide: a continuous wet track, not a row of dots
        int n = clamp((int)ceil(moved * 1.5), 1, 24);
        int hw = milk ? (int)clamp(ceil(DropBase(d.vol) * 0.5), 1, 5) : (int)clamp(ceil(r * 0.6), 1, 3);   // (a white track is about as wide as the drip's tail)
        float2 dirn = normalize(p1 - p0 + float2(1e-5, 0));
        float2 side = float2(-dirn.y, dirn.x);
        float per = left / n / (hw + 1.0);
        [loop] for (int k = 0; k < n; ++k) {
            float2 q = lerp(p0, p1, (k + 0.5) / n);
            [loop] for (int j = -hw; j <= hw; ++j) {
                int2 tq = int2(q + side * j);
                if (ForceIn[tq].w <= 0) continue;
                uint amt = (uint)(per * (1.0 - abs(j) / (hw + 1.0)) * kDepositScale);
                if (milk) InterlockedAdd(MilkDeposit[tq], amt);   // a white track
                else {
                    InterlockedAdd(Deposit[tq], amt);
                    // (12-18) the shining streak: the middle of the track full, its sides less; a bigger drop a stronger one
                    if (trailOn > 0 && abs(j) <= max(hw - 1, 0)) {
                        float sv = saturate(0.55 + 0.15 * r) * (1.0 - abs(j) / (hw + 1.0));
                        InterlockedMax(TrailMark[tq], (uint)(sv * 65535.0));
                    }
                }
            }
        }
    }
    // falls off: pulled away from the skin (underside, a flick) and heavy enough -> a drop in the world (L4)
    if (!milk && f.z > detach / max(r, 0.5)) {   // (the white liquid clings; what drips from it is the strands' work)
        if (r >= fallMinRadius && fallCount > 0) {
            uint s;
            Counter.InterlockedAdd(4, 1, s);
            Fall fl;
            fl.pos = PosIn[t].xyz + NrmIn[t].xyz * 0.3;
            fl.size = min(r * texelWorld * 0.5, 0.16);
            fl.vel = PrevVelIn[t].xyz;   // (bound to this step's texel velocity) it leaves with the skin's motion
            fl.life = 6.0;
            Falls[s % fallCount] = fl;
        }
        d.vol = 0;
    }
    // (12-18) a sweat bead seeping out: from a point to its size over sweatSeep seconds, then as any other
    if (sweaty && (d.flags >> 16) != 0) {
        float want = (float)(d.flags >> 16) / 1000.0;
        d.vol += (want - 0.18) / max(sweatSeep, 0.1) * dt;
        if (d.vol >= want || sweatSeep <= 0) d.flags &= 0xFFFFu;
    }
    // a sweat bead keeps growing while the body sweats (the pore under it keeps giving)
    if (sweaty) d.vol += sweatRate * sweatGrow * d.pad * dt * (length(d.vel) < 1.0 ? 1.0 : 0.35) * (1.0 - big);   // (12-18) a big one grows no more
    d.vol = min(d.vol, milk ? milkVolMax : (sweaty ? sweatVolMax * 14.0 : rainVolMax * 8.0));
    if (milk) {
        // fades over minutes; under water it washes off in seconds, rain takes longer
        float wash = (PosIn[t].z < waterZ ? milkWash : 0.0) + rain * milkWash * 0.06;
        d.vol -= d.vol * saturate((milkFade + wash) * dt);
    }
    // a rain drop that sits still spreads into the skin's film and is gone in a few seconds (no drops frozen in place)
    if (!sweaty && !milk && length(d.vel) < 0.3) {
        float soak = min(d.vol, stillDry * dt * (0.5 + r));
        // (test 93) with many small drops (sizeSpread) a small one soaked in as fast as a big one and was gone in a second or two,
        // so the fine drops never showed: now each lasts about as long as a big one (a fine droplet clings for seconds)
        // (test 95) the user: too many drops stayed put. How long they stay is now a setting (fluidSmallStay): between as fast as
        // a big one (0) and as long as a big one (1)
        soak *= lerp(1.0, pow(min(1.0, r * r / 6.25), saturate(smallStay)), saturate(sizeSpread));
        d.vol -= soak;
        InterlockedAdd(Deposit[int2(d.pos)], (uint)(soak * 0.25 * kDepositScale));
    }
    // dries slowly (small drops first)
    d.vol -= evaporate * dt * 0.6 * r * r;
    d.age += dt;
    if (d.vol < 0.15) d.vol = 0;
    if (d.vol > 0) Counts.InterlockedAdd(milk ? 8 : (sweaty ? 4 : 0), 1);
    Drops[id.x] = d;
}

// ---------------------------------------------------------------- 6b. falling drops: gravity, the ground, a small splash
[numthreads(64, 1, 1)]
void CSFall(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= fallCount) return;
    Fall fl = Falls[id.x];
    if (fl.life <= 0) return;
    fl.vel += gravity.xyz * dt;
    fl.pos += fl.vel * dt;
    fl.life -= dt;
    if (fl.pos.z <= floorZ + fl.size) {
        if (fl.life > 0.7 && fl.size > 0.08) {
            // the first hit: the drop breaks into a few small ones that hop
            float a0 = RandU(Hash(id.x) ^ frame * 2654435761u) * 6.2832;   // (12-19 review: RandU, Rand stops changing after ~1M steps)
            float sp = clamp(-fl.vel.z, 20.0, 400.0);
            for (uint k = 0; k < 3; ++k) {
                float a = a0 + k * 2.094;
                Fall sm;
                sm.pos = float3(fl.pos.xy, floorZ + 0.2);
                sm.size = fl.size * 0.45;
                float h = 0.10 + 0.08 * RandU(Hash(id.x * 3 + k) ^ (frame + 5) * 2654435761u);
                sm.vel = float3(cos(a), sin(a), 0) * sp * h + float3(0, 0, sp * (0.18 + h));
                sm.life = 0.7;
                if (k == 0) fl = sm;
                else { uint s; Counter.InterlockedAdd(4, 1, s); Falls[s % fallCount] = sm; }
            }
        } else fl.life = 0;
    }
    Falls[id.x] = fl;
}

// ---------------------------------------------------------------- 7. merge: the bigger drop takes the smaller
uint Pack(float vol, uint idx) { return (min((uint)(vol * 64.0), 0xFFFFu) << 16) | (idx & 0xFFFFu); }

[numthreads(64, 1, 1)]
void CSMergeMark(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= dropCount) return;
    Drop d = Drops[id.x];
    if (d.vol <= 0) return;
    InterlockedMax(Occupancy[int2(d.pos)], Pack(d.vol, id.x));
}
[numthreads(64, 1, 1)]
void CSMerge(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= dropCount) return;
    Drop d = Drops[id.x];
    if (d.vol <= 0) return;
    float r = DropBase(d.vol);
    int reach = (int)ceil(r * 2.0);
    uint mine = Pack(d.vol, id.x);
    uint best = mine;
    for (int y = -reach; y <= reach; ++y)
    for (int x = -reach; x <= reach; ++x) {
        uint o = Occupancy[int2(d.pos) + int2(x, y)];
        if (o == 0 || o <= best) continue;
        uint other = o & 0xFFFFu;
        float rr = DropBase((o >> 16) / 64.0);
        if (length(float2(x, y)) <= (r + rr) * 0.75) best = o;
    }
    if (best != mine) {
        InterlockedAdd(Gain[best & 0xFFFFu], (uint)(d.vol * kDepositScale));
        if (d.flags & 8) InterlockedOr(Drops[best & 0xFFFFu].flags, 8u);   // white liquid in it: the bigger drop is white now
        d.vol = 0;
        Drops[id.x] = d;
    }
}

// ---------------------------------------------------------------- 8. splat and compose
[numthreads(64, 1, 1)]
void CSSplat(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= dropCount) return;
    Drop d = Drops[id.x];
    if (d.vol <= 0) return;
    if (d.flags & 8) {
        // a white drip: a round head with a tail that thins out behind it into the track it leaves (one body of liquid, not a
        // white pebble on a faint line). The tail points up the way it came (while it sits still: the way it creeps from).
        // Its height matches a fresh rope's middle, so the head is as milky as the rope it fell from, and the tail fades like the track.
        float rh = DropBase(d.vol) * 0.95;
        float vl = length(d.vel);
        float2 dw = vl > 1e-3 ? d.vel / vl : float2(0, 1);
        float tail = rh * lerp(2.2, 4.0, saturate(vl / 6.0));   // longer while it runs
        int reachM = (int)min(ceil(rh + tail), 28);
        // its top: as high as a fresh rope's middle for a small drip, and higher for a big gob (test 73: a hard limit of 1 made every
        // gob over about 7 texels flat on top, and a flat top has no shading; now it bends over softly towards 2)
        float top = rh * dropHeight * 0.5;
        top = top <= 0.8 ? top : 0.8 + 1.2 * (1.0 - exp(-(top - 0.8) / 1.2));
        [loop] for (int y = -reachM; y <= reachM; ++y)
        [loop] for (int x = -reachM; x <= reachM; ++x) {
            float2 q = float2(int2(d.pos) + int2(x, y)) + 0.5 - d.pos;
            float al = dot(q, dw), ac = dot(q, float2(-dw.y, dw.x));
            float hg = 0;
            if (al >= 0) {
                // the head: a little flattened against the skin's front (it sags) but round
                float dd = (al * al * 1.15 + ac * ac) / (rh * rh);
                if (dd < 1) hg = (1 - dd);
            } else {
                // the tail: from the head's full width it narrows to the track's width, and thins
                float b = saturate(-al / tail);
                float w = rh * lerp(0.78, 0.42, sqrt(b)) * (1 + 0.22 * saturate(1 - b * 6.0));   // (a little neck behind the head: the head bulges)
                float dd = (ac * ac) / (w * w) + (b > 0.98 ? 1 : 0);
                if (dd < 1) hg = (1 - dd) * lerp(1.0, 0.3, b);
            }
            if (hg <= 0) continue;
            InterlockedMax(MilkSplat[int2(d.pos) + int2(x, y)], asuint(hg * top));
        }
        return;
    }
    if (shapeVary > 0) {
        // (test 92) each drop its own outline (WetShapeOf): an oval or a tear of the same water, with a ragged edge
        WetDropShape sh = WetShapeOf(id.x, d.vel, d.vol, shapeVary);
        float rb = DropBase(d.vol) * 1.1;
        float rc = rb * rsqrt(0.5 * (sh.sF + sh.sB));   // across: narrower as it gets longer (the same water)
        float2 side = float2(-sh.dir.y, sh.dir.x);
        int reachS = (int)min(ceil(rc * max(sh.sF, sh.sB) * 1.15 + 1), 24);
        [loop] for (int y = -reachS; y <= reachS; ++y)
        [loop] for (int x = -reachS; x <= reachS; ++x) {
            float2 q = float2(int2(d.pos) + int2(x, y)) + 0.5 - d.pos;
            float al = dot(q, sh.dir), ac = dot(q, side);
            float th = (abs(al) + abs(ac)) > 1e-6 ? atan2(ac, al) : 0;   // (12-19 review: atan2(0,0) is NaN, a pit at a still bead's middle)
            float edge = 1.0 + sh.rag.x * cos(2.0 * th + sh.rag.y) + sh.rag.z * cos(3.0 * th + sh.rag.w);
            float s = al >= 0 ? sh.sF : sh.sB;
            float back = al < 0 ? saturate(-al / (rc * sh.sB)) : 0;
            float rr = rc * edge * (1.0 - 0.4 * back * saturate(sh.sB - 1.2));   // a long tail narrows
            float a2 = al / s;
            float dd = (a2 * a2 + ac * ac) / (rr * rr);
            if (dd >= 1) continue;
            float hgt = sqrt(1 - dd) * rr * dropHeight * (1 - 0.45 * back * saturate(sh.sB - 1.2));
            InterlockedMax(SplatOut[int2(d.pos) + int2(x, y)], asuint(hgt));
        }
        return;
    }
    float r = DropBase(d.vol) * 1.1;
    float sp = length(d.vel);
    float2 dir = sp > 1 ? d.vel / sp : float2(0, 1);
    float stretch = sp > 1 ? 1 + min(sp * 0.05, 3.0) : 1;   // a drop that runs is long: a head and a tail behind it
    int reach = (int)min(ceil(r * stretch), 24);
    [loop] for (int y = -reach; y <= reach; ++y)
    [loop] for (int x = -reach; x <= reach; ++x) {
        float2 q = float2(int2(d.pos) + int2(x, y)) + 0.5 - d.pos;
        float al = dot(q, dir), ac = dot(q, float2(-dir.y, dir.x));
        float back = al < 0 ? saturate(-al / (r * stretch)) : 0;
        if (al < 0) al /= stretch;
        float rr = r * (1 - 0.45 * back);   // the tail narrows
        float dd = (al * al + ac * ac) / (rr * rr);
        if (dd >= 1) continue;
        float hgt = sqrt(1 - dd) * rr * dropHeight * (1 - 0.5 * back);
        InterlockedMax(SplatOut[int2(d.pos) + int2(x, y)], asuint(hgt));
    }
}
Texture2D<uint> SplatIn : register(t9);
// the white liquid's height at a texel, roughly (compose's formula without its small blur and lumps): what lies round a texel,
// for the shade a thick lump casts on the skin next to it
float MilkNear(int2 p)
{
    float f = MilkIn[p];
    float raw = f * milkFilmShow;
    return max(asfloat(MilkSplatIn[p]), smoothstep(0.003, 0.02, f) * 0.05 + raw / (1.0 + raw * 0.3));
}
[numthreads(8, 8, 1)]
void CSCompose(uint3 id : SV_DispatchThreadID)
{
    float film = FilmIn[id.xy];
    float drop = asfloat(SplatIn[id.xy]);
    // the white liquid: its drops and its film (a smear reads as a thin raised layer)
    // (a raised layer: its height keeps the rope's rounded cross-section and the beads along it instead of a flat cap)
    // (read through a small blur: the film moves texel by texel and its outline would show the texel grid as a frayed edge)
    float mf = 0;
    [unroll] for (int by = -1; by <= 1; ++by)
    [unroll] for (int bx = -1; bx <= 1; ++bx)
        mf += MilkIn[int2(id.xy) + int2(bx, by)] * ((bx == 0 ? 2.0 : 1.0) * (by == 0 ? 2.0 : 1.0) / 16.0);
    // a thick liquid does not lie flat: it gathers in lumps and beads with thin necks between (a pattern fixed on the skin, so
    // the lumps stay where they are while it slowly runs); thin smears stay smooth
    // (only broad swells: fine lumps looked like brush strokes in thick paint; a liquid's surface is smooth)
    float lump = 0.7 * WetValueNoise(float2(id.xy) * 0.045) + 0.3 * WetValueNoise(float2(id.xy) * 0.09 + 7.3);
    float thick = saturate(mf * 10.0);
    // where it meets the skin it stands up (surface tension): a small step at the edge instead of fading to nothing, so the
    // outline is crisp and catches the light
    float lip = smoothstep(0.003, 0.02, mf) * 0.05;
    float raw = mf * milkFilmShow * lerp(1.0, lerp(0.85, 1.15, lump), thick);   // (linear: a thin smear stays low and clear, only a rope reads thick)
    // (a soft limit: a hard one cut the thick middle flat, and a flat top has nothing to shade)
    // the white drops through the same small blur (drawn on the texel grid their round tops came out faceted)
    float ms = 0;
    [unroll] for (int cy = -1; cy <= 1; ++cy)
    [unroll] for (int cx = -1; cx <= 1; ++cx)
        ms += asfloat(MilkSplatIn[int2(id.xy) + int2(cx, cy)]) * ((cx == 0 ? 2.0 : 1.0) * (cy == 0 ? 2.0 : 1.0) / 16.0);
    float milk = max(ms, lip + raw / (1.0 + raw * 0.3));
    // (test 73) the skin right round a thick lump is in its shade: how much more liquid lies around (two rings, 4 and 9 texels
    // out) than here. Only round thick lumps (a thin rope or smear gives next to nothing: the grey outline of tests 45-46), soft
    // and wide, never a line. The skin shader darkens with it (WetGame row 26.w).
    float near = 0, far = 0;
    [unroll] for (int k = 0; k < 8; ++k) {
        float a = (k + 0.5) * 0.785398;
        near += MilkNear(int2(id.xy) + int2(round(float2(cos(a), sin(a)) * 4.0)));
    }
    [unroll] for (int k2 = 0; k2 < 12; ++k2) {
        float a = k2 * 0.523599;
        far += MilkNear(int2(id.xy) + int2(round(float2(cos(a), sin(a)) * 9.0)));
    }
    // (the far ring weighs more: a shade that fades out over some 8 texels, not a band of 2 or 3 along the edge)
    float around = near / 8.0 * 0.4 + far / 12.0 * 0.6;
    float contact = saturate((around - milk) * smoothstep(0.05, 0.35, around) * 0.5);
    MilkHeightOut[id.xy] = float2(milk, contact);
    // (12-18) a streak where a drop ran lately: it stands a little over the film (so it shows on skin wet all over too) and
    // fades over trailSeconds; faded here, each texel its own (no neighbour read: the pass writes them)
    float trail = 0;
    [branch] if (trailOn > 0) {
        float tv = TrailRW[id.xy] / 65535.0;
        tv = max(0.0, tv - trailFade * dt);
        TrailRW[id.xy] = (uint)(tv * 65535.0);
        trail = smoothstep(0.0, 1.0, tv) * trailHeight * saturate(trailOn);
    }
    float hOut = max(max(drop, min(film * 4.0, 0.5) + trail), milk);
    [branch] if (flowView > 0.5) {
        // (test 105) check view (debugView 12 shows x * 3 in red): 1 = how much of the way down along the skin is sideways
        // (0 on a hanging arm), 2 = how far the film's step is off the way down (0..90 degrees -> 0..1)
        float4 fc = ForceIn[id.xy];
        float3 du = DuIn[id.xy].xyz, dv = DvIn[id.xy].xyz;
        float v = 0;
        // 3 = lines of equal height from where the water thinks this skin is (every 3 game units): on the real body they must lie
        // level on screen; where they do not, the water's picture of the body is off
        if (flowView > 2.5) { float4 pz = PosIn[id.xy]; v = (pz.w > 0 && frac(pz.z / 3.0) < 0.3) ? 1.0 : 0.0; }
        else if (fc.w > 0 && length(fc.xy) > 1e-3) {
            float3 w = du * fc.x + dv * fc.y;
            if (flowView < 1.5) v = length(w.xy) / max(length(w), 1e-6);
            else {
                float2 dir = normalize(fc.xy);
                int2 off = clamp(int2(round(dir * 1.3)), -1, 1);
                if (off.x == 0 && off.y == 0) off = int2(round(dir * 1.4142));
                float3 ws = du * off.x + dv * off.y;
                v = acos(saturate(dot(normalize(ws), normalize(w)))) / 1.5708;
            }
        }
        hOut = v / 3.0;
    }
    HeightOut[id.xy] = float2(hOut, saturate(DuIn[id.xy].w));   // a thin track still reads as a wet line
}
