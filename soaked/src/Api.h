// SPDX-License-Identifier: GPL-3.0-or-later
// Wet and Sweat, game plugin: what other mods may read (stage C1, 2026-12-06; the public side is g1\api\WetAndSweatAPI.h).
//  - the exported C function WetSweat_GetState (any thread)
//  - Papyrus: WetAndSweat.GetSeeThrough / GetWetness / GetClothWetness / GetSweat / GetHeat / GetApiVersion (g1\papyrus)
//  - mod events: WetSweat_SeeThrough, WetSweat_Squirt, WetSweat_SplashedOn (sent on the main thread)
#pragma once
#include "../api/WetAndSweatAPI.h"

namespace wetapi
{
	struct Values
	{
		float seeTop = 0, seeBottom = 0, skin = 0, cloth = 0, sweat = 0, heat = 0;
	};
	void Publish(RE::FormID a_actor, const Values& a_v);   // main thread
	void Forget(RE::FormID a_actor);                       // no longer tracked
	void Reset();                                          // a load or a new game: nobody from the last one (12-19 review)
	void Squirted(RE::Actor* a_her, float a_amount);      // main thread: she squirted now (and the mod event)
	void SplashedOn(RE::Actor* a_who, RE::Actor* a_her, float a_water);   // main thread: her squirt hit a_who
	void SeeThrough(RE::Actor* a_actor, bool a_on, float a_amount);       // main thread: the mod event
	bool RegisterPapyrus(RE::BSScript::IVirtualMachine* a_vm);

	// ---- (12-19, the user: "このmodの機能を別のmodからトリガーできる口を作って"; "濡らす・乾かす, 汗・火照り, 絶頂の液・愛液,
	// 一時的に止める"; "3 つとも": Papyrus, mod events, C++) what other mods may make happen. Queued on any thread; the main thread
	// applies them at the actor's next step (the player and the people it tracks).
	enum class Cmd : std::int32_t
	{
		Soak = 1,        // amount 0..1 of water; zones (0 = all, from above as rain); where 0 skin and cloth, 1 skin only, 2 cloth only
		Dry = 2,         // amount 0..1 taken off (1 = all) in zones (0 = all)
		Sweat = 3,       // amount 0..1 as exertion, for seconds (0 = stop this mod's sweat)
		SweatBurst = 4,  // amount 0..1: a sudden sweat
		Heat = 5,        // amount -1..1 added to the body heat
		Squirt = 6,      // (explicit add-on; the player, API 3 her female partners too) amount 0..1: how aroused (harder, more)
		Slick = 7,       // amount 0..1 of slick at the vulva (a rush)
		Cum = 8,         // (explicit add-on; the player receives, API 3 her female partners too) amount ml (0 = as a climax); where 0 outside, 1 inside, 2 in her mouth; from (optional)
		Suspend = 9,     // seconds (0 = resume, < 0 until resumed): the look of this actor shows nothing (dry, no see-through, no drops)
		BlockSee = 10,   // amount 1 = no see-through on this actor, 0 = as usual
	};
	struct Command
	{
		Cmd           type = Cmd::Soak;
		RE::FormID    actor = 0;
		RE::FormID    from = 0;
		std::uint32_t zones = 0;   // a bit per wet::Zone; 0 = all
		std::int32_t  where = 0;
		float         amount = 0.0f;
		float         seconds = 0.0f;
	};
	bool                 Queue(const Command& a_c, std::string* a_why = nullptr);   // any thread: false (and why) if refused
	std::vector<Command> Take(RE::FormID a_actor);    // main thread: this actor's queued commands, oldest first
	float                Effort(RE::FormID a_actor);  // main thread: the sweat other mods asked for now (0..1)
	bool                 Suspended(RE::FormID a_actor);
	bool                 SeeBlocked(RE::FormID a_actor);   // (also while suspended)
	std::uint32_t        ZonesOf(std::string_view a_part, bool* a_ok = nullptr);   // "all", "top", "chest", "back", .. or zone names, comma separated
	void                 SetExplicit(bool a_installed);   // the explicit add-on is installed (Squirt, Cum)
	void                 InstallEvents();                 // the mod events (SoakedThrough_*)
	const char*          CommandName(Cmd a_t);            // (logs)
}
