// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// (12-19) The pixel shader registers Soaked Through binds its data at for Lighting.hlsl / Utility.hlsl (WetGame.hlsli).
// The defaults (t46..t49, t58, t59, t68, t69) fit Community Shaders 1.9 / 2.0 and Bottled Shaders. Open Shaders 2.27 declares
// t47..t49 and t69 (Common/WindowShadow.hlsli) and t58 / t59 (Lighting.hlsl's TexDeferredMasks): the injected shaders did not
// compile there and the bound data overwrote its own. So the registers are picked once, from the shader files that are
// installed: every register that Lighting.hlsl / Utility.hlsl or a file they include declares is taken; a default that is
// taken moves to a free one (first one no shader file declares at all, then one neither of the two files' includes declares).
// The injection then puts "#define WET_..._REG tN" in front of the source for the moved ones, and the plugin binds there.
// With nothing moved the source is the same as before (the shader caches stay valid).

#include <algorithm>
#include <bitset>
#include <cctype>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace WetSlots
{
	enum Id : unsigned { kBlobs, kZones, kGame, kBody, kWfrA, kWfrB, kFluidH, kFluidM, kCount };
	inline constexpr unsigned    kDefault[kCount]{ 46, 47, 48, 49, 58, 59, 68, 69 };
	inline constexpr const char* kMacro[kCount]{ "WET_BLOBS_REG", "WET_ZONES_REG", "WET_GAME_REG", "WET_BODY_REG", "WET_WFRA_REG",
		"WET_WFRB_REG", "WET_FLUIDH_REG", "WET_FLUIDM_REG" };
	inline constexpr unsigned    kMaxSlot = 128;  // D3D11: t0..t127
	inline constexpr unsigned    kMinPick = 16;   // never below: the game's own textures

	struct Set
	{
		unsigned    t[kCount]{ 46, 47, 48, 49, 58, 59, 68, 69 };
		bool        moved = false;
		bool        scanned = false;  // Lighting.hlsl was found and read
		bool        noRoom = false;   // (PickWith) not enough free registers
		std::string note;             // for the log
	};

	inline std::string ReadAll(const std::filesystem::path& a_p)
	{
		std::ifstream f(a_p, std::ios::binary);
		return f ? std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>()) : std::string();
	}

	inline bool Skipped(const std::filesystem::path& a_p)
	{
		for (const auto& part : a_p) {
			if (part == L"WetAndSweat")
				return true;  // ours (a local build includes it already)
		}
		return false;
	}

	// every "register(tN)" in the text; "Name[n] : register(tN)" takes tN..tN+n-1
	inline void Registers(std::string_view a_s, std::bitset<kMaxSlot>& a_used)
	{
		for (std::size_t p = a_s.find("register"); p != std::string_view::npos; p = a_s.find("register", p + 8)) {
			std::size_t q = p + 8;
			while (q < a_s.size() && (a_s[q] == ' ' || a_s[q] == '\t'))
				++q;
			if (q >= a_s.size() || a_s[q] != '(')
				continue;
			++q;
			while (q < a_s.size() && (a_s[q] == ' ' || a_s[q] == '\t'))
				++q;
			if (q >= a_s.size() || (a_s[q] != 't' && a_s[q] != 'T'))
				continue;
			++q;
			unsigned n = 0, digits = 0;
			while (q < a_s.size() && a_s[q] >= '0' && a_s[q] <= '9' && digits < 4) {
				n = n * 10 + static_cast<unsigned>(a_s[q] - '0');
				++q;
				++digits;
			}
			if (!digits)
				continue;
			// an array: "[count]" before the ':' that precedes "register"
			unsigned    count = 1;
			std::size_t c = p;
			while (c > 0 && (a_s[c - 1] == ' ' || a_s[c - 1] == '\t'))
				--c;
			if (c > 0 && a_s[c - 1] == ':') {
				--c;
				while (c > 0 && (a_s[c - 1] == ' ' || a_s[c - 1] == '\t'))
					--c;
				if (c > 0 && a_s[c - 1] == ']') {
					std::size_t open = a_s.rfind('[', c - 1);
					if (open != std::string_view::npos && c - 1 - open <= 4) {
						unsigned k = 0;
						bool     ok = c - 1 > open + 1;
						for (std::size_t i = open + 1; i < c - 1; ++i) {
							if (a_s[i] < '0' || a_s[i] > '9') {
								ok = false;
								break;
							}
							k = k * 10 + static_cast<unsigned>(a_s[i] - '0');
						}
						if (ok && k > 0)
							count = k;
					}
				}
			}
			for (unsigned k = 0; k < count && n + k < kMaxSlot; ++k)
				a_used.set(n + k);
		}
		// (12-19, test 151) a register named by a macro: Open Shaders' TerrainShadows.hlsli has "#define TERRAIN_SHADOW_REGISTER t60"
		// and "register(TERRAIN_SHADOW_REGISTER)", which the loop above does not see (t60 was picked, and the skin's Lighting shaders
		// with TERRAIN_SHADOWS fell back). Every "#define NAME tN" counts as declared
		auto ident = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; };
		for (std::size_t p = a_s.find("define"); p != std::string_view::npos; p = a_s.find("define", p + 6)) {
			std::size_t b = p;
			while (b > 0 && (a_s[b - 1] == ' ' || a_s[b - 1] == '\t'))
				--b;
			if (b == 0 || a_s[b - 1] != '#')
				continue;
			std::size_t q = p + 6;
			if (q >= a_s.size() || (a_s[q] != ' ' && a_s[q] != '\t'))
				continue;
			while (q < a_s.size() && (a_s[q] == ' ' || a_s[q] == '\t'))
				++q;
			const std::size_t name = q;
			while (q < a_s.size() && ident(a_s[q]))
				++q;
			if (q == name || q >= a_s.size() || (a_s[q] != ' ' && a_s[q] != '\t'))
				continue;   // (no name, or a macro with arguments)
			while (q < a_s.size() && (a_s[q] == ' ' || a_s[q] == '\t'))
				++q;
			if (q >= a_s.size() || (a_s[q] != 't' && a_s[q] != 'T'))
				continue;
			++q;
			unsigned n = 0, digits = 0;
			while (q < a_s.size() && a_s[q] >= '0' && a_s[q] <= '9' && digits < 4) {
				n = n * 10 + static_cast<unsigned>(a_s[q] - '0');
				++q;
				++digits;
			}
			if (digits && (q >= a_s.size() || !ident(a_s[q])) && n < kMaxSlot)
				a_used.set(n);
		}
	}

	// (12-19, Bottled Shaders 2.0.19) the text without what only the landscape's shaders see: the lines inside "#if defined(LANDSCAPE)"
	// (alone or and-ed with other terms; "#ifdef LANDSCAPE"; the "#else" of "#if !defined(LANDSCAPE)"), blanked, line breaks kept.
	// Bottled 2.0.19 declares nearly every register from t16 up in its two files and their includes, a good part of them for the
	// landscape only (Lighting.hlsl's displacement / RMAOS maps t80..t97, LandscapeSeams.hlsli t104..t121). Ours are only used where
	// WET_LIGHTING is (never in a landscape shader) and in Utility's depth / shadow passes; fxc fails on two resources at one register
	// only when the shader uses both, so a register only the landscape uses is free for us. Only taken when the plain count leaves no
	// room (Pick), so the registers picked for the other versions stay as they were
	inline bool LandTerm(std::string a_c, bool a_ifdef, bool a_negated)
	{
		std::string c;
		for (char ch : a_c.substr(0, a_c.find("//"))) {
			if (ch != ' ' && ch != '\t' && ch != '\r')
				c += ch;
		}
		if (a_ifdef)
			return c == "LANDSCAPE";
		if (c.find("||") != std::string::npos)
			return false;
		for (std::size_t b = 0; b <= c.size();) {
			std::size_t e = c.find("&&", b);
			if (e == std::string::npos)
				e = c.size();
			std::string t = c.substr(b, e - b);
			while (t.size() > 2 && t.front() == '(' && t.back() == ')')
				t = t.substr(1, t.size() - 2);
			if (a_negated ? (t == "!defined(LANDSCAPE)" && e == c.size() && b == 0) : (t == "defined(LANDSCAPE)" || t == "definedLANDSCAPE"))
				return true;
			b = e + 2;
		}
		return false;
	}

	inline std::string NoLandscape(const std::string& a_s)
	{
		struct Level
		{
			bool land;
			bool elseLand;
		};
		std::vector<Level> stack;
		std::string        out;
		out.reserve(a_s.size());
		for (std::size_t b = 0; b < a_s.size();) {
			std::size_t e = a_s.find('\n', b);
			e = e == std::string::npos ? a_s.size() : e + 1;
			const std::string_view line(a_s.data() + b, e - b);
			std::size_t            q = line.find_first_not_of(" \t");
			bool                   directive = false;
			if (q != std::string_view::npos && line[q] == '#') {
				q = line.find_first_not_of(" \t", q + 1);
				const std::string_view rest = q == std::string_view::npos ? std::string_view() : line.substr(q);
				auto word = [&](std::string_view w) { return rest.substr(0, w.size()) == w && (rest.size() == w.size() || !std::isalnum(static_cast<unsigned char>(rest[w.size()]))); };
				auto cond = [&](std::size_t n) { return std::string(rest.substr(std::min(n, rest.size()))); };
				if (word("ifdef")) {
					stack.push_back({ LandTerm(cond(5), true, false), false }), directive = true;
				} else if (word("ifndef")) {
					stack.push_back({ false, LandTerm(cond(6), true, false) }), directive = true;
				} else if (word("if")) {
					stack.push_back({ LandTerm(cond(2), false, false), LandTerm(cond(2), false, true) }), directive = true;
				} else if (word("elif") && !stack.empty()) {
					stack.back() = { LandTerm(cond(4), false, false), false }, directive = true;
				} else if (word("else") && !stack.empty()) {
					stack.back() = { stack.back().elseLand, false }, directive = true;
				} else if (word("endif") && !stack.empty()) {
					stack.pop_back(), directive = true;
				}
			}
			bool land = false;
			for (const auto& l : stack)
				land = land || l.land;
			if (land && !directive) {
				for (char ch : line)
					out += ch == '\n' ? '\n' : ' ';
			} else {
				out.append(line);
			}
			b = e;
		}
		return out;
	}

	// the file and every file it includes ("#include "x"": next to the including file, else from the Shaders folder)
	inline void Closure(const std::filesystem::path& a_root, const std::filesystem::path& a_file, std::set<std::wstring>& a_seen,
		std::bitset<kMaxSlot>& a_used, int a_depth = 0, bool a_noLand = false)
	{
		std::error_code ec;
		auto            key = std::filesystem::weakly_canonical(a_file, ec).wstring();
		if (ec)
			key = a_file.wstring();
		if (a_depth > 64 || !a_seen.insert(key).second || Skipped(a_file))
			return;
		const std::string s = a_noLand ? NoLandscape(ReadAll(a_file)) : ReadAll(a_file);
		if (s.empty())
			return;
		Registers(s, a_used);
		for (std::size_t p = s.find("include"); p != std::string::npos; p = s.find("include", p + 7)) {
			std::size_t b = p;
			while (b > 0 && (s[b - 1] == ' ' || s[b - 1] == '\t'))
				--b;
			if (b == 0 || s[b - 1] != '#')
				continue;
			std::size_t q = p + 7;
			while (q < s.size() && (s[q] == ' ' || s[q] == '\t'))
				++q;
			if (q >= s.size() || s[q] != '"')
				continue;
			const std::size_t e = s.find('"', q + 1);
			if (e == std::string::npos || e - q > 260)
				continue;
			const std::filesystem::path inc(std::u8string(reinterpret_cast<const char8_t*>(s.data() + q + 1), e - q - 1));
			for (const auto& base : { a_file.parent_path(), a_root }) {
				const auto cand = base / inc;
				if (std::filesystem::exists(cand, ec)) {
					Closure(a_root, cand, a_seen, a_used, a_depth + 1, a_noLand);
					break;
				}
			}
		}
	}

	inline Set PickWith(const std::filesystem::path& a_shaders, bool a_noLand)
	{
		Set             set;
		std::error_code ec;
		if (!std::filesystem::exists(a_shaders / L"Lighting.hlsl", ec)) {
			set.note = "no Shaders\\Lighting.hlsl: the default registers";
			return set;
		}
		set.scanned = true;
		std::bitset<kMaxSlot>  inclUsed;  // declared by Lighting.hlsl, Utility.hlsl and what they include: never ours
		std::set<std::wstring> seen;
		Closure(a_shaders, a_shaders / L"Lighting.hlsl", seen, inclUsed, 0, a_noLand);
		Closure(a_shaders, a_shaders / L"Utility.hlsl", seen, inclUsed, 0, a_noLand);
		std::bitset<kMaxSlot> all = inclUsed;  // declared anywhere in the Shaders folder: free ones of these are taken first
		std::size_t           files = 0;
		for (auto it = std::filesystem::recursive_directory_iterator(a_shaders, std::filesystem::directory_options::skip_permission_denied, ec);
			 !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
			if (!it->is_regular_file(ec) || Skipped(it->path()))
				continue;
			const auto ext = it->path().extension().wstring();
			if (ext != L".hlsl" && ext != L".hlsli")
				continue;
			Registers(a_noLand ? NoLandscape(ReadAll(it->path())) : ReadAll(it->path()), all);
			++files;
		}
		std::bitset<kMaxSlot> taken;
		std::vector<unsigned> moved;
		for (unsigned id = 0; id < kCount; ++id) {
			const unsigned d = kDefault[id];
			if (!inclUsed.test(d) && !taken.test(d)) {
				set.t[id] = d;
				taken.set(d);
				continue;
			}
			unsigned got = 0;
			for (int pass = 0; pass < 2 && !got; ++pass) {
				for (unsigned s = kMaxSlot - 1; s >= kMinPick && !got; --s) {
					if (taken.test(s) || inclUsed.test(s) || (pass == 0 && all.test(s)))
						continue;
					got = s;
				}
			}
			if (!got) {
				set.note = std::format("no free register for {} (t{} is declared by the shaders): the default registers", kMacro[id], d);
				Set def;
				def.scanned = true;
				def.noRoom = true;
				def.note = set.note;
				return def;
			}
			set.t[id] = got;
			taken.set(got);
			moved.push_back(id);
		}
		set.moved = !moved.empty();
		std::string list;
		for (unsigned id = 0; id < kCount; ++id)
			list += std::format("{}t{}", id ? " " : "", set.t[id]);
		set.note = std::format("{} include files and {} shader files read; registers {}{}{}", seen.size(), files, list,
			set.moved ? " (moved: the defaults are declared by these shaders)" : " (the defaults)",
			a_noLand ? "; the landscape's own declarations left out, too few free otherwise" : "");
		return set;
	}

	inline Set Pick(const std::filesystem::path& a_shaders)
	{
		Set set = PickWith(a_shaders, false);
		if (!set.noRoom)
			return set;
		Set retry = PickWith(a_shaders, true);
		if (retry.noRoom)
			retry.note = set.note + "; " + retry.note + " (without the landscape's)";
		return retry;
	}

	// once, from the game's Data\Shaders (through the mod manager's virtual folder)
	inline const Set& Get()
	{
		static const Set s = Pick(std::filesystem::path(L"Data") / L"Shaders");
		return s;
	}

	// what the injection puts in front of the source: nothing when nothing moved
	inline std::string Defines(const Set& a_set)
	{
		if (!a_set.moved)
			return {};
		std::string d = "// Soaked Through: registers moved (WetSlots.h)\n";
		for (unsigned id = 0; id < kCount; ++id) {
			if (a_set.t[id] != kDefault[id])
				d += std::format("#define {} t{}\n", kMacro[id], a_set.t[id]);
		}
		return d;
	}
}
