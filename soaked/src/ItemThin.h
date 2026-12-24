// SPDX-License-Identifier: GPL-3.0-or-later
// Wet and Sweat, game plugin: how thin a worn item is, set by hand. Four layers, the first that says something wins:
//   0. (12-20) the player's own choice on the settings page "See-through check": Data\SKSE\Plugins\WetAndSweat_Items_User.ini,
//      lines "Plugin.esp|0x00ABCD = 0.60, auto" (see-through: auto or 0..1; underwear: auto, yes or no). Always used, also with
//      the setting itemTable off (it is what the player asked for on that page)
//   1. keywords on the item (KID can give them, and makes them when no plugin has them):
//        WET_Opaque  never see-through
//        WET_Sheer   very thin (0.85)
//        WET_ThinNN  thin NN / 100 (WET_Thin25, WET_Thin50, WET_Thin75 ... any two digits)
//   2. tables: Data\SKSE\Plugins\WetAndSweat_Items.ini and WetAndSweat_Items_*.ini, lines "Plugin.esp|0x00ABCD = 0.6"
//   3. the guess from the item's words (Classify), which SLO's SLA_ArmorTransparent can lift to at least slaSheer.
// The value replaces the guess only for the cloth of the item: a shape the guess calls metal, glass or leather stays as guessed
// (a sheer dress keeps an opaque buckle).
#pragma once

#include <string>

namespace RE
{
	class TESObjectARMO;
}

namespace itemthin
{
	struct Override
	{
		bool        has = false;   // a keyword or a table line says how thin it is
		float       thin = 0.0f;   // 0 .. 1
		float       floor = 0.0f;  // at least this thin (SLA_ArmorTransparent); 0 none
		const char* reason = "";   // "WET_Sheer", "table", "SLA_ArmorTransparent", "you"
		int         underwear = 0; // (12-20) the player's choice: 1 underwear, -1 not underwear, 0 as guessed
	};

	// (12-20) the player's choice for one item (the settings page): thin < 0 = as decided by the other layers; underwear as above
	struct UserChoice
	{
		float thin = -1.0f;
		int   underwear = 0;
	};

	void     Load();                                    // once, when the game's data is loaded (reads the tables)
	void     SetOptions(bool a_table, float a_slaSheer); // the settings itemTable and slaSheer; any thread
	Override Find(const RE::TESObjectARMO* a_armo);     // main thread

	// The shape's thinness after the item's override: a_guess is GuessThinShape's for this shape.
	float Apply(const Override& a_ov, float a_guess, bool a_hardOrLeather, const char*& a_reason);

	std::string Summary();  // for the log: how many table lines were read and resolved

	// (12-20) the settings page "See-through check"
	int        Generation();                                        // any thread: changes when a value can have changed (rescan)
	UserChoice User(RE::FormID a_id);                               // main thread
	void       AskUser(RE::FormID a_id, const UserChoice& a_choice); // any thread (the menu): applied by the next Drain
	void       Drain();                                             // main thread, often: applies the asks; writes the file a second after the last
}
