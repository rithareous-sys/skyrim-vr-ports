// Copyright (C) 2026 miyata0105
// SPDX-License-Identifier: GPL-3.0-or-later
// Kagura Style Armor Break (KSAB) — torn-clothing field shared by Lighting.hlsl (colour pass) and Utility.hlsl (depth / shadow passes).
// The DLL binds this buffer (pixel shader slot b13) for worn-garment draws only; every other draw sees zeros.
// Positions are bind-pose model space (the vertex position before skinning), so the pattern sticks to the cloth.
//
// "Torn panels": the garment is cut into Voronoi panels fixed to the body. Each panel has a random tear order (lowered
// over breasts / crotch / buttocks / thighs), and a panel whose order is below the threshold is gone whole, so tearing
// only ever grows. Panel borders are warped into jagged rips and stretched vertically along the weave; a second, finer
// layer adds small rips; the cloth left next to a gone panel is bitten ragged and frayed into hanging threads.

// (VR port) b13 holds the game's own VRValues in VR; b11 (AlphaTestRef) is used by flat only
#if defined(KKT_REG)  // (texture mode) TearBake.hlsl names its own
#elif defined(VR)
#	define KKT_REG b11
#else
#	define KKT_REG b13
#endif
cbuffer KKTearCB : register(KKT_REG)
{
	float4 KKTearParams;  // x: share of panels torn away (0 = off), y: panel frequency, z: rip edge width, w: edge darkness
	float4 KKTearSeed;    // xyz: per-actor offset, w: jaggedness of the rip lines
	float4 KKTearStyle;   // x: body-region bias, y: vertical grain (0..1), z: thread fringe, w: grime (already x amount)
	float4 KKBreast;      // |x|, y, z, radius   (radius 0 = landmark unknown)
	float4 KKButt;        // |x|, y, z, radius
	float4 KKCrotch;      // |x|, y, z, radius
	float4 KKThigh;       // |x|, y, z, radius
	float4 KKScrap;       // x: on (>0), y: reach into the hole (panel units), z: opacity at the rip, w: brightness
	float4 KKBlush;       // face draws only: x: blush strength (0 = off), y: hatch-line strength, z: body specular strength for WFR (0 = off)
};

// (VR port) the same stipple in both eyes: the pixel counted from its own eye's left edge
float2 KKT_NoiseCoord(float2 screenPos)
{
#if defined(VR)
	float halfW = floor(SharedData::BufferDim.x * 0.5);
	return float2(screenPos.x >= halfW ? screenPos.x - halfW : screenPos.x, screenPos.y);
#else
	return screenPos;
#endif
}

float KKT_Hash(float3 p)
{
	p = frac(p * 0.3183099 + float3(0.71, 0.113, 0.419));
	p *= 17.0;
	return frac(p.x * p.y * p.z * (p.x + p.y + p.z));
}

float3 KKT_Hash3(float3 p)
{
	return float3(KKT_Hash(p), KKT_Hash(p + float3(17.13, 3.71, 9.29)), KKT_Hash(p + float3(5.39, 23.17, 13.07)));
}

float KKT_Noise(float3 x)
{
	float3 i = floor(x);
	float3 f = frac(x);
	f = f * f * (3.0 - 2.0 * f);
	return lerp(lerp(lerp(KKT_Hash(i + float3(0, 0, 0)), KKT_Hash(i + float3(1, 0, 0)), f.x),
					lerp(KKT_Hash(i + float3(0, 1, 0)), KKT_Hash(i + float3(1, 1, 0)), f.x), f.y),
		lerp(lerp(KKT_Hash(i + float3(0, 0, 1)), KKT_Hash(i + float3(1, 0, 1)), f.x),
			lerp(KKT_Hash(i + float3(0, 1, 1)), KKT_Hash(i + float3(1, 1, 1)), f.x), f.y),
		f.z);
}

// mirrored (left/right) soft blob around a body landmark
float KKT_Blob(float3 mp, float4 b)
{
	[flatten] if (b.w <= 0.0) return 0.0;
	float3 d = float3(abs(mp.x), mp.y, mp.z) - b.xyz;
	return exp(-dot(d, d) / (b.w * b.w));
}

// 1 where cloth gives way first: breasts, crotch, buttocks, thighs
float KKT_Bias(float3 mp)
{
	float b = KKT_Blob(mp, KKBreast);
	b = max(b, 0.9 * KKT_Blob(mp, KKCrotch));
	b = max(b, 0.8 * KKT_Blob(mp, KKButt));
	b = max(b, 0.6 * KKT_Blob(mp, KKThigh));
	return b;
}

float3 KKT_Scaled(float3 mp)
{
	return mp * KKTearParams.y + KKTearSeed.xyz;
}

float3 KKT_CellPoint(float3 cell)
{
	return cell + KKT_Hash3(cell) * 0.8 + 0.1;
}

// Panel space: scaled, stretched vertically (grain) and warped so straight Voronoi edges become ragged rips.
float3 KKT_PanelSpace(float3 mp, float freq, float3 offset)
{
	float3 p = mp * freq + KKTearSeed.xyz + offset;
	float3 w = float3(KKT_Noise(p * 2.7 + 1.3), KKT_Noise(p * 2.7 + 7.1), KKT_Noise(p * 2.7 + 3.7)) - 0.5;
	p += w * (0.3 + 2.5 * KKTearSeed.w);
	p.z *= 1.0 - 0.6 * KKTearStyle.y;
	return p;
}

// Tear order of a panel (0..1, lower = earlier). The region bias is sampled at the panel's centre so panels go whole.
float KKT_PanelOrder(float3 cell, float freq, float3 offset)
{
	float3 c = KKT_CellPoint(cell);
	c.z /= 1.0 - 0.6 * KKTearStyle.y;
	float3 centreMs = (c - KKTearSeed.xyz - offset) / freq;
	return KKT_Hash(cell + 41.7) - KKTearStyle.x * KKT_Bias(centreMs);
}

struct KKPanelHit
{
	bool   gone;  // this point's panel is torn away
	float  edge;  // gone: distance into the hole from a remaining neighbour; kept: distance to a torn neighbour (10 = none)
	float3 c1;    // this panel
	float3 c2;    // the neighbour across the nearest border
};

KKPanelHit KKT_PanelLayer(float3 mp, float freq, float threshold, float3 offset)
{
	float3 p = KKT_PanelSpace(mp, freq, offset);
	float3 i = floor(p);
	float  d1 = 64.0, d2 = 64.0;
	float3 c1 = 0, c2 = 0;
	[unroll] for (int z = -1; z <= 1; ++z)
	{
		[unroll] for (int y = -1; y <= 1; ++y)
		{
			[unroll] for (int x = -1; x <= 1; ++x)
			{
				float3 cell = i + float3(x, y, z);
				float3 d = KKT_CellPoint(cell) - p;
				float  dd = dot(d, d);
				if (dd < d1) {
					d2 = d1;
					c2 = c1;
					d1 = dd;
					c1 = cell;
				} else if (dd < d2) {
					d2 = dd;
					c2 = cell;
				}
			}
		}
	}
	KKPanelHit h;
	h.c1 = c1;
	h.c2 = c2;
	h.gone = KKT_PanelOrder(c1, freq, offset) < threshold;
	bool nbGone = KKT_PanelOrder(c2, freq, offset) < threshold;
	h.edge = (h.gone != nbGone) ? sqrt(d2) - sqrt(d1) : 10.0;
	return h;
}

// Thin black cloth left along every rip: a band reaching into the hole that fades out with distance from the edge
// (stochastic, stable within a frame across passes, so it reads as sheer cloth getting thinner).
bool KKT_Scrap(float3 mp, float into, float2 screenPos)
{
	[branch] if (KKScrap.x <= 0.0 || into >= 10.0) return false;
	float3 p = KKT_Scaled(mp);
	float  len = KKScrap.y * (0.75 + 0.5 * KKT_Noise(p * float3(5.0, 5.0, 1.5) + 19.0));  // softly uneven reach
	float  fade = 1.0 - saturate(into / max(len, 1e-4));
	fade *= fade;  // denser at the rip, thinning quickly
	return Random::InterleavedGradientNoise(KKT_NoiseCoord(screenPos), SharedData::FrameCount) < KKScrap.z * fade;
}
// Discards torn-away panels, the ragged bite along each rip and the gaps between frayed threads.
// Returns how far inside the remaining cloth this fragment is (0 at the rip), or -1 for a black scrap.
float KKT_Clip(float3 mp, float2 screenPos)
{
	float      th = KKTearParams.x;
	float      freq = KKTearParams.y;
	KKPanelHit big = KKT_PanelLayer(mp, freq, th, float3(0, 0, 0));
	[branch] if (big.gone)
	{
		if (KKT_Scrap(mp, big.edge, screenPos))
			return -1.0;
		clip(-1.0);
	}
	KKPanelHit small = KKT_PanelLayer(mp, freq * 2.3, th * 0.55, float3(31.0, 17.0, 5.0));
	clip(small.gone ? -1.0 : 1.0);
	float d = min(big.edge, small.edge * 0.6);
	float w = max(KKTearParams.z, 1e-4);
	float jag = KKT_Noise(KKT_Scaled(mp) * float3(9.0, 9.0, 3.0) + 11.0);
	float bite = w * (0.3 + jag);
	[branch] if (d < bite)
	{
		if (big.edge < 10.0 && KKT_Scrap(mp, bite - d, screenPos))
			return -1.0;
		clip(-1.0);
	}
	d -= bite;
	float k = saturate(1.0 - d / (w * 2.0));
	float threads = KKT_Noise(KKT_Scaled(mp) * float3(16.0, 16.0, 1.4) + 41.0);  // long vertical strands
	clip(threads - k * KKTearStyle.z);
	return d;
}
// Colour of the remaining cloth near a rip: scorched/dirty rim, lighter frayed fibres just inside, grime spreading out.
float3 KKT_EdgeColor(float3 c, float d, float3 mp)
{
	[branch] if (d < 0.0)  // black scrap: near-black sheer cloth with a faint weave
	{
		return KKScrap.w * (0.6 + 0.4 * KKT_Noise(KKT_Scaled(mp) * float3(20.0, 20.0, 6.0))).xxx;
	}
	float  w = max(KKTearParams.z, 1e-4);
	float3 p = KKT_Scaled(mp);
	float  rim = 1.0 - saturate(d / (w * 0.6));
	float  fray = saturate(1.0 - abs(d - w * 1.1) / (w * 0.7));
	float  fib = KKT_Noise(p * float3(14.0, 14.0, 2.0) + 7.0);
	c *= lerp(1.0, 1.0 + 0.35 * fib, fray * KKTearParams.w);
	c = lerp(c, c * float3(0.22, 0.17, 0.13), rim * KKTearParams.w);
	float grime = KKTearStyle.w * (0.5 + 0.5 * KKT_Noise(p * 0.7 + 3.0)) * saturate(1.0 - d * 1.5);
	return c * (1.0 - 0.45 * grime);
}

// Cut-in blush on the face (FaceGen draws). Positions are in the vanilla head UV layout (512 px reference): a soft
// reddening over both cheeks and the bridge of the nose, plus three short anime-style hatch lines on each cheek.
float KKT_Gauss(float2 p, float2 c, float2 r)
{
	float2 q = (p - c) / r;
	return exp(-dot(q, q));
}

float KKT_SegDist(float2 p, float2 a, float2 b)
{
	float2 v = b - a;
	float  t = saturate(dot(p - a, v) / dot(v, v));
	return length(p - (a + t * v));
}

float3 KKT_Blush(float3 c, float2 uv)
{
	float2 p = uv * 512.0;
	float  m = max(max(KKT_Gauss(p, float2(185, 232), float2(46, 26)), KKT_Gauss(p, float2(310, 232), float2(46, 26))),
		 0.5 * KKT_Gauss(p, float2(247, 222), float2(34, 10)));
	float  t = smoothstep(0.06, 0.8, m) * KKBlush.x;
	c = lerp(c, c * float3(1.05, 0.52, 0.58) + float3(0.06, 0.0, 0.01), t);
	float d = 1e3;
	[unroll] for (int s = 0; s < 2; s++)
	{
		float cx = s == 0 ? 185.0 : 310.0;
		[unroll] for (int k = -1; k <= 1; k++)
		{
			float x0 = cx + k * 14.0;
			d = min(d, KKT_SegDist(p, float2(x0 - 6.0, 244.0), float2(x0 + 6.0, 220.0)));
		}
	}
	float hatch = saturate((2.0 - d) / 1.2) * KKBlush.y;
	return lerp(c, c * float3(0.78, 0.22, 0.28), hatch);
}