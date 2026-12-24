// SPDX-License-Identifier: GPL-3.0-or-later
// Wet and Sweat, game plugin: how thin a worn item is, set by hand (see ItemThin.h).
#include "ItemThin.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace itemthin
{
	namespace
	{
		std::unordered_map<RE::FormID, float> g_table;   // from the ini files
		int                                   g_lines = 0, g_unresolved = 0, g_files = 0;
		std::string                           g_firstMissing;

		std::atomic<bool>  g_useTable{ true };
		std::atomic<float> g_slaSheer{ 0.6f };
		std::atomic<int>   g_generation{ 0 };   // bumped when an option changes: the cache below is thrown away

		std::unordered_map<RE::FormID, Override> g_cache;  // main thread only
		int                                      g_cacheGeneration = -1;

		// (12-20) the player's choices on the settings page: main thread only, but the asks come from the menu's thread
		constexpr std::wstring_view                     kUserFile = L"WetAndSweat_Items_User.ini";
		std::unordered_map<RE::FormID, UserChoice>      g_user;
		std::unordered_map<RE::FormID, std::string>     g_userKey;    // "Plugin.esp|0x00ABCD", as it is written back
		std::vector<std::string>                        g_userKeep;   // lines of plugins not loaded now: written back as they were
		std::mutex                                      g_askLock;
		std::vector<std::pair<RE::FormID, UserChoice>> g_asks;
		bool                                            g_userDirty = false;
		std::chrono::steady_clock::time_point           g_userChanged{};

		std::string Trim(std::string s)
		{
			const auto a = s.find_first_not_of(" \t\r\n");
			if (a == std::string::npos) {
				return {};
			}
			const auto b = s.find_last_not_of(" \t\r\n");
			return s.substr(a, b - a + 1);
		}

		bool StartsWithNoCase(const char* a_text, const char* a_prefix)
		{
			for (; *a_prefix; ++a_text, ++a_prefix) {
				if (!*a_text || std::tolower(static_cast<unsigned char>(*a_text)) != std::tolower(static_cast<unsigned char>(*a_prefix))) {
					return false;
				}
			}
			return true;
		}

		// "Plugin.esp|0x00ABCD = 0.6"
		void ReadLine(const std::string& a_raw)
		{
			std::string line = a_raw;
			if (const auto c = line.find_first_of(";#"); c != std::string::npos) {
				line.resize(c);
			}
			line = Trim(line);
			if (line.empty() || (line.front() == '[' && line.find('|') == std::string::npos)) {
				return;  // a section header ("[Brackets]MyOutfitMod.esp|0x801" is a line: plugin names may start with '[')
			}
			const auto eq = line.find('=');
			const auto bar = line.find('|');
			if (eq == std::string::npos || bar == std::string::npos || bar > eq) {
				return;
			}
			++g_lines;
			const std::string plugin = Trim(line.substr(0, bar));
			std::string       id = Trim(line.substr(bar + 1, eq - bar - 1));
			const std::string value = Trim(line.substr(eq + 1));
			if (id.starts_with("0x") || id.starts_with("0X")) {
				id = id.substr(2);
			}
			RE::FormID local = 0;
			float      thin = 0.0f;
			const auto r1 = std::from_chars(id.data(), id.data() + id.size(), local, 16);
			const auto r2 = std::from_chars(value.data(), value.data() + value.size(), thin);
			if (r1.ec != std::errc{} || r2.ec != std::errc{} || !std::isfinite(thin)) {   // (12-19 review: "nan" parses)
				++g_unresolved;
				return;
			}
			auto dh = RE::TESDataHandler::GetSingleton();
			const RE::FormID full = dh ? dh->LookupFormID(local & 0x00FFFFFF, plugin) : 0;
			auto form = full ? RE::TESForm::LookupByID(full) : nullptr;
			if (!form || !form->Is(RE::FormType::Armor)) {
				++g_unresolved;
				if (g_firstMissing.empty()) {
					g_firstMissing = plugin + "|" + id;
				}
				return;
			}
			g_table[full] = std::clamp(thin, 0.0f, 1.0f);
		}

		// (12-20) the settings page's file
		std::filesystem::path UserPath()
		{
			std::error_code ec;
			return std::filesystem::current_path(ec) / L"Data" / L"SKSE" / L"Plugins" / std::wstring(kUserFile);
		}

		// "Plugin.esp|0x00ABCD", the item's own plugin and its id in that plugin (a light plugin's 0xFFF id too)
		std::string KeyOf(const RE::TESForm* a_form)
		{
			auto file = a_form ? a_form->GetFile(0) : nullptr;
			if (!file || !*file->fileName) {
				return {};
			}
			return std::format("{}|0x{:06X}", file->fileName, a_form->GetLocalFormID());
		}

		std::string Lower(std::string s)
		{
			for (auto& c : s) {
				c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
			}
			return s;
		}

		// "Plugin.esp|0x00ABCD = 0.60, auto": see-through (auto or 0..1), underwear (auto, yes or no)
		void ReadUserLine(const std::string& a_raw)
		{
			std::string line = a_raw;
			if (const auto c = line.find_first_of(";#"); c != std::string::npos) {
				line.resize(c);
			}
			line = Trim(line);
			const auto eq = line.find('=');
			const auto bar = line.find('|');
			if (line.empty() || eq == std::string::npos || bar == std::string::npos || bar > eq) {
				return;
			}
			const std::string plugin = Trim(line.substr(0, bar));
			std::string       id = Trim(line.substr(bar + 1, eq - bar - 1));
			std::string       value = Lower(Trim(line.substr(eq + 1)));
			if (id.starts_with("0x") || id.starts_with("0X")) {
				id = id.substr(2);
			}
			std::string thinText = value, underText = "auto";
			if (const auto comma = value.find(','); comma != std::string::npos) {
				thinText = Trim(value.substr(0, comma));
				underText = Trim(value.substr(comma + 1));
			}
			UserChoice u;
			if (thinText != "auto") {
				float      v = -1.0f;
				const auto r = std::from_chars(thinText.data(), thinText.data() + thinText.size(), v);
				if (r.ec != std::errc{} || !std::isfinite(v)) {
					return;
				}
				u.thin = std::clamp(v, 0.0f, 1.0f);
			}
			u.underwear = underText == "yes" ? 1 : (underText == "no" ? -1 : 0);
			RE::FormID local = 0;
			if (std::from_chars(id.data(), id.data() + id.size(), local, 16).ec != std::errc{}) {
				return;
			}
			auto dh = RE::TESDataHandler::GetSingleton();
			const RE::FormID full = dh ? dh->LookupFormID(local, plugin) : 0;
			auto form = full ? RE::TESForm::LookupByID(full) : nullptr;
			if (!form || !form->Is(RE::FormType::Armor)) {
				g_userKeep.push_back(Trim(a_raw));   // (a plugin not loaded now: kept for when it is)
				return;
			}
			if (u.thin >= 0.0f || u.underwear != 0) {
				g_user[full] = u;
				g_userKey[full] = std::format("{}|0x{:06X}", plugin, local);
			}
		}

		void LoadUser()
		{
			std::ifstream f(UserPath());
			std::string   line;
			while (f && std::getline(f, line)) {
				ReadUserLine(line);
			}
		}

		void WriteUser()
		{
			std::vector<std::string> lines;
			for (const auto& [id, u] : g_user) {
				auto k = g_userKey.find(id);
				if (k == g_userKey.end() || k->second.empty()) {
					continue;
				}
				lines.push_back(std::format("{} = {}, {}", k->second, u.thin < 0.0f ? std::string("auto") : std::format("{:.2f}", u.thin),
					u.underwear > 0 ? "yes" : (u.underwear < 0 ? "no" : "auto")));
			}
			std::sort(lines.begin(), lines.end());
			std::ofstream f(UserPath(), std::ios::binary | std::ios::trunc);
			if (!f) {
				return;
			}
			f << "; Soaked Through: your choices on the settings page \"See-through check\" (written by the game; you may edit it by hand).\r\n"
			     "; Plugin|FormID = see-through (auto, or 0 .. 1), underwear (auto, yes or no)\r\n";
			for (const auto& l : lines) {
				f << l << "\r\n";
			}
			for (const auto& l : g_userKeep) {
				f << l << "\r\n";
			}
		}
	}

	void Load()
	{
		namespace fs = std::filesystem;
		std::error_code ec;
		const fs::path  dir = "Data/SKSE/Plugins";
		// (12-19 review) the merged Data folder can hold a file whose name is outside the ANSI code page: path::string() throws for it
		// (and so does a range-for's ++), which crashed the game at data load. Names are compared wide, the walk steps with an error code
		fs::directory_iterator it(dir, ec);
		const fs::directory_iterator endIt;
		for (; !ec && it != endIt; it.increment(ec)) {
			const auto& e = *it;
			std::error_code fec;
			if (!e.is_regular_file(fec)) {
				continue;
			}
			const std::wstring name = e.path().filename().wstring();
			constexpr std::wstring_view kPrefix = L"WetAndSweat_Items";
			if (name.size() < kPrefix.size() + 4 || _wcsnicmp(name.c_str(), kPrefix.data(), kPrefix.size()) != 0 ||
				_wcsicmp(name.c_str() + name.size() - 4, L".ini") != 0) {
				continue;
			}
			if (_wcsicmp(name.c_str(), kUserFile.data()) == 0) {
				continue;  // (12-20) the settings page's file: its own format, read by LoadUser
			}
			std::ifstream f(e.path());
			std::string   line;
			++g_files;
			while (std::getline(f, line)) {
				ReadLine(line);
			}
		}
		LoadUser();
	}

	void SetOptions(bool a_table, float a_slaSheer)
	{
		a_slaSheer = std::clamp(a_slaSheer, 0.0f, 1.0f);
		const bool tableChanged = g_useTable.exchange(a_table) != a_table;
		const bool slaChanged = std::abs(g_slaSheer.exchange(a_slaSheer) - a_slaSheer) > 1e-4f;
		if (tableChanged || slaChanged) {
			++g_generation;
		}
	}

	Override Find(const RE::TESObjectARMO* a_armo)
	{
		if (!a_armo) {
			return {};
		}
		if (const int gen = g_generation.load(); gen != g_cacheGeneration) {
			g_cache.clear();
			g_cacheGeneration = gen;
		}
		if (auto it = g_cache.find(a_armo->GetFormID()); it != g_cache.end()) {
			return it->second;
		}
		Override o;
		const bool  useTable = g_useTable.load();
		const float sla = g_slaSheer.load();
		// 0. (12-20) the player's own choice on the settings page: over everything, also with itemTable off
		UserChoice user;
		if (auto u = g_user.find(a_armo->GetFormID()); u != g_user.end()) {
			user = u->second;
		}
		o.underwear = user.underwear;
		if (user.thin >= 0.0f) {
			o.has = true, o.thin = user.thin, o.reason = "you";
		} else if (useTable) {
			// 1. keywords: WET_Opaque wins over the rest (an author who says "never" means it)
			bool  opaque = false, sheer = false;
			float thinKw = -1.0f;
			for (std::uint32_t i = 0; i < a_armo->numKeywords; ++i) {
				auto kw = a_armo->keywords ? a_armo->keywords[i] : nullptr;
				const char* id = kw ? kw->GetFormEditorID() : nullptr;
				if (!id || !*id) {
					continue;
				}
				if (_stricmp(id, "WET_Opaque") == 0) {
					opaque = true;
				} else if (_stricmp(id, "WET_Sheer") == 0) {
					sheer = true;
				} else if (StartsWithNoCase(id, "WET_Thin")) {
					int n = 0;
					const char* p = id + 8;
					const auto  r = std::from_chars(p, p + std::strlen(p), n);
					if (r.ec == std::errc{} && n >= 0 && n <= 100) {
						thinKw = std::max(thinKw, static_cast<float>(n) / 100.0f);
					}
				} else if (sla > 0.0f && _stricmp(id, "SLA_ArmorTransparent") == 0) {
					o.floor = sla;
				}
			}
			if (opaque) {
				o.has = true, o.thin = 0.0f, o.reason = "WET_Opaque";
			} else if (sheer) {
				o.has = true, o.thin = 0.85f, o.reason = "WET_Sheer";
			} else if (thinKw >= 0.0f) {
				o.has = true, o.thin = thinKw, o.reason = "WET_Thin";
			} else if (auto t = g_table.find(a_armo->GetFormID()); t != g_table.end()) {
				// 2. the tables
				o.has = true, o.thin = t->second, o.reason = "table";
			}
		}
		g_cache.emplace(a_armo->GetFormID(), o);
		return o;
	}

	float Apply(const Override& a_ov, float a_guess, bool a_hardOrLeather, const char*& a_reason)
	{
		if (a_ov.has) {
			if (a_ov.thin <= 0.0f) {
				a_reason = a_ov.reason;
				return 0.0f;  // WET_Opaque / 0 in a table: every part
			}
			if (a_hardOrLeather) {
				return a_guess;  // the buckle of a sheer dress stays as it was guessed
			}
			a_reason = a_ov.reason;
			return a_ov.thin;
		}
		if (a_ov.floor > a_guess && !a_hardOrLeather) {
			a_reason = "SLA_ArmorTransparent";
			return a_ov.floor;
		}
		return a_guess;
	}

	std::string Summary()
	{
		std::string s = std::format("items: {} table file(s), {} line(s), {} item(s) resolved, {} not found; your choices {} ({} kept for plugins not loaded)",
			g_files, g_lines, g_table.size(), g_unresolved, g_user.size(), g_userKeep.size());
		if (!g_firstMissing.empty()) {
			s += std::format(" (first: {})", g_firstMissing);
		}
		return s;
	}

	int Generation() { return g_generation.load(); }

	UserChoice User(RE::FormID a_id)
	{
		auto u = g_user.find(a_id);
		return u != g_user.end() ? u->second : UserChoice{};
	}

	void AskUser(RE::FormID a_id, const UserChoice& a_choice)
	{
		std::scoped_lock l(g_askLock);
		for (auto& [id, c] : g_asks) {
			if (id == a_id) {
				c = a_choice;   // (a slider dragged: only its last value counts)
				return;
			}
		}
		g_asks.emplace_back(a_id, a_choice);
	}

	void Drain()
	{
		std::vector<std::pair<RE::FormID, UserChoice>> asks;
		{
			std::scoped_lock l(g_askLock);
			asks.swap(g_asks);
		}
		for (auto& [id, c] : asks) {
			auto form = RE::TESForm::LookupByID(id);
			if (!form || !form->Is(RE::FormType::Armor)) {
				continue;
			}
			c.thin = c.thin < 0.0f ? -1.0f : std::clamp(c.thin, 0.0f, 1.0f);
			c.underwear = std::clamp(c.underwear, -1, 1);
			if (c.thin < 0.0f && c.underwear == 0) {
				g_user.erase(id);
				g_userKey.erase(id);
			} else {
				const std::string key = KeyOf(form);
				if (key.empty()) {
					continue;   // (an item made in the game, with no plugin: nothing to write it as)
				}
				g_user[id] = c;
				g_userKey[id] = key;
			}
			++g_generation;
			g_userDirty = true;
			g_userChanged = std::chrono::steady_clock::now();
		}
		if (g_userDirty && std::chrono::steady_clock::now() - g_userChanged >= std::chrono::seconds(1)) {
			g_userDirty = false;
			WriteUser();
		}
	}
}
