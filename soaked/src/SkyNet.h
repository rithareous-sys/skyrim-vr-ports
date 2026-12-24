// SPDX-License-Identifier: GPL-3.0-or-later
// Wet and Sweat, game plugin: SkyrimNet (the AI that voices the NPCs) learns how wet and sweaty people are.
//  - decorator "wetsweat_body" (player and tracked NPCs): a short English phrase ("soaking wet, clothes soaked through", ..), or
//    empty when dry. "kkds_skin" too (the player; DripSim's name, which the user's prompt 0416 reads), when DripSim's sweat mode
//    is not there to answer it.
//  - short-lived events for changes people would notice (soaked by the rain, drenched in sweat, thin clothes gone see-through),
//    one of each kind per actor at a time (SkyrimNetApi.RegisterShortLivedEvent).
// Nothing happens without SkyrimNet.dll.
#pragma once

namespace wetnet
{
	void SetLog(std::function<void(const std::string&)> a_log);
	void Register();                          // kDataLoaded: the decorators
	void Configure(bool a_decorator, bool a_events, float a_eventSeconds);
	bool Loaded();
	// main thread: what the decorator says about this actor now ("" = dry); kkds: the player's DripSim-style word
	void SetText(RE::FormID a_actor, std::string a_text);
	void SetKkdsSkin(std::string a_text);
	// main thread: a change people would notice; a_kind is a short id ("rain", "sweat", "seethrough"), one per actor and kind
	void Tell(RE::Actor* a_actor, const char* a_kind, const std::string& a_text);
	void Forget(RE::FormID a_actor);          // the actor is no longer tracked
	void Reset();                             // a load or a new game: what was said about the last one's people
}
