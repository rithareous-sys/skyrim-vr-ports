// SPDX-License-Identifier: GPL-3.0-or-later
// Wet and Sweat, game plugin: the settings page "See-through check" (see ItemView.h).
#include "ItemView.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <format>
#include <mutex>
#include <unordered_map>

#include "MenuApi.h"
#include "Settings.h"

namespace itemview
{
	namespace
	{
		std::mutex          g_lock;     // g_people: written by the main thread, read by the menu's
		std::vector<Person> g_people;
		std::atomic<std::int64_t> g_lastDraw{ 0 };   // steady clock, ms

		// the menu's own state (its thread only)
		RE::FormID g_selected = 0x14;
		struct Pending
		{
			itemthin::UserChoice                  choice;
			std::chrono::steady_clock::time_point when;
		};
		std::unordered_map<RE::FormID, Pending> g_pending;   // what was just chosen, shown until the game has taken it

		std::int64_t NowMs()
		{
			return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
		}

		std::string SlotList(std::uint32_t a_bits)
		{
			std::string s;
			for (int b = 0; b < 32; ++b) {
				if (a_bits & (1u << b)) {
					s += std::format("{}{}", s.empty() ? "" : " ", b + 30);
				}
			}
			return s;
		}

		std::string SourceText(const Item& a_it, bool a_ja)
		{
			if (a_it.head) {
				return a_ja ? "頭の装備（透けない）" : "head gear (never see-through)";
			}
			const std::string_view s = a_it.source;
			if (s == "you") {
				return a_ja ? "あなたの指定（この画面）" : "your choice (this page)";
			}
			if (s == "WET_Opaque" || s == "WET_Sheer" || s == "WET_Thin") {
				return std::format("{} {}", a_ja ? "キーワード" : "keyword", s);
			}
			if (s == "table") {
				return a_ja ? "表（WetAndSweat_Items*.ini）" : "a table (WetAndSweat_Items*.ini)";
			}
			if (s == "SLA_ArmorTransparent") {
				return a_ja ? "SLO の「透ける防具」のキーワード" : "SLO's transparent-armor keyword";
			}
			return a_ja ? "名前・メッシュ・テクスチャからの推測" : "guessed from its names, mesh and textures";
		}

		void __stdcall Render()
		{
			g_lastDraw.store(NowMs(), std::memory_order_relaxed);
			const bool ja = wetset::Japanese();
			std::vector<Person> people;
			{
				std::scoped_lock l(g_lock);
				people = g_people;
			}
			KKMenu::TextWrapped(ja ?
				"着ている服ごとに、透けの判定（0 = 透けない、1 = 一番透ける）と、その理由を出します。ここで変えた指定は WetAndSweat_Items_User.ini に保存され、キーワードや表より優先されます。" :
				"For each worn item: how see-through it was judged (0 never, 1 the most) and why. What you set here is saved to WetAndSweat_Items_User.ini and wins over keywords and tables.");
			if (people.empty()) {
				KKMenu::Text(ja ? "（ゲームを読み込むと出ます）" : "(shown once a game is loaded)");
				return;
			}
			// whose clothes
			if (std::none_of(people.begin(), people.end(), [](const Person& p) { return p.id == g_selected; })) {
				g_selected = people.front().id;
			}
			KKMenu::Text(ja ? "誰の服:" : "Whose clothes:");
			int n = 0;
			for (const auto& p : people) {
				KKMenu::PushID(1000 + n++);
				const std::string label = p.player ? (ja ? "主人公" : "Player") : (p.name.empty() ? std::format("{:08X}", p.id) : p.name);
				KKMenu::SameLine();
				if (KKMenu::RadioButton(label.c_str(), p.id == g_selected)) {
					g_selected = p.id;
				}
				KKMenu::PopID();
			}
			if (people.size() == 1) {
				KKMenu::TextWrapped(ja ? "近くの女性は、この Mod が追っている人だけが出ます（設定の「NPC」の範囲と人数）。" :
				                         "Women nearby show up while this mod follows them (the NPC range and count in the settings).");
			}
			const Person& who = *std::find_if(people.begin(), people.end(), [](const Person& p) { return p.id == g_selected; });
			KKMenu::SeparatorText(who.player ? (ja ? "主人公の服" : "The player's clothes") : who.name.c_str());
			if (who.items.empty()) {
				KKMenu::Text(ja ? "（何も着ていません）" : "(nothing worn)");
			}
			const auto now = std::chrono::steady_clock::now();
			KKMenu::PushID(static_cast<int>(who.id));   // (test 159) each person's rows open and close on their own
			std::erase_if(g_pending, [&](const auto& kv) { return now - kv.second.when > std::chrono::seconds(2); });
			int i = 0;
			for (const auto& it : who.items) {
				KKMenu::PushID(i++);
				itemthin::UserChoice u = it.user;
				if (auto p = g_pending.find(it.id); p != g_pending.end()) {
					u = p->second.choice;
				}
				const bool  mine = u.thin >= 0.0f || u.underwear != 0;
				std::string title = std::format("{}  -  {} {:.2f}{}{}###item", it.name.empty() ? (ja ? "（名前なし）" : "(no name)") : it.name,
					ja ? "透け" : "see-through", it.thin, it.underwear ? (ja ? "（下着）" : " (underwear)") : "", mine ? (ja ? "  [指定あり]" : "  [set by you]") : "");
				if (KKMenu::TreeNode(title.c_str())) {
					KKMenu::Text(std::format("{}: {}", ja ? "決め手" : "Decided by", SourceText(it, ja)).c_str());
					KKMenu::Text(std::format("{}  /  {} {}", it.key.empty() ? (ja ? "（プラグインなし）" : "(no plugin)") : it.key, ja ? "スロット" : "slots",
						SlotList(it.slots)).c_str());
					if (!it.key.empty()) {
						bool changed = false;
						// see-through: auto / never / a value
						KKMenu::Text(ja ? "透け具合:" : "See-through:");
						KKMenu::SameLine();
						if (KKMenu::RadioButton(ja ? "自動##t" : "Auto##t", u.thin < 0.0f)) {
							u.thin = -1.0f, changed = true;
						}
						KKMenu::SameLine();
						if (KKMenu::RadioButton(ja ? "透けない##t" : "Never##t", u.thin == 0.0f)) {
							u.thin = 0.0f, changed = true;
						}
						KKMenu::SameLine();
						if (KKMenu::RadioButton(ja ? "値を指定##t" : "Set a value##t", u.thin > 0.0f)) {
							if (u.thin <= 0.0f) {
								u.thin = std::clamp(it.thin > 0.01f ? it.thin : 0.5f, 0.01f, 1.0f);
							}
							changed = true;
						}
						if (u.thin > 0.0f) {
							float v = u.thin;
							if (KKMenu::SliderFloat(ja ? "透けの値##v" : "Value##v", &v, 0.01f, 1.0f)) {
								u.thin = std::clamp(v, 0.01f, 1.0f), changed = true;
							}
							KKMenu::Tooltip(ja ? "布の部品だけに効きます。金属・ガラス・革の部品は推測のまま（「透けない」は全部に効きます）。下着は、この値の 4 分の 1 で透けます。" :
							                     "Only the cloth parts take it; metal, glass and leather parts stay as guessed (Never covers every part). Underwear goes see-through at a quarter of it.");
						}
						// underwear: auto / yes / no
						KKMenu::Text(ja ? "下着:" : "Underwear:");
						KKMenu::SameLine();
						if (KKMenu::RadioButton(ja ? "自動##u" : "Auto##u", u.underwear == 0)) {
							u.underwear = 0, changed = true;
						}
						KKMenu::SameLine();
						if (KKMenu::RadioButton(ja ? "下着として扱う##u" : "Underwear##u", u.underwear > 0)) {
							u.underwear = 1, changed = true;
						}
						KKMenu::SameLine();
						if (KKMenu::RadioButton(ja ? "下着として扱わない##u" : "Not underwear##u", u.underwear < 0)) {
							u.underwear = -1, changed = true;
						}
						KKMenu::Tooltip(ja ? "下着は透けが 4 分の 1 になり、上に着た薄い服からは肌ではなく下着が透けます。" :
						                     "Underwear goes see-through at a quarter, so thin clothes over it show the underwear, not the skin.");
						if (changed) {
							g_pending[it.id] = Pending{ u, now };
							itemthin::AskUser(it.id, u);
						}
					} else {
						KKMenu::Text(ja ? "（ゲーム中に作られた品なので、指定できません）" : "(made in the game: it cannot be set here)");
					}
					if (KKMenu::TreeNode(std::format("{} ({})###parts", ja ? "部品ごと" : "Parts", it.parts.size()).c_str())) {
						for (const auto& p : it.parts) {
							KKMenu::Text(std::format("{}: {:.2f}  ({}){}{}", p.name.empty() ? "?" : p.name, p.thin, p.reason, p.underwear ? (ja ? "  下着" : "  underwear") : "",
								p.hard ? (ja ? "  金属・ガラス・革" : "  metal, glass or leather") : "").c_str());
						}
						KKMenu::TreePop();
					}
					KKMenu::TreePop();
				}
				KKMenu::PopID();
			}
			KKMenu::PopID();   // (the person's scope)
		}
	}

	bool Wanted()
	{
		const auto last = g_lastDraw.load(std::memory_order_relaxed);
		return last != 0 && NowMs() - last < 2000;
	}

	void Publish(std::vector<Person> a_people)
	{
		std::scoped_lock l(g_lock);
		g_people = std::move(a_people);
	}

	void RegisterMenu()
	{
		if (KKMenu::Installed()) {
			KKMenu::AddSectionItem("Soaked Through/See-through check", Render);
		}
	}

	std::string KeyOf(const RE::TESForm* a_form)
	{
		auto file = a_form ? a_form->GetFile(0) : nullptr;
		if (!file || !*file->fileName) {
			return {};
		}
		return std::format("{}|0x{:06X}", file->fileName, a_form->GetLocalFormID());
	}

	Item& Entry(std::vector<Item>& a_items, const RE::TESObjectARMO* a_armo, std::uint32_t a_slots, bool a_head, const itemthin::Override& a_ov)
	{
		const RE::FormID id = a_armo->GetFormID();
		for (auto& it : a_items) {
			if (it.id == id) {
				return it;
			}
		}
		Item it;
		it.id = id;
		const char* name = a_armo->GetName();
		it.name = name ? name : "";
		it.key = KeyOf(a_armo);
		it.slots = a_slots;
		it.head = a_head;
		it.source = a_ov.has ? a_ov.reason : "guess";   // (a part lifted by SLO's floor sets "SLA_ArmorTransparent": main.cpp)
		it.user = itemthin::User(id);
		return a_items.emplace_back(std::move(it));
	}
}
