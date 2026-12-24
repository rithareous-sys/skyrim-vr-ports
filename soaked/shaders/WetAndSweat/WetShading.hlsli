// SPDX-License-Identifier: GPL-3.0-or-later
// WetMod L2: the look of wet / sweaty skin, wet cloth and see-through cloth.
// Shared by the game (through the shader hub) and WetSim. Engine independent: the host gives the material and the zone data,
// these functions change the material. Nothing here samples game textures by itself.
//
// The host may set the registers before including (WET_BLOBS_REG / WET_ZONES_REG, default t22 / t23):
//   WetBlobs: world -> unit space of each zone blob;  WetZones: x skin water, y sweat, z cloth water, w how much cloth covers the zone.
// The host keeps the WetLook values (struct below) in a constant buffer of its own.
#ifndef WET_SHADING_HLSLI
#define WET_SHADING_HLSLI

struct WetBlob
{
    float4 r0;     // ellipsoid: rows of the world -> unit matrix. capsule: r0 = end A (xyz) + radius (w)
    float4 r1;     //                                              r1 = end B (xyz) + 0
    float4 r2;
    uint zone;     // wet::Zone
    uint type;     // 0 ellipsoid, 1 capsule
    uint pad0, pad1;
};

struct WetLook
{
    float sweatGloss;     // how glossy sweat beads are (0..1)
    float sweatBeadScale; // bead pattern scale (UV repeats)
    float sweatAmount;    // global multiplier of the sweat look
    float waterAmount;    // global multiplier of the water look

    float coatRough;      // roughness of the water layer
    float skinDarken;     // how much wet skin darkens (0..1)
    float clothDarken;    // how much wet cloth darkens (0..1)
    float clothSaturate;  // colour boost of wet cloth

    float seeWet;         // see-through strength from water (0..1)
    float seeDry;         // see-through of thin cloth when dry (0..1)
    float seeMax;         // never more than this (wet cloth is never fully clear)
    float useWfr;         // 1 = use the WFR sweat textures when bound

    float flush;          // body heat flush (redness) strength
    float heat;           // body heat 0..1 (global for the actor)
    float debugView;      // 0 off, 1 zone, 2 skin water, 3 sweat, 4 cloth water, 5 see-through, 6 fabric mask
    float unevenness;     // 0 = an even film .. 1 = patchy: sweat gathers in places, runs in streaks, pools in creases

    float patchScale;     // size of the patches (UV repeats over the body, ~3..12)
    float poolAmount;     // how much water gathers in creases and hollows (0..1)
    float wfrGain;        // how strongly the WFR sweat texture shapes the sheen (0..2)
    float streak;         // how much water runs in vertical streaks (0..1)

    float edgeSoft;       // 0 = sharp wet / dry edges .. 1 = long gradients (zones, waterline, cloth)
    float soakZ;          // world height of the line the body was in water up to (per actor)
    float soakAmount;     // how wet that part still is (0 = dried)
    float soakBand;       // half width of the gradient around that line (game units)

    float wfrGainCloth;   // how strongly the WFR texture shows on wet cloth (weaker than skin by default)
    float rainLo, rainHi; // water on skin: the look goes from rainLo (just wet) to rainHi (soaked) as the water builds up
    float sweatLo;        // sweat: from sweatLo (just starting) ..

    float sweatHi;        // .. to sweatHi (drenched)
    float clothSpots;     // 0 = cloth gets wet evenly .. 1 = rain shows as spots that grow and join
    float spotSize;       // size of those spots (1 = about 1.5 game units across)
    float seeColored;     // how much of a thin item's see-through survives dark or strongly dyed cloth (0 = only pale cloth goes clear)

    float fill;           // thick water fills the pores: its surface is the smooth one, not the skin's fine relief (0 = off .. 1)
    float underSpec;      // how much of the skin's own shine is left under a full film of water (water and skin bend light almost alike)
    float coatBoost;      // strength of the water layer's highlight and reflections (1 = plain Fresnel .. 2 = the look so far)
    float clothCling;     // wet cloth: 0 = an even glossy layer when soaked (the look so far) .. 1 = broken up by the weave, it shines
                          // where the soaked cloth lies on the skin and stays dull where it hangs loose

    float time;           // seconds, in the game's time (the host counts; drops on cloth move with it)
    float rainNow;        // 0..1 how hard rain falls on the actor now (the host lets it fade for some seconds after the rain)
    float clothDrops;     // rain shows on cloth as drops (0 = off .. 1)
    float dropLens;       // how strongly a drop works as a lens: bright on its side away from the light (0 = off, 1 = default)

    float seeSweat;       // sweat under thin cloth makes it cling and show the skin, before the cloth looks wet (0 = off .. 1 = as soaked cloth .. 2)
    float hairWet;        // wet hair: 0 = off .. 1 (darker, clumped, tighter highlights)
    float seeSkin;        // light thin cloth that is wet and clings takes the skin's colour (0 = off .. 1 = default 0.6 .. 1.5)
    float faceShine;      // the shine of sweat and water on the face and head: 0 = none .. 1 = as the body

    float4 skinTint;      // rgb: the actor's skin colour (linear, the average of its body texture); a: 1 when known
    float seeBlush;       // (12-19, the user) the skin's warmth through white cloth not yet clear: a little always, more as the body heats (0 .. 3)
};

#ifndef WET_BLOBS_REG
#define WET_BLOBS_REG t22
#endif
#ifndef WET_ZONES_REG
#define WET_ZONES_REG t23
#endif
StructuredBuffer<WetBlob> WetBlobs : register(WET_BLOBS_REG);
StructuredBuffer<float4> WetZones : register(WET_ZONES_REG);
// where this actor's blobs and zones start in those buffers (the game keeps every tracked actor in them; WetSim has one)
#ifndef WET_BLOB_BASE
#define WET_BLOB_BASE 0
#endif
#ifndef WET_ZONE_BASE
#define WET_ZONE_BASE 0
#endif

// ---------------------------------------------------------------- hashing / noise
float WetHash12(float2 p)
{
    float3 p3 = frac(float3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.x + p3.y) * p3.z);
}
float2 WetHash22(float2 p)
{
    float3 p3 = frac(float3(p.xyx) * float3(0.1031, 0.1030, 0.0973));
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.xx + p3.yz) * p3.zy);
}
float WetValueNoise(float2 p)
{
    float2 i = floor(p), f = frac(p);
    float2 u = f * f * (3 - 2 * f);
    return lerp(lerp(WetHash12(i), WetHash12(i + float2(1, 0)), u.x), lerp(WetHash12(i + float2(0, 1)), WetHash12(i + float2(1, 1)), u.x), u.y);
}
float WetFbm2(float2 p)
{
    return 0.62 * WetValueNoise(p) + 0.38 * WetValueNoise(p * 2.03 + 17.1);
}
float WetFbm(float2 p)
{
    float a = 0.5, s = 0;
    [unroll] for (int i = 0; i < 4; ++i) { s += a * WetValueNoise(p); p = p * 2.03 + 17.1; a *= 0.5; }
    return s;
}
// (moved up 2026-12-13: the skin's streaks use them too)
float3 WetHash33(float3 p)
{
    p = frac(p * float3(0.1031, 0.1030, 0.0973));
    p += dot(p, p.yxz + 33.33);
    return frac((p.xxy + p.yxx) * p.zyx);
}
// a fine uneven pattern that stays on the garment (3D value noise, two sizes): where the water bridges the weave and where not
// (12-19, the user after test 147: the patches looked lopsided, "丸く＋縁を少し柔らかく") value noise keeps the grid's square
// corners; turned off the axes (an orthonormal turn), its patches come out round
float3 WetTurn(float3 p)
{
    return float3(0.80 * p.y + 0.60 * p.z, -0.80 * p.x + 0.36 * p.y - 0.48 * p.z, -0.60 * p.x - 0.48 * p.y + 0.64 * p.z);
}

float WetNoise3(float3 p)
{
    float3 i = floor(p), f = frac(p);
    f = f * f * (3 - 2 * f);
    float a = lerp(lerp(WetHash33(i).x, WetHash33(i + float3(1, 0, 0)).x, f.x), lerp(WetHash33(i + float3(0, 1, 0)).x, WetHash33(i + float3(1, 1, 0)).x, f.x), f.y);
    float b = lerp(lerp(WetHash33(i + float3(0, 0, 1)).x, WetHash33(i + float3(1, 0, 1)).x, f.x), lerp(WetHash33(i + float3(0, 1, 1)).x, WetHash33(i + float3(1, 1, 1)).x, f.x), f.y);
    return lerp(a, b, f.z);
}
// interleaved gradient noise (Jimenez), animated per frame: the same pattern in every pass that uses the same pixel
float WetIGN(float2 pixel, uint frame)
{
    pixel += 5.588238 * float(frame % 64);
    return frac(52.9829189 * frac(0.06711056 * pixel.x + 0.00583715 * pixel.y));
}

// ---------------------------------------------------------------- zones
// weight of a blob at a world position (1 at the centre, ~0.05 at its surface with k = 3; a smaller k = softer edges between zones)
float WetBlobWeight(WetBlob b, float3 p, float k)
{
    float d2;
    if (b.type == 1) {
        float3 a = b.r0.xyz, c = b.r1.xyz;
        float3 ab = c - a;
        float t = saturate(dot(p - a, ab) / max(dot(ab, ab), 1e-6));
        float3 q = a + ab * t;
        float d = length(p - q) / max(b.r0.w, 1e-3);
        d2 = d * d;
    } else {
        float3 u = float3(dot(b.r0.xyz, p) + b.r0.w, dot(b.r1.xyz, p) + b.r1.w, dot(b.r2.xyz, p) + b.r2.w);
        d2 = dot(u, u);
    }
    return exp(-k * d2);
}

struct WetZoneValues
{
    float skin, sweat, cloth, outer;   // outer: the part of the cloth's water that came from outside (rain, a swim)
    uint zone;  // strongest zone (debug)
};

WetZoneValues WetSampleZones(float3 posW, uint blobCount, float edgeSoft)
{
    float k = lerp(3.0, 0.55, saturate(edgeSoft));
    WetZoneValues r = (WetZoneValues)0;
    float wsum = 0, wbest = 0;
    float4 acc = 0;
    for (uint i = 0; i < blobCount; ++i) {
        WetBlob b = WetBlobs[WET_BLOB_BASE + i];
        float w = WetBlobWeight(b, posW, k);
        if (w < 1e-4) continue;
        acc += WetZones[WET_ZONE_BASE + b.zone] * w;
        wsum += w;
        if (w > wbest) { wbest = w; r.zone = b.zone; }
    }
    if (wsum > 1e-5) acc /= wsum;
    r.skin = acc.x; r.sweat = acc.y; r.cloth = acc.z; r.outer = acc.w;
    return r;
}

// the effect grows from `lo` to `hi` as the amount builds up (0 stays 0, with a short fade in)
float WetLimit(float v, float lo, float hi) { return lerp(lo, hi, saturate(v)) * smoothstep(0.0, 0.3, v); }
void WetApplyLimits(inout WetZoneValues z, WetLook L)
{
    z.skin = WetLimit(z.skin, L.rainLo, L.rainHi);
    z.sweat = WetLimit(z.sweat, L.sweatLo, L.sweatHi);
}

// the line the body was in water up to: fully wet below, a gradient across the band, dry above (water creeps up a little)
float WetSoakLine(float worldZ, WetLook L)
{
    float band = max(L.soakBand, 0.5);
    return L.soakAmount * (1.0 - smoothstep(L.soakZ - band * 0.6, L.soakZ + band, worldZ));
}

// ---------------------------------------------------------------- sweat beads (procedural; used when no WFR texture)
// returns height 0..1 of round beads, and the slope (d height / d uv) in .yz
float3 WetBeads(float2 uv, float density, float scale)
{
    float2 p = uv * scale;
    float2 cell = floor(p);
    float h = 0;
    float2 g = 0;
    [loop] for (int y = -1; y <= 1; ++y)
    [unroll] for (int x = -1; x <= 1; ++x) {
        float2 c = cell + float2(x, y);
        float2 rnd = WetHash22(c);
        float present = step(1.0 - density, WetHash12(c + 7.7));
        float2 centre = c + 0.15 + 0.7 * rnd;
        float radius = lerp(0.12, 0.42, WetHash12(c + 3.1)) * present;
        float2 dlt = p - centre;
        float dd = dot(dlt, dlt);
        float rr = radius * radius;
        if (dd < rr) {
            float hh = sqrt(1 - dd / rr);
            if (hh > h) { h = hh; g = -dlt / (rr * max(hh, 0.05)); }
        }
    }
    return float3(h, g * scale / max(scale, 1e-3));
}

// ---------------------------------------------------------------- materials
struct WetSurface
{
    float3 albedo;
    float3 N;          // shading normal (world)
    float roughness;   // base layer
    float specular;    // base specular strength (Skyrim style 0..~3)
    float metal;       // 0..1 (PBR) or a guess
    float coat;        // 0..1 water layer on top
    float3 coatN;      // normal of the water layer
    float coatRough;
};

// the white liquid (semen) on the skin: a cloudy layer that lets the skin show through where it is a thin smear and is
// milky white where it lies thick, and it is wet (a glossy layer like water). milk: its height from the water atlas
// (FluidMilk), density: the setting (1 = true to life). Returns how white it made this pixel (for debug views).
float WetMilkSkin(inout WetSurface s, float milk, float density, float slope)
{
    if (milk <= 0.002) return 0;
    // cloudy, not paint: a thin smear is a faint milky veil over the skin that shines (it is wet), it only gets white where it
    // lies thick (a fresh rope is a milky gel: its core hides most of the skin; at only 0.55 it read as clear over the darker
    // skin of a fold)
    // (test 73) by its thickness all the way: thin = see-through, a rope's core milky, a big gob (heights above 1 since test 73)
    // whiter and nearly opaque. The old limit of 70% at a height of 0.9 made every thick part the same flat white.
    float op = min(0.92 * max(density, 0.0) * smoothstep(0.06, 1.1, milk), 0.92);
    float3 white = float3(0.60, 0.59, 0.555);   // (0.40 was darker than lit skin: a thick bead read grey, only its gloss looked white)  // linear: a milky off-white with a little yellow (brighter clips to flat white in the sun)
    s.albedo = lerp(s.albedo, white * lerp(0.88, 1.05, smoothstep(0.1, 1.4, milk)), op);
    // (no darkening of its flanks here: with the rim the water layer darkens too, the edge of a rope read as a grey outline)
    s.roughness = lerp(s.roughness, 0.40, op);
    float wet = saturate(milk * 14.0);   // even a thin smear is glossy
    s.coat = max(s.coat, wet);
    s.coatRough = lerp(s.coatRough, 0.08, wet);
    return op;
}

// how much a pixel looks like fabric (1) rather than metal / leather / buckles (0)
//   colored: 0..1 how far the colour limit is lifted (thin items: a thin navy or black cloth still shows a little of what is under it)
float WetFabricMask(float3 albedo, float specMask, float metal, float colored)
{
    float lum = dot(albedo, float3(0.299, 0.587, 0.114));
    float m = 1.0 - saturate(metal * 1.5);
    m *= 1.0 - smoothstep(0.35, 0.8, specMask);  // shiny = leather / metal
    // dark, strongly dyed cloth takes the light up instead of letting it through: a wet navy skirt does not go clear like a white shirt
    // (white and pale cloth as before; what holds the light back is dye: dark or strongly coloured cloth)
    float mx = max(albedo.r, max(albedo.g, albedo.b)), mn = min(albedo.r, min(albedo.g, albedo.b));
    float dye = smoothstep(0.25, 0.6, (mx - mn) / max(mx, 1e-3));
    float tint = lerp(0.55, 1.0, smoothstep(0.08, 0.55, lum)) * lerp(1.0, 0.15, dye) * lerp(0.3, 1.0, smoothstep(0.1, 0.3, lum));
    m *= lerp(tint, 1.0, saturate(colored));
    return saturate(m);
}

// (2026-12-13) the streaks where water ran down, fixed to the body and long along it: the torso, legs and face up and down,
// an arm (and its hand) along its length. They were made in the body texture's UV, long along its v; but the texture lays the
// arms sideways, so on an arm they ringed it: on a hanging arm the user saw stripes running across it ("looks like stripes").
// posBind: bind-pose position (game units; +Y forward, +Z up, L bones on -X). patchScale: the look's size setting (3 = as before).
float WetStreak3(float3 p, float3 axis, float across, float along)
{
    float3 e1 = normalize(cross(axis, float3(0, 1, 0)));
    float3 e2 = cross(axis, e1);
    float3 c = float3(dot(p, e1) * across, dot(p, e2) * across, dot(p, axis) * along);
    return 0.62 * WetNoise3(c + 3.7) + 0.38 * WetNoise3(c * 2.03 + 17.1);
}
float WetBodyStreaks(float3 posBind, float patchScale)
{
    // about the old size: the body texture is about 127 game units per UV unit
    const float across = patchScale * 0.039, along = patchScale * 0.0047;
    float n = WetStreak3(posBind, float3(0, 0, 1), across, along);
    // the arm at bind (GT Softbody / XPMSE female skeleton, ZoneBlobs.h): shoulder -> wrist, on to the fingertips
    float sx = posBind.x < 0 ? -1.0 : 1.0;
    float3 q = float3(abs(posBind.x), posBind.y, posBind.z);
    const float3 sh = float3(13.0, -5.2, 106.5), wr = float3(28.9, 1.8, 72.8);
    float3 ax = normalize(sh - wr);   // (up the arm: never cancels against the torso's up)
    float t = clamp(dot(q - sh, -ax), 0.0, length(wr - sh) + 12.0);
    float d = length(q - (sh - ax * t));
    float arm = 1 - smoothstep(5.5, 8.5, d);
    [branch] if (arm > 0.001) {
        float3 axS = float3(ax.x * sx, ax.y, ax.z);
        float3 rel = posBind - float3(sh.x * sx, sh.y, sh.z);   // (about the shoulder: the arm's own pattern, not a sheared copy of the torso's)
        n = lerp(n, WetStreak3(rel + 41.3, axS, across, along), arm);
    }
    return n;
}

// skin: water film + sweat beads, uneven but without speckles. Skin does not get darker: wetness shows as shine only.
//   Ngeo: the mesh normal, ao: ambient occlusion (creases, hollows), microSpec: the skin's own specular map (pores),
//   underCloth: 0..1 how much worn cloth lies over this point (the cloth's water reaches the skin only there),
//   wfrSweat / wfrDrops: the WFR _s maps (raw texel values).
void WetSkin(inout WetSurface s, WetZoneValues z, WetLook L, float2 uv, float3 posBind, float3 T, float3 B, float3 Ngeo, float ao, float microSpec, float underCloth,
             float wfrSweat, float wfrDrops, float wfrK)
{
    float water0 = saturate(max(z.skin, z.cloth * saturate(underCloth) * 0.9)) * L.waterAmount;
    float sweat0 = saturate(z.sweat) * L.sweatAmount;
    float U = saturate(L.unevenness);
    float soft = saturate(L.edgeSoft);

    // (12-19 review) the patches' and streaks' noise only on skin that has water or sweat: both only scale water0 / sweat0
    float patch = 0.5, str = 0;
    [branch] if (water0 > 0 || sweat0 > 0) {
        // 1. broad patches (2 octaves only: large soft blotches, no fine mottling)
        patch = WetFbm2(uv * L.patchScale + 11.3);
        patch = saturate((patch - 0.5) * lerp(2.2, 1.4, soft) + 0.5);
        // 2. streaks where water ran down: long, soft, along the body (WetBodyStreaks; the old UV ones ringed the arms)
        str = WetBodyStreaks(posBind, L.patchScale);
        str = smoothstep(0.35, 0.8, str);
    }
    // 3. creases and hollows hold a little more (AO only: the normal map's fine detail made speckles)
    float crease = saturate((1 - ao) * 1.8);

    float sweat = saturate(sweat0 * lerp(1.0, lerp(0.35, 1.45, patch), U) + sweat0 * crease * L.poolAmount * 0.6);
    float water = saturate(water0 * lerp(1.0, lerp(0.55, 1.3, str), U * L.streak) + water0 * crease * L.poolAmount * 0.5);

    // WFR: its _s maps are dark (most texels 0.03..0.1); normalised they shape the sheen, gently (wfrGain).
    // wfrK: how much of it (0 none .. 1; a bool true is 1): the game fades it out up the neck, where the head (no WFR map) meets
    // the body, so the two meet with the same sheen (2026-12-07)
    float wk = L.useWfr > 0.5 ? saturate(wfrK) : 0;
    bool wfr = wk > 0.001;
    float wS = wfr ? saturate((wfrSweat - 0.025) / 0.07) : 0;
    float wD = wfr ? saturate((wfrDrops - 0.025) / 0.08) : 0;

    // beads: only where it is really sweaty or dripping, small and few, so the skin does not look spotted
    float heavy = smoothstep(0.5, 0.95, max(sweat, water));
    float density = heavy * 0.6;
    float3 b1 = 0;
    [branch] if (heavy > 0) {
        b1 = WetBeads(uv, density, L.sweatBeadScale * 1.6);   // (12-19 review: at density 0 it is all 0)
    }
    float bead = b1.x * heavy * 0.45;
    float2 slope = b1.yz * 0.015;
    if (wfr) {
        float specks = max(smoothstep(0.7, 1.0, wS) * saturate(sweat * 1.4), smoothstep(0.6, 1.0, wD) * saturate(water * 1.6)) * saturate(L.wfrGain * 0.6);
        bead = max(bead, specks * wk);
    }

    float film = saturate(water * 1.4 + sweat * 0.6);   // the continuous film: this is what makes skin look wet
    film = lerp(film, film * film * (3 - 2 * film), soft);   // a gentle start and end instead of a line between wet and dry
    float sheen = 1;
    // the sheen follows the WFR pattern; the gain can go above 1 (a deeper contrast between glossy and plain parts)
    // (12-16, test 123, the user: "a line between wet and not wet at the neck") the pattern only adds: its faint parts used to take
    // the sheen down to a quarter, so the body went dull in blotches next to the face (no WFR map) and the neck showed a line
    if (wfr) sheen = lerp(1.0, clamp(1.0 + max(wS - 0.35, 0.0) * 0.9 * L.wfrGain, 1.0, 1.9), wk);
    sheen *= lerp(1.0, lerp(0.9, 1.08, saturate(microSpec)), U);
    s.coat = saturate(max(film * 0.8 * sheen, bead));
    // a damp patch is a soft sheen, a thick film is glassy
    s.coatRough = lerp(L.coatRough * 3.0, L.coatRough, saturate(water * 1.2 + sweat * 0.6));
    // thick water fills the pores and the fine wrinkles: its surface follows the smooth shape (Ngeo), so the highlight on wet
    // skin is one clean shape; a damp film is thin and keeps the skin's relief
    float fillK = saturate(L.fill) * smoothstep(0.25, 0.85, saturate(water * 1.2 + sweat * 0.5));
    float3 Nfill = normalize(lerp(s.N, Ngeo, fillK));
    s.coatN = normalize(Nfill - (T * slope.x + B * slope.y) * bead);
    // optional (default 0): a slight deepening of colour under a thick film
    float dk = L.skinDarken * saturate(water) * saturate(s.coat * 1.4);
    float lum = dot(s.albedo, float3(0.299, 0.587, 0.114));
    s.albedo = lerp(s.albedo, lerp(lum.xxx, s.albedo, 1.1), dk) * (1.0 - dk * 0.3);
    // the skin itself only gets a little smoother: the shine comes from the water layer
    s.roughness = lerp(s.roughness, s.roughness * 0.88, film);
    // WFR works on the skin's own (broad) specular, not only on a sharp water layer: do the same, so its pattern shows over the lit areas
    if (wfr) {
        float k = saturate(film * 1.6) * L.wfrGain * wk;
        // (12-16, test 123) never below the skin's own specular: its faint parts took it down to 0.44 (wfrGain 1.6), dark grey
        // blotches on the neck and the upper chest in the shade, with the face beside them as before
        s.specular *= 1.0 + k * max(wS * 2.6 - 0.35, 0.0);
        s.roughness = lerp(s.roughness, max(s.roughness * 0.6, 0.2), saturate(k * wS));
    }
    // under water the skin's own broad shine nearly goes: light meets water first, and the step from water to skin is small
    // (n 1.33 -> 1.4 reflects a fortieth of air -> 1.4). Sweat is a thin, oily film: it takes much less of it away.
    s.specular *= lerp(1.0, saturate(L.underSpec), saturate(water * 1.3 + sweat * 0.3) * saturate(film * 1.5));
    // Skin under cloth is in the cloth's shade: its water mirrors neither the sky nor the sun. (Seen through thin wet cloth, a
    // shining skin put a white haze over the cloth.)
    float shade = saturate(underCloth);
    s.coat *= 1.0 - 0.9 * shade;
    s.specular *= 1.0 - 0.75 * shade;
    // heat flush
    s.albedo *= lerp(float3(1, 1, 1), float3(1.06, 0.93, 0.92), saturate(L.heat * L.flush));
}

// ---------------------------------------------------------------- cloth

// rain spots on absorbent cloth: where drops landed the cloth is wet; the spots grow and join as the water builds up.
// p: a position fixed to the garment (bind pose, in spot sizes), w: water in the cloth here (0..1)
float WetSpots(float3 p, float w, float soft)
{
    // water wicks along the threads: the spots are not round
    p += 0.16 * sin(p.yzx * 3.1 + 1.7) + 0.09 * sin(p.zxy * 7.3 + 4.1) + 0.05 * sin(p.yxz * 15.7);
    float3 base = floor(p - 0.5);
    float s = 0;
    [loop] for (int k = 0; k < 8; ++k) {
        float3 c = base + float3(k & 1, (k >> 1) & 1, (k >> 2) & 1);
        float3 h = WetHash33(c), h2 = WetHash33(c + 17.3);
        float3 centre = c + 0.25 + 0.5 * h;
        float grow = saturate((w * 1.5 - h2.x * 0.9) / 0.4);   // each spot appears at its own time
        float r = (0.12 + 0.38 * h2.y * h2.y) * grow * (1.0 + 0.5 * w);   // many small, a few large; they spread as the cloth takes more water
        float d = length((p - centre) * float3(1, 1.0 + 0.5 * h2.z, 1));
        if (r > 1e-3) s = max(s, 1 - smoothstep(r * lerp(0.8, 0.05, soft), r * lerp(1.0, 1.35, soft), d));   // a wide soft rim: the damp halo around a spot
    }
    return s;
}

// beads on a surface that does not take the water (metal, leather, shiny cloth): height in x, slope (garment space) in yzw
float4 WetBeads3(float3 p, float density)
{
    float3 base = floor(p - 0.5);
    float4 best = 0;
    [loop] for (int k = 0; k < 8; ++k) {
        float3 c = base + float3(k & 1, (k >> 1) & 1, (k >> 2) & 1);
        float3 h = WetHash33(c + 5.1), h2 = WetHash33(c + 41.7);
        if (h2.x > density) continue;
        float3 centre = c + 0.25 + 0.5 * h;
        float r = 0.12 + 0.2 * h2.y;
        float3 dlt = p - centre;
        float dd = dot(dlt, dlt) / (r * r);
        if (dd < 1) {
            float hh = sqrt(1 - dd);
            if (hh > best.x) best = float4(hh, dlt / (r * max(hh, 0.15)));
        }
    }
    return best;
}

float WetWeave(float3 posBind)
{
    float n = WetNoise3(posBind * 5.0) * 0.6 + WetNoise3(posBind * 1.3 + 17.0) * 0.4;
    return smoothstep(0.3, 0.72, n);
}

// As WetBeads3, but every drop has a life of its own: each cell of the pattern has its own start and its own length of
// life, and a new drop (place, size) each time. A drop lands, sits, and sinks into the cloth: its body of water goes
// (amount), while a wet stain spreads from where it sat and stays for a while (stain). soaked: 0 = cloth that takes the
// water up .. 1 = cloth that is full: there the drop keeps its body nearly to the end.
float4 WetBeads3T(float3 p, float density, float t, float life, float soaked, out float amount, out float stain)
{
    float3 base = floor(p - 0.5);
    float4 best = 0;
    amount = 0;
    stain = 0;
    [loop] for (int k = 0; k < 8; ++k) {
        float3 c = base + float3(k & 1, (k >> 1) & 1, (k >> 2) & 1);
        float3 h0 = WetHash33(c + 91.3);                       // this cell's own clock
        float tt = t / (life * lerp(0.7, 1.5, h0.y)) + h0.x;
        float gen = floor(tt), ph = frac(tt);
        float3 cg = c + gen * float3(17.1, 3.7, 9.3);          // a new drop each time
        float3 h = WetHash33(cg + 5.1), h2 = WetHash33(cg + 41.7);
        if (h2.x > density) continue;
        float3 centre = c + 0.25 + 0.5 * h;
        float r = 0.12 + 0.2 * h2.y;
        float3 dlt = p - centre;
        float dist = length(dlt);
        // the body of water: it lands at once, then sinks in (soaked cloth: it stays)
        float body = smoothstep(0.0, 0.04, ph) * (1.0 - smoothstep(lerp(0.25, 0.8, soaked), lerp(0.55, 1.0, soaked), ph));
        // the stain: it starts under the drop and spreads as the water goes into the cloth, then blends away
        // (water creeps along the threads unevenly: the edge of the stain is not a circle)
        float spread = r * lerp(1.0, 1.9, smoothstep(0.2, 0.6, ph)) * lerp(0.7, 1.3, WetNoise3(dlt / r * 1.7 + cg * 3.1));
        float mark = saturate((1.0 - dist / spread) * 2.5) * smoothstep(0.0, 0.08, ph) * (1.0 - smoothstep(0.82, 1.0, ph));
        stain = max(stain, mark);
        float dd = dist * dist / (r * r);
        if (dd < 1) {
            float hh = sqrt(1 - dd);
            if (hh * body > best.x * amount) { best = float4(hh, dlt / (r * max(hh, 0.15))); amount = body; }
        }
    }
    return best;
}

// Rain on cloth as drops, from a pattern in time (no simulation: it works on every garment, whatever its UV layout).
// They land on what looks up, sit a moment and soak in (dry cloth: soon; soaked cloth: they stay), and on soaked cloth they
// run down what is steep. Returns x = how much of a drop is here, yzw = the way out of the drop (as WetBeads3).
float4 WetClothRain(float3 posBind, float3 N, float t, float rain, float soaked, out float amount, out float stain)
{
    float4 best = 0;
    amount = 0;
    float up = saturate(N.z * 1.3 + 0.2);
    // 1. drops that land and sit: each on its own clock, so they never come or go in step
    // (a drop is 2 to 5 mm across: about the size of the drops on the skin; the front of the body catches rain too)
    {
        float a;
        float4 b = WetBeads3T(posBind * 0.85, rain * lerp(0.6, 0.95, up), t, lerp(4.0, 7.0, soaked), soaked, a, stain);
        a *= lerp(0.75, 1.0, up);
        stain *= lerp(0.75, 1.0, up);
        if (b.x * a > best.x * amount) { best = b; amount = a; }
    }
    // 2. on soaked cloth the water no longer soaks in: drops run down the steep parts (two speeds)
    float runK = (1.0 - saturate(abs(N.z) * 1.5)) * smoothstep(0.5, 0.95, soaked);
    [branch] if (runK > 0.02) {
        [loop] for (int k = 0; k < 2; ++k) {
            float speed = k == 0 ? 5.0 : 9.0;   // game units a second
            float3 q = float3(posBind.xy * 0.9 + k * 13.0, (posBind.z + t * speed) * 0.3);   // long along the way down
            float4 b = WetBeads3(q, rain * 0.4);
            b.w *= 0.33;
            if (b.x * runK > best.x * amount) { best = b; amount = runK; }
        }
    }
    return best;   // x = the height of the drop here (1 in its middle, 0 at its edge), yzw = the way out of it; amount = how much of it is there
}

// cloth: darker, more saturated, smoother when wet (Lekner & Dorf; Jensen et al.). Returns how wet this pixel is (0..1).
//   posBind: the pixel's position on the garment in the bind pose (a pattern that stays on the cloth), in game units
//   hard: 0 = cloth that soaks the water up .. 1 = metal / leather / shiny surface where it beads
//   wfrSweat / wfrDrops: the WFR _s maps read with the cloth's own UV (a water pattern for the sheen; weaker than on skin)
//   gloss: 0 = it does not shine when wet (leather, hide, fur: it only darkens) .. 1 = cloth
//   contact: 1 = the cloth lies on the skin here .. 0 = it hangs loose (a skirt, a sleeve)
//   drop (out): a drop of water on it here: xyz = where its surface rises (world), w = how much of a drop (for WetDropLens)
float WetCloth(inout WetSurface s, WetZoneValues z, WetLook L, float3 posBind, float hard, float gloss, float contact, float wfrSweat, float wfrDrops, bool hasWfr,
               out float4 drop)
{
    drop = 0;
    float amount = saturate(z.cloth);
    float soft = saturate(L.edgeSoft);
    float size = max(L.spotSize, 0.2);
    // an even ramp (no spots) and the spotted one; the spots matter while the cloth is only partly wet
    float even = smoothstep(0.0, 1.0, amount);
    float outerAmt = saturate(z.outer);
    float fromOutside = saturate(outerAmt / max(amount, 1e-3));   // rain spots only for water that fell on it; sweat comes through evenly
    float spotK = saturate(L.clothSpots) * (1 - hard) * fromOutside;
    // (12-19 review) the spots (16 cells of hashes) only where they are mixed in: dry cloth and sweat-only cloth skip them
    float spots = 0;
    [branch] if (amount > 0 && spotK > 0) {
        spots = max(WetSpots(posBind / (1.5 * size), amount, soft), WetSpots(posBind / (0.65 * size) + 31.7, amount * 0.9, soft));
    }
    float spotted = max(spots * saturate(amount * 8.0), smoothstep(lerp(0.3, 0.12, soft), 0.8, amount));
    float w = lerp(even, spotted, spotK);
    w *= lerp(1.0, fromOutside, hard);   // a plate does not get wet from the sweat behind it

    float lum = dot(s.albedo, float3(0.299, 0.587, 0.114));
    float3 sat = lerp(lum.xxx, s.albedo, 1.0 + L.clothSaturate * w);
    float dk = L.clothDarken * w * (0.55 + 0.45 * saturate(lum * 2)) * lerp(1.0, 0.35, hard);   // bright cloth darkens more; hard surfaces hardly
    dk = min(dk * lerp(1.8, 1.0, saturate(gloss)), 0.8);   // leather, hide, fur: no shine, but they darken clearly when they take up water
    s.albedo = max(sat * (1 - dk), 0);
    // Wet cloth is darker, but woven cloth does not turn glossy all over: the threads stay rough. Water makes a smooth
    // surface only where it bridges the weave, and that is where the soaked cloth is pressed on the skin, in patches.
    float cling = saturate(L.clothCling) * (1 - saturate(hard));   // plates and buckles keep the sheet-and-beads look below
    float touch = saturate(contact);
    s.roughness = lerp(s.roughness, s.roughness * lerp(0.55, lerp(0.92, 0.72, touch), cling), w * gloss);
    float soaked = saturate((w - 0.75) * 4.0);   // only soaked cloth gets a glassy layer
    float bridged = 0;
    [branch] if (soaked * gloss > 0) {
        bridged = lerp(0.12, 0.8, touch) * lerp(0.25, 1.0, WetWeave(posBind));   // (12-19 review: only under a coat)
    }
    s.coat = soaked * gloss * lerp(0.6, bridged, cling);
    s.coatN = s.N;
    s.coatRough = lerp(L.coatRough * 3.0, lerp(0.4, L.coatRough * 2.5, touch), cling);
    if (hasWfr && L.useWfr > 0.5 && L.wfrGainCloth > 0 && gloss > 0.01) {
        // WFR on cloth: the wet sheen varies with the pattern, and its brightest specks sit on the surface as a little water
        float wD = saturate((max(wfrSweat, wfrDrops) - 0.025) / 0.08);
        float g = L.wfrGainCloth * gloss;
        s.coat = saturate(s.coat * clamp(1.0 + (wD - 0.35) * 0.9 * g, 0.3, 1.8) + smoothstep(0.6, 1.0, wD) * w * 0.5 * saturate(g));
        s.roughness = lerp(s.roughness, s.roughness * 0.75, saturate(wD * w * g));
        s.specular *= max(0.3, 1.0 + saturate(w * 1.5) * g * (wD * 2.0 - 0.3));
    }
    // where the water is not taken up it beads on the surface
    if (hard > 0.05 && outerAmt > 0.02) {
        float4 b = WetBeads3(posBind * 1.25 / size, saturate(outerAmt * 1.3));
        float bead = b.x * saturate(hard * 1.5);
        float3 g3 = b.yzw - s.N * dot(b.yzw, s.N);
        // the water also lies on it as a thin sheet (it cannot soak in), broken up where it has run off
        // .. in streaks where it runs down (the garment's up axis is z)
        float run = WetFbm2(float2((posBind.x + posBind.y * 0.7) * 1.6, posBind.z * 0.12));
        float sheet = saturate(outerAmt * 1.2) * saturate(hard * 1.5) * lerp(0.25, 1.0, smoothstep(0.3, 0.7, run));
        s.roughness = lerp(s.roughness, s.roughness * 0.5, sheet);
        s.albedo *= 1.0 - 0.18 * sheet;
        s.coat = max(max(s.coat, sheet), bead);
        s.coatN = normalize(lerp(s.coatN, normalize(s.N - g3 * 0.7), bead));
        s.coatRough = lerp(s.coatRough, 0.04, bead);
        drop = float4(-g3, bead);
    }
    // rain on cloth: drops that land, soak in, and run down soaked cloth
    float rainOn = saturate(L.rainNow) * saturate(L.clothDrops) * (1.0 - saturate(hard));
    [branch] if (rainOn > 0.02) {
        float amount, stain;
        float4 b = WetClothRain(posBind, s.N, L.time, rainOn, saturate((w - 0.75) * 4.0), amount, stain);
        // where a drop sat the cloth is wet: a dark stain that spreads as the drop sinks in (cloth that is wet already shows none)
        s.albedo *= 1.0 - stain * 0.42 * (1.0 - w) * saturate(L.clothDarken * 1.8);
        [branch] if (b.x * amount > 0.001) {
            float3 rv = b.yzw * max(b.x, 0.15);        // from the drop's middle: 0 there, about 1 at its edge
            float3 tv = rv - s.N * dot(rv, s.N);       // .. along the cloth
            float bead = saturate(b.x * 3.0) * amount; // the whole drop carries water (not only its top)
            // the water's surface is a cap: level in the middle, falling away to the edge; it gets flat as the drop sinks in
            float3 capN = normalize(s.N * sqrt(max(1.0 - dot(tv, tv), 0.04)) + tv * 0.9 * amount);
            s.coat = max(s.coat, bead);
            s.coatN = normalize(lerp(s.coatN, capN, bead));
            s.coatRough = lerp(s.coatRough, 0.035, bead);
            // (its rounded look comes from the lens, WetDropLens, in the host's light: only a faint edge here)
            s.albedo *= 1.0 - bead * 0.10 - (1.0 - saturate(b.x * 2.0)) * amount * 0.06;
            if (bead > drop.w) drop = float4(-tv * 0.2, bead);   // (x 0.2: the lens's light and dark run across the whole drop)
        }
    }
    return w;
}

// hair: water fills the gaps between the strands, so less light scatters back out of the hair: it gets darker and a little
// more saturated. The strands stick together into clumps (uneven, a pattern that stays on the hair), and the clumps are
// smooth: the highlights get tighter and brighter (the host raises its hair shininess with the returned wetness).
// Returns how wet the hair is here (0..1). z: the zone values without the rain-facing factor (hair cards point anywhere).
float WetHair(inout WetSurface s, WetZoneValues z, WetLook L, float3 posBind)
{
    float water = max(max(z.skin, z.cloth) * L.waterAmount, z.sweat * L.sweatAmount * 0.5);   // (hair over the head counts as its cover: what it took up is the cloth value); sweat only wets the hairline a little
    float clumps = lerp(0.7, 1.0, smoothstep(0.2, 0.8, WetNoise3(posBind * 0.35 + 3.1)));
    float w = saturate(water * 1.4) * clumps * saturate(L.hairWet);
    float lum = dot(s.albedo, float3(0.299, 0.587, 0.114));
    float3 sat = lerp(lum.xxx, s.albedo, 1.0 + 0.25 * w);
    s.albedo = max(sat * (1.0 - 0.55 * w), 0);
    s.roughness = lerp(s.roughness, s.roughness * 0.45, w);
    return w;
}

// see-through probability of a cloth pixel: thin x (dry part + wet part) x fabric. wetLocal: what WetCloth returned
// how far a thin item lifts the colour limit of WetFabricMask: nothing for ordinary cloth, up to L.seeColored for clearly thin items
float WetColoredShare(float thin, WetLook L)
{
    return L.seeColored * smoothstep(0.3, 0.7, thin);
}

float WetSeeThrough(float thin, float wetLocal, WetLook L, float fabric)
{
    // (12-17, the user after test 137: "start showing a little sooner") it rises quickly at first: thin cloth turns translucent as soon
    // as it takes up water, before it lies on the skin in patches (WetClingMap, later)
    float w = saturate(wetLocal * 1.2);
    float wet = w * (1.7 - 0.7 * w);
    float p = thin * (L.seeDry + L.seeWet * wet) * fabric;
    return min(p, L.seeMax);
}

// Sweat under thin cloth: the damp cloth clings to the skin and lets it show, well before the cloth itself looks dark and
// soaked (a sweaty shirt on the chest and the back). Returns the wetness the see-through counts with: at least wetLocal.
//   sweat: the zone's sweat after WetApplyLimits (0..1); posBind: a pattern that stays on the cloth (it clings in patches)
float WetSeeSweat(float wetLocal, float sweat, WetLook L, float3 posBind)
{
    float patch = lerp(0.55, 1.0, smoothstep(0.25, 0.75, WetNoise3(WetTurn(posBind) * 0.22 + 7.3)));
    return max(wetLocal, saturate(saturate(sweat * 2.0) * clamp(L.seeSweat, 0.0, 2.0) * patch));
}

// The see-through of a cloth pixel with the sweat under it: as WetSeeThrough, and seeSweat above 1 makes the sweat's part
// stronger and lifts its ceiling (seeMax at 1 .. 0.9 at 2), so the setting goes on working up to 2.
// The fragments of wet thin cloth that stay: they take the colour of the skin behind them. Light cloth shows it most (white
// cloth scatters the skin's colour back; a dark dye swallows it), and only where it is see-through (wet or sweaty, thin, on the
// skin). The cloth keeps about its brightness: the skin's hue at the cloth's brightness, a little darker (the skin absorbs).
// Thin cloth that lies on the skin shows a faint trace of it even dry (thin: the item's thinness, touch: 1 on the skin .. 0 loose).
float3 WetSeeSkinTint(float3 albedo, float see, float thin, float touch, WetLook L)
{
    const float3 lum = float3(0.2126, 0.7152, 0.0722);
    // the old, faint warm shade (also for dark cloth and when the skin's colour is not known)
    albedo = lerp(albedo, albedo * float3(0.95, 0.82, 0.76), saturate(see * 0.6));
    float3 skin = L.skinTint.a > 0.5 ? L.skinTint.rgb : float3(0.56, 0.40, 0.33);
    float faint = L.skinTint.a > 0.5 ? 0.2 * saturate(thin) * saturate(touch) : 0.0;   // (only whose skin colour is known: the player)
    float k = saturate(max(see / max(L.seeMax, 0.05), faint));
    float y = dot(albedo, lum);
    float light = smoothstep(0.10, 0.55, y);
    float3 skinAtCloth = skin * (y / max(dot(skin, lum), 0.02));
    float3 target = lerp(skinAtCloth, skin, 0.35);
    albedo = lerp(albedo, target, saturate(k * light * clamp(L.seeSkin, 0.0, 1.5)) * 0.85);
    // (12-19, the user: "透けた服に肌の赤みが少し足される" / "いつも少し、火照ると強く"; after test 145, too faint: "完全に透けた状態だと
    // わかりづらい。白い服などで肌感がうっすら見える感じを目指したい") the skin's warmth through white cloth that is not yet clear: thin
    // cloth on the skin takes a flesh tint, dry or wet (the cloth's thinness and how close it lies on the skin); warmer
    // and redder as the body heats (its heat flush). Strength: seeBlush (0 off .. 3).
    // (12-19, the user: "この値は火照りとは関係なくして") no longer tied to the heat: as test 146's unheated look (the strength and
    // colour the user chose 2 from)
    // (12-19, the user: "乾いた服にも乗るようにして") dry thin cloth on the skin too, fully; only where the skin's colour is not
    // known (NPCs without a body slot: the default colour could be wrong) it waits for the see-through, as before
    float w = saturate(thin * 1.5) * saturate(touch) * light * (L.skinTint.a > 0.5 ? 1.0 : saturate(k * 3.0));
    float3 flesh = skin * float3(1.06, 0.96, 0.95);
    float3 fleshAtCloth = flesh * (dot(albedo, lum) / max(dot(flesh, lum), 0.02));
    // (12-19, test 146, the user: "乾いていたら3で透けていくと過剰になるので調整", then "やっぱり2で": default 2) full on dry cloth; as the cloth clears, the skin
    // itself shows through (above) and the tint fades to a third
    float clear = smoothstep(0.1, 0.7, saturate(see / max(L.seeMax, 0.05)));
    return lerp(albedo, fleshAtCloth, saturate(clamp(L.seeBlush, 0.0, 3.0) * 0.3 * 0.6 * w * lerp(1.0, 0.33, clear)));
}

float WetSeeThroughSweat(float thin, float wetLocal, float sweat, WetLook L, float3 posBind, float fabric)
{
    float p = WetSeeThrough(thin, WetSeeSweat(wetLocal, sweat, L, posBind), L, fabric);
    float extra = saturate(L.seeSweat - 1.0);
    [branch] if (extra <= 0.0) return p;
    float patch = lerp(0.55, 1.0, smoothstep(0.25, 0.75, WetNoise3(WetTurn(posBind) * 0.22 + 7.3)));
    float k = saturate(sweat * 2.0) * patch;   // how much the sweat holds the cloth on the skin here
    float pS = thin * (L.seeDry + L.seeWet * saturate(k * 1.2)) * fabric * lerp(1.0, 1.6, extra);
    float cap = L.seeMax;   // (12-17, the user: the limit is the setting's; seeSweat above 1 no longer lifts it)
    return max(p, min(pS, cap));
}

// wet cloth shows what it lies on: full where it touches the skin, little where it hangs loose (sleeves, skirts, collars)
float WetContact(float skinDist)
{
    return lerp(1.0, 0.12, smoothstep(0.35, 2.5, skinDist));
}

// ---- (12-17, the user: "make the see-through more realistic") wet cloth lies on the skin in patches: there the water fills the
// gap and it is nearly clear; between them it lifts in folds and air pockets, and stays pale and opaque, with a crisp border.
// posBind only (no texture coordinates): the depth passes must find the same number. Returns how much it lies on the skin here
// (0..1); fold: the ridge of a fold (for its light and shade)
float WetClingMap(float3 p, float wet, float dist, out float fold)
{
    // folds: long thin ridges, pulled mostly downwards, bent by a slow warp
    float3 wp = p + (float3(WetNoise3(p * 0.16 + 2.1), WetNoise3(p * 0.16 + 9.7), WetNoise3(p * 0.16 + 17.3)) - 0.5) * 4.0;
    float r1 = abs(WetNoise3(wp * float3(0.30, 0.30, 0.055) + 4.4) - 0.5) * 2.0;
    float r2 = abs(WetNoise3(wp * float3(0.55, 0.55, 0.11) + 23.8) - 0.5) * 2.0;
    // (12-17, the user after test 132: fewer, thinner folds; on dark cloth they came out as thick black stripes)
    float some = smoothstep(0.5, 0.8, WetNoise3(p * 0.13 + 31.0));   // (not everywhere: most of it lies flat)
    float soaked = smoothstep(0.35, 1.0, wet);
    float f1 = 1.0 - smoothstep(0.01, lerp(0.15, 0.085, soaked), r1);
    float f2 = (1.0 - smoothstep(0.01, lerp(0.11, 0.06, soaked), r2)) * 0.45;
    fold = max(f1, f2) * some;
    // where it has come to lie on the skin: from the places that touch first, outwards as it takes up water
    // (12-17, the user after test 133: "patchy" - a tight white blouse soaked came out clear all over) even soaked and tight, part of
    // the cloth stays off the skin (air caught in the weave, seams pulling it away): the pockets decide, about half lies on the skin
    // (the sim's wedding dress bodice after 58 s of rain 0.8 at 2x: 54 % on the skin, 33 % lifted; it was 84 % / 6 %)
    // (12-19, after test 147) turned off the grid and bent by the folds' slow warp: round, uneven pockets, not square ones
    float3 q = WetTurn(wp);
    float pocket = WetNoise3(q * 0.28 + 12.5) * 0.55 + WetNoise3(q * 0.75 + 41.0) * 0.30 + WetNoise3(q * 1.7 + 77.0) * 0.15;
    // (12-17, the user after test 137: "it should start clinging a little later") it starts later and fills in faster, to the same
    // share when soaked (the sim's wedding dress, rain 0.8 at 2x: 24 s 14 % -> 1 %, 30 s 33 % -> 28 %, 58 s 52 % -> 51 %)
    float reach = (wet - 0.9) * 3.25 - saturate((dist - 0.3) / 1.6) * 1.15 - (pocket - 0.5) * 1.6;
    float on = smoothstep(-0.08, 0.12, reach);   // (12-19, after test 147: a little softer border; it was -0.04 .. 0.08)
    return on * (1.0 - 0.65 * smoothstep(0.35, 0.9, fold));   // (a fold lifts the cloth only partly off the skin)
}

// see-through with the patches: the mean of the old number, but split into clear and opaque
// (12-17, the user after test 137: "a limit that can be set, a little lower by default") the clear patches stop at seeMax (they went
// up to 0.87 with the 0.72 default); the lifted parts keep a quarter, not a sixth (no dip when the patches come)
float WetSeePatched(float see, float seeMax, float on)
{
    float clear = min(see * 1.45, seeMax);
    return lerp(see * 0.25, clear, on);
}

// how far the cloth has gone over to the patches (lying on the skin / lifted): only once it is quite wet (it was 0.15 .. 0.4: the
// see-through dipped before the first patches came). The same in every pass.
float WetPatchK(float wetK, float thin)
{
    return smoothstep(0.55, 0.9, wetK) * saturate(thin * 1.5);
}

// seen at a grazing angle the light crosses more cloth: opaque at the silhouette, clearest straight on
float WetFacing(float NoV)
{
    return smoothstep(0.08, 0.65, NoV);
}

// A drop is a small lens: the light it gathers lands on the skin on the side away from the light (a bright crescent there),
// and the side towards the light gets less (a dark rim). Returns what to multiply the skin's direct diffuse light with.
//   uphill: the gradient of the water's height in world space (it points to the middle of the drop), cover: 0..1 the drop here
float WetDropLens(float3 uphill, float3 L, float3 N, float cover, float strength)
{
    float3 Lt = L - N * dot(L, N);   // the light's direction along the surface
    float towards = clamp(dot(uphill, Lt) / max(length(Lt), 0.15) * 5.0, -1.0, 1.0);   // +1 = the far side from the light
    float bright = towards > 0 ? towards * towards : 0.0;   // the gathered light: most towards the far edge
    float dark = towards < 0 ? -towards : 0.0;
    // (test 73: the bright side was +70%: with the sky in the drop and its gloss a sweat bead came out as a white dot, not clear water)
    return 1.0 + saturate(cover) * strength * (bright * 0.3 - dark * 0.35);
}

// true = drop this pixel (dithered transparency; TAA turns it into see-through)
bool WetDitherDrop(float p, float2 pixel, uint frame)
{
    return p > 0.001 && WetIGN(pixel, frame) < p;
}

// ---------------------------------------------------------------- arousal fluids (SPEC_AROUSAL_FLUIDS.md)
// Slick at the vulva (thick, glassy, milky when there is much; it reaches down onto the inner thighs in a few uneven runs as it
// builds up), saliva around the mouth and down the chin, and on a penis what it took on: a film with streaks along the shaft,
// more of them the faster it moved. Everything in the bind-pose model space of the zone blobs (shared/core/SlickGeo.h).
struct WetSlickData
{
    float4 amount;     // x vulva slick, y saliva, z penis, w streak (how fast it moved, 0..1)
    float4 vulva;      // xyz: the vulva's middle, w: its radius (0 = none)
    float4 vulvaDown;  // xyz: the way it runs (unit), w: strength (the setting)
    float4 mouth;      // xyz: the lips, w: radius (0 = none)
    float4 penA;       // xyz: the penis's root, w: radius (0 = none)
    float4 penB;       // xyz: its tip, w: time (s; the runs creep down with it)
    float4 insert;     // a penis in a vulva, measured by the host from the bones every frame (shares of the shaft from the
                       // root to the tip): x where the opening is now, y the deepest it has been, z 1 = in contact now, w 1 = known
};

// returns how much of it lies here (0..1). It is a liquid with a body: besides the glossy layer it has a height (game units),
// and its slope bends the layer's normal, so the edges of a run catch the light and its rim darkens (the light is bent away), as a
// bead of water does. uv, T, B: the skin's texture coordinates and the world directions of +u / +v (the slope is found from the
// screen derivatives of the height and of uv; the texture's scale from those of the bind position).
//   lens: out, as a drop of the water gives it to WetDropLens (xyz: where it gets higher, world; w: how much): a thick liquid
//   gathers the light on its far side and darkens its near rim, which is what makes it look like it has a body
float WetSlickSkin(inout WetSurface s, WetSlickData k, float3 p, float2 uv, float3 T, float3 B, out float4 lens)
{
    lens = 0;
    float cover = 0, cloudy = 0, h = 0;
    [branch] if (k.vulva.w > 0 && k.amount.x > 0.002) {
        float a = saturate(k.amount.x);
        float3 d = p - k.vulva.xyz;
        float3 dn = k.vulvaDown.xyz;
        float along = dot(d, dn);
        float3 perp = d - dn * along;
        float r = k.vulva.w;
        float reach = r * (1.0 + 1.6 * a);   // the pool reaches further down as it builds up
        float ax = along > 0 ? along / reach : along / r;
        // (wider: over the outer labia too; the inner ones shine by their own texture even dry, so the wet look is the skin round
        // them, 11-30 「女性の濡れをもう少しはっきり」)
        float rw = r * 1.4;
        float core = exp(-2.2 * (dot(perp, perp) / (rw * rw) + ax * ax));
        core *= lerp(0.8, 1.0, WetNoise3(p * 0.9 + 4.2));
        // the pool's own body: a smooth, uneven glaze round the vulva (a wet look that shows in the light), kept off the slit itself
        // (the labia's small, separately mapped triangles gave a height there sparkling dots along their edge, WetSim 11-29)
        float offSlit = smoothstep(r * 0.7, r * 1.2, length(perp)) * smoothstep(-r * 0.3, r * 0.6, -dot(d, dn) + r);   // (well off the slit)
        float glaze = WetNoise3(p * 0.55 + 13.0) * 0.6 + WetNoise3(p * 1.3 + 29.0) * 0.4;
        h = max(h, core * offSlit * (0.02 + 0.04 * smoothstep(0.35, 0.8, glaze)) * smoothstep(0.2, 0.7, a));
        // a few thin runs down the inner thighs (two or three each side). Each one creeps down slowly from the vulva (quickly at
        // first, slower as it goes: the slick is thick), rounded across (a liquid with a body), with a bead at its front where the
        // slick gathers; then it thins away (soaks in, dries) and a new one starts somewhere else. More slick: longer, more often.
        float down = -d.z;
        float runs = 0, beads = 0;
        float time = k.penB.w;
        [loop] for (int j = 0; j < 5; ++j) {
            float hj = frac(sin(j * 91.345 + 0.7) * 43758.5453);
            float period = (16.0 + 10.0 * hj) / (0.5 + a);
            float tph = time / period + hj;
            float cyc = floor(tph), ph = frac(tph);
            float h1 = frac(sin(j * 12.9898 + cyc * 4.17 + 1.3) * 43758.5453), h2 = frac(sin(j * 78.233 + cyc * 9.31 + 4.1) * 43758.5453);
            float sideSign = (j % 2 == 0) ? -1.0 : 1.0;
            // spaced apart on each side so they do not cross (an X looked made); they waver a little and the thighs part going down
            float x0 = sideSign * (1.4 + 0.55 * floor(j * 0.5) + 0.25 * h1 + down * 0.13) + 0.18 * sin(down * 0.32 + j * 1.7 + cyc * 2.1);
            float len = r * (0.6 + (1.5 + 3.0 * h2) * a * a);
            float grow = 1.0 - pow(1.0 - saturate(ph / 0.75), 2.5);
            float tip = len * (0.12 + 0.88 * grow);
            float life = smoothstep(0.0, 0.04, ph) * (1.0 - smoothstep(0.78, 1.0, ph));
            float beadSize = (0.28 + 0.18 * h1) * (0.8 + 0.4 * grow);   // it gathers more as it slows
            float bead = exp(-pow((down - tip) / beadSize, 2.0));
            // a little thicker and wider every so often (it does not run evenly), most of all at the bead
            float swell = 1.0 + 0.2 * sin(down * 1.9 + j * 2.3 + cyc) * sin(down * 0.7 + j);
            // a thin line, as a drop of rain leaves behind it (the user, 11-29: 「太いので筋で伝うように」); a small bead at its front
            float width = (0.07 + 0.05 * h2) * swell * (1.0 + 1.0 * bead) * lerp(0.6, 1.0, life);
            float across = saturate(1.0 - pow((d.x - x0) / width, 2.0));
            float span = smoothstep(0.0, r * 0.4, down) * (1.0 - smoothstep(tip, tip + width * 1.2, down));
            // the trail it leaves is thinner than its front
            float thick = (0.04 + 0.03 * a) * swell * lerp(0.5, 2.6, bead) * lerp(1.0, 0.7, saturate(down / max(len, 1e-3))) * life;
            float onFace = 1.0 - smoothstep(2.0, 3.5, abs(d.y));   // the inner faces of the thighs only (not their fronts)
            // rounded across, meeting the skin at a low angle (a plain sqrt stood up straight at the edge and sparkled there)
            h = max(h, sqrt(across) * smoothstep(0.0, 0.35, across) * thick * span * onFace * smoothstep(0.3, 0.65, a));
            runs = max(runs, smoothstep(0.0, 0.25, across) * span * onFace * life);
            beads = max(beads, smoothstep(0.0, 0.25, across) * span * onFace * life * bead);
        }
        float m = saturate(core * 1.5 + runs * smoothstep(0.25, 0.6, a));
        cover = max(cover, m * a);
        cloudy = max(cloudy, max(core, beads * 0.8) * smoothstep(0.4, 1.0, a) * 1.2);   // much of it: milky, most in the pool and the beads
    }
    [branch] if (k.mouth.w > 0 && k.amount.y > 0.002) {
        float a = saturate(k.amount.y);
        float3 d = p - k.mouth.xyz;
        float r = k.mouth.w;
        // the lips and just around them: a glossy film
        float dz = d.z < 0 ? d.z / (r * (0.8 + 0.6 * a)) : d.z / (r * 0.7);
        float core = exp(-2.0 * (d.x * d.x / (r * r * 1.4) + dz * dz + d.y * d.y / (r * r * 0.8)));
        float lipsFront = 1.0 - smoothstep(r * 0.8, r * 1.6, abs(d.y - r * 0.3));   // the front of the face, not the cheeks' sides
        // a run or two from the corners of the mouth down over the chin: creeping down, rounded, with a bead at the front (as the
        // slick's runs; shorter, quicker)
        float down = -d.z;
        float time = k.penB.w;
        float runs = 0, beads = 0;
        [loop] for (int j = 0; j < 3; ++j) {
            float hj = frac(sin(j * 37.719 + 2.9) * 43758.5453);
            float period = (9.0 + 6.0 * hj) / (0.5 + a);
            float tph = time / period + hj;
            float cyc = floor(tph), ph = frac(tph);
            float h1 = frac(sin(j * 15.311 + cyc * 3.71 + 0.4) * 43758.5453), h2 = frac(sin(j * 51.07 + cyc * 7.13 + 2.2) * 43758.5453);
            float x0 = (j == 0 ? -1.0 : (j == 1 ? 1.0 : 0.2)) * r * (0.55 + 0.25 * h1) + 0.15 * sin(down * 0.9 + cyc);
            float len = r * (0.8 + (1.0 + 1.6 * h2) * a);
            float grow = 1.0 - pow(1.0 - saturate(ph / 0.7), 2.0);
            float tip = len * (0.15 + 0.85 * grow);
            float life = smoothstep(0.0, 0.05, ph) * (1.0 - smoothstep(0.75, 1.0, ph)) * step(0.35 * (j == 2 ? 1.0 : 0.0), a - 0.5);   // (the middle one only with much saliva)
            float bead = exp(-pow((down - tip) / (0.2 + 0.12 * h1), 2.0));
            float width = (0.035 + 0.03 * h2) * (1.0 + 1.0 * bead);   // a thin line (as the slick's runs)
            float across = saturate(1.0 - pow((d.x - x0) / width, 2.0));
            float span = smoothstep(r * 0.2, r * 0.6, down) * (1.0 - smoothstep(tip, tip + width * 1.2, down));
            float thick = (0.02 + 0.015 * a) * lerp(0.5, 2.6, bead) * life;
            h = max(h, sqrt(across) * smoothstep(0.0, 0.35, across) * thick * span * lipsFront);
            runs = max(runs, smoothstep(0.0, 0.25, across) * span * lipsFront * life);
            beads = max(beads, smoothstep(0.0, 0.25, across) * span * lipsFront * life * bead);
        }
        cover = max(cover, saturate(core * lipsFront * 1.2 + runs * 0.9) * a);
        cloudy = max(cloudy, beads * smoothstep(0.6, 1.0, a) * 0.4);
    }
    [branch] if (k.penA.w > 0 && k.amount.z > 0.002) {
        float a = saturate(k.amount.z);
        float3 ab = k.penB.xyz - k.penA.xyz;
        float len = max(length(ab), 1e-3);
        float3 axis = ab / len;
        float3 d = p - k.penA.xyz;
        float t = dot(d, axis);
        float3 radial = d - axis * t;
        float dist = length(radial);
        // (the last genital bone sits well short of the tip: the shaft and the glans go on about 80 % further; TRX, WetSim 11-29)
        float tipT = len * 1.8;
        float inside = (1.0 - smoothstep(k.penA.w, k.penA.w * 1.7, dist)) * smoothstep(-1.5, 0.5, t) * (1.0 - smoothstep(tipT - 0.5, tipT + 1.0, t));
        // The slick on the shaft as a liquid with a body (the user, 11-29: lines that only moved 「水っぽくない」):
        //  - an uneven film over it all, thicker and thinner patches that are carried along by the strokes
        //  - a collar where it goes in: the slick pushed up in a thick ring that travels between the root and the tip with the
        //    strokes and leaves the film behind it
        //  - beads that sit on it, slide with the strokes and creep round to the underside (they are heavy)
        //  - streaks: smeared lines along it, more and longer the faster it goes
        // The look comes from the height (its slope bends the layer: highlights that run over the bumps, darker rims), only a
        // little milky colour.
        float3 u = normalize(abs(axis.z) < 0.9 ? cross(axis, float3(0, 0, 1)) : cross(axis, float3(1, 0, 0)));
        float3 v = cross(axis, u);
        float ang = atan2(dot(radial, v), dot(radial, u));
        float2 ring = float2(cos(ang), sin(ang));
        float speed = saturate(k.amount.w);
        float time = k.penB.w;
        // Spread on by going in (the user, 11-29: 「塗り広げられていく感じ」 / 「挿入された部分が動的に濡れていくように」; 11-30:
        // 「挿入位置は速さで動かさないで、女性側の性器に反応するように」): where the vulva's opening is on the shaft comes from the
        // bones (the host measures it every frame: insert). What has been inside is wet; the deepest it has been is a ragged
        // front where the slick pushed ahead of it gathers; the part that has just come out (right behind the opening) is the
        // freshest and shines most. Not in contact: it keeps what it has. Without the measurement (no partner's bones), the
        // wet part follows the amount taken on and there is no opening.
        float wetA = smoothstep(0.02, 0.12, a);
        float known = k.insert.w > 0.5 ? 1.0 : 0.0;
        float contact = saturate(k.insert.z) * known;
        float depthEnv = smoothstep(0.04, 0.8, a);
        float deepest = known > 0.5 ? tipT * k.insert.y : tipT * (1.0 - 1.1 * depthEnv);   // the tip (tipT) .. past the root (< 0)
        float entry = known > 0.5 ? tipT * k.insert.x : tipT + 10.0;
        float moving = contact;
        float stroke = 0;   // (not used: the opening is measured)
        // ragged front: fingers drawn along the shaft (long noise along it, short round it) and a slower wobble
        float finger = (WetNoise3(float3(ring * 5.0, t * 0.12) + 23.0) - 0.5) * 2.2 + (WetNoise3(float3(ring * 1.6, t * 0.6) + 7.0) - 0.5) * 0.9;
        float edgeD = t - deepest + finger;   // > 0: it has been inside here
        float covered = smoothstep(-0.25, 0.35, edgeD);
        // the slick pushed ahead gathers along the front, most when the opening is right at it
        float atFront = exp(-pow((entry - deepest) / 1.2, 2.0)) * contact;
        float ridge = exp(-pow((edgeD - 0.25) / 0.45, 2.0)) * 0.08 * wetA * (deepest > 0.0 ? 1.0 : 0.3) * lerp(0.6, 1.0, atFront);
        // fresh: what has just come out, behind the opening (toward the root, within what has been inside)
        float behind = entry - t;
        float fresh = covered * (behind > 0 ? exp(-behind / (1.0 + 1.5 * speed)) : 0.0) * contact;
        // the film, drawn out by the strokes (patches stretched along the shaft, carried back and forth)
        float carry = (entry - tipT * 0.5) * 0.3 * contact;   // the patches go with the opening as it slides along
        float patches = WetNoise3(float3(ring * 1.3, (t - carry) * 0.35) + 3.0) * 0.6 + WetNoise3(float3(ring * 3.2, (t - carry) * 0.9) + 11.0) * 0.4;
        // a thin film over all of it (the look before 11-30), and on it, here and there, water with a body: thick lumps that stand
        // up from the skin and work as lenses (the user, 11-30: 「前の薄い膜プラス今の立体的な水」)
        float film = (0.008 + 0.03 * smoothstep(0.42, 0.8, patches)) * wetA * (0.6 + 0.4 * a) * covered;
        float lumpN = WetNoise3(float3(ring * 1.9, (t - carry * 0.8) * 0.5) + 31.0) * 0.7 + WetNoise3(float3(ring * 4.0, (t - carry * 0.8) * 1.1) + 41.0) * 0.3;
        float lumps = 0.075 * smoothstep(0.58, 0.85, lumpN) * wetA * (0.5 + 0.5 * a) * covered;
        film += lumps;
        // smear marks: thin lines along the shaft, most in the fresh part and near the front, and when the strokes are fast
        float smear = WetNoise3(float3(ring * 6.0, (t - carry * 1.5) * 0.15) + 17.0);
        float nearFront = exp(-pow(max(edgeD, 0.0) / (1.5 + 2.0 * depthEnv), 2.0));
        float marks = smoothstep(0.62, 0.78, smear) * covered * (0.3 + 0.7 * max(nearFront, fresh)) * max(contact, 0.5);
        float hh = film + ridge + marks * 0.03 * wetA + fresh * 0.05 * wetA;
        // streaks left by the strokes (the user, 11-30: 「前後する時の筋はある程度ランダムに残るように」): every so often a stroke
        // leaves a thin line of slick along the shaft somewhere in what has been inside (where round it, where along it, how long
        // and how thick at random); it stays where it was left and thins away over a few seconds. More of them when it is fast.
        float leftStreaks = 0;
        [loop] for (int j = 0; j < 8; ++j) {
            float hj = frac(sin(j * 57.13 + 3.7) * 43758.5453);
            float life = 2.5 + 3.5 * hj;
            float tph = time / life + hj;
            float cyc = floor(tph), ph = frac(tph);
            float h1 = frac(sin(j * 12.7 + cyc * 7.77 + 0.3) * 43758.5453), h2 = frac(sin(j * 33.1 + cyc * 3.33 + 1.7) * 43758.5453);
            float h3 = frac(sin(j * 5.9 + cyc * 9.91 + 2.9) * 43758.5453);
            float on = saturate(2.0 + 6.0 * speed - j) * step(h3, 0.85);   // (some cycles leave none)
            float fade = smoothstep(0.0, 0.05, ph) * (1.0 - smoothstep(0.35, 1.0, ph));
            float theta = 6.2831853 * h1;
            float dTh = ang - theta;
            dTh -= 6.2831853 * floor((dTh + 3.14159265) / 6.2831853);
            float width = 0.06 + 0.07 * h3;
            float across = saturate(1.0 - pow(dTh * max(dist, 0.5) / width, 2.0));
            float t0 = lerp(max(deepest, 0.0), tipT, 0.85 * h2);
            float t1 = t0 + tipT * (0.12 + 0.3 * h3);
            float span = smoothstep(t0, t0 + 0.4, t) * (1.0 - smoothstep(t1 - 0.4, t1, t));
            float l = sqrt(across) * smoothstep(0.0, 0.35, across) * span * fade * on * (1.0 - 0.5 * ph);   // thinner as it goes
            leftStreaks = max(leftStreaks, l);
        }
        leftStreaks *= covered * max(contact, 0.35);   // (they go on thinning after it stops)
        hh += leftStreaks * 0.075 * wetA;   // (a little more of a body: 11-30 「筋をもう少しだけ立体的に」)
        // where it goes in: a low, wide band of slick at the opening (only while it moves)
        float collarW = 0.9 + 0.4 * speed;   // (wide and low: a narrow one trailed into ring lines as it moved)
        float collar = exp(-pow((t - entry) / collarW, 2.0)) * (0.05 + 0.03 * speed) * a * contact * covered;
        collar *= lerp(0.5, 1.0, WetNoise3(float3(ring * 2.0, time * 0.7) + 5.0));   // not an even ring
        hh += collar;
        // (no drops: the user, 11-29 「雫は無くして」)
        // only on the shaft (not the scrotum, not the skin around)
        hh *= inside;
        h = max(h, hh);
        float wetHere = max(covered * wetA, saturate(ridge * 12.0));
        cover = max(cover, inside * wetHere * saturate(0.55 + 6.0 * (hh - 0.015) + 0.25 * fresh));   // the fresh part, the front and the band shine most
        cloudy = max(cloudy, inside * max(collar * 5.0, ridge * 8.0) * smoothstep(0.5, 1.0, a) * 0.25);   // (watery: barely milky)
    }
    h *= saturate(k.vulvaDown.w);
    // the slope of the liquid's surface: d height / d u and d v from the screen derivatives, then per game unit along T and B
    float2 uvx = ddx(uv), uvy = ddy(uv);
    float hx = ddx(h), hy = ddy(h);
    float det = uvx.x * uvy.y - uvx.y * uvy.x;
    float unitsPerUv = (length(ddx(p)) + length(ddy(p))) / max(length(uvx) + length(uvy), 1e-8);
    float2 dhduv = abs(det) > 1e-14 ? float2(hx * uvy.y - hy * uvx.y, uvx.x * hy - uvy.x * hx) / det : 0;
    float3 slope = (T * dhduv.x + B * dhduv.y) / max(unitsPerUv, 1e-3);
    float sl = length(slope);
    slope *= sl > 1.2 ? 1.2 / sl : 1.0;
    sl = min(sl, 1.2);
    float c = saturate(cover * k.vulvaDown.w);
    [branch] if (c > 0.001) {
        s.coat = max(s.coat, saturate(c * 1.15));
        s.coatRough = lerp(s.coatRough, 0.06, saturate(c * 1.5));   // thick and smooth (its shape shows in the highlights)
        s.coatN = normalize(s.coatN - slope * 1.6);
        lens = float4(slope, saturate(sl * 6.0) * c);
        s.roughness = lerp(s.roughness, s.roughness * 0.7, c);
        // the rim of a run or bead bends the light away from the skin under it: a slightly darker edge
        s.albedo *= 1.0 - saturate(sl * 4.0) * 0.22 * c;
        float lum = dot(s.albedo, float3(0.299, 0.587, 0.114));
        // milky: a pale, slightly translucent white over the skin (scaled by the skin's own brightness it stayed the skin's colour,
        // and the streaks on a penis did not show: the user, 11-29)
        float3 milk = lerp(float3(0.80, 0.78, 0.74) * max(lum * 1.25, 0.25), float3(0.72, 0.70, 0.66), 0.6);
        s.albedo = lerp(s.albedo, milk, saturate(cloudy * k.vulvaDown.w) * 0.5);
    }
    return c;
}

float3 WetDebugColor(uint zone)
{
    float h = frac(zone * 0.61803);
    float3 c = saturate(abs(frac(h + float3(0, 2.0 / 3, 1.0 / 3)) * 6 - 3) - 1);
    return c * 0.8 + 0.1;
}

#endif
