// SPDX-License-Identifier: GPL-3.0-or-later
// Wet and Sweat, game plugin: breathing (the chest rises and falls, the mouth parts when it is heavy). Moved here from the
// author's Arousal Heat (same code, same numbers), and driven by more than arousal: body heat and exertion too.
// The player only for now (as the rest of this plugin). Does nothing while Arousal Heat itself is loaded: it does the same.
#pragma once

namespace wetbreath
{
	struct Config  // settings (the control file's keys: breath, breathBase, breathMouth, breathDepth)
	{
		bool  on = true;
		bool  base = true;    // a faint breath even at rest
		bool  mouth = true;   // the lips part when the breathing is heavy
		float depth = 1.0f;   // how deep (1 = Arousal Heat's)
	};

	void Install();                    // once, when the game's data is loaded
	void Configure(const Config& a_c); // any thread
	// main thread, every state step: what drives the breath now. a_arousal 0..100 (-1 = ask SLO Aroused NG), a_heat 0..1 body
	// heat, a_exertion 0..1; a_dt seconds.
	void Drive(RE::Actor* a_player, float a_dt, float a_arousal, float a_heat, float a_exertion);
	float Arousal(RE::Actor* a_actor);  // SLO Aroused NG's value, 0 when it is not installed
	bool  ArousalKnown();               // SLO Aroused NG is installed (Arousal's 0 is a real 0)
	// any thread: where one breath is now (0..1; the exhale starts at InhaleShare()), how strong the breathing is (0..1, the
	// effects' k), and whether Arousal Heat does the breathing (and its breath and steam effects) instead
	float Phase();
	float InhaleShare();
	float Strength();
	bool  Yielding();
	// once, before the game runs: called after each animation update of the player (the heat haze keeps its plate there)
	void  SetAfterAnim(void (*a_fn)(RE::Actor*));
	std::string Status();
}
