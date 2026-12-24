// SPDX-License-Identifier: GPL-3.0-or-later
// (VR port, texture mode) The wet look painted into copies of a shape's own textures, for renderers whose shaders cannot be added
// to (ENB, the game's own). CSWet runs the mod's own material (WetGame.hlsli) over the shape's texture layout; CSCompose puts the
// result into the colour texture, the gloss in the normal map's alpha, or the specular map; CSMip makes the smaller levels.
// Compiled with SKINNED and one of: FACEGEN + FACEGEN_RGB_TINT (body skin), FACEGEN (face), HAIR, none (cloth).
RWTexture2D<unorm float4> Out : register(u0);
Texture2D<float4> Src : register(t0);
cbuffer Bake : register(b1)
{
	uint2  Dim;
	uint   SrcMip;
	uint   Mode;       // CSCompose: 1 colour, 2 normal map (gloss in alpha), 3 specular map
	float  AlphaMode;  // 1 colour: 0 leave alpha, 1 opaque cloth, 2 cut out at AlphaCut, 3 its own soft alpha
	float  AlphaCut;
	float  GlossDiv;   // the material's specular strength was raised by this much
	float  GlossGain;
	float  Srgb;
	float  pad0, pad1, pad2;
};
SamplerState Lin : register(s0);

#ifdef BAKE_WET
#	define ddx(x) ((x) * 0.0)
#	define ddy(x) ((x) * 0.0)
namespace SharedData
{
	static const float4 BufferDim = 0;
}
Texture2D<float4> TexColorSampler : register(t4);  // (named in WetGame.hlsli; its use there is off)
#	include "WetAndSweat/WetGame.hlsli"
Texture2D<float4> Pos : register(t1);
Texture2D<float4> Nrm : register(t2);
Texture2D<float4> Gloss : register(t3);
RWTexture2D<float4> OutWet : register(u0);   // rgb: colour, wet / dry; a: how see-through
RWTexture2D<float4> OutCoat : register(u1);  // x: the water layer, y: how smooth it is

[numthreads(8, 8, 1)] void CSWet(uint3 id : SV_DispatchThreadID)
{
	if (any(id.xy >= Dim)) return;
	float4 p = Pos.Load(int3(id.xy, 0));
	OutWet[id.xy] = float4(1, 1, 1, 0);
	OutCoat[id.xy] = 0;
	WetDraw d = WetG_Draw();
	if (p.w <= 0.0 || !d.on) return;
	float2 uv = (id.xy + 0.5) / float2(Dim);
	float2 px = 1.0 / float2(Dim);
	float3 N = Nrm.Load(int3(id.xy, 0)).xyz;
	N = dot(N, N) > 1e-6 ? normalize(N) : float3(0, 0, 1);
	float3 T = normalize(cross(abs(N.z) < 0.9 ? float3(0, 0, 1) : float3(0, 1, 0), N));
	float3 B = cross(N, T);
	float3 c0 = max(Src.SampleLevel(Lin, uv, SrcMip).rgb, 0.004), c = c0;
	float  g = 0.3;
#	if defined(WET_KIND_CLOTH)
	g = Gloss.SampleLevel(Lin, uv, SrcMip).a;
#	endif
	float  rough = 0.6, gloss = 30, clothWet, coat, coatRough, reflectScale, see;
	float3 F0 = 0.04, coatN, surfN, dropN;
	float4 drop;
	WetG_Material(d, p.xyz, uv, float2(px.x, 0), float2(0, px.y), Lin, N, N, T, B, N, g, 0.0, false, c, rough, F0, gloss, clothWet, coat, coatRough, coatN, surfN, drop, dropN, reflectScale, see);
	float smooth = saturate(1.0 - coatRough * 1.6);
#	if defined(WET_KIND_CLOTH)
	coat = max(coat, saturate(clothWet) * 0.12 * saturate(d.gloss));  // (damp cloth: a faint sheen even without a layer)
#	elif defined(WET_KIND_HAIR)
	coat = saturate(clothWet) * 0.5;
	smooth = 0.6;
#	endif
	OutWet[id.xy] = float4(clamp(c / c0, 0.0, 4.0), saturate(see));
	OutCoat[id.xy] = float4(saturate(coat), smooth, 0, 0);
}
#else
Texture2D<float4> Wet : register(t1);
Texture2D<float4> Coat : register(t2);
float3 ToSrgb(float3 c) { return c <= 0.0031308 ? c * 12.92 : 1.055 * pow(abs(c), 1.0 / 2.4) - 0.055; }

[numthreads(8, 8, 1)] void CSCompose(uint3 id : SV_DispatchThreadID)
{
	if (any(id.xy >= Dim)) return;
	float2 uv = (id.xy + 0.5) / float2(Dim);
	float4 c = Src.Load(int3(id.xy, SrcMip));
	if (Mode == 1) {
		float4 w = Wet.SampleLevel(Lin, uv, 0);
		c.rgb *= w.rgb;
		if (AlphaMode > 2.5) c.a *= 1.0 - w.a;
		else if (AlphaMode > 1.5) c.a = c.a > AlphaCut ? 1.0 - w.a : 0.0;
		else if (AlphaMode > 0.5) c.a = 1.0 - w.a;
	} else {
		float2 k = Coat.SampleLevel(Lin, uv, 0).xy;
		float  add = k.x * lerp(0.45, 1.0, k.y) * GlossGain;
		if (Mode == 2) c.a = c.a / GlossDiv + add;
		else c.rgb = c.rgb / GlossDiv + add;
	}
	c = saturate(c);
	if (Srgb > 0.5) c.rgb = ToSrgb(c.rgb);
	Out[id.xy] = c;
}

[numthreads(8, 8, 1)] void CSMip(uint3 id : SV_DispatchThreadID)
{
	uint2 sd;
	Src.GetDimensions(sd.x, sd.y);
	if (any(id.xy >= max(sd / 2, 1))) return;
	float4 sum = 0, plain = 0;
	[unroll] for (uint k = 0; k < 4; ++k)
	{
		float4 s = Src.Load(int3(min(id.xy * 2 + uint2(k & 1, k >> 1), sd - 1), 0));
		sum += float4(s.rgb * s.a, s.a);
		plain += s * 0.25;
	}
	// a colour under a hole must not bleed out; a normal map (Mode 2) is averaged plainly
	Out[id.xy] = Mode == 1 && sum.a > 0.01 ? float4(sum.rgb / sum.a, plain.a) : plain;
}
#endif
