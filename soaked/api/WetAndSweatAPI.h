// SPDX-License-Identifier: MIT
// Soaked Through - Wet Sweat and See-Through (working name: Wet and Sweat; its DLL: SoakedThrough.dll) - what other SKSE
// plugins may read (stage C1, 2026-12-06). Copy this header into your plugin; it needs nothing
// from Wet and Sweat to build, and does nothing when Wet and Sweat is not installed:
//
//     #include "WetAndSweatAPI.h"
//     WetSweatState s{};
//     if (WetAndSweat::GetState(actor, s)) { ... s.seeTop ... }
//
// Read it on any thread; the values are refreshed by Wet and Sweat about twice a second (the player and the NPCs it tracks: up
// to 32 nearby people). An actor it does not track gives false.
// Papyrus has the same values: WetAndSweat.GetSeeThrough(akActor, aiPart), GetWetness, GetClothWetness, GetSweat, GetHeat.
// Mod events (RegisterForModEvent; the sender is the actor):
//   "WetSweat_SeeThrough"  strArg "on" / "off", numArg the see-through (0..1)   the player's thin clothes went see-through / back
//   "WetSweat_Squirt"      numArg how much (about 0..2)                          she squirted as she came
//   "WetSweat_SplashedOn"  strArg the squirting actor's FormID (hex), numArg how much water
//
// (API version 2, 12-19) Making things happen: WetAndSweat::Soak(actor, 0.6f, "chest"), Dry, AddSweat, SweatBurst, AddHeat,
// Squirt, AddSlick, Cum, Suspend, Resume, BlockSeeThrough (below), the same in Papyrus (WetAndSweat.psc) and as mod events
// (akActor.SendModEvent("SoakedThrough_Soak", "chest", 0.6)). They act at the actor's next step, if Soaked Through tracks it
// (the player and up to 32 nearby people); a command for someone it does not track is dropped after 10 seconds.
// Parts: "all", "head", "hair", "face", "neck", "chest" ("breasts"), "belly", "top" (chest and belly), "back", "armpits", "torso",
// "hips", "butt", "crotch", "bottom" (hips, butt and crotch), "arms", "hands", "legs", "thighs", "calves", "feet", or one side
// ("ChestL", "ThighR", ...); several with commas ("chest,belly").
#pragma once
#include <cstdint>
#include <windows.h>

extern "C"
{
	struct WetSweatState
	{
		std::uint32_t size = sizeof(WetSweatState);   // set by the caller (newer versions only add fields at the end)
		std::uint32_t version = 0;                    // filled in: 1
		float         seeTop = 0;      // 0..1 how see-through the clothes over the breasts and belly are now (0 for NPCs, for now)
		float         seeBottom = 0;   // 0..1 .. over the hips, buttocks and crotch
		float         skin = 0;        // 0..1 water on the skin (the wettest part)
		float         cloth = 0;       // 0..1 water in the clothes (the wettest part)
		float         sweat = 0;       // 0..1 sweat (the sweatiest part)
		float         heat = 0;        // 0..1 body heat
		float         squirtAgo = -1;  // seconds since this actor last squirted (-1 never, or not lately)
		float         splashedAgo = -1;   // seconds since someone's squirt last hit this actor (-1 never)
	};
}

extern "C"
{
	// (API version 2) one command; WetSweat_Command returns 1 when taken, 0 when refused (unknown part, the explicit add-on
	// missing for Squirt / Cum, or too many waiting). Squirt / Cum: the player; from API version 3 her female partners in her scene
	// too, while the setting "Climax fluids on partners too" is on (for anyone else nothing happens)
	struct WetSweatCommand
	{
		std::uint32_t size = sizeof(WetSweatCommand);
		std::int32_t  type = 0;        // 1 Soak, 2 Dry, 3 Sweat, 4 SweatBurst, 5 Heat, 6 Squirt, 7 Slick, 8 Cum, 9 Suspend, 10 BlockSeeThrough
		float         amount = 0;      // Soak 0..1 water, Dry 0..1 taken off, Sweat 0..1 as exertion, SweatBurst 0..1, Heat -1..1,
		                               // Squirt 0..1 how aroused, Slick 0..1, Cum ml (0 = as a climax), BlockSeeThrough 1 on / 0 off
		float         seconds = 0;     // Sweat: how long (0 = stop); Suspend: how long (0 = resume, < 0 until resumed)
		std::int32_t  where = 0;       // Soak: 0 skin and cloth (as rain), 1 skin only, 2 cloth only; Cum: 0 outside, 1 inside, 2 in her mouth
		std::uint32_t zones = 0;       // a bit per part, as Soaked Through numbers them (0 = all); "part" below wins when given
		void*         from = nullptr;  // Cum: who (RE::Actor*, optional: his penis is used when he is near and tracked)
		const char*   part = nullptr;  // Soak, Dry: the parts by name (above), or null
	};
}

namespace WetAndSweat
{
	using GetStateFn = bool (*)(void* a_actor, WetSweatState* a_out);
	using CommandFn = std::int32_t (*)(void* a_actor, const WetSweatCommand* a_cmd);

	inline FARPROC Find(const char* a_name)
	{
		for (const wchar_t* name : { L"SoakedThrough.dll", L"WetAndSweat.dll", L"WetG1.dll" }) {
			if (const auto dll = GetModuleHandleW(name)) {
				if (const auto fn = GetProcAddress(dll, a_name)) {
					return fn;
				}
			}
		}
		return nullptr;
	}

	// false: Soaked Through is not loaded (or older than API version 2), or refused it
	inline bool Command(void* a_actor, WetSweatCommand a_cmd)
	{
		static CommandFn fn = nullptr;
		if (!fn) {
			fn = reinterpret_cast<CommandFn>(Find("WetSweat_Command"));
		}
		a_cmd.size = sizeof(WetSweatCommand);
		return fn && a_actor && fn(a_actor, &a_cmd) != 0;
	}
	inline bool Soak(void* a_actor, float a_amount, const char* a_part = "all", int a_where = 0)
	{
		WetSweatCommand c; c.type = 1; c.amount = a_amount; c.part = a_part; c.where = a_where;
		return Command(a_actor, c);
	}
	inline bool Dry(void* a_actor, float a_amount = 1.0f, const char* a_part = "all")
	{
		WetSweatCommand c; c.type = 2; c.amount = a_amount; c.part = a_part;
		return Command(a_actor, c);
	}
	inline bool AddSweat(void* a_actor, float a_strength, float a_seconds)
	{
		WetSweatCommand c; c.type = 3; c.amount = a_strength; c.seconds = a_seconds;
		return Command(a_actor, c);
	}
	inline bool SweatBurst(void* a_actor, float a_amount = 1.0f)
	{
		WetSweatCommand c; c.type = 4; c.amount = a_amount;
		return Command(a_actor, c);
	}
	inline bool AddHeat(void* a_actor, float a_amount)
	{
		WetSweatCommand c; c.type = 5; c.amount = a_amount;
		return Command(a_actor, c);
	}
	inline bool Squirt(void* a_actor, float a_arousal = 0.8f)
	{
		WetSweatCommand c; c.type = 6; c.amount = a_arousal;
		return Command(a_actor, c);
	}
	inline bool AddSlick(void* a_actor, float a_amount = 0.5f)
	{
		WetSweatCommand c; c.type = 7; c.amount = a_amount;
		return Command(a_actor, c);
	}
	inline bool Cum(void* a_target, void* a_from = nullptr, float a_ml = 0.0f, int a_where = 0)
	{
		WetSweatCommand c; c.type = 8; c.amount = a_ml; c.where = a_where; c.from = a_from;
		return Command(a_target, c);
	}
	inline bool Suspend(void* a_actor, float a_seconds = -1.0f)
	{
		WetSweatCommand c; c.type = 9; c.seconds = a_seconds;
		return Command(a_actor, c);
	}
	inline bool Resume(void* a_actor) { return Suspend(a_actor, 0.0f); }
	inline bool BlockSeeThrough(void* a_actor, bool a_block = true)
	{
		WetSweatCommand c; c.type = 10; c.amount = a_block ? 1.0f : 0.0f;
		return Command(a_actor, c);
	}

	// false: Wet and Sweat is not loaded, or does not track this actor
	inline bool GetState(void* a_actor, WetSweatState& a_out)
	{
		static GetStateFn fn = nullptr;   // (looked up until found: plugins load one after another)
		if (!fn) {
			// (the public release's DLL name first - Soaked Through, 12-06 - then the older names: an earlier plan's and the
			// development build's)
			for (const wchar_t* name : { L"SoakedThrough.dll", L"WetAndSweat.dll", L"WetG1.dll" }) {
				if (const auto dll = GetModuleHandleW(name)) {
					fn = reinterpret_cast<GetStateFn>(GetProcAddress(dll, "WetSweat_GetState"));
					if (fn) {
						break;
					}
				}
			}
		}
		a_out.size = sizeof(WetSweatState);
		return fn && a_actor && fn(a_actor, &a_out);
	}
}
