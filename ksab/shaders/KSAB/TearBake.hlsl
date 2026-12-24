// SPDX-License-Identifier: GPL-3.0-or-later
// (VR port, texture mode) KSAB's tear pattern painted into a copy of the garment's own texture, for renderers whose shaders
// cannot be added to (ENB, the game's own): the holes are alpha 0, and the game's alpha test cuts them out in every pass.
#define KKT_REG b0
namespace Random
{
	float InterleavedGradientNoise(float2 uv, uint f)
	{
		return frac(52.9829189 * frac(dot(uv, float2(0.06711056, 0.00583715))));
	}
}
namespace SharedData
{
	static const uint FrameCount = 0;
}
static bool kkGone = false;
#define clip(x) { if ((x) < 0.0) kkGone = true; }
#include "Tear.hlsli"
#undef clip

cbuffer Bake : register(b1)
{
	uint2 Dim;
	uint  SrcMip;
	uint  Flags;  // 1: the garment's own alpha counts, 2: its texture is read as sRGB
};
Texture2D<float4>         Src : register(t0);
Texture2D<float4>         Pos : register(t1);
RWTexture2D<unorm float4> Out : register(u0);

float3 ToSrgb(float3 c)
{
	return c <= 0.0031308 ? c * 12.92 : 1.055 * pow(abs(c), 1.0 / 2.4) - 0.055;
}

// the place on the body, between the map's texels but never across a seam (two far places side by side in the texture)
bool Place(float2 uv, out float3 p)
{
	uint2 pd;
	Pos.GetDimensions(pd.x, pd.y);
	float2 q = uv * pd - 0.5;
	int2   i = int2(floor(q));
	float2 f = q - i;
	float4 s[4];
	float  w[4] = { (1 - f.x) * (1 - f.y), f.x * (1 - f.y), (1 - f.x) * f.y, f.x * f.y };
	int    best = -1;
	float  bw = -1.0;
	int    k;
	[unroll] for (k = 0; k < 4; ++k)
	{
		int2 c = i + int2(k & 1, k >> 1);
		c = (c + int2(pd)) % int2(pd);
		s[k] = Pos.Load(int3(c, 0));
		if (s[k].w > 0.0 && w[k] > bw) {
			bw = w[k];
			best = k;
		}
	}
	p = 0;
	if (best < 0) return false;
	float3 o = best == 0 ? s[0].xyz : best == 1 ? s[1].xyz : best == 2 ? s[2].xyz : s[3].xyz;
	float  sum = 0.0;
	[unroll] for (k = 0; k < 4; ++k)
	{
		if (s[k].w > 0.0 && distance(s[k].xyz, o) < 3.0) {
			p += s[k].xyz * w[k];
			sum += w[k];
		}
	}
	p = sum > 1e-4 ? p / sum : o;
	return true;
}

[numthreads(8, 8, 1)] void CSBake(uint3 id : SV_DispatchThreadID)
{
	if (any(id.xy >= Dim)) return;
	float4 c = Src.Load(int3(id.xy, SrcMip));
	if (!(Flags & 1)) c.a = 1.0;
	float3 mp;
	[branch] if (KKTearParams.x > 0.0 && Place((id.xy + 0.5) / float2(Dim), mp))
	{
		float  d = KKT_Clip(mp, float2(id.xy));
		float3 torn = KKT_EdgeColor(c.rgb, d, mp);
		c.rgb = kkGone ? c.rgb : torn;
		c.a = kkGone ? 0.0 : c.a;
	}
	c = saturate(c);
	if (Flags & 2) c.rgb = ToSrgb(c.rgb);
	Out[id.xy] = c;
}

[numthreads(8, 8, 1)] void CSMip(uint3 id : SV_DispatchThreadID)
{
	uint2 sd;
	Src.GetDimensions(sd.x, sd.y);
	if (any(id.xy >= max(sd / 2, 1))) return;
	float4 sum = 0;
	float3 plain = 0;
	[unroll] for (uint k = 0; k < 4; ++k)
	{
		float4 s = Src.Load(int3(min(id.xy * 2 + uint2(k & 1, k >> 1), sd - 1), 0));
		sum += float4(s.rgb * s.a, s.a);
		plain += s.rgb;
	}
	Out[id.xy] = float4(sum.a > 0.01 ? sum.rgb / sum.a : plain * 0.25, sum.a * 0.25);
}
