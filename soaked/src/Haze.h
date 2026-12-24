// SPDX-License-Identifier: GPL-3.0-or-later
// Wet and Sweat, game plugin: heat haze around a hot body (the user, 2026-11-28: 「陽炎をつけて」, strength 「標準で」).
// The author's Arousal Heat's way: an upright refracting plate (meshes\WetAndSweat\Haze.nif, Arousal Heat's haze_2.nif, made from
// the DLC1 lava shimmer) is put on the player as an art object, on a node kept at the hips a little behind the body as the camera
// sees it, so the air around her ripples and she stays sharp. No plugin record: the art object is made when the game's data is
// loaded. Nothing happens while Arousal Heat itself is loaded (it has its own haze).
#pragma once

namespace wethaze
{
	void Install();  // kDataLoaded: the art object
	// main thread, every state step: a_k 0..1 how hot (0 = none), a_strength the setting (1 = Arousal Heat's 0.1 refraction)
	void Update(RE::Actor* a_player, float a_k, float a_strength, bool a_on);
	// animation update of the player (Breath's hook): keeps the plate at the hips
	void AfterAnim(RE::Actor* a_player);
	std::string Status();
}
