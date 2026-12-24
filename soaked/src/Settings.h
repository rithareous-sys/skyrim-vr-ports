// SPDX-License-Identifier: GPL-3.0-or-later
// Wet and Sweat, game plugin: the mod's settings. A file (Data\SKSE\Plugins\WetAndSweat.ini) and, when SKSE Menu Framework
// is installed, a page in its menu. Every setting has the name of a key of the test control file, so both go the same way.
#pragma once

#include <string>
#include <utility>
#include <vector>

namespace wetset
{
	// (public build) the explicit add-on (the optional file) is installed: its marker Data\SKSE\Plugins\SoakedThrough_Explicit.ini
	bool ExplicitInstalled();
	void Load();                                           // once, when the game's data is loaded
	void RegisterMenu();                                   // once, after Load
	std::vector<std::pair<std::string, float>> Pairs();    // every setting as (key, value); any thread
	void Tick();                                           // now and then: writes the file a second after the last change in the menu
	bool Japanese();                                       // (12-20) the menu's language is Japanese; any thread
}
