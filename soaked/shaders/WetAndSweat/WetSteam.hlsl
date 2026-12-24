// SPDX-License-Identifier: GPL-3.0-or-later
// Wet and Sweat: steam off warm skin and the breath (shared/core/Steam.cpp moves the particles on the CPU). Drawn into Community
// Shaders' G-buffer right before the actor's skin, as the falling drops are (WetFall.hlsl): each particle a soft round blob
// whose density decides how many of its pixels are written (a stipple that changes every frame; TAA averages it into a haze).
// So the haze has its own depth and motion, is lit by the game and never smears when the body moves.
// The plugin compiles this file when the water starts (Data\Shaders\WetAndSweat\WetSteam.hlsl).

struct SteamDraw
{
    float3 cur;     // relative to this frame's camera
    float size;     // radius
    float3 prev;    // relative to last frame's camera (for the motion vectors)
    float alpha;    // density 0..1
    float seed;     // 0..1
    float kind;     // 0 breath, 1 skin steam
    float stretch;  // taller than wide (a wisp)
    float fade;     // 1 .. 0 at the end of its life (it frays away)
};
StructuredBuffer<SteamDraw> Steam : register(t0);

cbuffer WetSteamCB : register(b10)
{
    row_major float4x4 ViewProj;
    row_major float4x4 ViewProjUnjittered;
    row_major float4x4 PrevViewProjUnjittered;
    row_major float4x4 View;
    float4 Look;    // x: direct light, y: surroundings' light (albedo), z: density scale, w: frame number
    float4 Look2;   // x: how much the haze takes the sun through it (back light), y: size scale, z: 1 = debug (solid magenta), w: the blended drawing's extra size (0 = none)
    float4 Look3;   // xyz: the camera's world position (modulo 4096: the gas field stays put in the world), w: time (s)
    float4 Look4;   // blended drawing (PSSteamFwd): x, y: the projection's depth terms (view depth = y / (depth - x)), z: soft edge (units), w: surroundings' light
    float4 Look5;   // xyz: the camera's world position (whole), w: 1 = read Community Shaders' sun shadow map (t18, t98)
    float4 Look6;   // x: how much of the sun reaches it when the map is not read (the plugin's rays), y: the least light left in a shadow
};

// Community Shaders' Volumetric Shadows, as its particles read them (Shaders/VolumetricShadows/VolumetricShadows.hlsli): a variance
// shadow map whose mips 1 and 0 hold the near and far cascade, and the cascades' world-space projections and split distances. The
// plugin binds them here only after checking their shape; otherwise Look5.w is 0 and nothing is read.
struct WetDirShadow
{
    column_major float4x4 ShadowProj[2];
    column_major float4x4 InvShadowProj[2];
    float2 EndSplitDistances;
    float2 StartSplitDistances;
};
Texture2D<float2> WetShadowMap : register(t18);
StructuredBuffer<WetDirShadow> WetShadowData : register(t98);

float WetVsmAt(uint cascade, float3 ls)
{
    uint mip = 1u - cascade, w, h, levels;
    WetShadowMap.GetDimensions(mip, w, h, levels);
    int2 px = int2(saturate(ls.xy) * float2(w, h));
    px = min(px, int2(w, h) - 1);
    float2 m = WetShadowMap.Load(int3(px, mip));
    float variance = max(m.y - m.x * m.x, 0.00001);
    float d = ls.z - m.x;
    return ls.z <= m.x ? 1.0 : variance / (variance + d * d);
}

// 1 in the sun, 0 in a shadow, at a world position (whole) whose view depth is viewZ
float WetSunShadow(float3 posWS, float viewZ)
{
    WetDirShadow s = WetShadowData[0];
    if (viewZ >= s.EndSplitDistances.y)
        return 1.0;
    float fade = saturate(viewZ / s.EndSplitDistances.y);
    float sel = saturate((viewZ - s.StartSplitDistances.y) / max(s.EndSplitDistances.x - s.StartSplitDistances.y, 1e-3));
    uint c = uint(sel);
    float sh = WetVsmAt(c, mul(s.ShadowProj[c], float4(posWS, 1)).xyz);
    [branch] if (sel > 0.0 && sel < 1.0) {
        uint c2 = 1u - c;
        sh = lerp(sh, WetVsmAt(c2, mul(s.ShadowProj[c2], float4(posWS, 1)).xyz), smoothstep(0, 1, sel));
    }
    return lerp(1.0, sh, 1.0 - pow(fade * fade, 8));
}

cbuffer PerGeometry : register(b2)
{
    float3 DirLightDirection : packoffset(c0);
#if defined(WET_VR)
    float3 DirLightColor : packoffset(c13);   // (VR port) the VR layout of BSLightingShader's constants
    row_major float3x4 DirectionalAmbient : packoffset(c23);
#else
    float3 DirLightColor : packoffset(c1);
    row_major float3x4 DirectionalAmbient : packoffset(c11);   // (the blended drawing: a copy of the skin draw's own, read past its end as 0)
#endif
};

// the blended drawing: the scene's depth (read-only), for the depth test and the soft edge where the steam meets the body
Texture2D<float> WetSceneDepth : register(t1);

struct VSOut
{
    float4 pos : SV_Position;
    float2 q : TEXCOORD0;
    float3 view : TEXCOORD1;
    float4 cur : TEXCOORD2;
    float4 prev : TEXCOORD3;
    float3 gasPos : TEXCOORD6;   // where the pixel is in the world (for the gas field)
    nointerpolation float3 info : TEXCOORD4;   // alpha, seed, stretch
    nointerpolation float fade : TEXCOORD5;
};

VSOut VSSteam(uint vid : SV_VertexID)
{
    SteamDraw s = Steam[vid / 6];
    static const float2 corner[6] = { float2(-1, -1), float2(1, -1), float2(-1, 1), float2(-1, 1), float2(1, -1), float2(1, 1) };
    float2 c = corner[vid % 6];
    VSOut o = (VSOut)0;
    o.q = c;
    float3 view = normalize(s.cur);
    float3 up0 = abs(view.z) < 0.95 ? float3(0, 0, 1) : float3(1, 0, 0);
    float3 side = normalize(cross(up0, view));
    float3 up = cross(view, side);
    float r = s.size * Look2.y * (Look2.w > 0.0 ? Look2.w : 1.0);
    // a wisp stands upright: its quad's up is the world's up as far as the view allows
    float3 wup = float3(0, 0, 1) - view * view.z;
    wup = dot(wup, wup) > 1e-4 ? normalize(wup) : up;
    float3 wside = normalize(cross(wup, view));
    float st = max(s.stretch, 1.0);
    float3 off = wside * c.x * r / sqrt(st) + wup * c.y * r * sqrt(st);
    float3 w = s.cur + off;
    o.view = view;
    o.info = float3(s.alpha * Look.z, s.seed, max(s.stretch, 1.0));
    o.fade = saturate(s.fade);
    o.pos = s.alpha > 0.002 ? mul(ViewProj, float4(w, 1)) : float4(2, 2, 2, 1);
    o.gasPos = w + Look3.xyz;
    o.cur = mul(ViewProjUnjittered, float4(w, 1));
    o.prev = mul(PrevViewProjUnjittered, float4(s.prev + off, 1));
    return o;
}

struct PSOut
{
    float4 Diffuse : SV_Target0;
    float4 MotionVectors : SV_Target1;
    float4 NormalGlossiness : SV_Target2;
    float4 Albedo : SV_Target3;
    float4 Specular : SV_Target4;
    float4 Reflectance : SV_Target5;
    float4 Masks : SV_Target6;
    float4 Masks2 : SV_Target7;
};

float2 WetSteamOctWrap(float2 v) { return (1.0 - abs(v.yx)) * (v.xy >= 0.0 ? 1.0 : -1.0); }
float2 WetSteamEncodeNormal(float3 n)
{
    n = -n;
    n /= (abs(n.x) + abs(n.y) + abs(n.z));
    n.xy = n.z >= 0.0 ? n.xy : WetSteamOctWrap(n.xy);
    return n.xy * 0.5 + 0.5;
}

float WetSteamHash(float3 p)
{
    p = frac(p * 0.1031);
    p += dot(p, p.zyx + 31.32);
    return frac((p.x + p.y) * p.z);
}

float WetSteamNoise(float2 p)
{
    float2 i = floor(p), f = frac(p);
    float2 u = f * f * (3 - 2 * f);
    float a = WetSteamHash(float3(i, 1.7)), b = WetSteamHash(float3(i + float2(1, 0), 1.7));
    float c = WetSteamHash(float3(i + float2(0, 1), 1.7)), d = WetSteamHash(float3(i + float2(1, 1), 1.7));
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}


// the gas: one noise field in the world, rising and swirling (domain-warped fbm of value noise), 0..1
float GasHash3(float3 p) { p = frac(p * 0.3183099 + 0.1); p *= 17.0; return frac(p.x * p.y * p.z * (p.x + p.y + p.z)); }
float GasNoise3(float3 x)
{
    float3 i = floor(x), f = frac(x);
    f = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(lerp(GasHash3(i), GasHash3(i + float3(1, 0, 0)), f.x), lerp(GasHash3(i + float3(0, 1, 0)), GasHash3(i + float3(1, 1, 0)), f.x), f.y),
                lerp(lerp(GasHash3(i + float3(0, 0, 1)), GasHash3(i + float3(1, 0, 1)), f.x), lerp(GasHash3(i + float3(0, 1, 1)), GasHash3(i + float3(1, 1, 1)), f.x), f.y), f.z);
}
float GasFbm(float3 p)
{
    float s = 0.0, a = 0.5;
    [unroll] for (int k = 0; k < 4; ++k) { s += a * GasNoise3(p); p = p * 2.03 + float3(17.1, 9.2, 3.7); a *= 0.5; }
    return s / 0.9375;
}
float GasField(float3 w, float t)
{
    float3 p = w * 0.085 + float3(0.0, 0.0, -t * 0.32);   // it rises
    float3 q = float3(GasFbm(p + float3(0.0, 0.0, t * 0.06)), GasFbm(p + float3(5.2, 1.3, 2.8 - t * 0.04)), 0.0);
    return GasFbm(p + 1.7 * q);                            // swirls
}

// how thick the gas is at this pixel of this particle, 0..0.62 (both drawings)
float SteamDensity(VSOut i, float d, out float gas)
{
    // the particle gives only the soft outer shape; the density inside is the gas field, the same for every particle there
    gas = GasField(i.gasPos, Look3.w);
    // the end of its life frays it: the gas field's threshold rises, so its thin parts go first (not the whole particle at once)
    float e = 1.0 - i.fade;
    float density = i.info.x * pow(saturate(1.0 - d), 1.5) * smoothstep(0.32 + 0.42 * e, 0.78 + 0.17 * e, gas) * 2.0;
    // the faint tail goes faster (the stipple shows as dots at 1..2 tenths), smoothly so no hard cut-out edge appears
    density *= smoothstep(0.025, 0.09, density);
    // never solid: even the thick middle keeps some of what is behind, so it stays a haze and not a white lump (test 17)
    return min(density, 0.62);
}

// the blended drawing's density, 0..0.28 (test 19's 0.3 read as a soft haze, test 20's 0.18 was nearly invisible, test 21's 0.24 x 0.75 showed only at
// the setting's top; the user chose 「もう少し濃く」 2026-11-29: the default now looks like test 21's top, x 1.5, a little headroom above): thinner and softer than the stipple's (test 18: blended with that one, the steam read as
// small white balls of cotton with sharp edges; the user, 2026-11-28, chose 「薄くふんわり」). A soft fall-off to the rim, a wide ramp
// over the gas field (no hard inner edges), no cut tail (the stipple's dots are gone), and a low ceiling: it never hides what is behind
// test 24 (the first look ever seen: test 23 found nothing had been drawn before; the user chose the light setting 「さらに自然に」):
// the default is test 23's light setting (x 0.5625), the rim fades out smoothly (no round outline), and the gas is read at a coarser
// scale (fewer fine grains inside)
float SteamDensitySoft(VSOut i, float d, out float gas)
{
    gas = GasField(i.gasPos * 0.6, Look3.w);
    float e = 1.0 - i.fade;
    float rim = 1.0 - d;
    float shape = exp(-2.5 * d) * rim * rim;
    float raw = i.info.x * shape * smoothstep(0.1 + 0.45 * e, 0.9 + 0.08 * e, gas) * 0.5625;
    return 0.28 * (1.0 - exp(-raw / 0.28));   // eases toward 0.28 (a hard cap left a flat disc)
}

PSOut PSSteam(VSOut i)
{
    float d = dot(i.q, i.q);
    if (d > 1.0) discard;
    if (Look2.z > 0.5) {
        // debug: a solid bright blob, no gas field and no stipple (does the draw reach the screen at all?)
        PSOut b;
        b.Diffuse = float4(4, 0, 4, 1);
        b.Albedo = float4(1, 0, 1, 1);
        b.Specular = float4(0, 0, 0, 1);
        b.Reflectance = float4(0, 0, 0, 1);
        b.NormalGlossiness = float4(WetSteamEncodeNormal(normalize(mul((float3x3)View, -normalize(i.view)))), 0.02, 1);
        b.MotionVectors = float4(0, 0, 0, 1);
        b.Masks = float4(0, 1, 0, 1);
        b.Masks2 = float4(0, 0, 0, 1);
        return b;
    }
    float gas;
    float density = SteamDensity(i, d, gas);
    // the stipple: this pixel is written when the density beats a number that changes per pixel, per particle and per frame
    // interleaved gradient noise, moved every frame and per particle: TAA averages it into a smooth haze (white noise stays grainy)
    float2 px = i.pos.xy + 5.588238 * fmod(Look.w, 64.0);
    float t = frac(frac(52.9829189 * frac(dot(px, float2(0.06711056, 0.00583715)))) + i.info.y * 0.6180339);
    if (t >= saturate(density)) discard;

    float3 V = -normalize(i.view);
    float3 L = normalize(DirLightDirection);
    // a gas has no surface: lit evenly, facing the camera, a little darker where it is thick
    float3 N = V;
    float wrap = saturate((dot(N, L) + 0.6) / 1.6) * lerp(1.05, 0.85, smoothstep(0.5, 0.9, gas));
    float back = pow(saturate(dot(-V, L)), 4.0) * Look2.x;      // the sun behind it shines through
    float3 tint = float3(1, 1, 1)   /* (white: the user preferred it to a warm base, 2026-11-28) */;
    PSOut o;
    o.Diffuse = float4(DirLightColor * (wrap * Look.x + back) * tint, 1);
    o.Specular = float4(0, 0, 0, 1);
    o.Albedo = float4(Look.yyy * tint, 1);
    o.Reflectance = float4(0, 0, 0, 1);
    float3 nV = normalize(mul((float3x3)View, N));
    o.NormalGlossiness = float4(WetSteamEncodeNormal(nV), 0.02, 1);
    float2 cur = i.cur.xy / i.cur.w, prev = i.prev.xy / i.prev.w;
    o.MotionVectors = float4(float2(-0.5, 0.5) * (cur - prev), 0, 1);
    o.Masks = float4(0, 1, 0, 1);
    o.Masks2 = float4(0, 0, 0, 1);
    return o;
}

// The blended drawing (the default since 2026-11-28: the stipple above read as a grainy smear through TAA, the user): drawn after
// the G-buffer is lit (Community Shaders' EndDeferred), into the main colour target, over what is behind; premultiplied alpha.
// Lit as above, with the skin draw's directional ambient for what the deferred lighting gave the stipple's albedo.
float4 PSSteamFwd(VSOut i) : SV_Target0
{
    float d = dot(i.q, i.q);
    if (d > 1.0) discard;
    if (Look2.z > 0.5) {
        return float4(1, 0, 1, 1);   // debug: a solid magenta blob
    }
    float gas;
    float density = SteamDensitySoft(i, d, gas);
    // the depth: what is behind this pixel and the steam, both as view depth; the steam fades out as it nears a surface
    float sd = WetSceneDepth.Load(int3(i.pos.xy, 0));
    // (A is just above 1 and B negative, so depth - A is always negative: test 23 found that max(.., 1e-7) turned both into the same
    // huge number, the soft edge 0 and every pixel discarded since the blended drawing began; keep the sign, only keep it off zero)
    float dnS = sd - Look4.x, dnM = i.pos.z - Look4.x;
    dnS = dnS < 0 ? min(dnS, -1e-7) : max(dnS, 1e-7);
    dnM = dnM < 0 ? min(dnM, -1e-7) : max(dnM, 1e-7);
    float sceneZ = Look4.y / dnS;
    float myZ = Look4.y / dnM;
    float soft = saturate((sceneZ - myZ) / max(Look4.z, 0.01));
    float a = saturate(density) * soft;
    if (a < 0.002) discard;

    float3 V = -normalize(i.view);
    float3 L = normalize(DirLightDirection);
    float3 N = V;
    float wrap = saturate((dot(N, L) + 0.6) / 1.6) * lerp(1.05, 0.85, smoothstep(0.5, 0.9, gas));
    float back = pow(saturate(dot(-V, L)), 4.0) * Look2.x;
    float3 amb = max(0, mul(DirectionalAmbient, float4(N, 1.0)));
    // in the shade (the user, after test 27: 「日陰では暗くする」): Community Shaders' sun shadow at this very pixel when it can be read
    // (a tree's leaves too), else the plugin's rays toward the sun; a little light stays (the sky around a shadow)
    float sunShade = Look6.x;
    [branch] if (Look5.w > 0.5) {
        float3 posWS = (i.gasPos - Look3.xyz) + Look5.xyz;
        sunShade = lerp(Look6.y, 1.0, WetSunShadow(posWS, abs(myZ)));
    }
    float3 c = DirLightColor * (wrap * Look.x + back) * sunShade + amb * Look.y * Look4.w;
    // less white (the user, test 24: 「白さをすこし落としたい」): 0.8 -> 0.66, and the brightest light is eased down so a sunlit
    // puff does not turn into a bright blob (test 24's back view had one at the hip); dim light is nearly unchanged
    c = c / (1.0 + 0.3 * c);
    return float4(c * 0.66 * a, a);
}
