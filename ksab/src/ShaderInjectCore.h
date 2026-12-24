// Kagura Style Armor Break (KSAB) - shader source injection, the text part (no game or Windows code: the desk test
// tools/inject_test.cpp builds it on its own).
// Copyright (C) 2026 miyata0105
// SPDX-License-Identifier: GPL-3.0-or-later
//
// 1.3.0: instead of shipping Community Shaders' Lighting.hlsl / Utility.hlsl patched for each version, KSAB puts the same
// four blocks into whatever version is installed, while Community Shaders compiles it (see ShaderInject.h). The blocks
// and anchors are those of shaders/patch_lighting.py and shaders/patch_utility.py, applied the same way, so the result is
// byte for byte what the scripts write (the desk test checks that on every version the scripts know). Only when an exact
// anchor is missing, a looser match that ignores differences in spaces, tabs and line breaks is tried.
// Every anchor must be found, or the file is left as it is: never half patched.
// 1.4.1: KKModelPos moved to TEXCOORD9, and carried through Open Shaders' point light shadow geometry shader (see kUtilityField);
// Open Shaders 2.27's forms of the rim and vertex position anchors (before, Open got no tear code at all).
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace KSABInject
{
	inline constexpr std::string_view kMark = "Kagura Style Armor Break";

	enum class File
	{
		Lighting,
		Utility
	};

	// the file from a path or a source name ("...\Shaders\Lighting.hlsl"), by its file name only, any case
	inline std::optional<File> Classify(std::string_view a_path)
	{
		auto slash = a_path.find_last_of("\\/");
		auto name = slash == std::string_view::npos ? a_path : a_path.substr(slash + 1);
		auto eq = [&](std::string_view b) {
			if (name.size() != b.size())
				return false;
			for (std::size_t i = 0; i < b.size(); ++i) {
				char c = name[i];
				if (c >= 'A' && c <= 'Z')
					c = static_cast<char>(c - 'A' + 'a');
				if (c != b[i])
					return false;
			}
			return true;
		};
		if (eq("lighting.hlsl"))
			return File::Lighting;
		if (eq("utility.hlsl"))
			return File::Utility;
		return std::nullopt;
	}

	struct Result
	{
		bool        injected = false;
		bool        alreadyPatched = false;  // the source already has the tear code (shipped 1.2.x files, a local build): left alone
		bool        tolerant = false;        // an exact anchor was missing; the whitespace-tolerant match was used
		std::string text;                    // the injected source (only when injected)
		std::string note;                    // why not injected / which anchor was missing
	};

	namespace detail
	{
		// ---------------------------------------------------------------- the blocks (same text as the patch scripts)
		inline const std::string kLightingInclude =
			"\n#\tif !defined(FUR_SHELLS)\n#\t\tinclude \"KSAB/Tear.hlsli\"  // Kagura Style Armor Break\n#\tendif\n";

		inline const std::string kLightingClip =
			"\n"
			"\t// Kagura Style Armor Break: tear holes into worn garments (the DLL binds b13 only for those draws)\n"
			"#\tif !defined(LANDSCAPE) && !defined(LODLANDSCAPE) && !defined(FUR_SHELLS)\n"
			"\tfloat kkTearD = 1000.0;\n"
			"\t[branch] if (KKTearParams.x > 0.0)\n"
			"\t{\n"
			"\t\tkkTearD = KKT_Clip(input.ModelPosition.xyz, input.Position.xy);\n"
			"\t}\n"
			"#\tendif\n";

		inline const std::string kLightingEdge =
			"\n"
			"#\t\tif !defined(LANDSCAPE) && !defined(LODLANDSCAPE) && !defined(FUR_SHELLS)\n"
			"\t[branch] if (KKTearParams.x > 0.0)  // Kagura Style Armor Break: scorched rim, frayed fibres, grime\n"
			"\t{\n"
			"\t\tbaseColor.rgb = KKT_EdgeColor(baseColor.rgb, kkTearD, input.ModelPosition.xyz);\n"
			"\t}\n"
			"#\t\tendif\n";

		inline const std::string kLightingBlush =
			"\n"
			"#\tif (defined(FACEGEN) || defined(FACEGEN_RGB_TINT)) && !defined(FUR_SHELLS)\n"
			"\t[branch] if (KKBlush.x > 0.0)  // Kagura Style Armor Break: cut-in blush\n"
			"\t{\n"
			"\t\tbaseColor.xyz = KKT_Blush(baseColor.xyz, uv);\n"
			"\t}\n"
			"#\tendif\n";

		inline const std::string kUtilityCond =
			"!defined(FUR_SHELLS) && !(defined(RENDER_DEPTH) && defined(RENDER_SHADOWMASK_ANY)) && SHADOWFILTER != 2 && "
			"(defined(RENDER_DEPTH) || defined(RENDER_SHADOWMAP))";

		// 1.4.1: TEXCOORD9 (was 7). Open Shaders 2.27 and Bottled Shaders 2.0.19 give TEXCOORD7 to the shadow map's CasterClipZW
		// and the window pane's TransmitOnly, so their shadow permutations did not compile ("output TEXCOORD7 used more than once")
		// and fell back to the untouched file: no holes in those shadows. 9 to 15 are free in every version known (Wet and Sweat
		// takes 6, or 8 in Open's point light shadow)
		inline const std::string kUtilityField =
			"\n#\tif " + kUtilityCond + "\n\tfloat3 KKModelPos: TEXCOORD9;  // Kagura Style Armor Break\n#\tendif\n";

		inline const std::string kUtilityVsAssign =
			"\n#\tif " + kUtilityCond + "\n\tvsout.KKModelPos = input.PositionMS.xyz;  // Kagura Style Armor Break\n#\tendif\n";

		// 1.4.1: Open Shaders 2.27 cuts the point light (paraboloid) shadow's triangles again in its geometry shader
		// (ParaboloidPoint), which writes each field of the new vertices by hand: ours goes through there too
		inline const std::string kUtilityGsPoint =
			"#\tif " + kUtilityCond + "\n\to.KKModelPos = a.KKModelPos * w.x + b.KKModelPos * w.y + c.KKModelPos * w.z;  // Kagura Style Armor Break\n#\tendif\n";

		inline const std::string kUtilityInclude =
			"\n#if !defined(FUR_SHELLS)\n#\tinclude \"KSAB/Tear.hlsli\"  // Kagura Style Armor Break\n#endif\n";

		inline const std::string kUtilityPsClip =
			"\n#\tif " + kUtilityCond +
			"\n"
			"\t[branch] if (KKTearParams.x > 0.0)  // Kagura Style Armor Break: same holes as the lighting pass\n"
			"\t{\n"
			"\t\tKKT_Clip(input.KKModelPos, input.PositionCS.xy);\n"
			"\t}\n"
			"#\tendif\n";

		// ---------------------------------------------------------------- matching
		struct Span
		{
			std::size_t begin, end;
		};

		inline bool IsWs(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }

		// exact: every non-overlapping occurrence (as Python's str.count / str.index)
		inline std::vector<Span> FindExact(const std::string& a_text, const std::string& a_anchor)
		{
			std::vector<Span> out;
			for (std::size_t pos = a_text.find(a_anchor); pos != std::string::npos; pos = a_text.find(a_anchor, pos + a_anchor.size()))
				out.push_back({ pos, pos + a_anchor.size() });
			return out;
		}

		// tolerant: a run of whitespace in the anchor matches any run of whitespace (one or more) in the text. A run at
		// the anchor's end that holds a line break stops at the text's first line break, so a block put after it starts
		// on a new line as with the exact match.
		inline bool MatchAt(const std::string& t, std::size_t p, const std::string& a, std::size_t& o_end)
		{
			std::size_t i = 0;
			while (i < a.size()) {
				if (IsWs(a[i])) {
					std::size_t j = i;
					bool        hasNl = false;
					while (j < a.size() && IsWs(a[j]))
						hasNl |= a[j++] == '\n';
					if (p >= t.size() || !IsWs(t[p]))
						return false;
					if (j == a.size() && hasNl) {  // trailing run: up to and with the first line break
						while (p < t.size() && IsWs(t[p]) && t[p] != '\n')
							++p;
						if (p >= t.size() || t[p] != '\n')
							return false;
						++p;
					} else {
						while (p < t.size() && IsWs(t[p]))
							++p;
					}
					i = j;
				} else {
					if (p >= t.size() || t[p] != a[i])
						return false;
					++p;
					++i;
				}
			}
			o_end = p;
			return true;
		}

		inline std::vector<Span> FindTolerant(const std::string& a_text, const std::string& a_anchor)
		{
			std::vector<Span> out;
			std::size_t       lead = 0;  // the anchor's leading whitespace is not required
			while (lead < a_anchor.size() && IsWs(a_anchor[lead]))
				++lead;
			const std::string a = a_anchor.substr(lead);
			if (a.empty())
				return out;
			for (std::size_t p = a_text.find(a[0]); p != std::string::npos; p = a_text.find(a[0], p + 1)) {
				std::size_t end = 0;
				if (MatchAt(a_text, p, a, end)) {
					out.push_back({ p, end });
					p = end - 1;  // non-overlapping
				}
			}
			return out;
		}

		inline std::vector<Span> Find(const std::string& a_text, const std::string& a_anchor, bool a_tolerant)
		{
			return a_tolerant ? FindTolerant(a_text, a_anchor) : FindExact(a_text, a_anchor);
		}

		// patch_lighting.py's insert_after: the first alternative found exactly once wins; one found more than once fails
		inline bool InsertAfterFirst(std::string& t, const std::vector<std::string>& a_anchors, const std::string& a_block, bool a_tol,
			const char* a_name, std::string& o_note)
		{
			for (auto& anchor : a_anchors) {
				auto hits = Find(t, anchor, a_tol);
				if (hits.size() == 1) {
					t.insert(hits[0].end, a_block);
					return true;
				}
				if (hits.size() > 1) {
					o_note = std::string(a_name) + ": anchor found " + std::to_string(hits.size()) + " times";
					return false;
				}
			}
			o_note = std::string(a_name) + ": no anchor found";
			return false;
		}

		// patch_utility.py's insert_after / insert_before: the anchor exactly once; for alternatives, exactly one of them
		// present, and that one exactly once
		inline bool InsertOnce(std::string& t, const std::vector<std::string>& a_anchors, const std::string& a_block, bool a_after,
			bool a_tol, const char* a_name, std::string& o_note)
		{
			const std::string* anchor = &a_anchors[0];
			if (a_anchors.size() > 1) {
				int present = 0;
				for (auto& a : a_anchors) {
					if (!Find(t, a, a_tol).empty()) {
						anchor = &a;
						++present;
					}
				}
				if (present != 1) {
					o_note = std::string(a_name) + ": " + std::to_string(present) + " of the anchor alternatives found";
					return false;
				}
			}
			auto hits = Find(t, *anchor, a_tol);
			if (hits.size() != 1) {
				o_note = std::string(a_name) + ": anchor found " + std::to_string(hits.size()) + " times";
				return false;
			}
			t.insert(a_after ? hits[0].end : hits[0].begin, a_block);
			return true;
		}

		inline bool ApplyLighting(std::string& t, bool a_tol, std::string& o_note)
		{
			return InsertAfterFirst(t, { "#\tif !defined(VR)\ncbuffer AlphaTestRefBuffer : register(b11)\n{\n\tfloat AlphaTestRefRS : packoffset(c0);\n}\n#\tendif\n",  // (VR port) outside the flat-only block
			           "cbuffer AlphaTestRefBuffer : register(b11)\n{\n\tfloat AlphaTestRefRS : packoffset(c0);\n}\n" },
			           kLightingInclude, a_tol, "include", o_note) &&
			       InsertAfterFirst(t, { "PS_OUTPUT main(PS_INPUT input, bool frontFace : SV_IsFrontFace)\n{\n\tPS_OUTPUT psout;\n",
					   "\tbool frontFace : SV_IsFrontFace)\n{\n\tPS_OUTPUT psout;\n" },  // (VR port) Open Shaders 2.28
					   kLightingClip, a_tol, "clip", o_note) &&
			       InsertAfterFirst(t,
					   {
						   // Community Shaders 1.9.1 (its Lighting.hlsl is the same file as 1.9.0's)
						   "\tbaseColor = float4(Color::Diffuse(rawBaseColor.rgb), rawBaseColor.a);\n\tfloat4 normalColor;\n",
						   // Community Shaders 2.0.0, some 1.9.x development builds, Bottled Shaders 2.0.2 / 2.0.7
						   "ColorManagement::DiffuseToWorking(sampledBaseColor, PBRTextures);\n\tbaseColor.rgb = Color::Albedo(baseColor.rgb);\n\tfloat4 normalColor;\n",
						   // 1.4.1: Open Shaders 2.27 (after the world map / mesh #if, so both get the rim)
						   "\tbaseColor = float4(Color::Albedo(rawBaseColor.rgb), rawBaseColor.a);\n#\t\tendif\n\tfloat4 normalColor;\n",
					   },
					   kLightingEdge, a_tol, "rim", o_note) &&
			       InsertAfterFirst(t, { "#\tendif  // FACEGEN\n" }, kLightingBlush, a_tol, "blush", o_note);
		}

		// 1.4.1: places only some versions have (Open Shaders' geometry shader): in when the anchor is there exactly once, left out
		// otherwise (never a failure)
		inline bool ApplyUtilityOptional(std::string& t, bool a_tol)
		{
			auto hits = Find(t, "\to.TexCoord1 = a.TexCoord1 * w.x + b.TexCoord1 * w.y + c.TexCoord1 * w.z;\n", a_tol);
			if (hits.size() == 1)
				t.insert(hits[0].end, kUtilityGsPoint);
			return true;
		}

		inline bool ApplyUtility(std::string& t, bool a_tol, std::string& o_note)
		{
			return InsertOnce(t, { "#\tif defined(DEBUG_SHADOWSPLIT)\n\tfloat Depth: TEXCOORD2;\n#\tendif\n" }, kUtilityField, true, a_tol,
			           "field", o_note) &&
			       InsertOnce(t,
					   {
						   "#\tif defined(OFFSET_DEPTH)\n\tvsout.PositionCS.z += 10.0;\n#\tendif\n",  // Community Shaders 1.9.1 / 2.0.0
						   "#\tif defined(OFFSET_DEPTH)\n\tvsout.PositionCS = FrameBuffer::OffsetClipDepth(vsout.PositionCS, 10.0);\n#\tendif\n",  // Bottled Shaders (reverse Z)
						   "#\tif defined(OFFSET_DEPTH)\n\tvsout.PositionCS = FrameBuffer::OffsetClipDepth(vsout.PositionCS, 5.0);\n#\tendif\n",  // 1.4.1: Open Shaders 2.27
					   },
					   kUtilityVsAssign, false, a_tol, "vertex position", o_note) &&
			       InsertAfterFirst(t, { "#\tif !defined(VR)\ncbuffer AlphaTestRefCB : register(b11)\n{\n\tfloat AlphaTestRefRS : packoffset(c0);\n}\n#\tendif  // !VR\n",
					   "cbuffer AlphaTestRefCB : register(b11)\n{\n\tfloat AlphaTestRefRS : packoffset(c0);\n}\n" }, kUtilityInclude,
					   a_tol, "include", o_note) &&
			       InsertOnce(t, { "PS_OUTPUT main(PS_INPUT input)\n{\n\tPS_OUTPUT psout;\n" }, kUtilityPsClip, true, a_tol, "clip", o_note) &&
			       ApplyUtilityOptional(t, a_tol);
		}

		// Python's text mode (the patch scripts): "\r\n" and a lone "\r" become "\n"
		inline std::string NormalizeNewlines(std::string_view a_src)
		{
			std::string out;
			out.reserve(a_src.size());
			for (std::size_t i = 0; i < a_src.size(); ++i) {
				if (a_src[i] == '\r') {
					out.push_back('\n');
					if (i + 1 < a_src.size() && a_src[i + 1] == '\n')
						++i;
				} else {
					out.push_back(a_src[i]);
				}
			}
			return out;
		}
	}

	// a_src: the file's bytes as Community Shaders read them
	// a source that already has the tear code: KSAB's shipped files (the mark), and builds patched before the mod had its
	// name (their comments say "KK Tattered Garb"), which all include KSAB/Tear.hlsli and read KKTearParams
	inline bool AlreadyPatched(std::string_view a_src)
	{
		return a_src.find(kMark) != std::string_view::npos || a_src.find("KSAB/Tear.hlsli") != std::string_view::npos ||
		       a_src.find("KKTearParams") != std::string_view::npos;
	}

	inline Result Inject(File a_file, std::string_view a_src)
	{
		Result r;
		if (AlreadyPatched(a_src)) {
			r.alreadyPatched = true;
			r.note = "already has the tear code";
			return r;
		}
		const std::string base = detail::NormalizeNewlines(a_src);
		for (bool tol : { false, true }) {
			std::string t = base;
			std::string note;
			const bool  ok = a_file == File::Lighting ? detail::ApplyLighting(t, tol, note) : detail::ApplyUtility(t, tol, note);
			if (ok) {
				r.injected = true;
				r.tolerant = tol;
				r.text = std::move(t);
				r.note.clear();
				return r;
			}
			if (!tol)
				r.note = note;  // report the exact pass's reason (the tolerant one only adds to it)
			else
				r.note += "; whitespace-tolerant match: " + note;
		}
		return r;
	}
}
