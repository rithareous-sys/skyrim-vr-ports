"""Make the Kagura Style Armor Break version of Community Shaders' Lighting.hlsl.
SPDX-License-Identifier: GPL-3.0-or-later (the output is a modified Community Shaders file, GPL-3.0)

usage: python patch_lighting.py <Community Shaders Lighting.hlsl> <out Lighting.hlsl>
The tear maths lives in Shaders/KSAB/Tear.hlsli (shared with Utility.hlsl); this only wires it in:
  1. the include in the pixel-shader section,
  2. the clip at the top of the pixel shader's main,
  3. the scorched rim / fibres / grime on the base colour,
  4. the cut-in blush on FaceGen draws.
Made for Community Shaders 1.9.1 (tag v1.9.1), 2.0.0 (tag v2.0.0) and Bottled Shaders 2.0.2 / 2.0.7 (a Community Shaders fork). Each anchor must be
found exactly once; the script stops otherwise, so a release that moved things is noticed instead of patched wrongly.
Several anchors are listed where the builds differ.
Bottled Shaders' Fur Shells use the same constant buffer slot (b13) in their FUR_SHELLS permutations, so every KSAB part
is left out of those: a garment drawn with fur shells is not torn.
"""
import sys

MARK = "Kagura Style Armor Break"

INCLUDE = '\n#	if !defined(FUR_SHELLS)\n#		include "KSAB/Tear.hlsli"  // Kagura Style Armor Break\n#	endif\n'

CLIP = r'''
	// Kagura Style Armor Break: tear holes into worn garments (the DLL binds b13 only for those draws)
#	if !defined(LANDSCAPE) && !defined(LODLANDSCAPE) && !defined(FUR_SHELLS)
	float kkTearD = 1000.0;
	[branch] if (KKTearParams.x > 0.0)
	{
		kkTearD = KKT_Clip(input.ModelPosition.xyz, input.Position.xy);
	}
#	endif
'''

EDGE = r'''
#		if !defined(LANDSCAPE) && !defined(LODLANDSCAPE) && !defined(FUR_SHELLS)
	[branch] if (KKTearParams.x > 0.0)  // Kagura Style Armor Break: scorched rim, frayed fibres, grime
	{
		baseColor.rgb = KKT_EdgeColor(baseColor.rgb, kkTearD, input.ModelPosition.xyz);
	}
#		endif
'''

BLUSH = r'''
#	if (defined(FACEGEN) || defined(FACEGEN_RGB_TINT)) && !defined(FUR_SHELLS)
	[branch] if (KKBlush.x > 0.0)  // Kagura Style Armor Break: cut-in blush
	{
		baseColor.xyz = KKT_Blush(baseColor.xyz, uv);
	}
#	endif
'''

ANCHORS = [
    ("include", ["cbuffer AlphaTestRefBuffer : register(b11)\n{\n\tfloat AlphaTestRefRS : packoffset(c0);\n}\n"], INCLUDE),
    ("clip", ["PS_OUTPUT main(PS_INPUT input, bool frontFace : SV_IsFrontFace)\n{\n\tPS_OUTPUT psout;\n"], CLIP),
    ("rim", [
        # Community Shaders 1.9.1 (its Lighting.hlsl is the same file as 1.9.0's)
        "\tbaseColor = float4(Color::Diffuse(rawBaseColor.rgb), rawBaseColor.a);\n\tfloat4 normalColor;\n",
        # some 1.9.x development builds, and Bottled Shaders 2.0.2
        "ColorManagement::DiffuseToWorking(sampledBaseColor, PBRTextures);\n\tbaseColor.rgb = Color::Albedo(baseColor.rgb);\n\tfloat4 normalColor;\n",
        # 1.4.1: Open Shaders 2.27
        "\tbaseColor = float4(Color::Albedo(rawBaseColor.rgb), rawBaseColor.a);\n#\t\tendif\n\tfloat4 normalColor;\n",
    ], EDGE),
    ("blush", ["#\tendif  // FACEGEN\n"], BLUSH),
]


def insert_after(text, name, anchors, block):
    for anchor in anchors:
        n = text.count(anchor)
        if n == 1:
            i = text.index(anchor) + len(anchor)
            return text[:i] + block + text[i:]
        if n > 1:
            raise SystemExit(f"{name}: anchor found {n} times: {anchor[:60]!r}")
    raise SystemExit(f"{name}: no anchor found - this Community Shaders version is not supported")


src, dst = sys.argv[1], sys.argv[2]
t = open(src, encoding="utf-8").read()
if MARK in t:
    raise SystemExit("already patched")
for name, anchors, block in ANCHORS:
    t = insert_after(t, name, anchors, block)
open(dst, "w", encoding="utf-8", newline="\n").write(t)
print("patched ->", dst)
