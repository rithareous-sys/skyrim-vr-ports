"""Make the Kagura Style Armor Break version of Community Shaders' Utility.hlsl (depth pre-pass and shadow maps).
SPDX-License-Identifier: GPL-3.0-or-later (the output is a modified Community Shaders file, GPL-3.0)

usage: python patch_utility.py <Community Shaders Utility.hlsl> <out Utility.hlsl>
Without this the depth pre-pass still writes the intact garment, so the body behind a hole fails the depth test and the
hole shows the cleared G-buffer instead of skin. The tear maths is in KSAB/Tear.hlsli.
Made for Community Shaders 1.9.1 (tag v1.9.1), 2.0.0 (tag v2.0.0) and Bottled Shaders 2.0.2 / 2.0.7; each anchor must be found exactly once (where
the two differ, one of the alternatives).
1.4.1: KKModelPos is TEXCOORD9 (Open Shaders 2.27 and Bottled Shaders 2.0.19 use TEXCOORD7 in the shadow map). Left out of FUR_SHELLS permutations (Bottled Shaders' Fur Shells use b13 too).
"""
import sys

MARK = "Kagura Style Armor Break"
COND = "!defined(FUR_SHELLS) && !(defined(RENDER_DEPTH) && defined(RENDER_SHADOWMASK_ANY)) && SHADOWFILTER != 2 && (defined(RENDER_DEPTH) || defined(RENDER_SHADOWMAP))"

FIELD = f'''
#	if {COND}
	float3 KKModelPos: TEXCOORD9;  // Kagura Style Armor Break
#	endif
'''

VS_ASSIGN = f'''
#	if {COND}
	vsout.KKModelPos = input.PositionMS.xyz;  // Kagura Style Armor Break
#	endif
'''

# 1.4.1: Open Shaders 2.27's point light shadow geometry shader (ParaboloidPoint) writes the new vertices' fields by hand
GS_POINT = f"#	if {COND}\n\to.KKModelPos = a.KKModelPos * w.x + b.KKModelPos * w.y + c.KKModelPos * w.z;  // Kagura Style Armor Break\n#	endif\n"

INCLUDE = '\n#if !defined(FUR_SHELLS)\n#	include "KSAB/Tear.hlsli"  // Kagura Style Armor Break\n#endif\n'

PS_CLIP = f'''
#	if {COND}
	[branch] if (KKTearParams.x > 0.0)  // Kagura Style Armor Break: same holes as the lighting pass
	{{
		KKT_Clip(input.KKModelPos, input.PositionCS.xy);
	}}
#	endif
'''


def find_once(text, anchor):
    n = text.count(anchor)
    if n != 1:
        raise SystemExit(f"anchor found {n} times (this Community Shaders version is not supported): {anchor[:70]!r}")
    return text.index(anchor)


def insert_after(text, anchor, block):
    i = find_once(text, anchor) + len(anchor)
    return text[:i] + block + text[i:]


def insert_before(text, anchor, block):
    if isinstance(anchor, (list, tuple)):  # alternatives: exactly one of them must be there
        hits = [a for a in anchor if a in text]
        if len(hits) != 1:
            raise SystemExit(f"{len(hits)} of the anchor alternatives found (this shader version is not supported): {anchor[0][:70]!r}")
        anchor = hits[0]
    i = find_once(text, anchor)
    return text[:i] + block + text[i:]


src, dst = sys.argv[1], sys.argv[2]
t = open(src, encoding="utf-8").read()
if MARK in t:
    raise SystemExit("already patched")
t = insert_after(t, "#	if defined(DEBUG_SHADOWSPLIT)\n\tfloat Depth: TEXCOORD2;\n#	endif\n", FIELD)
t = insert_before(t, [
    "#	if defined(OFFSET_DEPTH)\n\tvsout.PositionCS.z += 10.0;\n#	endif\n",  # Community Shaders 1.9.1
    "#	if defined(OFFSET_DEPTH)\n\tvsout.PositionCS = FrameBuffer::OffsetClipDepth(vsout.PositionCS, 10.0);\n#	endif\n",  # Bottled Shaders 2.0.2 (reverse Z)
    "#	if defined(OFFSET_DEPTH)\n\tvsout.PositionCS = FrameBuffer::OffsetClipDepth(vsout.PositionCS, 5.0);\n#	endif\n",  # 1.4.1: Open Shaders 2.27
], VS_ASSIGN)
t = insert_after(t, "cbuffer AlphaTestRefCB : register(b11)\n{\n\tfloat AlphaTestRefRS : packoffset(c0);\n}\n", INCLUDE)
t = insert_after(t, "PS_OUTPUT main(PS_INPUT input)\n{\n\tPS_OUTPUT psout;\n", PS_CLIP)
GS_ANCHOR = "\to.TexCoord1 = a.TexCoord1 * w.x + b.TexCoord1 * w.y + c.TexCoord1 * w.z;\n"
if t.count(GS_ANCHOR) == 1:  # optional (1.4.1): only Open Shaders has it
    t = insert_after(t, GS_ANCHOR, GS_POINT)
open(dst, "w", encoding="utf-8", newline="\n").write(t)
print("patched ->", dst)
