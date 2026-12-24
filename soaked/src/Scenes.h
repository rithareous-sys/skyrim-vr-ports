// SPDX-License-Identifier: GPL-3.0-or-later
// Wet and Sweat, game plugin: what other mods tell the body (moved here from the author's DripSim sweat mode):
//  - OStim: the player's scene heats the player up (more with OStim's excitement) and the NPCs in it (the ones right next to the
//    player while it runs); a climax (ostim_actor_orgasm, sender = the actor) is a sudden flush of sweat for that actor.
//  - Mod events for other mods (Papyrus: akActor.SendModEvent(...), the sender is the actor; none = the player):
//      WetAndSweat_Sweat      strArg = a source name of your choice, numArg = how hard it makes the actor sweat (0..1; 0 clears it)
//      WetAndSweat_SweatBurst numArg = a sudden flush of sweat now (0..1)
//      WetAndSweat_Water      numArg = water poured over the actor now (0..1)
//    DripSim's DripSim_Sweat / DripSim_SweatBurst / DripSim_Soak are taken as well (Wet and Sweat replaces DripSim).
#pragma once

namespace wetscene
{
	struct Config  // settings: ostim, ostimBase, ostimExcitement, orgasmBurst
	{
		bool  ostim = true;
		float base = 0.45f;        // effort of a scene at no excitement ..
		float excitement = 0.55f;  // .. plus this much at full excitement (OActor.GetExcitement / 100)
		float burst = 0.6f;        // a climax: a flush of sweat of this strength
	};

	void Install();                     // once, when the game's data is loaded
	void Configure(const Config& a_c);  // any thread
	void Reset();                       // a game is loaded: nothing carries over

	// main thread, every state step
	void Tick(float a_dt);
	// how hard the actor works because of a scene or a mod's source (0..1; the state takes the most of this and its own exertion)
	float Effort(RE::Actor* a_actor);
	// what was poured over the actor or burst out of it since the last call (0 = nothing)
	float TakeBurst(RE::FormID a_actor);
	float TakeWater(RE::FormID a_actor);
	// whether the actor had a climax (OStim's ostim_actor_orgasm) in the last few seconds, not yet taken
	bool  TakeClimax(RE::FormID a_actor);
	// (12-18 the user: "no white liquid or squirt seen in the game") how many ostim_actor_orgasm events came, from whom the last,
	// and whether it was taken (the OStim setting on); for the log
	std::uint32_t OrgasmEvents(RE::FormID* a_last, bool* a_taken);
	// What the actor does in an OStim scene now, from OStim's action factions (OStim Standalone puts each actor of an action in
	// that action's faction while it runs: SKSE\Plugins\OStimctions\*.json, all in OStim.esp). 0..1 each.
	struct Acts
	{
		float oralReceive = 0;   // its genitals are licked or sucked
		float oralGive = 0;      // its mouth is on someone's genitals
		float penetration = 0;   // vaginal sex, either side
		float touched = 0;       // fingered, rubbed (its vulva)
		float excitement = 0;    // the scene's (0..100; 0 outside one)
		float speed = 0;         // 0..1
		bool  inScene = false;   // (test 73) an OStim scene runs with it in it, or near the player
	};
	Acts Actions(RE::Actor* a_actor);   // main thread
	std::string FactionStatus();
	std::string Status();
}
