// SPDX-License-Identifier: GPL-3.0-or-later
// Wet and Sweat, game plugin: the white liquid inside her, for Pseudo X-Ray (SPEC_CLIMAX_FLUIDS.md C5; the user, 2026-12-03: the
// canal and the womb, the womb's wall drawn too, the mouth and throat as well, and "while it is in her, show the cross-section after
// the scene too, on by default").
// meshes\WetAndSweat\Womb.nif (game\tools\make_womb.py) is put on the player as an art object, on a node kept along her vagina:
// x from the entrance's ring of bones (VaginaD?03) toward the deeper one (01), in units of the canal's length. Its wall
// (WetWombWall: the canal's tube, the neck, the womb's sac) opens a window of its own in Pseudo X-Ray ([WindowGroups] Womb=1|WetWomb,
// a line the user adds to PseudoXRay.ini), so it shows when her vagina's window has shut after the scene; the white liquid's
// clumps (WetCreamBlobShape*, Pseudo X-Ray's FluidShapes) fill the womb first, then the canal, and empty from the entrance as it
// seeps out. The mouth's clumps are moved to her lips and throat. No plugin record.
#pragma once

namespace wetinside
{
	void Install();  // kDataLoaded: the art object
	// main thread, every state step: a_canalMl the white liquid in her vagina that seeps out (ml; Seep), a_mouthMl in her mouth;
	// a_inserted a penis is in her now; a_keep the setting (show it after the scene too). What stays in her womb is kept here.
	// a_inScene (test 73, the user 12-05): she is in an OStim scene - the cross-section shows in a scene, and outside one only
	// while her womb holds some (or it seeps)
	void Update(RE::Actor* a_player, float a_canalMl, float a_mouthMl, bool a_inserted, bool a_on, bool a_keep, bool a_inScene);
	// main thread (test 73, the user 12-05 "physics on the womb, reacting to the penis"): the partner's penis in her now (Gen01,
	// Gen06; none: nothing in her), and the control file wombPoke (> 0: a made-up thrusting tip, for tests)
	void SetPenis(RE::NiAVObject* a_gen01, RE::NiAVObject* a_gen06, float a_poke);
	// main thread: a partner came in her (a_where 0) or in her mouth (1), a_ml in all (from his arousal), from his penis (Gen01 and
	// Gen06; none: a test, from a point in her). It comes in spurts (the user, 12-04: "the spurting at the moment he comes"), each
	// fills her womb's pool a little more; the pool adds up over climaxes (the user, 12-04) and empties only slowly.
	void Climax(int a_where, RE::NiAVObject* a_gen01, RE::NiAVObject* a_gen06, float a_ml, float a_arousal);
	void Reset();          // a game loaded or a new one: her womb is empty
	// main thread (12-20, SPEC_PARTNER_CLIMAX.md): whose climax fluids these are (wetfluid's actor slot: 0 the player, 1 .. a woman
	// partner) - her seep's waves push the womb's lumps out. Who is followed is main.cpp's (one woman, the most in her); a new one
	// is Reset first.
	void SetWho(int a_who);
	// main thread (12-20 review): the art object on a_actor ends now (she is no longer followed), not after its 3 s
	void Leave(RE::FormID a_actor);
	float WombMl();        // what is in her womb now
	// main thread (test 72, the user's A, 12-05): the share of a climax in her that stays in her womb (0 without Pseudo X-Ray); the
	// rest goes to the seep at once. What stays overflows over her womb's neck into her canal as the pool's level stands over it
	// (standing: on and on; lying on her back: hardly), held back while he is in her and let go in a gush as he leaves (E), pushed
	// out in a lump with each of the seep's waves (D): TakeOverflow gives what overflowed since it was last asked (ml), for the seep.
	float WombShare();
	float TakeOverflow();
	// animation update of the player (Breath's hook): keeps it along her vagina and the mouth's clumps in her mouth
	void AfterAnim(RE::Actor* a_player);
	void SetLength(float a_scale);  // the control file xrayLen: the canal's length over the distance of its two rings of bones
	void SetCheck(int a_stage, bool a_inAnim);   // the control file xrayStage / xrayAnim (checks)
	// render thread (the draw hook): reads her own vagina's shape when it is asked for (the womb is put at its deep end)
	void Serve(ID3D11Device* a_dev, ID3D11DeviceContext* a_ctx);
	void SetPoolLook(int a_look);   // the control file poolLook (test 63): 0 = the pool's own look, 1..3 = the others to compare
	void SetWombTilt(float a_deg);  // the control file wombTilt (test 67; test 71: the womb's bend toward her spine, the mean - neck 0, fundus 2 x this; default 10)
	void SetWombSink(float a_part); // the control file wombSink (test 69): the womb sits back into her canal by this part of its length (default 0.30)
	void SetProbe(int a_probe);   // the control file xrayProbe (a check): 1 = the pool full whatever is in her, 2 = also the wall shrunk away
	std::string Status();
}
