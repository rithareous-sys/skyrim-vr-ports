// SPDX-License-Identifier: GPL-3.0-or-later
// Wet and Sweat, game plugin: the water on the skin (L3) with the game's device. The steps and the shaders are WetSim's
// (sim/src/Fluid.cpp, shared/shaders/WetFluid.hlsl); this file gives them what WetSim's Character gives them there:
// the body's meshes (read back from the game's vertex buffers), this frame's bones, the cloth cover and the zones' places.
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace wetfluid
{
	struct BoneRef
	{
		kk::Held<RE::NiAVObject> node;  // our own reference: never a freed bone
		RE::NiTransform               skinToBone;
	};

	// how to pose one zone blob (the order of the snapshot's blobs)
	struct BlobRig
	{
		std::uint32_t zone = 0;
		std::uint32_t type = 0;  // 0 ellipsoid, 1 capsule
		BoneRef       a, b;      // b: the capsule's other end
		float         c[3]{};    // bind (skin space): the ellipsoid's centre, or the capsule's end A
		float         c2[3]{};   // the capsule's end B
		float         r[3]{};    // radii (capsule: r[0])
	};

	struct Request  // main thread -> render thread, when the actor's shapes changed
	{
		std::uint32_t                                              id = 0;
		std::vector<std::pair<kk::Held<RE::BSGeometry>, int>> skin;   // shape and its atlas: 1 body and feet, 2 hands, 3 head (the face)
		std::vector<kk::Held<RE::BSGeometry>>                 cloth;  // what lies over the skin (for the cover)
		std::vector<kk::Held<RE::BSGeometry>>                 hair;   // what lies over the head only (the scalp under the hair takes no drops)
		std::vector<BlobRig>                                       blobs;
		kk::Held<RE::NiAVObject>                              root;   // the actor's 3D: positions are kept near it
		// (12-18 CTD) each shape's bones, taken by Ask on the main thread while the shape is in the actor's 3D. The skin's bones
		// are plain pointers into the skeleton: read later on the render thread, after the 3D was made again, they were freed
		std::vector<std::pair<const RE::BSGeometry*, std::vector<BoneRef>>> bones;
	};

	struct Env  // main thread -> render thread, every state step
	{
		bool  enabled = true;
		float rain = 0;        // 0..1, 0 under a roof
		float sweat = 0;       // 0..1 how hard the body sweats now
		bool  swimming = false;
		float rainLimit = 0;   // 0..1 share of the most rain drops
		float sweatLimit = 0;  // 0..1 share of the most sweat beads
		float bump = 2.0f;     // how strongly the drops tilt the water layer (WetSim's "水滴の凹凸")
		float filmNormal = 0.5f;  // how far the G-buffer normal follows a film of water
		float dropNormal = 0.3f;  // .. and a drop (more = stronger shading and bent reflections, but it looks like a bump of the skin)
		float lens = 1.0f;        // how strongly a drop works as a lens (bright far side, dark near side)
		float inertia = 1.0f;  // how much of the body's own motion the water feels (WetSim's "体の動きの慣性")
		// what it may cost (settings)
		int   size = 1024;     // the body's water texture: 1024, 512 or 256 (the hands' is half of it); read once, when the water starts
		int   every = 1;       // step the water every n-th frame (1 = every frame)
		float drops = 1.0f;    // share of the most drops (and of how many new ones are tried)
		float dropVol = 1.0f;  // (test 91, the user: fewer drops) how big each new drop of rain and sweat is (1 = WetSim's sizes)
		bool  falls = true;     // drops that come off the skin fall through the air and hop on the ground (L4)
		float fallGlint = 1.0f; // the sun in a falling drop
		float fallSize = 1.0f;  // how big they are drawn
		float beadMirror = 0.25f;   // (test 90, N1) how much of the sky a round bead mirrors where the sky reaches the skin
		float sizeSpread = 0.0f;    // (test 92) new drops many small and a few big (0 = all about one size, as before)
		float shapeVary = 0.0f;     // (test 92) drops not all round (0 = round, as before)
		float realLight = 0.0f;     // (test 96 probe) the beads' light from the game's own shadow and lamps (0 = the guess, as before)
		float glintSoft = 0.0f;     // (test 99) the beads' point of light softer and weaker (0 = as before .. 1)
		float glintArea = 0.0f;     // (test 99) a point widened for a small bead weaker by as much (0 = as before .. 1 = all of it)
		float glintVary = 0.0f;     // (test 99) each bead's surface its own: tilted, sagging, wobbling (0 = as before)
		float accFix = 0.0f;        // (test 105) the skin's own acceleration smoothed and capped lower (0 = as before .. 1)
		float trailOn = 1.0f;       // (12-18 the user: 「光る筋を残す」) a running drop leaves a shining streak (0 = as before)
		float trailSeconds = 6.0f;
		float trailHeight = 0.22f;
		float spawnFix = 3.0f;   // (12-19) the spawn's candidates per second x this (see FluidGame.cpp)
		float bigFlow = 1.0f;       // (12-18 the user: lying down the drops piled up) a big drop on flat skin runs off (0 = as before)
		float slipSoft = 1.0f;      // (test 105, 1 by default user 12-13) a drop from held to sliding without a step (0 = as before .. 1)
		float wander = 1.0f;        // (test 105) how far drops stray from the straight way down (1 = as before)
		float filmSplit = 0.0f;     // (test 105) the film runs the exact way down (0 = as before: the nearest of 8 neighbours)
		float flowView = 0.0f;      // (test 105) check view of the way down (debugView 12)
		float beadLerp = 1.0f;      // (test 105, 1 by default user 12-13) a bead's place blended between texels, not snapped (0 = as before .. 1)
		float smallStay = 1.0f;     // (test 95) how long a small still drop stays with fluidSizeSpread (0 = as short as before test 93)
		float fallTune[8]{};    // (2026-12-09) free numbers for WetFall.hlsl's Tune, for tuning the look in the game (0 = as shipped)
		int   fallReload = 0;   // (2026-12-09) when this changes, WetFall.hlsl is compiled again while the game runs
		bool  head = true;      // water on the face and head too (its own atlas, half the body's size)
		// (2026-12-07) the bigger drops on the skin drawn as real round beads (WetFall.hlsl VSBead): on / off, the smallest foot drawn
		// so (radius, game units), the bead's height over its foot's radius, and the skin's colour seen through it (linear; [3] 1 = known)
		bool  beads = true;
		float beadMin = 0.2f;
		float beadHeight = 0.6f;
		float beadBend = 1.0f;  // (2026-12-08) how much a bead bends the skin seen through it (the "fluidRefract" setting; 0 none)
		float skin[4]{};
		unsigned zoneBase = 0;  // where this actor's zones start in t47 (main.cpp: its actor slot x wet::ZoneCount; the player 0)
		int      npcSlot = -1;  // main.cpp's NPC slot of this actor (-1 the player): her squirt that hits him is laid on his water
	};

	// Stage A0 (12-06): the water is kept per actor. 0 is the player (every call below without a_who is hers, as before);
	// 1 .. kWho - 1 are for her partners (stage A1: each one's own textures, at its own size).
	constexpr int kWho = 4;

	void SetLog(std::function<void(const std::string&)> a_log);
	// (after test 76) where the render-thread side last was (a fixed text), for the watchdog
	const char* Stage();
	// main thread only: takes the shapes' bones (a shape no longer under a_req->root is left out), then hands the request on
	void Ask(std::shared_ptr<Request> a_req, int a_who = 0);
	void SetEnv(const Env& a_env, int a_who = 0);
	// main thread: the actor a_who (1 ..) left: its water and textures are freed at the player's next frame
	void Release(int a_who);
	void ResetAll();   // main thread, a load or a new game: the fluids and every body's water start over (taken at the next draw)
	// any thread, as soon as the settings are read: the body's water texture size (Env::size reaches the water only with the
	// first state step, which can be after the first body was read)
	void SetSize(int a_size, int a_who = 0);

	// render thread, at any tracked skin draw (wet or dry): reads the meshes back when the main thread asked (cheap otherwise)
	void Serve(ID3D11Device* a_dev, ID3D11DeviceContext* a_ctx, int a_who = 0);
	// render thread, from the lighting hook at a tracked skin draw: reads the meshes back when asked, steps the water once a
	// frame (the D3D state the game set is put back exactly)
	void Frame(ID3D11Device* a_dev, ID3D11DeviceContext* a_ctx, ID3D11ShaderResourceView* a_zones, int a_who = 0);
	// render thread, per skin draw (whoever's skin it is): binds this part's water height (t68) and fills the row the shader reads
	// (x atlas 1 / 2 / 3, y one texel in uv, z bump); false when the part has no water. a_milk: 1 when the white liquid's height is
	// bound too (t69, climax fluids); a_milk[2] / a_milk[3] (WetGame row 26.z / w) are always filled with SetMilkLook's values
	bool Bind(ID3D11DeviceContext* a_ctx, const RE::BSGeometry* a_geo, float a_row[4], float* a_milk = nullptr);
	// any thread (the control file, test 73): how far the diffuse light takes the white liquid's own surface where it lies thick
	// (milkShade, 0.4 = WetSim; more drew a dark outline on the side away from the light) and how dark the skin round a thick lump
	// gets (milkContact, 1 = as CSCompose makes it, 0 = none)
	void SetMilkLook(float a_shade, float a_contact);
	// main thread, once (main.cpp LoadWfr, test 73): a "WFR Sweaty Wet Skin" pattern read from the game's files and made smooth
	// (WfrSmooth.h: blurred, 16 bits with mips, the same values on average). a_kind 0 body sweat, 1 body drops, 2 hands. Falls back
	// to the file as it is; null when it is not there
	ID3D11ShaderResourceView* LoadWfrSmooth(ID3D11Device* a_dev, const char* a_path, int a_kind);
	// render thread: the two values of the skin's header row ([1].y lens, [1].w the drops' share of the G-buffer normal)
	void DropLook(float& a_lens, float& a_normalShare);
	// render thread, at a tracked skin draw after its Frame: once a frame, in the main view's deferred pass only, draws the
	// falling drops into the G-buffer (the game's state is put back exactly)
	void DrawFalls(ID3D11DeviceContext* a_ctx);
	std::string Status();

	// Steam and breath (shared/core/Steam.cpp, drawn by WetSteam.hlsl). The main thread says when and where they come out (world
	// positions); the render thread moves the particles every frame and draws them with the falling drops (DrawSteam).
	struct SteamEnv
	{
		bool  on = true;
		float wind[3]{};       // units / s
		float light = 0.24f;   // the direct light it takes (lower: test 17 showed it brighter than a white shirt, the user 2026-11-28)
		float albedo = 0.30f;  // .. and the surroundings' light
		float density = 2.0f;  // a setting: how thick it looks (2 by default: the user, 2026-11-28, after test 17)
		float back = 0.35f;    // the sun behind it shines through
		float size = 1.0f;     // a setting: how big the blobs are
		float mat = 0.0f;      // the control file: 1 = the steam takes the camera matrices as they come, untransposed (a check; see DrawSteam)
		float debug = 0.0f;    // the control file: 1 = solid magenta blobs (no gas field, no stipple)
		float mode = 1.0f;     // the control file steamMode: 1 = blended over the lit scene (the default), 0 = stippled into the G-buffer (the old way)
		float soft = 6.0f;     // the blended drawing: it fades out this close (units) in front of a surface (no hard line where it meets the body)
		float ambient = 1.0f;  // the blended drawing: how much of the surroundings' light (the skin's directional ambient) it takes
		float sun = 1.0f;      // how much of the sun reaches it (0 in the shade: the main thread casts rays toward the sun; used when
		                       // Community Shaders' shadow map cannot be read)
		float outdoors = 1.0f; // 1 outdoors: the game's sun shadows apply (Community Shaders' shadow map, read per pixel)
		float shadowMap = 1.0f;  // the control file steamShadowMap: 0 = never read the game's shadow map (the rays only)
	};
	void SteamSet(const SteamEnv& a_env);
	void SteamPuff(const float a_at[3], const float a_dir[3], float a_strength);
	void SteamClump(const float a_at[3], const float a_out[3], float a_strength);
	// render thread, right after DrawFalls (the same pass): steps the particles once a frame and draws them
	void DrawSteam(ID3D11DeviceContext* a_ctx);
	// render thread, after the G-buffer is lit (the hook in main.cpp, after Community Shaders' EndDeferred): the blended drawing of
	// what DrawSteam stepped this frame
	void DrawSteamBlended(ID3D11DeviceContext* a_ctx);
	std::string SteamStatus();

	// Strands of slick that hang from the vulva and snap (shared/core/Strands.cpp; the player only). The main thread says where they
	// hang from (a bind point carried by a bone) and how much slick there is; the render thread steps and draws them every frame,
	// into the G-buffer as the falling drops are (WetFall.hlsl VSStrand / PSStrand).
	struct StrandEnv
	{
		bool    on = false;
		BoneRef bone;            // VaginaB1 (or the pelvis)
		float   point[3]{};      // the bind point (model space) it carries
		float   slit[3]{ 0.0f, 1.0f, 0.0f };   // the slit's direction (model space): strands hang from points along it
		float   slick = 0.0f;    // 0..1
		float   rate = 1.0f;     // the setting: 0 none, 1 few .. 3 (the test control file: up to 10)
		float   creep = 1.0f;    // the test control file: < 1 = a strand creeps longer more slowly (hangs longer)
		float   big = 1.0f;      // the test control file (strandBig): draws the strands this many times thicker (to find them)
		float   floorZ = -1e9f;  // world
		// what a falling drop sticks to: her thighs and calves, her partner's penis, thighs, calves and belly (from bone a to
		// bone b; extend > 1 reaches past b: the glans goes on past the last genital bone)
		struct Limb
		{
			kk::Held<RE::NiAVObject> a, b;
			float                         r = 0.0f;
			float                         extend = 1.0f;
		};
		std::array<Limb, 12> limbs{};
		int                  limbCount = 0;
	};
	void StrandSet(const StrandEnv& a_env);
	// render thread, right after DrawFalls at the player's skin draw
	void DrawStrands(ID3D11DeviceContext* a_ctx);
	std::string StrandStatus();
	// test switches (the test control file): the strands drawn over the lit scene (1) or into the G-buffer (0); and whether the
	// falling drops and the strands in the G-buffer bring their own depth test (1: drawn where nearer, writing depth; 0: the
	// skin's, which test 37 found set to EQUAL with no writing)
	void SetTestSwitches(int a_strandFwd, int a_fallDepth, int a_strandDepth, int a_strandFwdDbg, float a_strandRefract, float a_strandShine);
	// (after test 86) the falling drops over the lit scene (1, the default) or into the G-buffer (0, the old way; the control file's fallFwd)
	void SetFallFwd(int a_on);
	// (after test 86) the water's values gone bad or huge in the log, every 5 s (a GPU readback; the control file's fluidDiag 1)
	void SetFluidDiag(int a_on);
	// (12-10 review) the drop counts in the 5 s status line (a GPU readback; the control file's fluidStats 1, off by default)
	void SetFluidStats(int a_on);
	// the blended pass right after the G-buffer is lit (main.cpp's hook, after DrawSteamBlended)
	void DrawStrandsBlended(ID3D11DeviceContext* a_ctx);

	// Climax fluids (SPEC_CLIMAX_FLUIDS.md C2 / C3; 12-20: the player and her female partners, each by her actor slot a_who, as the
	// water: SPEC_PARTNER_CLIMAX.md): a climax of her partner outside her fires spurts from his penis
	// that land on her body as the white liquid (shared/core/Spurts); one in her fills her and it seeps out of her vagina over a few
	// minutes, runs down her skin and hangs in white strands (shared/core/Seep, Strands' white ones); her vagina opens a little after
	// him and closes. The main thread says what happened and where her body is; the render thread steps it all with the strands and
	// draws the white liquid in the air as smooth bodies (WetFall.hlsl VSChain / PSChain).
	struct ClimaxEnv
	{
		RE::FormID    owner = 0;         // (12-20) whose: a new owner of the actor slot starts her fluids over
		bool          on = true;
		float         amount = 1.0f;     // a setting: how much (the white liquid's film and drops, and the ml in her)
		std::uint32_t spurtId = 0;       // a new number: a climax outside her now (from penA toward penB, past it)
		kk::Held<RE::NiAVObject> penA, penB;   // his Gen01 and Gen06
		bool          virt = false;      // (a test: no penis, a tip and a way in the world instead)
		float         tip[3]{}, dir[3]{};
		std::uint32_t seepId = 0;        // a new number: a climax in her now
		float         seepMl = 5.0f;     // a climax's ml before his arousal (main.cpp; 7 until 12-05: the user found it too much in the own test, 3.5 too little)
		float         seepTotal = 0.0f;  // every ml he has left in her so far (it only grows): what is new since the last step goes in
		bool          inserted = false;  // he is in her now
		std::array<kk::Held<RE::NiAVObject>, 4> ring3{}, ring1{};   // her vagina's VaginaDF/DR/DB/DL 03 (the entrance) and 01
		struct Cap
		{
			kk::Held<RE::NiAVObject> a, b;   // b = a: a sphere
			float                         r = 0.0f;
			float                         extend = 1.0f;
			bool                          leg = false;   // a trickle runs on it
		};
		std::array<Cap, 20> body{};      // her body, from her bones: the spurts land on it, a trickle runs down it, it shades
		int                 bodyCount = 0;
		float               sun = 1.0f;  // how much of the sun reaches her (the steam's rays)
		float               sunDir[3]{ 0.0f, 0.0f, 1.0f };
		float               floorZ = -1e9f;
		// her squirt (PLAN_NEXT_STAGES.md D): a new number = she came now. From her urethra (between Clitoral1 and the entrance's
		// front bone), out of her; how much and how hard by her arousal then and the setting
		std::uint32_t                 squirtId = 0;
		float                         squirtExcite = 0.7f;   // 0..1
		float                         squirtAmount = 1.0f;   // the setting (0 none .. 2)
		kk::Held<RE::NiAVObject> clit, pelvis;          // her Clitoral1, her pelvis
		struct PartnerCap
		{
			kk::Held<RE::NiAVObject> a, b;
			float                         r = 0.0f;
			int                           slot = -1;   // its NPC slot (main.cpp g_npc; 32 the player, a partner of a woman who is not her)
			int                           zone = -1;   // wet::Zone it wets
		};
		std::array<PartnerCap, 24> partner{};   // her partners near her: what of her squirt hits them wets them there
		int                        partnerCount = 0;
	};
	void ClimaxSet(const ClimaxEnv& a_env, int a_who = 0);
	// main thread: the water a squirt put on her partners since the last call, per NPC slot and zone (added to o, then cleared)
	void SquirtTakePartnerWater(float (*o)[26], int a_slots);
	// main thread (12-20): .. and on the player (a partner's squirt)
	void SquirtTakePlayerWater(float o[26]);
	// any thread: how open her vagina should be now (0 .. 1.2) and a wave's push (-1 clench .. 1 push)
	void ClimaxOpening(float& a_gape, float& a_push, int a_who = 0);
	// render thread: how full her vagina shows at its entrance (0 = nothing to show)
	float ClimaxFull(int a_who = 0);
	// any thread: the white liquid is on her or in the air (her skin draws must go on, dry or not)
	bool MilkOn(int a_who = 0);
	// any thread (12-20): something of her climax fluids is still in the air, on her skin or in her (keep her water)
	bool ClimaxBusy(int a_who);
	// main thread: the white liquid in her now (ml)
	float ClimaxInside(int a_who = 0);
	// any thread (test 72): the seep's waves so far (a new number: she clenched, or he left her - a gob), and the last one's strength
	int ClimaxWave(float& o_strength, int a_who = 0);
	std::string ClimaxStatus();
	void ClimaxDebug(int a_mode);   // the control file climaxDebug: 1 = the white liquid's bodies as plain magenta squares (a check)

	// main thread: how much of each zone the cloth covers, from the shapes of request a_id (false while that is not ready).
	// a_weight: how much skin the read shapes have in the zone (near 0 = the zone is not on them: the head, the hair)
	bool Coverage(std::uint32_t a_id, float* a_covered, float* a_weight, int a_zones, int a_who = 0);

	// a skinned shape as its vertex buffers hold it (its bind shape, which never changes) with each vertex's 4 bones and weights:
	// read once on the render thread, then posed on any thread with its bones as they are now (PosedVertex)
	struct SkinnedMesh
	{
		std::vector<std::array<float, 3>>         pos;   // skin space
		std::vector<std::array<std::uint8_t, 4>>  bi;    // into bones
		std::vector<std::array<float, 4>>         bw;
		std::vector<BoneRef>                      bones;
	};
	// render thread (with the game's device and immediate context): false and a_why when it cannot be read
	bool ReadSkinned(RE::BSGeometry* a_geo, ID3D11Device* a_dev, ID3D11DeviceContext* a_ctx, SkinnedMesh& a_out, std::string& a_why,
		const std::vector<BoneRef>* a_bones = nullptr);   // a_bones: taken with the shape on the thread that chose it
	// vertex a_i where its bones have it now (world)
	RE::NiPoint3 PosedVertex(const SkinnedMesh& a_m, std::size_t a_i);
}
