// SPDX-License-Identifier: GPL-3.0-or-later
// Wet and Sweat, game plugin: the settings page "See-through check" (12-20, the user: "設定画面で透けの判定の確認、管理をできる
// 機能を追加して"). For the player and the women nearby whose clothes this mod follows, every worn item with how see-through it
// was judged (0 never .. 1 the most), why, whether it counts as underwear, and each of its parts (folded). Each item can be set
// by hand: see-through auto / never / a value, underwear auto / yes / no. The choices go to ItemThin's first layer and to
// Data\SKSE\Plugins\WetAndSweat_Items_User.ini.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "ItemThin.h"

namespace itemview
{
	struct Part
	{
		std::string name;              // the shape's name in the mesh
		float       thin = 0.0f;       // its see-through after everything
		std::string reason;            // the word or layer that decided it
		bool        underwear = false;
		bool        hard = false;      // metal, glass or leather: a value set by hand leaves it as guessed (0 excepted)
	};

	struct Item
	{
		RE::FormID           id = 0;
		std::string          name;     // the item's shown name
		std::string          key;      // "Plugin.esp|0x00ABCD"
		std::uint32_t        slots = 0; // body slots, bit 0 = slot 30
		float                thin = 0.0f;   // its thinnest-looking part (what the see-through of the body part under it uses)
		bool                 underwear = false;
		bool                 head = false;  // head gear: never see-through
		std::string          source;   // the layer that set it: "you", "WET_Opaque", "WET_Sheer", "WET_Thin", "table", "SLA_ArmorTransparent", "guess"
		itemthin::UserChoice user;     // the player's choice now
		std::vector<Part>    parts;
	};

	struct Person
	{
		RE::FormID        id = 0;
		std::string       name;
		bool              player = false;
		std::vector<Item> items;
	};

	bool Wanted();                              // any thread: the page was drawn in the last 2 s (then the main thread publishes)
	void Publish(std::vector<Person> a_people); // main thread
	void RegisterMenu();                        // once, after the settings' page

	// main thread, while judging an item's parts: the entry of this item in a_items (made the first time)
	Item& Entry(std::vector<Item>& a_items, const RE::TESObjectARMO* a_armo, std::uint32_t a_slots, bool a_head, const itemthin::Override& a_ov);
	std::string KeyOf(const RE::TESForm* a_form);
}
