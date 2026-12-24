// SPDX-License-Identifier: GPL-3.0-or-later
// Wet and Sweat — G1: the first game-side stage (a prototype; the plugin's final name is not decided).
// Per body zone water / sweat / cloth water of the player (the shared L1 model, shared/core/WetState) reaches Community Shaders'
// Lighting pixel shader, which changes the material of the player's skin and worn cloth (the shared look, WetShading.hlsli).
//
// For every BSLightingShader draw the SetupGeometry hook binds, for the player's shapes:
//   t46 the zone blobs in bind-pose model space, t47 the zone values, t48 the draw header + the look.
// Every other draw gets an all-zero t48 (the shader then does nothing).
//
// WetG1.txt next to the SKSE logs steers it ("key value" per line, read every 250 ms):
//   on 0|1, debug <view>, rain / exertion / arousal / water <value or -1 = from the game>, timescale <x>, dry <n> (a new n dries all),
//   splash <n>, tune0..3 <x> (see Shared::tune), and any look value by its name (seeWet 0.5 ...).
// The bone lookup follows Kagura Style Armor Break (own code); nothing here is taken from DripSim yet.

#include "WetState.h"
#include "ZoneBlobs.h"
#include "Classify.h"

#include "Breath.h"
#include "Haze.h"
#include "Inside.h"
#include "FluidGame.h"
#include "Scenes.h"
#include "SlickGeo.h"
#include "Settings.h"
#include "SkyNet.h"
#include "WetInject.h"
#include "ItemThin.h"
#include "ItemView.h"
#include "Api.h"

#include <unordered_set>
#include <array>
#include <atomic>
#include <chrono>
#include <thread>

namespace
{
	// ------------------------------------------------------------------ logging (wide path: safe on non-ASCII Documents)
	std::mutex            g_logLock;
	std::ofstream         g_log;
	std::filesystem::path g_dir;

	void OpenLog()
	{
		auto dir = SKSE::log::log_directory();
		if (!dir) {
			return;
		}
		g_dir = *dir;
		std::filesystem::create_directories(g_dir);
		g_log.open(g_dir / L"WetG1.log", std::ios::out | std::ios::trunc);
	}

	template <class... Args>
	void Log(std::format_string<Args...> a_fmt, Args&&... a_args)
	{
		std::scoped_lock l(g_logLock);
		if (!g_log.is_open()) {
			return;
		}
		g_log << std::format(a_fmt, std::forward<Args>(a_args)...) << '\n';
		g_log.flush();
	}

	// ------------------------------------------------------------------ what the shader gets
	// (12-19) the registers: t46..t49, t58 / t59 (the WFR patterns) unless the installed shaders declare those (WetSlots.h)
	inline UINT Slot(WetSlots::Id a_id) { return WetSlots::Get().t[a_id]; }
	// the body distance volume (bind-pose space; the same numbers are in WetGame.hlsli): 0..255 = 0..5 game units
	constexpr int   kVX = 64, kVY = 45, kVZ = 112;
	constexpr float kVCell = 1.25f, kVOriginX = -40.0f, kVOriginY = -28.0f, kVOriginZ = 0.0f, kVMax = 5.0f;
	constexpr int  kMaxBlobs = 64;
	constexpr int  kGameRows = 32;   // (12-10 review: + [31] the look's trials)
	constexpr int  kGameRowsWas = 31;  // header 2 + the shape's average colour 1 + tuning 3 + look 11 + the actor's place in t46 / t47 + skin colour
	                                // + .. + [29] the drops' darkening of the skin (test 87)
	                                // + the arousal fluids 7 (rows 19..25: WetSlickData, WetShading.hlsli; 25 = a penis in a vulva)
	                                // + the white liquid 3 (26: x its height bound at t69, y its density; 27, 28: inside her vagina's entrance)
	constexpr int  kLookCount = 44;
	// (2026-12-07) "fluidRefract": the skin seen through a drop shifted a little, as WetSim's slider "水滴の屈折" (0 off .. 4)
	std::atomic<float> g_waterRefract{ 1.0f };
	// (test 87, the user chose A: weaker, a setting) "fluidDarken": how much the skin under a drop is darkened and deepened
	// (0 none .. 1 = as before test 87; it read as a brown spot in candle light)
	std::atomic<float> g_waterDarken{ 0.0f };
	// (test 88, the user chose to show the drops by light instead) "fluidShine": how much more a drop shines than the plain water
	// layer (its highlight and its mirror of the sky and the surroundings; 1 = as before test 89)
	std::atomic<float> g_waterShine{ 2.0f };
	// (2026-12-09, tuning the drops' look in the game after test 89; control-file keys, not in the menu yet) the rim of a drop on
	// its own (fluidRim, 1 = as WetSim), the rim and lens on the small drops too (fluidSmallLens, 1 = as WetSim), the share of the
	// shine in the mirror of the sky and surroundings (fluidShineMirror, 1 = as test 89), the least roughness of a drop's layer
	// (fluidDropRough), a check view of the drops (fluidDropView)
	std::atomic<float> g_waterRim{ 0.0f }, g_waterSmallLens{ 0.0f }, g_waterShineMirror{ 0.0f }, g_waterDropRough{ 0.0f }, g_waterDropView{ 0.0f }, g_seeBlush{ 2.0f };
	// (12-10 review) trials of the look, 0 = as before (WetGame.hlsli row 31): the water layer's highlight by the corrected formula at this
	// strength (fluidLobeFix), the drops' mirror of the sky only where the sky reaches (fluidSkyVis), wet cloth by the physics of wet fabric (clothWetPhys)
	std::atomic<float> g_lookTrial[4]{ 0.0f, 1.0f, 0.0f, 1.0f };   // (12-10 user: fluidSkyVis 1 by default; test 105: + fluidCoatFix, 1 by default (user 12-12))
	// (test 105, the user 12-11: the arm's water moves sideways, the drops move choppily) 0 = as before; fluidWander 1 = as before
	std::atomic<float> g_waterAccFix{ 0.0f }, g_waterSlipSoft{ 1.0f }, g_waterWander{ 1.0f }, g_waterBeadLerp{ 1.0f }, g_waterFilmSplit{ 0.0f }, g_waterFlowView{ 0.0f }, g_waterBigFlow{ 1.0f }, g_waterTrail{ 1.0f }, g_waterTrailSec{ 6.0f }, g_waterTrailHeight{ 0.22f }, g_waterSpawnFix{ 3.0f };
	// (test 90, N1, the user's choice) the drops' mirror of the sky off by default (fluidShineMirror 0: it showed as pale bubbles in the
	// shade), and the round beads' mirror a quarter (fluidBeadMirror: how much of the sky a bead mirrors where the sky reaches the skin)
	// (12-10) the user's choices of tests 91..101 made the defaults: the beads' mirror 1 (test 91), the real shadow and the lights in
	// use (fluidRealLight 2, test 98/100), the soft point and the beads' own lean (fluidGlintSoft 1, fluidGlintVary 1, test 99),
	// no weakening of the small beads' points (fluidGlintArea 0, 12-10). The point's strength 1.0 and the beads' edge 0.85 are
	// WetFall.hlsl's own defaults (fallTuneA / fallTuneF 0 = those; the point 0.03 since 12-11)
	std::atomic<float> g_waterBeadMirror{ 1.0f };
	std::atomic<float> g_waterDropVol{ 1.0f };   // (test 91) fluidDropVol: how big each new drop is (1 = as WetSim)
	// (12-10, the user's choice: the values the tests 93..101 ran with) many small drops, drop shapes, small drops staying half as long
	std::atomic<float> g_waterSizeSpread{ 1.0f }, g_waterShape{ 1.0f }, g_waterSmallStay{ 0.5f }, g_waterRealLight{ 2.0f };   // (test 92) fluidSizeSpread, fluidShape (0 = as before)
	std::atomic<float> g_waterGlintSoft{ 1.0f }, g_waterGlintArea{ 0.0f }, g_waterGlintVary{ 1.0f };   // (test 99) fluidGlintSoft / Area / Vary (0 = as before)
	constexpr int  kLookSeeSweat = 40;
	constexpr int  kLookHairWet = 41;
	// nearby NPCs (L1 state + L2 look, no water on the skin and no see-through: those need the body read back, the player only)
	constexpr int  kMaxNpc = 32;
	constexpr int  kActors = 1 + kMaxNpc;  // slot 0 the player
	enum Kind : int { kNone = 0, kSkin = 1, kCloth = 2, kHair = 3 };

	struct BlobGPU
	{
		float         r0[4], r1[4], r2[4];
		std::uint32_t zone, type, pad0, pad1;
	};
	static_assert(sizeof(BlobGPU) == 64);

	struct DrawInfo
	{
		int   kind = kNone;
		float thin = 0.0f;
		float gloss = 1.0f;
		float hard = 0.0f;
		int   wfr = 0;  // skin: 0 no WFR pattern, 1 body and feet, 2 hands
		int   actor = 0;  // 0 the player, n = NPC slot n - 1
		bool  cream = false;  // skin: her vagina's own mesh (the white liquid inside its entrance is drawn on it)
		// (test 82, 12-06) what the shape was when it went into the table: the table is keyed by the shape's address only, and when
		// OStim undressed an actor at a scene's start, a new shape (her face, her body) could take the address of a piece of
		// clothing that had just gone. Until the table was made again it was drawn as that thin cloth: the depth pass dropped
		// its pixels as see-through, black holes in the face and grey smudges on the body. The draw checks these two.
		const void* prop = nullptr;   // its shader property
		const void* name = nullptr;   // its name (the pooled string)
	};

	inline void Stamp(DrawInfo& a_di, const RE::BSGeometry* a_geo)
	{
		a_di.prop = a_geo ? a_geo->GetGeometryRuntimeData().shaderProperty.get() : nullptr;
		a_di.name = a_geo ? static_cast<const void*>(a_geo->name.c_str()) : nullptr;
	}
	inline bool StampMatches(const DrawInfo& a_di, const RE::BSGeometry* a_geo)
	{
		return a_geo && a_di.prop == a_geo->GetGeometryRuntimeData().shaderProperty.get() && a_di.name == static_cast<const void*>(a_geo->name.c_str());
	}

	struct Snapshot
	{
		std::unordered_map<const RE::BSGeometry*, DrawInfo> map;
		std::vector<BlobGPU>                                blobs;     // the player's
		std::vector<BlobGPU>                                npcBlobs;  // kMaxBlobs per NPC slot
		std::array<std::uint32_t, kMaxNpc>                  npcBlobCount{};
		int                                                 npcUsed = 0;  // slots 0 .. npcUsed - 1 may be in use
		std::uint32_t                                       blobVersion = 0;
		std::array<wet::SlickGeo, kActors>                  slickGeo{};      // where the arousal fluids are drawn, per actor (0 the player)
		// a penis in a vulva, measured on the render thread every frame: each actor's genital bones (TNG) and the player's opening
		std::array<kk::Held<RE::NiAVObject>, kActors> gen01{}, gen06{};
		kk::Held<RE::NiAVObject>                       openA, openB;    // the player's Clitoral1 and VaginaB1
		kk::Held<RE::NiAVObject>                       mouthA, mouthB;  // .. and her lips (MouthU, MouthD of the FaceGen head)
		float                                               creamA[3]{}, creamB[3]{};   // the player's vagina: the middle of its entrance
		bool                                                creamOk = false;            // (VaginaD*03) and deeper in (VaginaD*01), bind pose
	};
	std::atomic<std::shared_ptr<const Snapshot>> g_snapshot;

	// the look, in the order of WetLook (WetShading.hlsli); the names are the control file's keys
	constexpr const char* kLookNames[kLookCount] = {
		"sweatGloss", "sweatBeadScale", "sweatAmount", "waterAmount", "coatRough", "skinDarken", "clothDarken", "clothSaturate",
		"seeWet", "seeDry", "seeMax", "useWfr", "flush", "heat", "debugView", "unevenness",
		"patchScale", "poolAmount", "wfrGain", "streak", "edgeSoft", "soakZ", "soakAmount", "soakBand",
		"wfrGainCloth", "rainLo", "rainHi", "sweatLo", "sweatHi", "clothSpots", "spotSize", "seeColored",
		"fill", "underSpec", "coatBoost", "clothCling",
		"time", "rainNow", "clothDrops", "dropLens",
		"seeSweat", "hairWet", "seeSkin", "faceShine"
	};
	// WetSim's defaults (App::DefaultLook), without the WFR textures and the waterline (zones carry the soak here)
	constexpr float kLookDefault[kLookCount] = {
		0.85f, 180.0f, 1.0f, 1.0f, 0.07f, 0.0f, 0.55f, 0.35f,
		0.75f, 0.12f, 0.72f, 1.0f, 0.6f, 0.0f, 0.0f, 0.75f,
		3.0f, 0.5f, 1.6f, 0.5f, 0.9f, 0.0f, 0.0f, 11.0f,
		0.35f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.7f, 0.15f,   // spotSize 0.7 (1 until 0.2.0; 12-18 the user: the drops soaking into clothes a little smaller)
		1.0f, 0.15f, 1.3f, 1.0f,  // coatBoost 1.3 (12-16 the user: a little stronger; 0.1.0 had 0.9: 1.2 the user's choice 2026-11-27; 12-05 own test: slick and sweat beads read too white); a setting of the mod
		0.0f, 0.0f, 0.6f, 1.0f,   // time and rainNow are filled in per frame; dropLens 0.6 (1 until 12-05: sweat beads too white)
		1.0f,                     // seeSweat 1: underwear shows lightly through a sweaty thin top (the user, 2026-11-27)
		1.0f,                     // hairWet: wet hair (darker, clumped)
		0.6f,                     // seeSkin: light wet thin cloth takes the skin's colour (the user, 2026-11-28)
		1.0f                      // faceShine: the sweat and water's shine on the face and head (0 none; the user, 2026-12-07)
	};

	struct Shared  // main thread writes, render thread reads (under g_sharedLock)
	{
		bool          on = true;
		float         look[kLookCount];
		// the game tuning rows of WetGame.hlsli (tune0..tune11 in the control file):
		//  A: base roughness under a full water layer (multiplier), base F0 floor under it, specular gain, roughness of the full layer
		//  B: rain prefers faces that look up, reflections held back on faces that look down, runs and patches, cloth's share of the film
		//  C: how fast the layer gets glossy as it builds up, how much smoother wet cloth gets, spare, spare
		// (tune3 and tune8 multiply the look's coatBoost: 1 and 1.25 are WetSim's direct light and reflections)
		float         tune[12] = { 1.0f, 0.0f, 1.0f, 1.0f, 0.4f, 0.8f, 0.35f, 1.0f, 1.25f, 1.0f, 1.5f, 0.0f };
		float         zones[wet::ZoneCount][4]{};
		// nothing to show: such parts get no data at all (no shader work). drySkip 0 = always bind (to compare).
		bool          drySkip = true;
		bool          skinActive = false;   // water, sweat or a heat flush somewhere on the skin
		bool          clothActive = false;  // water somewhere in the cloth, or rain falling on it
		bool          sweatSee = false;     // sweat somewhere, and the setting that lets thin cloth show it (seeSweat)
		bool          hairActive = false;   // water or sweat somewhere (hair near it may be wet), and wet hair is on
		float         rainShown = 0.0f;     // the rain on the actor, fading for some seconds after it stops (drops on cloth)
		float         slick[4]{};           // arousal fluids: vulva slick, saliva, penis, streak (WetSlickData.amount)
		float         slickStrength = 1.0f; // the setting
		bool          mouthOpening = false; // the player's mouth is on a penis now (its opening is her lips, not her vulva)
		bool          seeBlock = false;     // (12-19) another mod asked: no see-through on the player (wetapi BlockSeeThrough, Suspend)
		// nearby NPCs, by slot
		struct Npc
		{
			float zones[wet::ZoneCount][4]{};
			float heat = 0.0f, rainShown = 0.0f;
			float soakZ = 0.0f, soakAmount = 0.0f;   // the line it was in water up to (bind space, above the feet), how wet it still is
			float slick[4]{};
			bool  skinActive = false, clothActive = false, hairActive = false;
			int   who = 0;   // (stage A1) its water on the skin: wetfluid's actor (0 none; her scene partners)
			int   see = 0;   // (stage A2) its body for the see-through: g_body's slot (0 none)
			bool  sweatSee = false;   // sweat somewhere, and the setting that lets thin cloth show it (as the player's)
			std::uint32_t id = 0;     // its form id (logs: test 78)
			bool          seeBlock = false;   // (12-19) another mod asked: no see-through on her (wetapi)
			float         creamA[3]{}, creamB[3]{};   // (12-20) her vagina (NpcSlot.creamA, B): the white liquid in it
			bool          creamOk = false;
		};
		Npc           npc[kMaxNpc]{};
		int           npcUsed = 0;
		std::uint32_t version = 1;
	};
	std::mutex g_sharedLock;
	Shared     g_shared;

	ID3D11Buffer*             g_bufBlobs = nullptr;
	ID3D11Buffer*             g_bufZones = nullptr;
	ID3D11Buffer*             g_bufGame = nullptr;
	ID3D11Buffer*             g_bufZero = nullptr;
	ID3D11ShaderResourceView* g_srvBlobs = nullptr;
	ID3D11ShaderResourceView* g_srvZones = nullptr;
	ID3D11ShaderResourceView* g_srvGame = nullptr;
	ID3D11ShaderResourceView* g_srvZero = nullptr;
	bool                      g_d3dTried = false;
	bool                      g_d3dOk = false;
	// render thread only: what is in the buffers now
	std::uint32_t g_upVersion = 0;
	std::uint32_t g_upBlobVersion = 0;
	std::uint32_t g_upBlobCount = 0;
	Shared        g_rt;

	std::atomic<std::uint64_t> g_draws{ 0 };
	// (after test 76: the game froze once at the start of a scene and the log could not say where) the watchdog in Ticker: the
	// draws so far, the steps done, and where the main thread last was (fixed texts)
	std::atomic<std::uint64_t> g_drawsTotal{ 0 }, g_stepsTotal{ 0 };
	std::atomic<std::uint64_t> g_heldFreed{ 0 };   // our references to the game's objects given up on the main thread (kk::Held)
	std::atomic<const char*>   g_mainStage{ "none yet" };
	inline void Stage(const char* a_where) { g_mainStage.store(a_where, std::memory_order_relaxed); }
	std::atomic<std::uint64_t> g_hits[4]{};
	std::atomic<std::uint64_t> g_depthHits{ 0 };
	// (test 76: a woman's see-through was not seen, and a debug view put no colour on her cloth) her cloth's draws, per actor
	// (0 the player, 1.. nearby NPCs), each 5 s: [0] colour pass got its data, [1] .. with its average colour known, [2] colour
	// pass skipped as dry, [3] depth pass got its data, [4] depth pass refused (nothing thin, or no body volume); (test 79: colour 0
	// and dry 0 for the player too, until her cloth was wet) [5] colour pass found her cloth in the table, [6] .. left as not an NPC of
	// this frame's data, [7] .. left as off or with no blobs
	std::atomic<std::uint32_t> g_clothDraws[kActors][8]{};
	// "WFR Sweaty Wet Skin" patterns, when its files are there: body sweat, body drops, hands (made once on the main thread)
	ID3D11ShaderResourceView* g_srvWfr[3]{};
	std::atomic<bool>         g_wfrReady{ false };

	// The body distance volume is asked for by the main thread and read back on the render thread: only that thread may use the
	// immediate context (reading the vertex buffers from a game task froze the game). Stage A0 (12-06): one slot per actor that
	// needs one (the player 0; A2: women nearby), and nothing waits any more: the copies are read a later frame when the GPU has
	// made them, and the distances (about 120 ms for a body; the render thread stalled that long before) are worked out on a
	// worker thread. The texture is made on the render thread once the worker is done.
	struct BodyRequest
	{
		std::uint32_t                              id = 0;
		std::vector<kk::Held<RE::BSGeometry>> shapes;  // the actor's skin shapes; empty = no volume
		std::vector<std::pair<kk::Held<RE::BSGeometry>, kk::Held<RE::NiSourceTexture>>> cloth;  // see-through cloth and its diffuse texture
		kk::Held<RE::NiSourceTexture>         skin;    // the body's diffuse texture: its average is the skin colour wet light cloth takes
	};
	struct BodyResult  // worker -> render thread
	{
		std::uint32_t             id = 0;
		std::vector<std::uint8_t> vol;   // empty: nothing to build from
		std::size_t               vertices = 0;
		float                     ms = 0;
	};
	struct BodyRead  // one staging copy waiting to be read (render thread)
	{
		ID3D11Resource*       staging = nullptr;
		int                   kind = 0;  // 0 a skin shape's vertices, 1 a cloth shape's texture, 2 the skin texture
		std::size_t           stride = 0, posOff = 0, count = 0;   // vertices
		const RE::BSGeometry* geo = nullptr;                        // cloth
		std::string           name;
		UINT                  w = 0, h = 0;
		DXGI_FORMAT           fmt = DXGI_FORMAT_UNKNOWN;
		bool                  done = false;
	};
	constexpr int kBodySlots = 9;  // the player 0; stage A2 adds up to 8 women nearby
	struct BodySlot
	{
		std::atomic<std::shared_ptr<const BodyRequest>> request;   // main thread -> render thread
		// render thread
		std::uint32_t                                                   doneId = 0;
		ID3D11ShaderResourceView*                                       rt = nullptr;   // the volume in use (owned)
		std::unordered_map<const RE::BSGeometry*, std::array<float, 3>> avg;            // average colour (linear) of a cloth shape
		std::unordered_map<const RE::BSGeometry*, std::array<float, 3>> avgNew;         // .. being read (replaces avg when all are read)
		float                                                           skin[4]{};      // the skin colour (linear; [3] = 1 when known)
		std::vector<BodyRead>                                           reads;
		std::uint32_t                                                   copyFrame = 0;
		std::vector<float>                                              pos;
		std::string                                                     names, colours;
		std::chrono::steady_clock::time_point                           t0{};
		std::atomic<std::shared_ptr<BodyResult>>                        result;  // the worker's
		std::atomic<std::uint32_t>                                      latest{ 0 };   // the newest request id (a worker for an older one drops its result)
	};
	BodySlot g_body[kBodySlots];
	std::atomic<float> g_bodyMs[kBodySlots]{};   // (stage A3, the log) a slot's volume: how long it took (ms), 0 = none
	void     ServeBodies(ID3D11DeviceContext* a_ctx);

	bool MakeStructured(ID3D11Device* a_dev, UINT a_stride, UINT a_count, bool a_dynamic, ID3D11Buffer** a_buf, ID3D11ShaderResourceView** a_srv)
	{
		std::vector<std::uint8_t> zero(static_cast<std::size_t>(a_stride) * a_count, 0);
		D3D11_BUFFER_DESC         desc{};
		desc.ByteWidth = a_stride * a_count;
		desc.StructureByteStride = a_stride;
		desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
		desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		desc.Usage = a_dynamic ? D3D11_USAGE_DYNAMIC : D3D11_USAGE_IMMUTABLE;
		desc.CPUAccessFlags = a_dynamic ? D3D11_CPU_ACCESS_WRITE : 0;
		D3D11_SUBRESOURCE_DATA init{ zero.data(), 0, 0 };
		if (FAILED(a_dev->CreateBuffer(&desc, &init, a_buf))) {
			return false;
		}
		D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
		sd.Format = DXGI_FORMAT_UNKNOWN;
		sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
		sd.Buffer.NumElements = a_count;
		return SUCCEEDED(a_dev->CreateShaderResourceView(*a_buf, &sd, a_srv));
	}

	bool EnsureBuffers()
	{
		if (g_d3dTried) {
			return g_d3dOk;
		}
		auto device = reinterpret_cast<ID3D11Device*>(RE::BSGraphics::Renderer::GetDevice());
		if (!device) {
			return false;
		}
		g_d3dTried = true;
		g_d3dOk = MakeStructured(device, sizeof(BlobGPU), kMaxBlobs * kActors, true, &g_bufBlobs, &g_srvBlobs) &&
		          MakeStructured(device, 16, wet::ZoneCount * kActors, true, &g_bufZones, &g_srvZones) &&
		          MakeStructured(device, 16, kGameRows, true, &g_bufGame, &g_srvGame) &&
		          MakeStructured(device, 16, kGameRows, false, &g_bufZero, &g_srvZero);
		Log("d3d: structured buffers + views {}", g_d3dOk ? "ok" : "FAILED");
		return g_d3dOk;
	}

	template <class T>
	void Write(ID3D11DeviceContext* a_ctx, ID3D11Buffer* a_buf, const T* a_data, std::size_t a_bytes)
	{
		D3D11_MAPPED_SUBRESOURCE ms{};
		if (SUCCEEDED(a_ctx->Map(a_buf, 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
			std::memcpy(ms.pData, a_data, a_bytes);
			a_ctx->Unmap(a_buf, 0);
		}
	}

	// render thread: seconds in the game's time, counted once a frame (the drops on cloth move with it and stop with the game)
	float RenderClock()
	{
		static std::uint32_t                         frame = 0;
		static std::chrono::steady_clock::time_point last{};
		static float                                 clock = 0.0f;
		auto                                         gs = RE::BSGraphics::State::GetSingleton();
		const std::uint32_t                          now = gs ? gs->GetFrameCount() : frame + 1;
		if (now != frame) {
			frame = now;
			const auto  t = std::chrono::steady_clock::now();
			const float dt = last.time_since_epoch().count() ? std::min(std::chrono::duration<float>(t - last).count(), 0.1f) : 0.0f;
			last = t;
			auto ui = RE::UI::GetSingleton();
			if (!ui || !ui->GameIsPaused()) {
				clock = std::fmod(clock + dt * std::clamp(RE::BSTimer::QGlobalTimeMultiplier(), 0.0f, 4.0f), 4096.0f);
			}
		}
		return clock;
	}

	// ------------------------------------------------------------------ (test 78) logs to find the freeze and the NPCs' cloth
	// A frame that never ends (tests 76-78: the main thread drew the pass list on and on): the draws since the frame's mark (the
	// blended decals' call, once a frame). Past a limit, the next passes are logged once: whether the list runs in a ring, and what.
	std::atomic<std::uint64_t>            g_drawsInFrame{ 0 };
	std::chrono::steady_clock::time_point g_frameMarkAt{};
	int                                   g_loopLeft = 0;      // passes still to log
	bool                                  g_loopTold = false;  // once a session
	std::unordered_map<const void*, int>  g_loopSeen;
	constexpr std::uint64_t               kLoopDraws = 300000;

	std::string GeoName(const RE::NiAVObject* a_obj)
	{
		return a_obj && a_obj->name.c_str() ? std::string(a_obj->name.c_str()) : std::string("?");
	}
	std::string Parents(const RE::NiAVObject* a_obj, int a_most = 5)
	{
		std::string s;
		for (auto p = a_obj ? a_obj->parent : nullptr; p && a_most-- > 0; p = p->parent) {
			s += " < '" + GeoName(p) + "'";
		}
		return s;
	}

	void LoopWatch(int a_tag, RE::BSRenderPass* a_pass, const char* a_stage)
	{
		const auto n = g_drawsInFrame.fetch_add(1, std::memory_order_relaxed) + 1;
		if (n < kLoopDraws) {
			return;
		}
		if (!g_loopTold) {
			if (g_frameMarkAt.time_since_epoch().count() == 0) {
				return;   // (no frame mark yet: the blended decals' hook is not in)
			}
			const float since = std::chrono::duration<float>(std::chrono::steady_clock::now() - g_frameMarkAt).count();
			if (since < 3.0f || static_cast<float>(n) / since < 50000.0f) {
				return;   // (a menu draws its few items for long without the world's frame: slow, not a freeze)
			}
			g_loopTold = true;
			g_loopLeft = 400;
			Log("loop watch: {} draws and {:.1f} s since the last frame's mark: logging the next {} passes once (the main thread was last at '{}', "
				"the water at '{}')", n, since, g_loopLeft, a_stage, wetfluid::Stage());
		}
		if (g_loopLeft <= 0) {
			return;
		}
		const int i = 400 - g_loopLeft--;
		std::string again;
		if (auto [it, fresh] = g_loopSeen.try_emplace(a_pass, i); !fresh) {
			again = std::format(" AGAIN (first #{}, {} passes later)", it->second, i - it->second);
		}
		auto geo = a_pass ? a_pass->geometry : nullptr;
		auto ref = geo ? geo->GetUserData() : nullptr;
		Log("  pass #{} t{} {:p} next {:p} group {:p} enum {:08X} geo {:p} '{}' prop {:p} ref {:08X}{}{}", i, a_tag, static_cast<const void*>(a_pass),
			a_pass ? static_cast<const void*>(a_pass->next) : nullptr, a_pass ? static_cast<const void*>(a_pass->passGroupNext) : nullptr,
			a_pass ? a_pass->passEnum : 0u, static_cast<const void*>(geo), GeoName(geo), a_pass ? static_cast<const void*>(a_pass->shaderProperty) : nullptr,
			ref ? ref->GetFormID() : 0u, Parents(geo, 3), again);
		if (g_loopLeft == 0) {
			Log("loop watch: {} different passes in the last 400", g_loopSeen.size());
		}
	}

	// the NPCs' cloth in the colour pass (test 78: the depth pass found it in the table, the colour pass never): a shape drawn in the
	// colour pass that is not in the table but hangs under a tracked NPC is logged once (its name, address and parents), with the
	// table's shapes for that NPC; the depth pass's hits are logged once per shape too, to compare the addresses
	std::unordered_set<const void*> g_missChecked, g_hitLogged;
	int                             g_missTold = 0, g_hitTold = 0;

	template <class Snap>
	void MissWatch(int a_tag, const RE::BSGeometry* a_geo, const Snap* a_snap, int a_used, const std::uint32_t* a_ids)
	{
		if (!a_geo || !a_snap || a_used <= 0 || g_missTold >= 40 || g_missChecked.size() > 50000 || !g_missChecked.insert(a_geo).second) {
			return;
		}
		auto ref = a_geo->GetUserData();
		const std::uint32_t id = ref ? ref->GetFormID() : 0;
		int slot = -1;
		for (int n = 0; n < a_used && id; ++n) {
			if (a_ids[n] == id) {
				slot = n;
			}
		}
		if (slot < 0) {
			return;
		}
		++g_missTold;
		std::string mine;
		int         k = 0;
		for (const auto& [g, di] : a_snap->map) {
			if (di.actor == slot + 1 && k++ < 12) {
				mine += std::format(" {:p} kind {} thin {:.2f};", static_cast<const void*>(g), di.kind, di.thin);
			}
		}
		Log("miss watch: t{} not in the table: NPC {:08X} (slot {}) shape {:p} '{}'{} | the table for that slot ({} shown):{}", a_tag, id, slot,
			static_cast<const void*>(a_geo), GeoName(a_geo), Parents(a_geo, 4), k, mine.empty() ? std::string(" none") : mine);
	}

	void HitWatch(int a_tag, const RE::BSGeometry* a_geo, int a_actor, int a_kind)
	{
		if (a_actor <= 0 || a_kind != kCloth || g_hitTold >= 24 || !g_hitLogged.insert(a_geo).second) {
			return;
		}
		++g_hitTold;
		Log("hit watch: t{} in the table: NPC slot {} cloth {:p} '{}'{}", a_tag, a_actor - 1, static_cast<const void*>(a_geo), GeoName(a_geo), Parents(a_geo, 4));
	}

	// (test 82) a draw whose shape is not the one the table has at its address: counted, and the first few written to the log
	std::atomic<std::uint32_t> g_stale[2]{};
	std::atomic<int>           g_staleTold{ 0 };
	void StaleHit(int a_tag, const RE::BSGeometry* a_geo, const DrawInfo& a_was)
	{
		g_stale[a_tag ? 1 : 0].fetch_add(1, std::memory_order_relaxed);
		if (g_staleTold.fetch_add(1, std::memory_order_relaxed) < 24) {
			Log("stale table entry: t{} shape {:p} '{}' is drawn where the table had kind {} thin {:.2f} actor {} (its name {}) - not used", a_tag,
				static_cast<const void*>(a_geo), GeoName(a_geo), a_was.kind, a_was.thin, a_was.actor, a_was.name == static_cast<const void*>(a_geo->name.c_str()) ? "the same" : "another");
		}
	}

#include "SoakTex.h"

	template <int Tag>
	struct SetupGeometryHook
	{
		// a draw with nothing wet on it
		static void Nothing(ID3D11DeviceContext* a_ctx, RE::BSRenderPass* a_pass)
		{
			if (!SoakTex::g_on) {
				a_ctx->PSSetShaderResources(Slot(WetSlots::kGame), 1, &g_srvZero);
			} else if (Tag == 0 && a_pass && a_pass->geometry) {
				SoakTex::Dry(a_pass->geometry);
			}
		}
		static void thunk(RE::BSShader* a_this, RE::BSRenderPass* a_pass, std::uint32_t a_flags)
		{
			func(a_this, a_pass, a_flags);
			LoopWatch(Tag, a_pass, g_mainStage.load(std::memory_order_relaxed));
			if (!EnsureBuffers()) {
				return;
			}
			auto rd = RE::BSGraphics::Renderer::GetRendererDataSingleton();
			auto ctx = rd ? reinterpret_cast<ID3D11DeviceContext*>(rd->context) : nullptr;
			if (!ctx) {
				return;
			}
			g_draws.fetch_add(1, std::memory_order_relaxed);
			g_drawsTotal.fetch_add(1, std::memory_order_relaxed);

			const DrawInfo* info = nullptr;
			auto            snap = g_snapshot.load(std::memory_order_acquire);
			if (snap && a_pass && a_pass->geometry) {
				if (auto it = snap->map.find(a_pass->geometry); it != snap->map.end()) {
					if (StampMatches(it->second, a_pass->geometry)) {
						info = &it->second;
					} else {
						StaleHit(Tag, a_pass->geometry, it->second);   // (test 82) another shape at an address the table had
						Nothing(ctx, a_pass);
						return;
					}
				}
			}
			if (snap && a_pass && a_pass->geometry) {
				if (!info) {
					if (Tag == 0) {
						std::uint32_t ids[kMaxNpc]{};
						const int     used = std::clamp(g_rt.npcUsed, 0, kMaxNpc);
						for (int n = 0; n < used; ++n) {
							ids[n] = g_rt.npc[n].id;
						}
						MissWatch(Tag, a_pass->geometry, snap.get(), used, ids);
					}
				} else {
					HitWatch(Tag, a_pass->geometry, info->actor, info->kind);
				}
			}
			// depth and shadow passes: only cloth that can be see-through needs anything
			if (Tag == 0 && info && info->kind == kCloth && info->actor >= 0 && info->actor < kActors) {
				g_clothDraws[info->actor][5].fetch_add(1, std::memory_order_relaxed);
			}
			if (Tag == 0 && info && info->kind != kNone) {
				ServeBodies(ctx);
				if (info->kind == kSkin) {
					wetfluid::Serve(reinterpret_cast<ID3D11Device*>(RE::BSGraphics::Renderer::GetDevice()), ctx);
					wetinside::Serve(reinterpret_cast<ID3D11Device*>(RE::BSGraphics::Renderer::GetDevice()), ctx);
				}
			}
			if (SoakTex::g_on && Tag == 1) {
				if (info && info->kind == kCloth) {
					SoakTex::DrawDepth(a_pass->geometry);
				}
				return;
			}
			// the body volume of the actor drawn (stage A2: the player's slot 0, a woman nearby her own slot; -1 none)
			auto bodySlotOf = [](int a_actor) -> int {
				if (a_actor == 0) {
					return 0;
				}
				if (a_actor > 0 && a_actor <= kMaxNpc && a_actor <= g_rt.npcUsed) {
					const int b = g_rt.npc[a_actor - 1].see;
					return b > 0 && b < kBodySlots ? b : -1;
				}
				return -1;
			};
			// depth and shadow passes: only see-through cloth on an actor whose body volume is there
			if (!info || info->kind == kNone ||
				(Tag == 1 && (info->kind != kCloth || info->thin <= 0.001f || bodySlotOf(info->actor) < 0 || !g_body[bodySlotOf(info->actor)].rt))) {
				if (Tag == 1 && info && info->kind == kCloth && info->actor >= 0 && info->actor < kActors) {
					g_clothDraws[info->actor][4].fetch_add(1, std::memory_order_relaxed);
				}
				Nothing(ctx, a_pass);
				return;
			}

			// every tracked actor's data: only when it changed (the zones in one go: the player, then each NPC slot)
			{
				std::scoped_lock l(g_sharedLock);
				if (g_shared.version != g_upVersion) {
					g_rt = g_shared;
					g_upVersion = g_shared.version;
					static float zones[kActors][wet::ZoneCount][4];
					std::memcpy(zones[0], g_rt.zones, sizeof(g_rt.zones));
					const int used = std::clamp(g_rt.npcUsed, 0, kMaxNpc);
					for (int n = 0; n < used; ++n) {
						std::memcpy(zones[1 + n], g_rt.npc[n].zones, sizeof(g_rt.npc[n].zones));
					}
					Write(ctx, g_bufZones, &zones[0][0][0], sizeof(zones[0]) * static_cast<std::size_t>(1 + used));
				}
			}
			if (snap->blobVersion != g_upBlobVersion) {
				g_upBlobVersion = snap->blobVersion;
				g_upBlobCount = static_cast<std::uint32_t>(std::min<std::size_t>(snap->blobs.size(), kMaxBlobs));
				static std::vector<BlobGPU> all;
				all.assign(static_cast<std::size_t>(kMaxBlobs) * (1 + snap->npcUsed), BlobGPU{});
				std::copy_n(snap->blobs.begin(), g_upBlobCount, all.begin());
				if (!snap->npcBlobs.empty()) {
					std::copy_n(snap->npcBlobs.begin(), std::min(snap->npcBlobs.size(), all.size() - kMaxBlobs), all.begin() + kMaxBlobs);
				}
				Write(ctx, g_bufBlobs, all.data(), all.size() * sizeof(BlobGPU));
			}
			const int  actor = info->actor;
			const bool isNpc = actor > 0 && actor <= kMaxNpc && actor <= g_rt.npcUsed;
			if (actor != 0 && !isNpc) {
				if (Tag == 0 && info->kind == kCloth && actor >= 0 && actor < kActors) {
					g_clothDraws[actor][6].fetch_add(1, std::memory_order_relaxed);
				}
				Nothing(ctx, a_pass);
				return;
			}
			const auto*         npc = isNpc ? &g_rt.npc[actor - 1] : nullptr;
			const int           bodySlot = bodySlotOf(actor);
			ID3D11ShaderResourceView* bodyRt = bodySlot >= 0 ? g_body[bodySlot].rt : nullptr;
			const std::uint32_t blobCount = isNpc ? std::min<std::uint32_t>(snap->npcBlobCount[actor - 1], kMaxBlobs) : g_upBlobCount;
			if (!g_rt.on || blobCount == 0) {
				if (Tag == 0 && info->kind == kCloth && actor >= 0 && actor < kActors) {
					g_clothDraws[actor][7].fetch_add(1, std::memory_order_relaxed);
				}
				Nothing(ctx, a_pass);
				return;
			}
			if (g_rt.drySkip && g_rt.look[14] < 0.5f) {  // (a debug view shows every tracked part)
				// A dry actor costs nothing: skin with no water, sweat or flush; cloth with no water, unless it is a thin item
				// that is a little see-through even when dry; hair with no water near it.
				bool show = false;
				// (stage A2: a woman nearby with her body volume as the player)
				const bool skinOn = npc ? npc->skinActive : g_rt.skinActive;
				const bool clothOn = npc ? npc->clothActive : g_rt.clothActive;
				const bool hairOn = npc ? npc->hairActive : g_rt.hairActive;
				const bool seeOn = g_rt.tune[11] > 0.5f && bodyRt != nullptr;
				const bool dryThin = seeOn && info->thin > 0.001f && ((g_rt.look[9] > 0.001f && !SoakTex::g_on) || (npc ? npc->sweatSee : g_rt.sweatSee));  // look[9] = seeDry; or sweat under it
				show = info->kind == kSkin ? skinOn : (info->kind == kCloth ? (Tag == 0 ? (clothOn || dryThin) : (seeOn && (clothOn || dryThin))) : (info->kind == kHair && Tag == 0 && hairOn));
				if (!show) {
					if (Tag == 0 && info->kind == kCloth && actor >= 0 && actor < kActors) {
						g_clothDraws[actor][2].fetch_add(1, std::memory_order_relaxed);
					}
					Nothing(ctx, a_pass);
					return;
				}
			}
			if (Tag == 0) {
				g_hits[info->kind].fetch_add(1, std::memory_order_relaxed);
			} else {
				g_depthHits.fetch_add(1, std::memory_order_relaxed);
			}
			if (info->kind == kCloth && actor >= 0 && actor < kActors) {
				g_clothDraws[actor][Tag == 0 ? 0 : 3].fetch_add(1, std::memory_order_relaxed);
			}

			float rows[kGameRows][4]{};
			rows[0][0] = static_cast<float>(info->kind);
			rows[0][1] = (npc && !bodyRt) ? 0.0f : info->thin;   // (an NPC with no body volume: as before stage A2, nothing thin)
			rows[0][2] = info->gloss;
			rows[0][3] = 4646.0f;
			rows[1][0] = static_cast<float>(blobCount);
			rows[1][1] = info->hard;
			if (Tag == 0 && info->kind == kSkin && info->wfr != 0 && !SoakTex::g_on && g_wfrReady.load(std::memory_order_acquire)) {
				ID3D11ShaderResourceView* wfr[2]{ info->wfr == 2 ? g_srvWfr[2] : g_srvWfr[0], info->wfr == 2 ? g_srvWfr[2] : g_srvWfr[1] };
				if (wfr[0] && wfr[1]) {
					ctx->PSSetShaderResources(Slot(WetSlots::kWfrA), 1, &wfr[0]);
					ctx->PSSetShaderResources(Slot(WetSlots::kWfrB), 1, &wfr[1]);
					rows[1][2] = 1.0f;
				}
			}
			rows[1][3] = (bodyRt && (!npc || info->kind == kCloth)) ? 1.0f : 0.0f;   // (an NPC's skin: the drops' share, from its own water only)
			if (SoakTex::g_on && info->kind == kSkin) {
				rows[1][1] = 0.0f;   // (texture mode: no running drops, they would need a new painting every frame)
				rows[1][3] = 0.0f;
			} else if (npc) {
				rows[1][1] = info->kind == kSkin ? 0.0f : rows[1][1];   // (skin: no drops, no lens)
				if (Tag == 0 && info->kind == kSkin && npc->who > 0) {
					// (stage A1) her partner's own water on his skin: stepped once a frame (or every n-th) here, then this part's height
					Stage("draw hook: a partner's water");
					wetfluid::Frame(reinterpret_cast<ID3D11Device*>(RE::BSGraphics::Renderer::GetDevice()), ctx, g_srvZones, npc->who);
					// (12-20) the climax fluids step at the first tracked skin drawn this frame (frame-guarded): a man's first person
					// view draws none of the player's skin
					wetfluid::DrawStrands(ctx);
					if (wetfluid::Bind(ctx, a_pass->geometry, rows[2], &rows[26][0])) {   // (12-20: and the white liquid on her)
						rows[26][1] = 1.0f;
						wetfluid::DropLook(rows[1][1], rows[1][3]);
					}
					Stage("draw hook: after a partner's water");
				}
			} else if (Tag == 0 && info->kind == kSkin) {
				// the water on the skin: stepped once a frame here (this frame's bones are final), then this part's height
				Stage("draw hook: the player's water");
				wetfluid::Frame(reinterpret_cast<ID3D11Device*>(RE::BSGraphics::Renderer::GetDevice()), ctx, g_srvZones);
				wetfluid::DrawFalls(ctx);  // (once a frame, deferred pass only) the drops that came off, before this skin is drawn
				wetfluid::DrawStrands(ctx);  // .. and the strands of slick
				wetfluid::DrawSteam(ctx);  // .. and the steam and breath (the same pass)
				if (wetfluid::Bind(ctx, a_pass->geometry, rows[2], &rows[26][0])) {
					rows[26][1] = 1.0f;   // (the white liquid's density: a setting later)
					wetfluid::DropLook(rows[1][1], rows[1][3]);  // skin: the lens strength and the drops' share of the G-buffer normal
				} else {
					rows[1][1] = 0.0f;
					rows[1][3] = 0.0f;
				}
				Stage("draw hook: after the player's water");
			} else if (auto av = g_body[0].avg.find(a_pass->geometry); av != g_body[0].avg.end()) {
				rows[2][0] = av->second[0];
				rows[2][1] = av->second[1];
				rows[2][2] = av->second[2];
				rows[2][3] = 1.0f;
				if (Tag == 0 && actor == 0 && info->kind == kCloth) {
					g_clothDraws[0][1].fetch_add(1, std::memory_order_relaxed);
				}
			}
			if (npc && bodySlot > 0 && info->kind == kCloth) {
				// (stage A2) the average colour of her see-through cloth
				if (auto av = g_body[bodySlot].avg.find(a_pass->geometry); av != g_body[bodySlot].avg.end()) {
					rows[2][0] = av->second[0];
					rows[2][1] = av->second[1];
					rows[2][2] = av->second[2];
					rows[2][3] = 1.0f;
					if (Tag == 0) {
						g_clothDraws[actor][1].fetch_add(1, std::memory_order_relaxed);
					}
				}
			}
			std::memcpy(rows[3], g_rt.tune, sizeof(g_rt.tune));
			std::memcpy(rows[6], g_rt.look, sizeof(g_rt.look));
			rows[15][0] = RenderClock();
			rows[15][1] = npc ? npc->rainShown : g_rt.rainShown;
			if (npc) {
				rows[6 + 13 / 4][13 % 4] = npc->heat;   // look[13] = this actor's heat
				rows[6 + 21 / 4][21 % 4] = npc->soakZ;        // look[21] soakZ, look[22] soakAmount: this actor's waterline
				rows[6 + 22 / 4][22 % 4] = npc->soakAmount;
			}
			rows[17][0] = static_cast<float>(actor * kMaxBlobs);
			rows[17][1] = static_cast<float>(actor * wet::ZoneCount);
			rows[17][2] = static_cast<float>(actor);
			rows[17][3] = g_waterRefract.load();   // the drops' refraction on the skin (WetGame.hlsli)
			rows[29][0] = g_waterDarken.load();    // .. and how much they darken the skin under them
			rows[29][1] = g_waterShine.load();     // .. and how much more they shine
			rows[29][2] = g_waterRim.load();
			rows[29][3] = g_waterSmallLens.load();
			rows[30][0] = g_waterShineMirror.load();
			rows[30][1] = g_waterDropRough.load();
			rows[30][2] = g_waterDropView.load();
			rows[30][3] = g_seeBlush.load();   // (12-19) the skin's redness through see-through cloth (WetSeeSkinTint)
			rows[31][0] = g_lookTrial[0].load();
			rows[31][1] = g_lookTrial[1].load();
			rows[31][2] = g_lookTrial[2].load();
			rows[31][3] = g_lookTrial[3].load();
			if (npc ? npc->seeBlock : g_rt.seeBlock) {
				// (12-19) another mod asked: no see-through on this actor (the see-through's settings at 0 for its draws)
				rows[6 + 8 / 4][8 % 4] = 0.0f;     // seeWet
				rows[6 + 9 / 4][9 % 4] = 0.0f;     // seeDry
				rows[6 + 10 / 4][10 % 4] = 0.0f;   // seeMax
				rows[6 + 40 / 4][40 % 4] = 0.0f;   // seeSweat
				rows[6 + 42 / 4][42 % 4] = 0.0f;   // seeSkin
				rows[30][3] = 0.0f;                // seeBlush
			}
			if (bodySlot >= 0) {
				std::memcpy(rows[18], g_body[bodySlot].skin, sizeof(g_body[bodySlot].skin));  // (an NPC with no body slot: its skin colour is not known, the row stays 0)
			}
			if (info->kind == kSkin && actor < kActors) {
				// the arousal fluids (WetSlickData): the amounts, then where they are on this actor
				const float* am = npc ? npc->slick : g_rt.slick;
				const auto&  g = snap->slickGeo[actor];
				if (am[0] + am[1] + am[2] > 0.002f) {
					std::memcpy(rows[19], am, sizeof(float) * 4);
					std::memcpy(rows[20], g.vulva, sizeof(g.vulva));
					std::memcpy(rows[21], g.vulvaDown, sizeof(g.vulvaDown));
					rows[21][3] = g_rt.slickStrength;
					std::memcpy(rows[22], g.mouth, sizeof(g.mouth));
					std::memcpy(rows[23], g.penA, sizeof(g.penA));
					std::memcpy(rows[24], g.penB, sizeof(g.penB));
					// a penis in the player's vulva: where her opening is on his shaft (shares of the shaft from the root to the
					// tip, as the shader takes them), and the deepest it has been (the user, 11-30: the wet part follows her, not
					// the speed). Measured here, on the render thread, so it follows every frame of the strokes.
					static float deepFrac[kActors];
					static bool  deepInit = false;
					if (!deepInit) {
						std::fill(std::begin(deepFrac), std::end(deepFrac), 1.2f);
						deepInit = true;
					}
					const auto& g1 = snap->gen01[actor];
					const auto& g6 = snap->gen06[actor];
					if (am[2] < 0.02f) {
						deepFrac[actor] = 1.2f;   // dried (or not begun): nothing has been in
					}
					// (her lips when her mouth is on it: 11-30 「口のシーンでも反応するように」)
					const bool  byMouth = g_rt.mouthOpening && snap->mouthA && snap->mouthB;
					const auto& oA = byMouth ? snap->mouthA : snap->openA;
					const auto& oB = byMouth ? snap->mouthB : snap->openB;
					if (am[2] > 0.002f && g1 && g6 && oA && oB) {
						const RE::NiPoint3 p1 = g1->world.translate, p6 = g6->world.translate;
						const RE::NiPoint3 ax = p6 - p1;
						const float        len = std::max(ax.Length(), 1e-3f), tip = len * 1.8f;   // (the shader's tipT: the glans goes on past Gen06)
						const RE::NiPoint3 dir = ax * (1.0f / len);
						const RE::NiPoint3 open = (oA->world.translate + oB->world.translate) * 0.5f;
						const RE::NiPoint3 rel = open - p1;
						const float        along = rel.Dot(dir);
						const float        radial = (rel - dir * along).Length();
						const bool         contact = radial < 4.5f && along < tip + 0.3f && along > -2.0f;
						const float        frac = along / tip;
						if (contact) {
							deepFrac[actor] = std::min(deepFrac[actor], frac);
						}
						rows[25][0] = frac;
						rows[25][1] = deepFrac[actor];
						rows[25][2] = contact ? 1.0f : 0.0f;
						rows[25][3] = 1.0f;
					}
					rows[24][3] = rows[15][0];   // the game's clock (RenderClock): the runs creep down with it
				}
			}
			if (Tag == 0 && !SoakTex::g_on && info->kind == kSkin && info->cream && (npc ? (npc->who > 0 && npc->creamOk) : snap->creamOk)) {
				// (her vagina's own mesh: the white liquid inside its entrance, as full as she is, pushed out in a wave; 12-20: a
				// woman partner's too, by her water's actor)
				const int   cw = npc ? npc->who : 0;
				const float full = wetfluid::ClimaxFull(cw);
				if (full > 0.0f) {
					float gape = 0, push = 0;
					wetfluid::ClimaxOpening(gape, push, cw);
					std::memcpy(rows[27], npc ? npc->creamA : snap->creamA, sizeof(snap->creamA));
					rows[27][3] = full;
					std::memcpy(rows[28], npc ? npc->creamB : snap->creamB, sizeof(snap->creamB));
					rows[28][3] = push;
					rows[26][1] = 1.0f;
				}
			}
			if (SoakTex::g_on) {
				rows[15][0] = 0.0f;   // (no clock: a painting stands still)
				rows[15][1] = 0.0f;
				rows[6 + 9 / 4][9 % 4] = 0.0f;   // (seeDry: dry clothes stay solid, or every thin garment would be blended all the time)
				{
					const auto* z = npc ? npc->zones : g_rt.zones;
					float       most = 0.0f;
					for (std::size_t n = 0; n < static_cast<std::size_t>(wet::ZoneCount); ++n) {
						most = std::max({ most, z[n][1], z[n][2] });
					}
					rows[30][3] *= std::clamp(most * 3.0f, 0.0f, 1.0f);   // (the skin's warmth through pale cloth comes with the water, no jump from dry)
				}
				ID3D11ShaderResourceView* in[4]{ g_srvBlobs, g_srvZones, g_srvGame, bodyRt };
				const bool see = info->kind == kCloth && info->thin > 0.001f && bodyRt && rows[5][3] > 0.5f && rows[6 + 10 / 4][10 % 4] > 0.001f;
				SoakTex::Draw(ctx, a_pass->geometry, *info, reinterpret_cast<const float(*)[4]>(&rows[0][0]),
					reinterpret_cast<const float(*)[4]>(npc ? &npc->zones[0][0] : &g_rt.zones[0][0]), blobCount, in, see,
					[&] { Write(ctx, g_bufGame, rows, sizeof(rows)); });
				return;
			}
			Write(ctx, g_bufGame, rows, sizeof(rows));
			ID3D11ShaderResourceView* srvs[4]{ g_srvBlobs, g_srvZones, g_srvGame, bodyRt };   // (stage A2: an NPC's own slot)
			// (12-19) one by one: the registers need not be next to each other (WetSlots.h); no body volume: that register is left alone
			ctx->PSSetShaderResources(Slot(WetSlots::kBlobs), 1, &srvs[0]);
			ctx->PSSetShaderResources(Slot(WetSlots::kZones), 1, &srvs[1]);
			ctx->PSSetShaderResources(Slot(WetSlots::kGame), 1, &srvs[2]);
			if (srvs[3]) {
				ctx->PSSetShaderResources(Slot(WetSlots::kBody), 1, &srvs[3]);
			}
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};

	// After the G-buffer is lit: the call to the blended decals in the world's render (Community Shaders hooks the same call and
	// lights the G-buffer, EndDeferred, right after the decals; it hooks at load, before this at data loaded, so its thunk is what
	// this one calls). The steam is drawn blended here, over the lit scene (before the water and the other blended passes).
	struct BlendedDecalsHook
	{
		static void thunk(void* a_this, std::uint32_t a_flags)
		{
			g_drawsInFrame.store(0, std::memory_order_relaxed);   // (the frame's mark for the loop watch)
			g_frameMarkAt = std::chrono::steady_clock::now();
			func(a_this, a_flags);
			auto rd = RE::BSGraphics::Renderer::GetRendererDataSingleton();
			if (auto ctx = rd && !SoakTex::g_on ? reinterpret_cast<ID3D11DeviceContext*>(rd->context) : nullptr) {
				wetfluid::DrawSteamBlended(ctx);
				wetfluid::DrawStrandsBlended(ctx);   // (the strands of slick, over the lit scene too)
			}
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};
	std::string g_blendedHook = "not installed";

	void InstallBlendedHook()
	{
		const auto site = REL::RelocationID(99938, 106583).address() + REL::Relocate(0x319, 0x308, 0x321);
		const auto bytes = reinterpret_cast<const std::uint8_t*>(site);
		if (bytes[0] != 0xE8) {
			g_blendedHook = std::format("not installed (no call at +{:X})", site - REL::Module::get().base());
			Log("blended steam hook: {}", g_blendedHook);
			return;
		}
		const auto target = site + 5 + *reinterpret_cast<const std::int32_t*>(site + 1);
		const auto base = REL::Module::get().base();
		const bool inGame = target >= base && target < base + REL::Module::get().segment(REL::Segment::textx).offset() + REL::Module::get().segment(REL::Segment::textx).size();
		BlendedDecalsHook::func = SKSE::GetTrampoline().write_call<5>(site, BlendedDecalsHook::thunk);
		g_blendedHook = std::format("installed at +{:X} ({})", site - base, inGame ? "the call went to the game: Community Shaders had not hooked it" : "after Community Shaders' hook");
		Log("blended steam hook: {}", g_blendedHook);
	}

	// (12-17, test 129) The game builds a lighting shape's pixel shader without the Skinned flag when the shape has no model-space
	// normals (only its vertex shader needs the bones), so Community Shaders compiled those pixel shaders without SKINNED, and the
	// wet look (WetGame.hlsli: only where SKINNED) never reached most clothes. Every call the game makes to
	// BSLightingShader::GetPixelTechnique gets the Skinned flag back when the raw technique has it: skinned shapes (actors' clothes,
	// and other skinned meshes, which get an all-zero t48 and so nothing) then use a pixel shader built with SKINNED. Static shapes
	// never have the flag, so their shaders do not change.
	std::atomic<std::uint64_t> g_pixelSkinKept{ 0 };
	std::string g_pixelHook = "not installed";
	struct PixelTechHook
	{
		static std::uint32_t thunk(std::uint32_t a_raw)
		{
			std::uint32_t px = func(a_raw);
			constexpr std::uint32_t kSkinned = 1u << 1;
			if ((a_raw & kSkinned) && !(px & kSkinned)) {
				px |= kSkinned;
				g_pixelSkinKept.fetch_add(1, std::memory_order_relaxed);
			}
			return px;
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};

	void InstallPixelTechHook()
	{
		const auto target = REL::RelocationID(101633, 108700).address();
		const auto base = REL::Module::get().base();
		const auto seg = REL::Module::get().segment(REL::Segment::textx);
		const auto start = reinterpret_cast<const std::uint8_t*>(seg.address());
		const std::size_t size = seg.size();
		std::vector<std::uintptr_t> sites;
		for (std::size_t i = 0; i + 5 <= size; ++i) {
			if (start[i] != 0xE8) {
				continue;
			}
			const auto site = reinterpret_cast<std::uintptr_t>(start + i);
			if (site + 5 + *reinterpret_cast<const std::int32_t*>(start + i + 1) == target) {
				sites.push_back(site);
			}
		}
		std::string where;
		for (auto s : sites) {
			where += std::format(" +{:X}", s - base);
		}
		if (sites.empty() || sites.size() > 8) {
			g_pixelHook = std::format("not installed: {} calls to GetPixelTechnique (+{:X}) found{}", sites.size(), target - base, where);
			Log("pixel technique hook: {}", g_pixelHook);
			return;
		}
		for (auto s : sites) {
			PixelTechHook::func = SKSE::GetTrampoline().write_call<5>(s, PixelTechHook::thunk);
		}
		g_pixelHook = std::format("installed at {} call(s) to GetPixelTechnique (+{:X}):{}", sites.size(), target - base, where);
		Log("pixel technique hook: {}", g_pixelHook);
	}

	void InstallHooks()
	{
		// (12-19 review) one trampoline for both hooks, taken first: CommonLib keeps only the first AllocTrampoline (call_once), so the
		// pixel hook's own request did nothing (its 3 stubs fit in 32 bytes only because they share one target), and when the
		// blended hook found no call it took none at all and the pixel hook wrote into an empty trampoline. Room for 1 + 8 stubs
		SKSE::AllocTrampoline(14 * 9);
		InstallBlendedHook();
		SoakTex::Decide();
		if (!SoakTex::g_on) {
			InstallPixelTechHook();   // (only Community Shaders can make the pixel shaders it asks for)
		}
		REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_BSLightingShader[0] };
		SetupGeometryHook<0>::func = vtbl.write_vfunc(0x6, SetupGeometryHook<0>::thunk);
		REL::Relocation<std::uintptr_t> utilVtbl{ RE::VTABLE_BSUtilityShader[0] };
		SetupGeometryHook<1>::func = utilVtbl.write_vfunc(0x6, SetupGeometryHook<1>::thunk);
		Log("hooks installed: BSLightingShader::SetupGeometry, BSUtilityShader::SetupGeometry");
		Log("shader registers: {}", WetSlots::Get().note);
		SoakTex::Install();
	}

	// ------------------------------------------------------------------ main thread: the player's shapes, zones and state
	std::string Lower(std::string s)
	{
		std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return s;
	}

	// "NPC L Thigh [LThg]" -> "NPC R Thigh [RThg]", "L Breast01" -> "R Breast01" (as WetSim)
	std::string MirrorName(std::string s)
	{
		auto swap = [&](const std::string& a, const std::string& b) {
			for (std::size_t p = s.find(a); p != std::string::npos; p = s.find(a, p + b.size())) {
				s.replace(p, a.size(), b);
			}
		};
		swap(" L ", " R ");
		if (s.rfind("L ", 0) == 0) {
			s[0] = 'R';
		}
		swap("[L", "[R");
		swap("Lft ", "Rft ");
		return s;
	}

	bool IsLeftName(const char* n)
	{
		const std::string s = n ? n : "";
		return s.find(" L ") != std::string::npos || s.rfind("L ", 0) == 0;
	}

	// bone origins in the shape's skin space = bind-pose model space, the space the shader samples (input.ModelPosition)
	void CollectBones(RE::BSGeometry* a_geo, std::unordered_map<std::string, RE::NiPoint3>& a_out, std::unordered_map<std::string, wetfluid::BoneRef>& a_refs)
	{
		auto skin = a_geo && a_geo->parent ? a_geo->GetGeometryRuntimeData().skinInstance.get() : nullptr;   // (test 80: not a shape cut off its 3D)
		auto data = skin ? skin->skinData.get() : nullptr;
		if (!data || !skin->bones) {
			return;
		}
		for (std::uint32_t i = 0; i < data->GetBoneCount(); ++i) {
			auto b = skin->bones[i];
			if (!b || b->name.empty()) {
				continue;
			}
			std::string name = b->name.c_str();
			if (a_out.contains(name)) {
				continue;
			}
			const auto&        t = data->GetBoneDataSkinToBone(i);  // skin -> bone: v_b = s R v + t
			a_refs.emplace(name, wetfluid::BoneRef{ kk::Held<RE::NiAVObject>(b), t });
			const auto&        R = t.rotate;
			const RE::NiPoint3 m{ -t.translate.x, -t.translate.y, -t.translate.z };
			const float        s = t.scale != 0.0f ? t.scale : 1.0f;
			a_out.emplace(std::move(name), RE::NiPoint3{ (R.entry[0][0] * m.x + R.entry[1][0] * m.y + R.entry[2][0] * m.z) / s,
										   (R.entry[0][1] * m.x + R.entry[1][1] * m.y + R.entry[2][1] * m.z) / s,
										   (R.entry[0][2] * m.x + R.entry[1][2] * m.y + R.entry[2][2] * m.z) / s });
		}
	}

	std::vector<BlobGPU> MakeBlobs(const std::unordered_map<std::string, RE::NiPoint3>& a_bones, float a_zoneHeight[wet::ZoneCount],
		const std::unordered_map<std::string, wetfluid::BoneRef>& a_refs, std::vector<wetfluid::BlobRig>& a_rig)
	{
		std::vector<BlobGPU> out;
		float                top[wet::ZoneCount];
		std::fill(top, top + wet::ZoneCount, -1.0e9f);   // (-1e9: no blob in this zone)
		auto add = [&](const wet::BlobDef& d, bool mirror) {
			const float sx = mirror ? -1.0f : 1.0f;
			auto        p1 = a_bones.find(mirror ? MirrorName(d.bone) : d.bone);
			if (p1 == a_bones.end()) {
				return;
			}
			BlobGPU b{};
			b.zone = static_cast<std::uint32_t>(mirror ? wet::MirrorZone(d.zone) : d.zone);
			wetfluid::BlobRig rig;  // the same blob, tied to its bones (the water poses it every frame)
			rig.zone = b.zone;
			if (auto r1 = a_refs.find(p1->first); r1 != a_refs.end()) {
				rig.a = r1->second;
			}
			float cz;
			if (d.bone2) {
				auto p2 = a_bones.find(mirror ? MirrorName(d.bone2) : d.bone2);
				if (p2 == a_bones.end()) {
					return;
				}
				b.type = 1;
				b.r0[0] = p1->second.x + d.off[0] * sx; b.r0[1] = p1->second.y + d.off[1]; b.r0[2] = p1->second.z + d.off[2]; b.r0[3] = d.r[0];
				b.r1[0] = p2->second.x + d.off2[0] * sx; b.r1[1] = p2->second.y + d.off2[1]; b.r1[2] = p2->second.z + d.off2[2];
				cz = (b.r0[2] + b.r1[2]) * 0.5f;
				rig.type = 1;
				if (auto r2 = a_refs.find(p2->first); r2 != a_refs.end()) {
					rig.b = r2->second;
				}
				std::copy(b.r0, b.r0 + 3, rig.c);
				std::copy(b.r1, b.r1 + 3, rig.c2);
				rig.r[0] = d.r[0];
			} else {
				const float c[3]{ p1->second.x + d.off[0] * sx, p1->second.y + d.off[1], p1->second.z + d.off[2] };
				b.type = 0;
				b.r0[0] = 1.0f / d.r[0]; b.r0[3] = -c[0] / d.r[0];
				b.r1[1] = 1.0f / d.r[1]; b.r1[3] = -c[1] / d.r[1];
				b.r2[2] = 1.0f / d.r[2]; b.r2[3] = -c[2] / d.r[2];
				cz = c[2];
				std::copy(c, c + 3, rig.c);
				std::copy(d.r, d.r + 3, rig.r);
			}
			top[b.zone] = std::max(top[b.zone], cz);
			out.push_back(b);
			a_rig.push_back(std::move(rig));
		};
		for (const auto& d : wet::kBlobs) {
			add(d, false);
			if (IsLeftName(d.bone) || d.off[0] != 0.0f) {
				add(d, true);
			}
		}
		for (int z = 0; z < wet::ZoneCount; ++z) {
			// a zone with no blob (its bone is in none of the shapes read: the neck on some bodies) has no height. 0 put it under
			// any water she walked into (test 44: the neck "under" at thigh depth, and its water ran down to the chest). It is
			// never under walked-in water now (swimming still wets everything).
			a_zoneHeight[z] = top[z] < -1.0e8f ? 1.0e4f : std::max(top[z], 0.0f);
		}
		return out;
	}

	// ------------------------------------------------------------------ the body distance volume
	// Positions of a skinned shape, read back from its GPU vertex buffer (the layout notes follow DripSim's Body.cpp, GPL-3.0:
	// the partitions of a shape usually share one buffer that holds every vertex; position = 3 floats at the offset in the descriptor).
	int g_bodyWhy[6]{};  // render thread: why shapes gave nothing (dynamic, no partition, no buffer, layout, staging, map)

	// the copies of a skin shape's vertex buffer (read a later frame: ReadBodyCopies)
	void CopySkinVertices(RE::BSGeometry* a_geo, ID3D11Device* a_dev, ID3D11DeviceContext* a_ctx, std::vector<BodyRead>& a_out)
	{
		if (a_geo->AsDynamicTriShape()) {
			++g_bodyWhy[0];
			return;  // the head keeps its positions elsewhere; head gear is never see-through
		}
		auto skin = a_geo->GetGeometryRuntimeData().skinInstance.get();
		auto part = skin ? skin->skinPartition.get() : nullptr;
		if (!part || part->numPartitions == 0) {
			++g_bodyWhy[1];
			return;
		}
		const std::size_t nv = part->vertexCount;
		for (std::uint32_t p = 0; p < part->numPartitions; ++p) {
			const auto& pt = part->partitions[p];
			auto        buf = pt.buffData;
			if (!buf || !buf->vertexBuffer) {
				++g_bodyWhy[2];
				continue;
			}
			std::uint64_t desc = 0;
			std::memcpy(&desc, &buf->vertexDesc, std::min(sizeof(desc), sizeof(buf->vertexDesc)));
			const std::size_t stride = (desc & 0xF) * 4;
			const std::size_t posOff = ((desc >> 4) & 0xF) * 4;
			const bool        hasPos = ((desc >> 44) & 0x1) != 0;
			if (!hasPos || stride < 16 || posOff + 12 > stride) {
				++g_bodyWhy[3];
				continue;
			}
			auto              src = reinterpret_cast<ID3D11Buffer*>(buf->vertexBuffer);
			D3D11_BUFFER_DESC bd{};
			src->GetDesc(&bd);
			const UINT bytes = bd.ByteWidth;
			bd.Usage = D3D11_USAGE_STAGING;
			bd.BindFlags = 0;
			bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
			bd.MiscFlags = 0;
			ID3D11Buffer* staging = nullptr;
			if (FAILED(a_dev->CreateBuffer(&bd, nullptr, &staging)) || !staging) {
				++g_bodyWhy[4];
				continue;
			}
			a_ctx->CopyResource(staging, src);
			const std::size_t have = bytes / stride;
			const bool        shared = have >= nv;
			BodyRead          r;
			r.staging = staging;
			r.kind = 0;
			r.stride = stride;
			r.posOff = posOff;
			r.count = shared ? nv : std::min<std::size_t>(pt.vertices, have);
			a_out.push_back(std::move(r));
			if (shared) {
				break;
			}
		}
	}

	// distance to the nearest skin vertex on a grid (0..255 = 0..kVMax); empty when there is nothing to build from. Any thread.
	std::vector<std::uint8_t> BodyDistances(const std::vector<float>& a_pos)
	{
		const std::size_t n = a_pos.size() / 3;
		if (n < 100) {
			return {};
		}
		std::vector<float> d2(static_cast<std::size_t>(kVX) * kVY * kVZ, kVMax * kVMax);
		const int          r = static_cast<int>(std::ceil(kVMax / kVCell));
		for (std::size_t i = 0; i < n; ++i) {
			const float px = a_pos[i * 3], py = a_pos[i * 3 + 1], pz = a_pos[i * 3 + 2];
			const int   cx = static_cast<int>(std::floor((px - kVOriginX) / kVCell)), cy = static_cast<int>(std::floor((py - kVOriginY) / kVCell)),
						cz = static_cast<int>(std::floor((pz - kVOriginZ) / kVCell));
			for (int z = std::max(cz - r, 0); z <= std::min(cz + r, kVZ - 1); ++z) {
				const float dz = kVOriginZ + (z + 0.5f) * kVCell - pz;
				for (int y = std::max(cy - r, 0); y <= std::min(cy + r, kVY - 1); ++y) {
					const float dy = kVOriginY + (y + 0.5f) * kVCell - py;
					float*      row = d2.data() + (static_cast<std::size_t>(z) * kVY + y) * kVX;
					for (int x = std::max(cx - r, 0); x <= std::min(cx + r, kVX - 1); ++x) {
						const float dx = kVOriginX + (x + 0.5f) * kVCell - px;
						const float dd = dx * dx + dy * dy + dz * dz;
						if (dd < row[x]) {
							row[x] = dd;
						}
					}
				}
			}
		}
		std::vector<std::uint8_t> vol(d2.size());
		for (std::size_t i = 0; i < d2.size(); ++i) {
			vol[i] = static_cast<std::uint8_t>(std::min(std::sqrt(d2[i]) / kVMax, 1.0f) * 255.0f + 0.5f);
		}
		return vol;
	}

	// render thread: the volume's texture from the worker's distances
	ID3D11ShaderResourceView* MakeBodyTexture(ID3D11Device* a_dev, const std::vector<std::uint8_t>& a_vol)
	{
		if (a_vol.size() != static_cast<std::size_t>(kVX) * kVY * kVZ) {
			return nullptr;
		}
		D3D11_TEXTURE3D_DESC td{};
		td.Width = kVX;
		td.Height = kVY;
		td.Depth = kVZ;
		td.MipLevels = 1;
		td.Format = DXGI_FORMAT_R8_UNORM;
		td.Usage = D3D11_USAGE_IMMUTABLE;
		td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		D3D11_SUBRESOURCE_DATA    init{ a_vol.data(), kVX, kVX * kVY };
		ID3D11Texture3D*          tex = nullptr;
		ID3D11ShaderResourceView* srv = nullptr;
		if (FAILED(a_dev->CreateTexture3D(&td, &init, &tex)) || !tex) {
			return nullptr;
		}
		a_dev->CreateShaderResourceView(tex, nullptr, &srv);
		tex->Release();
		return srv;
	}

	bool          g_seeWanted = false;  // main thread
	std::uint32_t g_bodyAskId = 0;      // main thread

	// render thread: copy the smallest mip of a texture that still holds whole 4 x 4 blocks (its average colour is read a later
	// frame: ReadBodyCopies)
	bool CopyForAverage(ID3D11Device* a_dev, ID3D11DeviceContext* a_ctx, ID3D11Resource* a_res, BodyRead& a_out)
	{
		ID3D11Texture2D* tex = nullptr;
		if (!a_res || FAILED(a_res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex))) || !tex) {
			return false;
		}
		D3D11_TEXTURE2D_DESC d{};
		tex->GetDesc(&d);
		UINT mip = 0, w = d.Width, h = d.Height;
		while (mip + 1 < d.MipLevels && w / 2 >= 4 && h / 2 >= 4) {
			w /= 2;
			h /= 2;
			++mip;
		}
		bool ok = false;
		if (w <= 64 && h <= 64 && w >= 4 && h >= 4 && d.SampleDesc.Count == 1) {
			D3D11_TEXTURE2D_DESC sd{};
			sd.Width = w;
			sd.Height = h;
			sd.MipLevels = 1;
			sd.ArraySize = 1;
			sd.Format = d.Format;
			sd.SampleDesc.Count = 1;
			sd.Usage = D3D11_USAGE_STAGING;
			sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
			ID3D11Texture2D* st = nullptr;
			if (SUCCEEDED(a_dev->CreateTexture2D(&sd, nullptr, &st)) && st) {
				a_ctx->CopySubresourceRegion(st, 0, 0, 0, 0, tex, D3D11CalcSubresource(mip, 0, d.MipLevels), nullptr);
				a_out.staging = st;
				a_out.w = w;
				a_out.h = h;
				a_out.fmt = d.Format;
				ok = true;
			}
		}
		tex->Release();
		return ok;
	}

	// the average colour (linear) of a mapped copy (CopyForAverage)
	bool AverageOf(const BodyRead& a_r, const D3D11_MAPPED_SUBRESOURCE& a_ms, std::array<float, 3>& a_out, bool a_skipDark)
	{
		DXGI_FORMAT fmt = a_r.fmt;
		if (DirectX::IsTypeless(fmt)) {
			fmt = DirectX::MakeTypelessUNORM(fmt);
		}
		const bool     bc = DirectX::IsCompressed(fmt);
		DirectX::Image img{};
		img.width = a_r.w;
		img.height = a_r.h;
		img.format = fmt;
		img.rowPitch = a_ms.RowPitch;
		img.slicePitch = static_cast<std::size_t>(a_ms.RowPitch) * (bc ? (a_r.h + 3) / 4 : a_r.h);
		img.pixels = static_cast<std::uint8_t*>(a_ms.pData);
		DirectX::ScratchImage plain;
		const DirectX::Image* src = &img;
		if (bc) {
			src = SUCCEEDED(DirectX::Decompress(img, DXGI_FORMAT_R8G8B8A8_UNORM, plain)) ? plain.GetImage(0, 0, 0) : nullptr;
		} else if (fmt != DXGI_FORMAT_R8G8B8A8_UNORM) {
			src = SUCCEEDED(DirectX::Convert(img, DXGI_FORMAT_R8G8B8A8_UNORM, DirectX::TEX_FILTER_DEFAULT, DirectX::TEX_THRESHOLD_DEFAULT, plain)) ? plain.GetImage(0, 0, 0) :
			                                                                                                                                       nullptr;
		}
		if (!src || !src->pixels) {
			return false;
		}
		double sum[3]{}, n = 0;
		for (std::size_t y = 0; y < src->height; ++y) {
			const std::uint8_t* row = src->pixels + y * src->rowPitch;
			for (std::size_t x = 0; x < src->width; ++x) {
				double c[3];
				for (int k = 0; k < 3; ++k) {
					c[k] = std::pow(row[x * 4 + k] / 255.0, 2.2);  // the diffuse texture holds sRGB values
				}
				if (a_skipDark && c[0] * 0.2126 + c[1] * 0.7152 + c[2] * 0.0722 < 0.02) {
					continue;  // the padding around a body texture's UV islands
				}
				for (int k = 0; k < 3; ++k) {
					sum[k] += c[k];
				}
				n += 1;
			}
		}
		if (n < 1) {
			return false;
		}
		a_out = { static_cast<float>(sum[0] / n), static_cast<float>(sum[1] / n), static_cast<float>(sum[2] / n) };
		return true;
	}

	void DropReads(BodySlot& a_s)
	{
		for (auto& r : a_s.reads) {
			if (r.staging) {
				r.staging->Release();
				r.staging = nullptr;
			}
		}
		a_s.reads.clear();
	}

	// render thread: a new request: drop what the slot had and copy what is to be read
	void StartBody(int a_slot, BodySlot& a_s, const BodyRequest& a_req, ID3D11Device* a_dev, ID3D11DeviceContext* a_ctx, std::uint32_t a_frame)
	{
		DropReads(a_s);
		// the volume and the colours in use stay until the new ones are ready (no blink when the clothes change); with no body
		// to build from they go now
		if (a_req.shapes.empty() || !a_dev) {
			if (a_s.rt) {
				a_s.rt->Release();   // (a draw that still has it bound keeps its own reference)
				a_s.rt = nullptr;
				g_bodyMs[a_slot].store(0.0f, std::memory_order_relaxed);
			}
			a_s.avg.clear();
		}
		a_s.avgNew.clear();
		a_s.pos.clear();
		a_s.names.clear();
		a_s.colours.clear();
		if (a_req.shapes.empty() || !a_dev) {
			return;
		}
		a_s.t0 = std::chrono::steady_clock::now();
		a_s.copyFrame = a_frame;
		for (const auto& [geo, texture] : a_req.cloth) {
			auto     res = texture && texture->rendererTexture ? reinterpret_cast<ID3D11Resource*>(texture->rendererTexture->texture) : nullptr;
			BodyRead r;
			r.kind = 1;
			r.geo = geo.get();
			r.name = geo && geo->name.c_str() ? geo->name.c_str() : "?";
			if (geo && CopyForAverage(a_dev, a_ctx, res, r)) {
				a_s.reads.push_back(std::move(r));
			} else if (geo) {
				a_s.colours += std::format("{} (unknown)  ", r.name);
			}
		}
		{
			auto     res = a_req.skin && a_req.skin->rendererTexture ? reinterpret_cast<ID3D11Resource*>(a_req.skin->rendererTexture->texture) : nullptr;
			BodyRead r;
			r.kind = 2;
			if (CopyForAverage(a_dev, a_ctx, res, r)) {
				a_s.reads.push_back(std::move(r));
			} else {
				Log("body {}: skin colour unknown (a default is used)", a_slot);
			}
		}
		std::fill(g_bodyWhy, g_bodyWhy + 6, 0);
		for (const auto& g : a_req.shapes) {
			if (g) {
				const std::size_t before = a_s.reads.size();
				CopySkinVertices(g.get(), a_dev, a_ctx, a_s.reads);
				std::size_t n = 0;
				for (std::size_t k = before; k < a_s.reads.size(); ++k) {
					n += a_s.reads[k].count;
				}
				a_s.names += std::format("{} {}  ", g->name.c_str() ? g->name.c_str() : "?", n);
			}
		}
		if (g_bodyWhy[0] + g_bodyWhy[1] + g_bodyWhy[2] + g_bodyWhy[3] + g_bodyWhy[4] > 0) {
			Log("body {}: nothing from: dynamic {} no partition {} no buffer {} layout {} staging {}", a_slot, g_bodyWhy[0], g_bodyWhy[1], g_bodyWhy[2], g_bodyWhy[3],
				g_bodyWhy[4]);
		}
		if (a_s.reads.empty()) {
			// nothing could be copied: no volume for these clothes
			if (a_s.rt) {
				a_s.rt->Release();
				a_s.rt = nullptr;
				g_bodyMs[a_slot].store(0.0f, std::memory_order_relaxed);
			}
			a_s.avg.clear();
			Log("body {}: nothing could be read ({})", a_slot, a_s.names);
		}
	}

	// render thread: read the copies the GPU has made (never waits); true when all are read
	bool ReadBodyCopies(int a_slot, BodySlot& a_s, ID3D11DeviceContext* a_ctx)
	{
		bool all = true;
		for (auto& r : a_s.reads) {
			if (r.done) {
				continue;
			}
			D3D11_MAPPED_SUBRESOURCE ms{};
			const HRESULT            hr = a_ctx->Map(r.staging, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &ms);
			if (hr == DXGI_ERROR_WAS_STILL_DRAWING) {
				all = false;
				continue;
			}
			if (SUCCEEDED(hr) && ms.pData) {
				if (r.kind == 0) {
					auto base = static_cast<const std::uint8_t*>(ms.pData);
					for (std::size_t i = 0; i < r.count; ++i) {
						float v[3];
						std::memcpy(v, base + i * r.stride + r.posOff, 12);
						a_s.pos.insert(a_s.pos.end(), v, v + 3);
					}
				} else {
					std::array<float, 3> avg{};
					if (AverageOf(r, ms, avg, r.kind == 2)) {
						if (r.kind == 1) {
							a_s.avgNew[r.geo] = avg;
							a_s.colours += std::format("{} ({:.2f} {:.2f} {:.2f})  ", r.name, avg[0], avg[1], avg[2]);
						} else {
							a_s.skin[0] = avg[0];
							a_s.skin[1] = avg[1];
							a_s.skin[2] = avg[2];
							a_s.skin[3] = 1.0f;
							Log("body {}: skin colour (wet light cloth takes it): {:.2f} {:.2f} {:.2f}", a_slot, avg[0], avg[1], avg[2]);
						}
					} else if (r.kind == 1) {
						a_s.colours += std::format("{} (unknown)  ", r.name);
					}
				}
				a_ctx->Unmap(r.staging, 0);
			} else {
				Log("body {}: a copy could not be read ({:08X})", a_slot, static_cast<std::uint32_t>(hr));
			}
			r.done = true;
			r.staging->Release();
			r.staging = nullptr;
		}
		return all;
	}

	// render thread (from the hook): every slot's request, copies and finished volume
	void ServeBodies(ID3D11DeviceContext* a_ctx)
	{
		auto                dev = reinterpret_cast<ID3D11Device*>(RE::BSGraphics::Renderer::GetDevice());
		const auto          gs = RE::BSGraphics::State::GetSingleton();
		const std::uint32_t frame = gs ? gs->GetFrameCount() : 0;
		{
			// (12-19 review) once a frame: it is called on every tracked colour draw (often hundreds a frame), each time loading and
			// swapping every slot and polling every staging copy
			static std::uint32_t served = ~0u;
			if (gs && frame == served) {
				return;
			}
			served = frame;
		}
		for (int i = 0; i < kBodySlots; ++i) {
			BodySlot& s = g_body[i];
			auto      req = s.request.load(std::memory_order_acquire);
			if (req && req->id != s.doneId) {
				s.doneId = req->id;
				s.latest.store(req->id, std::memory_order_release);
				StartBody(i, s, *req, dev, a_ctx, frame);
			}
			if (!s.reads.empty() && frame != s.copyFrame && ReadBodyCopies(i, s, a_ctx)) {
				s.reads.clear();
				s.avg = std::move(s.avgNew);
				s.avgNew = {};
				if (!s.colours.empty()) {
					Log("body {}: cloth colours: {}", i, s.colours);
				}
				Log("body {}: shapes: {}", i, s.names);
				std::thread([slot = &s, id = s.doneId, pos = std::move(s.pos), t0 = s.t0]() {
					auto r = std::make_shared<BodyResult>();
					r->id = id;
					r->vertices = pos.size() / 3;
					r->vol = BodyDistances(pos);
					r->ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count();
					if (slot->latest.load(std::memory_order_acquire) == id) {
						slot->result.store(std::move(r), std::memory_order_release);
					}
				}).detach();
				s.pos = {};
			}
			if (auto r = s.result.exchange(nullptr, std::memory_order_acq_rel)) {
				if (r->id == s.doneId && dev) {
					if (s.rt) {
						s.rt->Release();
					}
					s.rt = r->vol.empty() ? nullptr : MakeBodyTexture(dev, r->vol);
					g_bodyMs[i].store(s.rt ? std::max(r->ms, 0.001f) : 0.0f, std::memory_order_relaxed);
					Log("body {}: volume from {} vertices {} ({:.0f} ms from the request, made on a worker; the render thread did not wait)", i,
						r->vertices, s.rt ? "built" : "none", r->ms);
				}
			}
		}
	}

	// a texture of the game's files (loose or in an archive) as a shader resource; null when it is not there
	ID3D11ShaderResourceView* LoadGameTexture(ID3D11Device* a_dev, const char* a_path)
	{
		RE::BSResourceNiBinaryStream file(a_path);
		if (!file.good() || !file.stream || file.stream->totalSize < 128 || file.stream->totalSize > (64u << 20)) {
			return nullptr;
		}
		std::vector<char> bytes(file.stream->totalSize);
		if (!file.read(bytes.data(), static_cast<std::uint32_t>(bytes.size()))) {
			return nullptr;
		}
		DirectX::ScratchImage img;
		if (FAILED(DirectX::LoadFromDDSMemory(reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size(), DirectX::DDS_FLAGS_NONE, nullptr, img))) {
			return nullptr;
		}
		ID3D11ShaderResourceView* srv = nullptr;
		DirectX::CreateShaderResourceView(a_dev, img.GetImages(), img.GetImageCount(), img.GetMetadata(), &srv);
		return srv;
	}

	bool g_wfrTried = false;  // main thread
	void LoadWfr()
	{
		auto dev = reinterpret_cast<ID3D11Device*>(RE::BSGraphics::Renderer::GetDevice());
		if (g_wfrTried || !dev) {
			return;
		}
		g_wfrTried = true;
		constexpr const char* files[3]{ "textures/actors/character/WetFunction/wet_010_s.dds", "textures/actors/character/WetFunction/wet_100_s.dds",
			"textures/actors/character/WetFunction/wethand_s.dds" };
		for (int i = 0; i < 3; ++i) {
			g_srvWfr[i] = wetfluid::LoadWfrSmooth(dev, files[i], i);   // (test 73, C: the pattern smoothed)
		}
		Log("WFR patterns: body sweat {}, body drops {}, hands {}", g_srvWfr[0] ? "found" : "missing", g_srvWfr[1] ? "found" : "missing",
			g_srvWfr[2] ? "found" : "missing");
		g_wfrReady.store(g_srvWfr[0] && g_srvWfr[1], std::memory_order_release);
	}

	// hidden helpers inside outfits that use the skin shader (by name: the soft body collision shapes)
	bool HelperShape(RE::BSGeometry* a_geo)
	{
		const std::string n = Lower(a_geo->name.c_str() ? a_geo->name.c_str() : "");
		return n.rfind("body_", 0) == 0 || n.rfind("virtual", 0) == 0 || n.rfind("box0", 0) == 0;
	}

	// main thread state
	wet::State    g_state;
	wet::Params   g_params;
	float         g_zoneHeight[wet::ZoneCount]{};
	float         g_waterDepthNow = 0.0f;   // main thread: how deep the player stands in water (the log)
	float         g_covered[wet::ZoneCount]{};   // the guess from the biped slots
	// (C1, 12-06) the player: how thin the clothes over each part are - the least thin of the pieces that cover it (a thin top
	// under an opaque one does not show), -1 none
	float         g_zoneThin[wet::ZoneCount]{};
	float         g_coverNow[wet::ZoneCount]{};  // what the state uses: from the real shapes where the water read them, else the guess
	std::uint32_t g_coverFromId = 0;             // the water request whose shapes g_coverNow came from (0 = the guess)
	std::uint32_t g_blobVersion = 0;
	std::uint32_t g_waterAskId = 0;  // main thread
	std::size_t   g_lastShapeHash = 0;
	std::atomic<float> g_waterOn{ 1.0f };    // control file: "fluid 0" stops the water on the skin
	std::atomic<float> g_waterBump{ 2.0f };  // "fluidBump"
	std::atomic<float> g_waterFilmNormal{ 0.5f };  // "fluidFilmNormal"
	std::atomic<float> g_waterInertia{ 1.0f };     // "fluidInertia"
	std::atomic<float> g_waterDropNormal{ 0.3f };  // "fluidDropNormal"
	std::atomic<float> g_waterLens{ 1.0f };        // "fluidLens"
	// what the water may cost: "fluidSize" (1024 / 512 / 256, read when the water starts), "fluidEvery" (every n-th frame),
	// "fluidDrops" (share of the most drops). "quality" sets all of them at once: 3 high (the defaults), 2 medium, 1 low,
	// 0 = no water on the skin and no see-through (the wet shine and the wet cloth only); keys after it in the file override it.
	std::atomic<int>   g_waterSize{ 1024 };
	std::atomic<int>   g_waterEvery{ 1 };
	std::atomic<float> g_waterDrops{ 1.0f };
	std::atomic<bool>  g_waterFalls{ true };
	std::atomic<bool>  g_waterHead{ true };
	// (2026-12-07) the bigger drops on the skin as round beads: "fluidBeads" 0 / 1, "fluidBeadMin" the smallest foot drawn so (radius,
	// game units), "fluidBeadHeight" a bead's height over its foot's radius
	std::atomic<bool>  g_waterBeads{ true };
	std::atomic<float> g_waterBeadMin{ 0.2f }, g_waterBeadHeight{ 0.6f };
	// (stage A1) water on her scene partners' skin: "partnerFluid" 0 / 1, "partnerFluidMax" (how many, 1 .. 3), "partnerFluidSize"
	// (their body's texture: 512 by default, never more than hers), "partnerFluidEvery" (every n-th frame: 2 by default)
	std::atomic<bool>  g_partnerWaterOn{ true };
	std::atomic<int>   g_partnerWaterMax{ wetfluid::kWho - 1 }, g_partnerWaterSize{ 512 }, g_partnerWaterEvery{ 2 };
	// (stage A2) see-through on women nearby (followers first, then the nearest): "npcSee" 0 / 1, "npcSeeMax" (0 .. 8), "npcSeeRange" (metres)
	std::atomic<bool>  g_npcSeeOn{ true };
	std::atomic<int>   g_npcSeeMax{ kBodySlots - 1 };
	std::atomic<float> g_npcSeeRange{ 15.0f };
	wetfluid::Env      g_playerWaterEnv;          // main thread: her last env (a partner's follows its settings)
	float              g_waterLim[4]{ 0, 1, 0, 1 };   // main thread: rainLo, rainHi, sweatLo, sweatHi as she last used them
	std::uint32_t      g_partnerAskId = 0x40000000u;   // main thread (apart from hers: her cover is looked up by g_waterAskId)
	std::atomic<bool>  g_steamOn{ true }, g_steamColdBreath{ false }, g_hazeOn{ true };
	std::atomic<float> g_hazeStrength{ 1.0f };
	std::atomic<float> g_steamDensity{ 2.0f }, g_steamSize{ 1.0f }, g_steamTest{ 0.0f }, g_steamDebug{ 0.0f }, g_steamMat{ 0.0f }, g_steamMode{ 1.0f }, g_steamSoft{ 6.0f }, g_steamAmb{ 1.0f };
	std::atomic<float> g_steamShadowMap{ 1.0f };   // the control file steamShadowMap: 0 = the rays only (a check)
	std::atomic<float> g_steamSunForce{ -1.0f };   // the control file steamSun: 0..1 = how much sun reaches the steam, as if measured (a check); -1 = measured
	std::atomic<float> g_fallGlint{ 1.0f }, g_fallSize{ 1.0f };
	std::atomic<float> g_fallTune[8]{};   // (2026-12-09) fallTuneA..D: free numbers for WetFall.hlsl, for tuning the look in the game
	std::atomic<int>   g_fallReload{ 0 };   // (2026-12-09) fallReload: a change compiles WetFall.hlsl again while the game runs
	struct Control
	{
		float rain = -1, exertion = -1, arousal = -1, water = -1;
		// arousal fluids, for tests: force the amounts (-1 = computed) and what the player does in a scene (-1 = OStim's)
		float slick = -1, saliva = -1, penisSlick = -1, actOralReceive = -1, actOralGive = -1, actPenetration = -1;
		float timeScale = 1.0f;
		int   dry = 0, splash = 0;
		// climax fluids, for tests (a new number fires it): outside her (from a point in front of her hips, aimed at her chest), in her
		int   climaxOut = 0, climaxIn = 0, climaxMouth = 0;
		int   climaxSquirt = 0;   // (stage D) her climax: a squirt (her arousal: climaxArousal, -1 = hers now)
		float climaxMl = -1;
		float climaxArousal = -1;   // the test climaxes' partner's arousal (-1: none, the plain ml)
		int   climaxPlug = -1;      // (test 72) 1: as if he were in her, 0: as if he had left (-1: OStim's)
		int   xrayScene = -1;       // (test 73) 1: as if she were in a scene, 0: not (-1: OStim's)
		float wombPoke = 0.0f;      // (test 73) > 0: a thrusting penis tip is made up to push her womb (its depth past the neck, canal lengths)
	} g_ctl;
	// Pseudo X-Ray (C5): the white liquid inside her shown in its windows; after the scene too while it is in her (the user, 2026-12-03:
	// on by default); the white liquid in her mouth (ml; swallowed over about half a minute)
	std::atomic<bool>  g_xrayOn{ true }, g_xrayKeep{ true };
	float              g_mouthMl = 0.0f;
	float              g_seepTotal = 0.0f;   // every ml her partners left in her (ClimaxEnv::seepTotal; it only grows)

	// A climax's ml from his arousal (the user, 12-04: "more the more aroused he is"): the setting's ml at 50 or so, half at 0, three
	// times at 100. a_arousal < 0 (no SLO Aroused NG): the plain ml.
	float ClimaxMl(float a_base, float a_arousal)
	{
		if (a_arousal < 0.0f) {
			return a_base;
		}
		const float a = std::clamp(a_arousal / 100.0f, 0.0f, 1.0f);
		return a_base * (0.5f + 2.5f * std::pow(a, 1.5f));
	}
	int g_dryDone = 0, g_splashDone = 0;
	// arousal fluids (SPEC_AROUSAL_FLUIDS.md; an optional part: the setting "fluids")
	std::atomic<bool>  g_fluidsOn{ true };
	std::atomic<float> g_squirtAmount{ 1.0f };   // (stage D) the setting "squirt"
	std::atomic<bool>  g_partnerClimax{ true };  // (12-20) the setting "partnerClimax": her female partners take the climax fluids too
	std::atomic<float> g_strandRate{ 1.0f };
	std::atomic<float> g_strandCreep{ 1.0f };  // the test control file only (strandCreep)
	std::atomic<float> g_strandBig{ 1.0f };    // the test control file only (strandBig: thicker strands, to find them)
	wet::SlickGeo      g_playerGeo;          // main thread
	wetfluid::BoneRef  g_playerDripBone;     // .. the bone the strands hang from
	// climax fluids: her vagina's entrance (VaginaD*03) and deeper in (VaginaD*01), and the bones that open it after him
	std::array<kk::Held<RE::NiAVObject>, 4> g_playerRing3{}, g_playerRing1{};
	// (12-20) the player's own genital bones (TNG), when the player has them: his climax lands on the woman nearest his tip
	kk::Held<RE::NiAVObject>                g_playerGen01, g_playerGen06;
	struct GapeBone
	{
		kk::Held<RE::NiAVObject> node;
		int                           ring = 0;   // 1..3 (3 the entrance); 0 the labia
		int                           side = 0;   // F R B L (labia: 0 left, 1 right)
		float                         amount = 0; // how far it moves out when fully open (game units)
		RE::NiPoint3                  base{}, written{};
		bool                          valid = false;
	};
	std::array<GapeBone, 14> g_gapeBones{};
	// (12-20) her female partners' openings: each by her water's actor slot, the bones found on the main thread (StepClimax), moved
	// after her own animation update (NpcAnimHook; the lock: that may run off the main thread)
	struct NpcGape
	{
		std::mutex                 lock;
		std::atomic<RE::FormID>    id{ 0 };
		std::array<GapeBone, 14>   bones{};
	};
	std::array<NpcGape, wetfluid::kWho> g_npcGape;
	std::atomic<RE::FormID>             g_xrayFollow{ 0 };   // (12-20) the woman Pseudo X-Ray's white liquid is on (her animation update places it)
	// main thread: the woman of actor slot a_who now (null: none) - a new one's bones are found again, the last one's put back
	void SetNpcGape(int a_who, RE::FormID a_id, RE::NiAVObject* a_root)
	{
		if (a_who <= 0 || a_who >= wetfluid::kWho) {
			return;
		}
		auto& ng = g_npcGape[a_who];
		if (ng.id.load() == a_id && (a_id == 0 || !a_root || ng.bones[0].node.get() == a_root->GetObjectByName("VaginaDF01"))) {
			return;   // (the same woman, her 3D not made again)
		}
		std::scoped_lock l(ng.lock);
		for (auto& b : ng.bones) {   // (put back what we moved on her before)
			if (auto n = b.node.get(); n && n->parent && b.valid && (n->local.translate - b.written).Length() < 1e-4f) {
				n->local.translate = b.base;
			}
			b = {};
		}
		ng.id.store(0);
		if (a_id == 0 || !a_root) {
			return;
		}
		const char* sides[4]{ "VaginaDF0", "VaginaDR0", "VaginaDB0", "VaginaDL0" };
		const float depthOut[4]{ 0.0f, 0.12f, 0.3f, 0.55f };
		const float share[4]{ 0.6f, 1.0f, 1.2f, 1.0f };
		int         k = 0;
		for (int ring = 1; ring <= 3; ++ring) {
			for (int s = 0; s < 4; ++s) {
				auto& gb = ng.bones[k++];
				gb.node.reset(a_root->GetObjectByName(std::string(sides[s]) + std::to_string(ring)));
				gb.ring = ring;
				gb.side = s;
				gb.amount = depthOut[ring] * share[s];
			}
		}
		for (int s = 0; s < 2; ++s) {
			auto& gb = ng.bones[k++];
			gb.node.reset(a_root->GetObjectByName(s == 0 ? "NPC L Pussy02" : "NPC R Pussy02"));
			gb.side = s;
			gb.amount = 0.22f;
		}
		ng.id.store(a_id);
	}
	float              g_sceneVulva = 0.0f;  // the most slick of a vulva in the player's scene (last step): a penis in it takes it on
	float              g_sceneSaliva = 0.0f; // .. and the most saliva
	wetscene::Acts     g_playerActs;
	// (12-18, test 140) at a climax OStim moves on to the next scene in the same moment, so the acts read 0 and an orgasm inside
	// her was taken as one outside (the spurts all fell to the floor). The user: 「直前の行為を覚える」 - an act seen in the last
	// 3 seconds still counts for a climax
	constexpr float    kActHold = 3.0f;
	float              g_holdPen = 0.0f, g_holdOralOut = 0.0f;
	float HoldAct(float a_now, float a_hold, float a_dt) { return a_now > 0.0f ? kActHold : std::max(0.0f, a_hold - a_dt); }

	void FluidEnv(wet::Env& a_e, const wetscene::Acts& a_acts, const wet::SlickGeo& a_geo)
	{
		a_e.fluidsOn = g_fluidsOn.load();
		a_e.hasVulva = a_geo.vulva[3] > 0.0f;
		a_e.hasPenis = a_geo.penA[3] > 0.0f;
		a_e.oralReceive = a_acts.oralReceive;
		a_e.oralGive = a_acts.oralGive;
		a_e.penetration = a_acts.penetration;
		a_e.touched = a_acts.touched;
		if (a_acts.excitement > 0.0f) {
			a_e.sceneExcitement = a_acts.excitement;
			a_e.sceneSpeed = a_acts.speed;
		}
		a_e.partnerSlick = g_sceneVulva;
		a_e.partnerSaliva = g_sceneSaliva;
	}

	wet::SlickGeo SlickGeoOf(const std::unordered_map<std::string, RE::NiPoint3>& a_bones, RE::SEX a_sex)
	{
		return wet::MakeSlickGeo([&](const char* a_name, float* a_out) {
			auto it = a_bones.find(a_name);
			if (it == a_bones.end()) {
				return false;
			}
			a_out[0] = it->second.x;
			a_out[1] = it->second.y;
			a_out[2] = it->second.z;
			return true;
		}, a_sex == RE::SEX::kFemale, a_sex == RE::SEX::kMale);
	}

	// which zones the worn items cover: a rough guess from the biped slots (the geometric cover of WetSim comes later)
	void AddCover(RE::BGSBipedObjectForm::BipedObjectSlot a_slots, float a_cov[wet::ZoneCount])
	{
		using S = RE::BGSBipedObjectForm::BipedObjectSlot;
		using namespace wet;
		auto has = [&](S s) { return (static_cast<std::uint32_t>(a_slots) & static_cast<std::uint32_t>(s)) != 0; };
		auto set = [&](std::initializer_list<int> zs, float v) {
			for (int z : zs) {
				a_cov[z] = std::max(a_cov[z], v);
			}
		};
		if (has(S::kBody)) {
			set({ ChestL, ChestR, UnderBreast, Belly, BackUpper, BackLower, Hips, Butt, Crotch }, 1.0f);
			set({ ArmpitL, ArmpitR, UpperArmL, UpperArmR, ThighL, ThighR }, 0.5f);
		}
		if (has(S::kHands)) set({ HandL, HandR }, 1.0f);
		if (has(S::kForearms)) set({ ForearmL, ForearmR }, 1.0f);
		if (has(S::kFeet)) set({ FootL, FootR }, 1.0f);
		if (has(S::kCalves)) set({ CalfL, CalfR }, 1.0f);
		if (has(S::kHair) || has(S::kLongHair) || has(S::kHead)) set({ Hair }, 1.0f);
	}

	// ------------------------------------------------------------------ main thread: the surroundings (the spec's heat sources)
	// The air by the weather and the hour, the sun, the wind; the fires near the player (campfires, braziers, hearths, forges,
	// smelters); how heavy an actor's armour is. The state model takes them (shared/core/WetState: ambientC, sun, wind, fire,
	// armorWeight): cold needs more heat to sweat and dries slower, a fire or the sun heats, heavy armour makes work harder.
	struct World
	{
		float                     ambientC = 15.0f;  // outdoors (indoors: 18)
		float                     sun = 0.0f;        // outdoors in the day, by how clear it is
		float                     wind = 0.0f;
		std::vector<RE::NiPoint3> fires;             // near the player (looked for every 2 s)
		float                     fireAcc = 9.0f;
		bool                      inForge = false;   // the player works at a forge or a smelter
	} g_world;

	bool HotModelOf(const RE::TESForm* a_base);
	bool HotModel(const RE::TESForm* a_base)  // (each base object is looked at once: a town has thousands of references)
	{
		static std::unordered_map<const RE::TESForm*, bool> cache;
		if (!a_base) {
			return false;
		}
		if (auto it = cache.find(a_base); it != cache.end()) {
			return it->second;
		}
		return cache.emplace(a_base, HotModelOf(a_base)).first->second;
	}

	bool HotModelOf(const RE::TESForm* a_base)
	{
		auto model = a_base ? a_base->As<RE::TESModel>() : nullptr;
		const char* path = model ? model->GetModel() : nullptr;
		if (!path || !*path) {
			return false;
		}
		const std::string m = Lower(path);
		if (m.find("firewood") != std::string::npos || m.find("fireplace01off") != std::string::npos || m.find("unlit") != std::string::npos) {
			return false;
		}
		for (const char* w : { "campfire", "firepit", "fire0", "brazier", "hearth", "forge", "smelter", "fxfire", "firelg", "firesm" }) {
			if (m.find(w) != std::string::npos) {
				return true;
			}
		}
		return false;
	}

	void UpdateWorld(RE::PlayerCharacter* a_player, float a_dt)
	{
		auto sky = RE::Sky::GetSingleton();
		auto w = sky ? sky->currentWeather : nullptr;
		using WF = RE::TESWeather::WeatherDataFlag;
		const float hour = RE::Calendar::GetSingleton() ? RE::Calendar::GetSingleton()->GetHour() : 12.0f;
		const bool  day = hour >= 7.0f && hour < 19.0f;
		float       air = 16.0f;
		float       sun = 0.0f;
		if (w) {
			if (w->data.flags.any(WF::kSnow)) {
				air = -6.0f;
			} else if (w->data.flags.any(WF::kRainy)) {
				air = 10.0f;
			} else if (w->data.flags.any(WF::kPleasant)) {
				air = 21.0f;
				sun = day ? 1.0f : 0.0f;
			} else if (w->data.flags.any(WF::kCloudy)) {
				air = 14.0f;
				sun = day ? 0.3f : 0.0f;
			}
			g_world.wind = static_cast<float>(w->data.windSpeed) / 255.0f;
		}
		if (hour < 6.0f || hour >= 20.0f) {
			air -= 5.0f;  // the night is colder
		}
		g_world.ambientC = air;
		g_world.sun = sun;
		g_world.fireAcc += a_dt;
		if (g_world.fireAcc >= 2.0f) {
			g_world.fireAcc = 0.0f;
			g_world.fires.clear();
			if (auto tes = RE::TES::GetSingleton()) {
				tes->ForEachReferenceInRange(a_player, 1500.0f, [](RE::TESObjectREFR* a_ref) {
					if (a_ref && !a_ref->IsDisabled() && g_world.fires.size() < 64 && HotModel(a_ref->GetBaseObject())) {
						g_world.fires.push_back(a_ref->GetPosition());
					}
					return RE::BSContainer::ForEachResult::kContinue;
				});
			}
			g_world.inForge = false;
			if (auto f = a_player->GetOccupiedFurniture().get()) {
				g_world.inForge = HotModel(f->GetBaseObject());
			}
		}
	}

	// how close a fire is (1 = right at it .. 0 = 3 m away or more)
	float FireNear(RE::Actor* a_actor)
	{
		const auto p = a_actor->GetPosition();
		float      best = 0.0f;
		for (const auto& f : g_world.fires) {
			best = std::max(best, std::clamp(1.0f - f.GetDistance(p) / 210.0f, 0.0f, 1.0f));
		}
		return best;
	}

	// 0 nothing worn .. 1 a full set of heavy armour (by the worn items' weight)
	float ArmorLoad(RE::Actor* a_actor)
	{
		const auto& biped = a_actor->GetBiped(false);
		if (!biped) {
			return 0.0f;
		}
		std::unordered_set<const RE::TESObjectARMO*> seen;
		float                                        weight = 0.0f;
		for (std::uint32_t slot = 0; slot < RE::BIPED_OBJECTS::kEditorTotal; ++slot) {
			auto armo = biped->objects[slot].item ? biped->objects[slot].item->As<RE::TESObjectARMO>() : nullptr;
			if (armo && seen.insert(armo).second) {
				weight += armo->weight;
			}
		}
		return std::clamp(weight / 55.0f, 0.0f, 1.0f);
	}

	// (12-18 the user: "outdoors under a roof she still gets wet") Outdoors the rain used to reach anyone who was not in an interior cell:
	// under a roof, an eave or a bridge too. Now a ray goes straight up from the head, the chest and the hips (as the steam's sun
	// check casts them: kLOS, world scale, the world's read lock); the share that reach open sky is how much of the rain falls on
	// her (the user: 「割合で弱める」, half under the eave = half the rain). Leaves have no collision in Skyrim, so under a tree it
	// still rains. NPCs have it too (the user: 「NPC にも入れる」), checked less often.
	struct RainCover
	{
		float open = 1.0f, target = 1.0f, wait = 0.0f;   // the share of open sky above (smoothed), what the last rays said
		float logged = 1.0f;                             // (the player's log: the share last written)
	};

	void UpdateRainCover(RainCover& a_c, RE::Actor* a_actor, bool a_interior, float a_dt, float a_every)
	{
		a_c.wait -= a_dt;
		if (a_c.wait <= 0.0f) {
			a_c.wait = a_every;
			auto* root = a_actor ? a_actor->Get3D(false) : nullptr;
			auto* cell = a_actor ? a_actor->GetParentCell() : nullptr;
			auto* physics = cell ? cell->GetbhkWorld() : nullptr;
			if (a_interior || !root || !physics) {
				a_c.target = 1.0f;   // (indoors the rain is off anyway; no 3D or no world to read: as before)
			}
			else {
				static const auto& names = *new std::array<RE::BSFixedString, 3>{ "NPC Head [Head]", "NPC Spine2 [Spn2]", "NPC Pelvis [Pelv]" };   // (left alive at exit)
				const float scale = RE::bhkWorld::GetWorldScale();
				int         rays = 0, clear = 0;
				RE::BSReadLockGuard lock(physics->worldLock);
				for (const auto& n : names) {
					auto node = root->GetObjectByName(n);
					if (!node) {
						continue;
					}
					const RE::NiPoint3 at = node->world.translate;
					const RE::NiPoint3 from{ at.x, at.y, at.z + 35.0f };     // (out of the body's own collision)
					const RE::NiPoint3 to{ at.x, at.y, at.z + 4000.0f };     // (about 57 m: any roof above her)
					RE::bhkPickData pick;
					pick.rayInput.from = RE::hkVector4(from.x * scale, from.y * scale, from.z * scale, 0.0f);
					pick.rayInput.to = RE::hkVector4(to.x * scale, to.y * scale, to.z * scale, 0.0f);
					pick.rayInput.filterInfo.SetCollisionLayer(RE::COL_LAYER::kLOS);
					physics->PickObject(pick);
					++rays;
					if (!pick.rayOutput.HasHit()) {
						++clear;
					}
				}
				a_c.target = rays > 0 ? static_cast<float>(clear) / static_cast<float>(rays) : 1.0f;
			}
		}
		// stepping under a roof takes the rain away over about half a second
		a_c.open += (a_c.target - a_c.open) * (1.0f - std::exp(-a_dt / 0.35f));
	}

	// the game's rain on an actor, less what a roof above holds off
	void ApplyRainCover(wet::Env& a_e, const RainCover& a_c)
	{
		if (a_e.rain <= 0.0f || a_e.sheltered) {
			return;
		}
		a_e.rain *= std::clamp(a_c.open, 0.0f, 1.0f);
		if (a_c.open < 0.05f) {
			a_e.rain = 0.0f;
			a_e.sheltered = true;
		}
	}

	RainCover g_playerRainCover;   // main thread

	// what an actor feels of the surroundings (indoors: mild air, no sun, no wind)
	void Surroundings(RE::Actor* a_actor, bool a_interior, wet::Env& a_env)
	{
		a_env.ambientC = a_interior ? 18.0f : g_world.ambientC;
		a_env.sun = a_interior ? 0.0f : g_world.sun;
		a_env.wind = a_interior ? 0.0f : g_world.wind;
		a_env.fire = FireNear(a_actor);
		if (a_actor->IsPlayerRef() && g_world.inForge) {
			a_env.fire = std::max(a_env.fire, 0.8f);   // smithing at a forge
		}
		a_env.armorWeight = ArmorLoad(a_actor);
	}

	// ------------------------------------------------------------------ SkyrimNet: what people would notice
	struct Noticed
	{
		bool soaked = false, drenched = false, seeThrough = false;  // told already (until it fades)
	};

	// a short English phrase for the decorator; a_now: the three things now (for the events)
	// a_seeTop, a_seeBottom: how see-through the clothes over the breasts and belly, and over the hips, buttocks and crotch are
	std::string BodyPhrase(const std::array<wet::ZoneOut, wet::ZoneCount>& a_zo, float a_seeTop, float a_seeBottom, bool a_now[3], std::string* a_kkds)
	{
		const bool top = a_seeTop > 0.5f, bottom = a_seeBottom > 0.5f;
		const bool a_seeThrough = top || bottom;
		float skin = 0, sweat = 0, cloth = 0;
		for (const auto& z : a_zo) {
			skin = std::max(skin, z.skin);
			sweat = std::max(sweat, z.sweat);
			cloth = std::max(cloth, z.cloth);
		}
		a_now[0] = skin > 0.55f || cloth > 0.75f;
		a_now[1] = sweat > 0.6f;
		a_now[2] = a_seeThrough;
		std::string out;
		auto add = [&](const char* a_s) {
			out += out.empty() ? "" : ", ";
			out += a_s;
		};
		if (a_now[0]) add("soaking wet");
		else if (skin > 0.15f) add("wet");
		if (a_now[1]) add("drenched in sweat");
		else if (sweat > 0.2f) add("glistening with sweat");
		if (cloth > 0.75f) add("clothes soaked through");
		else if (cloth > 0.3f) add("clothes damp");
		if (top && bottom) add("thin clothes gone see-through over the breasts and hips");
		else if (top) add("thin top gone see-through over the breasts");
		else if (bottom) add("thin clothes gone see-through over the hips");
		if (a_kkds) {
			*a_kkds = a_now[0] ? "soaking wet" : (a_now[1] ? "drenched in sweat" : (sweat > 0.05f ? "glistening with sweat" : ""));
		}
		return out;
	}

	// a change becomes an event once; it can be told again only after it has faded (a lower threshold)
	void NoticeChanges(RE::Actor* a_actor, Noticed& a_told, const bool a_now[3], const std::array<wet::ZoneOut, wet::ZoneCount>& a_zo, bool a_raining,
		float a_seeTop, float a_seeBottom)
	{
		float skin = 0, sweat = 0, cloth = 0;
		for (const auto& z : a_zo) {
			skin = std::max(skin, z.skin);
			sweat = std::max(sweat, z.sweat);
			cloth = std::max(cloth, z.cloth);
		}
		const auto  base = a_actor->GetActorBase();
		const bool  female = base && base->GetSex() == RE::SEX::kFemale;
		const char* poss = female ? "her" : "his";
		const char* name = a_actor->GetDisplayFullName();
		const std::string who = name && *name ? name : "Someone";
		if (a_now[0] && !a_told.soaked) {
			a_told.soaked = true;
			wetnet::Tell(a_actor, "soaked", a_raining ? std::format("{} is soaked through by the rain.", who) : std::format("{} is soaking wet.", who));
		} else if (a_told.soaked && skin < 0.3f && cloth < 0.4f) {
			a_told.soaked = false;
		}
		if (a_now[1] && !a_told.drenched) {
			a_told.drenched = true;
			wetnet::Tell(a_actor, "sweat", std::format("{} is drenched in sweat.", who));
		} else if (a_told.drenched && sweat < 0.3f) {
			a_told.drenched = false;
		}
		if (a_now[2] && !a_told.seeThrough) {
			a_told.seeThrough = true;
			const bool        top = a_seeTop > 0.5f, bottom = a_seeBottom > 0.5f;
			const std::string where = top && bottom ? std::format("over {} breasts and hips", poss) : (top ? std::format("over {} breasts", poss) : std::format("over {} hips", poss));
			wetnet::Tell(a_actor, "seethrough", std::format("{}'s thin clothes have gone see-through {}, clinging to {} skin.", who, where, poss));
		} else if (a_told.seeThrough && std::max(a_seeTop, a_seeBottom) < 0.35f) {
			a_told.seeThrough = false;   // (faded well below: no event again and again at the edge)
		}
	}

	// (C1) what other mods read: the wettest, sweatiest part
	wetapi::Values ApiValues(const std::array<wet::ZoneOut, wet::ZoneCount>& a_zo, float a_heat)
	{
		wetapi::Values v;
		for (const auto& z : a_zo) {
			v.skin = std::max(v.skin, z.skin);
			v.cloth = std::max(v.cloth, z.cloth);
			v.sweat = std::max(v.sweat, z.sweat);
		}
		v.skin = std::clamp(v.skin, 0.0f, 1.0f);
		v.cloth = std::clamp(v.cloth, 0.0f, 1.0f);
		v.sweat = std::clamp(v.sweat, 0.0f, 1.0f);
		v.heat = std::clamp(a_heat, 0.0f, 1.0f);
		return v;
	}

	Noticed g_playerNoticed;
	bool    g_apiSeeOn = false;   // (C1) the player's see-through mod event: on was sent
	float   g_playerMaxThin = 0.0f;  // the thinnest-looking worn cloth of the player (Rebuild)
	float   g_netAcc = 0.0f;

	// ------------------------------------------------------------------ main thread: nearby NPCs (L1 state + L2 look)
	// Up to npcMax humanoid adults within npcRange metres of the player, nearest first. Each gets the same state model as the
	// player (rain, water, exertion, combat, arousal, heat) and the same look on its skin, cloth and hair; the water on the skin (L3)
	// only for her scene partners (stage A1), the see-through only for women nearby in something thin (stage A2, AssignSee).
	// (12-19, the user: "下着の見分けを強めて") underwear also by the item: worn only in the underwear slots (52, the pelvis's second
	// slot, and 56, the chest's: the usual places for panties and bras), or a shown name that says so ("Sports Bra", "黒のショーツ").
	// Underwear goes see-through at a quarter (thin x 0.25), so a blouse over it shows the bra, not the skin
	void MarkUnderwear(wet::ThinGuess& a_g, const RE::TESObjectARMO* a_armo, std::uint32_t a_bits)
	{
		const std::string_view why = a_g.reason ? a_g.reason : "";
		if (a_g.underwear || !a_armo || why == "heavy armour" || why == "skin item") {
			return;
		}
		constexpr std::uint32_t kUnder = (1u << (52 - 30)) | (1u << (56 - 30));
		const std::uint32_t     bits = a_bits;
		const char*             shown = a_armo->GetName();
		const bool              bySlot = bits != 0 && (bits & ~kUnder) == 0;
		if (bySlot || (shown && *shown && wet::UnderwearName(shown))) {
			a_g.underwear = true;
			a_g.thin = std::max(a_g.thin, 0.5f);
			a_g.reason = bySlot ? "underwear (slot)" : "underwear (name)";
		}
	}

	// (12-20) the player's choice on the page "See-through check" (ItemThin's Override::underwear): yes or no, over the guess
	// (test 159, the user 12-20 "透けさせない") metal, glass and leather parts take the mark but keep their guess: a steel
	// armour marked as underwear went see-through at 0.12 on every plate
	void UserUnderwear(wet::ThinGuess& a_g, int a_choice, bool a_heavy)
	{
		if (a_choice > 0 && !a_g.underwear) {
			a_g.underwear = true;
			if (!a_heavy && !a_g.hard && a_g.wetGloss >= 0.5f) {   // (heavy armour: its guess returns before the hard words are read)
				a_g.thin = std::max(a_g.thin, 0.5f);
			}
			a_g.reason = "underwear (you)";
		} else if (a_choice < 0 && a_g.underwear) {
			a_g.underwear = false;
			a_g.reason = "not underwear (you)";
		}
	}

	struct NpcSlot
	{
		RE::ActorHandle                                         handle;
		RE::FormID                                              id = 0;  // 0 = free
		wet::State                                              state;
		float                                                   zoneHeight[wet::ZoneCount]{};
		float                                                   covered[wet::ZoneCount]{};
		std::vector<BlobGPU>                                    blobs;
		std::vector<wetfluid::BlobRig>                          blobRig;  // the same blobs tied to its bones (stage A0: kept for its own water, A1)
		// (stage A1) its water on the skin, when it is her scene partner: wetfluid's actor and the shapes it reads
		int                                                        who = 0;
		float                                                      partnerHold = 0.0f;   // seconds it stays a partner after it left her scene
		std::size_t                                                waterAsked = 0;       // the shapes (hash) last asked for
		std::vector<std::pair<kk::Held<RE::BSGeometry>, int>> waterSkin;            // shape and its atlas (1 body and feet, 2 hands, 3 head)
		std::vector<kk::Held<RE::BSGeometry>>                 waterCloth, waterHair;
		kk::Held<RE::NiAVObject>                              root3d;
		// (stage A2) the see-through, for a woman: how thin the clothes over each part are (as the player's g_zoneThin, -1 none),
		// what her body volume is made from, and the body slot she has (0 none)
		bool                                                       female = false;
		float                                                      zoneThin[wet::ZoneCount]{};
		float                                                      maxThin = 0.0f;
		std::vector<kk::Held<RE::BSGeometry>>                 seeSkin;
		std::vector<std::pair<kk::Held<RE::BSGeometry>, kk::Held<RE::NiSourceTexture>>> seeCloth;
		kk::Held<RE::NiSourceTexture>                         seeSkinTex;
		int                                                        see = 0;
		std::size_t                                                seeAsked = 0;   // the shapes (hash) her body slot was last asked for
		bool                                                       apiSeeOn = false;   // the see-through mod event: on was sent
		float                                                      seeTopNow = 0.0f, seeBottomNow = 0.0f;   // (the log)
		std::vector<std::pair<const RE::BSGeometry*, DrawInfo>> shapes;
		std::vector<itemview::Item>                             view;       // (12-20) her items for the page "See-through check"
		std::string                                             viewName;
		std::size_t                                             hash = 0;
		float                                                   rainShown = 0.0f;
		Noticed                                                 told;
		std::uint32_t                                           scanned = 0;  // the selection round of the last scan
		wet::SlickGeo                                           geo;          // where its arousal fluids are drawn
		wetscene::Acts                                          acts;         // what it does in the player's scene (last step)
		kk::Held<RE::NiAVObject>                           gen01, gen06; // its genital bones (TNG), when it has them
		float                                                   arousalPeak = -1.0f;  // its arousal lately (-1: unknown)
		RainCover                                               rainCover;    // the roof above it (12-18)
		float                                                   holdPen = 0.0f, holdOralIn = 0.0f;   // (12-18) seconds its last act still counts at a climax
		float                                                   creamA[3]{}, creamB[3]{};   // (12-20) her vagina's entrance and deeper in (bind pose)
		bool                                                    creamOk = false;
	};
	std::array<NpcSlot, kMaxNpc> g_npc;  // main thread (game tasks)
	std::atomic<bool>            g_npcOn{ true };
	std::atomic<int>             g_npcMax{ kMaxNpc };
	std::atomic<float>           g_npcRange{ 40.0f };  // metres
	std::uint32_t                g_npcRound = 0;
	int                          g_npcSlowTick = 0;
	bool                         g_npcChanged = false;  // the slots or an NPC's blobs changed: upload the blobs again

	bool NpcEligible(RE::Actor* a_actor)
	{
		if (!a_actor || a_actor->IsPlayerRef() || a_actor->IsDead() || a_actor->IsDisabled() || a_actor->IsChild() || !a_actor->Get3D(false)) {
			return false;
		}
		auto race = a_actor->GetRace();
		return race && race->HasKeywordString("ActorTypeNPC");
	}

	// one NPC's shapes (skin, cloth, hair), its bones and zone blobs, and the slots' guess of what its clothes cover
	void ScanNpc(RE::Actor* a_actor, NpcSlot& a_slot, int a_index)
	{
		auto root = a_actor->Get3D(false);
		if (!root) {
			return;
		}
		using F = RE::BSShaderMaterial::Feature;
		using S = RE::BGSBipedObjectForm::BipedObjectSlot;
		auto lightingOf = [](RE::BSGeometry* a_geo) -> RE::BSLightingShaderProperty* {
			auto prop = a_geo->GetGeometryRuntimeData().shaderProperty.get();
			auto lsp = prop ? netimmerse_cast<RE::BSLightingShaderProperty*>(prop) : nullptr;
			return lsp && lsp->material ? lsp : nullptr;
		};
		std::size_t hash = 0;
		RE::BSVisit::TraverseScenegraphGeometries(root, [&](RE::BSGeometry* a_geo) {
			if (!lightingOf(a_geo)) {
				return RE::BSVisit::BSVisitControl::kContinue;   // (12-19 review) spell and torch effects come and go: not her shapes
			}
			hash = hash * 1099511628211ull ^ reinterpret_cast<std::size_t>(a_geo);
			hash = hash * 1099511628211ull ^ reinterpret_cast<std::size_t>(a_geo->GetGeometryRuntimeData().shaderProperty.get());   // (test 82: the table's stamp)
			return RE::BSVisit::BSVisitControl::kContinue;
		});
		if (hash == a_slot.hash && !a_slot.blobs.empty()) {
			return;  // the same shapes as the last scan
		}
		a_slot.hash = hash;
		a_slot.shapes.clear();
		a_slot.view.clear();
		{
			const char* shown = a_actor->GetDisplayFullName();
			a_slot.viewName = shown ? shown : "";
		}
		a_slot.waterSkin.clear();
		a_slot.waterCloth.clear();
		a_slot.waterHair.clear();
		a_slot.root3d.reset(root);
		std::fill(a_slot.covered, a_slot.covered + wet::ZoneCount, 0.0f);
		std::unordered_set<const RE::BSGeometry*> seen;
		const auto& biped = a_actor->GetBiped(false);
		const auto  sex = a_actor->GetActorBase() ? a_actor->GetActorBase()->GetSex() : RE::SEX::kFemale;
		// (stage A2) a woman's clothes get their thinness as the player's (the see-through); a man's stay opaque
		const bool female = sex == RE::SEX::kFemale;
		a_slot.female = female;
		std::fill(a_slot.zoneThin, a_slot.zoneThin + wet::ZoneCount, -1.0f);
		a_slot.maxThin = 0.0f;
		a_slot.seeSkin.clear();
		a_slot.seeCloth.clear();
		a_slot.seeSkinTex.reset();
		if (biped) {
			for (std::uint32_t slot = 0; slot < RE::BIPED_OBJECTS::kEditorTotal; ++slot) {
				auto& obj = biped->objects[slot];
				auto  armo = obj.item ? obj.item->As<RE::TESObjectARMO>() : nullptr;
				if (!armo || !obj.partClone) {
					continue;
				}
				const auto slots = armo->GetSlotMask().get();
				const bool headGear = (static_cast<std::uint32_t>(slots) &
										  (static_cast<std::uint32_t>(S::kHead) | static_cast<std::uint32_t>(S::kHair) | static_cast<std::uint32_t>(S::kLongHair) |
											  static_cast<std::uint32_t>(S::kCirclet) | static_cast<std::uint32_t>(S::kEars))) != 0;
				const auto ov = female ? itemthin::Find(armo) : itemthin::Override{};
				float      itemThin = 0.0f;   // (its thinnest-looking shape)
				wet::ArmorType type = wet::ArmorType::Clothing;
				switch (armo->GetArmorType()) {
				case RE::BGSBipedObjectForm::ArmorType::kLightArmor: type = wet::ArmorType::Light; break;
				case RE::BGSBipedObjectForm::ArmorType::kHeavyArmor: type = wet::ArmorType::Heavy; break;
				default: break;
				}
				const std::string model = obj.addon ? obj.addon->bipedModels[sex].GetModel() : "";
				bool              anyCloth = false;
				RE::BSVisit::TraverseScenegraphGeometries(obj.partClone.get(), [&](RE::BSGeometry* a_geo) {
					auto lsp = lightingOf(a_geo);
					if (!lsp || seen.contains(a_geo)) {
						return RE::BSVisit::BSVisitControl::kContinue;
					}
					switch (lsp->material->GetFeature()) {
					case F::kFaceGen:
					case F::kFaceGenRGBTint:
					case F::kHairTint:
					case F::kEye:
						return RE::BSVisit::BSVisitControl::kContinue;  // skin and hair: the pass below
					default:
						break;
					}
					const std::string        name = a_geo->name.c_str() ? a_geo->name.c_str() : "";
					std::vector<std::string> tex;
					auto                     mat = static_cast<RE::BSLightingShaderMaterialBase*>(lsp->material);
					if (female && mat->textureSet) {
						for (std::uint32_t t = 0; t < 8; ++t) {
							if (t == 4) {
								continue;  // the environment map: its name is about the reflection, not the cloth
							}
							const char* p = mat->textureSet->GetTexturePath(static_cast<RE::BSTextureSet::Texture>(t));
							if (p && *p) {
								tex.emplace_back(p);
							}
						}
					}
					auto     g = wet::GuessThinShape(model, name, tex, type, false);
					MarkUnderwear(g, armo, static_cast<std::uint32_t>(slots));
					UserUnderwear(g, ov.underwear, type == wet::ArmorType::Heavy);
					DrawInfo di;
					di.kind = kCloth;
					di.thin = 0.0f;  // (a man's cloth: not see-through)
					if (female) {
						const char* why = g.reason;
						const float thin = itemthin::Apply(ov, g.thin, g.hard || g.wetGloss < 0.5f, why);
						di.thin = headGear ? 0.0f : thin * (g.underwear ? 0.25f : 1.0f);
						itemThin = std::max(itemThin, di.thin);
						// (12-20) the page "See-through check"
						auto& e = itemview::Entry(a_slot.view, armo, static_cast<std::uint32_t>(slots), headGear, ov);
						e.parts.push_back({ name, di.thin, why ? why : "", g.underwear, g.hard || g.wetGloss < 0.5f });
						e.thin = std::max(e.thin, di.thin);
						e.underwear = e.underwear || g.underwear;
						if (why && std::string_view(why) == "SLA_ArmorTransparent") {
							e.source = "SLA_ArmorTransparent";
						}
						if (di.thin > 0.001f && mat->diffuseTexture) {
							a_slot.seeCloth.emplace_back(kk::Held<RE::BSGeometry>(a_geo), mat->diffuseTexture);
						}
					}
					di.gloss = g.wetGloss;
					di.hard = g.hard ? 1.0f : 0.0f;
					di.actor = a_index + 1;
					seen.insert(a_geo);
					Stamp(di, a_geo);
					a_slot.shapes.emplace_back(a_geo, di);
					anyCloth = true;
					if (!a_geo->GetAppCulled()) {
						a_slot.waterCloth.emplace_back(a_geo);   // (what covers the skin, for its water)
					}
					return RE::BSVisit::BSVisitControl::kContinue;
				});
				if (anyCloth) {
					AddCover(slots, a_slot.covered);
					if (female) {
						float c[wet::ZoneCount]{};
						AddCover(slots, c);
						for (int z = 0; z < wet::ZoneCount; ++z) {
							if (c[z] >= 1.0f) {
								a_slot.zoneThin[z] = a_slot.zoneThin[z] < 0.0f ? itemThin : std::min(a_slot.zoneThin[z], itemThin);
							}
						}
						a_slot.maxThin = std::max(a_slot.maxThin, itemThin);
					}
				}
			}
		}
		std::unordered_map<std::string, RE::NiPoint3>      bones;
		std::unordered_map<std::string, wetfluid::BoneRef> boneRefs;
		RE::BSVisit::TraverseScenegraphGeometries(root, [&](RE::BSGeometry* a_geo) {
			CollectBones(a_geo, bones, boneRefs);
			auto lsp = lightingOf(a_geo);
			if (!lsp || seen.contains(a_geo)) {
				return RE::BSVisit::BSVisitControl::kContinue;
			}
			DrawInfo di;
			di.actor = a_index + 1;
			switch (lsp->material->GetFeature()) {
			case F::kFaceGen:
			case F::kFaceGenRGBTint:
				{
					di.kind = kSkin;
					auto              sm = static_cast<RE::BSLightingShaderMaterialBase*>(lsp->material);
					const char*       dp = sm->textureSet ? sm->textureSet->GetTexturePath(RE::BSTextureSet::Texture::kDiffuse) : nullptr;
					const std::string d = Lower(dp ? dp : "");
					di.wfr = d.find("femalehands") != std::string::npos ? 2 : (d.find("femalebody") != std::string::npos ? 1 : 0);
					di.cream = female && Lower(a_geo->name.c_str() ? a_geo->name.c_str() : "").find("vagina") != std::string::npos;   // (12-20)
					// (stage A1) its water's atlas: a man's body and hands too ("malebody" is in "femalebody"); the FaceGen head
					if (!a_geo->GetAppCulled() && !HelperShape(a_geo)) {
						if (female) {
							// (stage A2) her body under the cloth, as the player's: drawn skin only, the body's texture its colour
							a_slot.seeSkin.emplace_back(a_geo);
							if (di.wfr == 1 && !a_slot.seeSkinTex) {
								a_slot.seeSkinTex.reset(sm->diffuseTexture.get());
							}
						}
						const int atlas = d.find("malehands") != std::string::npos ? 2 :
						                  (d.find("malebody") != std::string::npos ? 1 : (a_geo->AsDynamicTriShape() ? 3 : 0));
						if (atlas != 0) {
							a_slot.waterSkin.emplace_back(kk::Held<RE::BSGeometry>(a_geo), atlas);
						}
					}
				}
				break;
			case F::kHairTint:
				di.kind = kHair;
				if (!a_geo->GetAppCulled()) {
					a_slot.waterHair.emplace_back(a_geo);
				}
				break;
			default:
				return RE::BSVisit::BSVisitControl::kContinue;
			}
			seen.insert(a_geo);
			Stamp(di, a_geo);
			a_slot.shapes.emplace_back(a_geo, di);
			return RE::BSVisit::BSVisitControl::kContinue;
		});
		a_slot.blobRig.clear();
		a_slot.blobs = MakeBlobs(bones, a_slot.zoneHeight, boneRefs, a_slot.blobRig);
		a_slot.geo = SlickGeoOf(bones, sex);
		{
			// (12-20) her vagina's rings (3BA), as the player's: the white liquid in it is drawn between them
			const char* sides[4]{ "VaginaDF0", "VaginaDR0", "VaginaDB0", "VaginaDL0" };
			int         found = 0;
			std::memset(a_slot.creamA, 0, sizeof(a_slot.creamA));
			std::memset(a_slot.creamB, 0, sizeof(a_slot.creamB));
			for (int k = 0; k < 4 && female; ++k) {
				auto i3 = bones.find(std::string(sides[k]) + "3"), i1 = bones.find(std::string(sides[k]) + "1");
				if (i3 != bones.end() && i1 != bones.end()) {
					a_slot.creamA[0] += i3->second.x * 0.25f; a_slot.creamA[1] += i3->second.y * 0.25f; a_slot.creamA[2] += i3->second.z * 0.25f;
					a_slot.creamB[0] += i1->second.x * 0.25f; a_slot.creamB[1] += i1->second.y * 0.25f; a_slot.creamB[2] += i1->second.z * 0.25f;
					++found;
				}
			}
			a_slot.creamOk = found == 4;
		}
		a_slot.gen01.reset(a_slot.geo.penA[3] > 0.0f ? root->GetObjectByName("NPC Genitals01 [Gen01]") : nullptr);
		a_slot.gen06.reset(a_slot.geo.penA[3] > 0.0f ? root->GetObjectByName("NPC Genitals06 [Gen06]") : nullptr);
		if (a_slot.blobs.size() > static_cast<std::size_t>(kMaxBlobs)) {
			a_slot.blobs.resize(kMaxBlobs);
		}
		if (a_slot.blobRig.size() > static_cast<std::size_t>(kMaxBlobs)) {
			a_slot.blobRig.resize(kMaxBlobs);
		}
		g_npcChanged = true;
	}

	// (stage A2) a body slot's request: her skin, see-through cloth and skin texture (null: nothing, the slot's volume goes)
	void SendSee(int a_body, const NpcSlot* a_s)
	{
		if (a_body <= 0 || a_body >= kBodySlots) {
			return;
		}
		auto req = std::make_shared<BodyRequest>();
		req->id = ++g_bodyAskId;
		if (a_s) {
			req->shapes = a_s->seeSkin;
			req->cloth = a_s->seeCloth;
			req->skin = a_s->seeSkinTex;
		}
		g_body[a_body].request.store(std::move(req), std::memory_order_release);
	}

	// (stage A2) which women nearby get a body volume (the see-through): the ones wearing something thin, within npcSeeRange,
	// followers first, then the nearest, up to npcSeeMax. One that has it keeps it until she is a little farther than the range
	// (no swapping for a nearer one), unless a follower needs it.
	void AssignSee()
	{
		auto player = RE::PlayerCharacter::GetSingleton();
		bool seeWanted;
		{
			std::scoped_lock l(g_sharedLock);
			seeWanted = g_shared.tune[11] > 0.5f;
		}
		const bool  on = player && seeWanted && g_npcSeeOn.load();
		const int   most = on ? std::clamp(g_npcSeeMax.load(), 0, kBodySlots - 1) : 0;
		const float range = std::clamp(g_npcSeeRange.load(), 1.0f, 200.0f) * 70.0f;
		const auto  ppos = player ? player->GetPosition() : RE::NiPoint3{};
		bool        taken[kBodySlots]{};
		struct Cand
		{
			int   index;
			float dist;
			bool  follower;
		};
		std::vector<Cand> kept, cands;
		auto drop = [](NpcSlot& a_s, const char* a_why) {
			Log("see-through: {:08X} body slot {} freed ({})", a_s.id, a_s.see, a_why);
			SendSee(a_s.see, nullptr);
			a_s.see = 0;
			a_s.seeAsked = 0;
		};
		for (int i = 0; i < kMaxNpc; ++i) {
			NpcSlot& s = g_npc[i];
			bool     ok = false, follower = false;
			float    d = 1.0e9f;
			if (on && s.id != 0 && s.female && s.maxThin > 0.001f && !s.seeSkin.empty()) {
				if (auto a = s.handle.get(); a && a->Get3D(false)) {
					d = a->GetPosition().GetDistance(ppos);
					follower = a->IsPlayerTeammate();
					ok = d <= range * (s.see ? 1.15f : 1.0f);
				}
			}
			if (s.see) {
				if (!ok || static_cast<int>(kept.size()) >= most) {
					drop(s, ok ? "too many" : "out of range or nothing thin");
				} else {
					taken[s.see] = true;
					kept.push_back({ i, d, follower });
					if (s.hash != s.seeAsked) {
						s.seeAsked = s.hash;
						SendSee(s.see, &s);
						Log("see-through: {:08X} body slot {} asked again (clothes changed)", s.id, s.see);
					}
				}
			} else if (ok) {
				cands.push_back({ i, d, follower });
			}
		}
		std::sort(cands.begin(), cands.end(), [](const Cand& x, const Cand& y) { return x.follower != y.follower ? x.follower : x.dist < y.dist; });
		for (const auto& c : cands) {
			int b = 0;
			if (static_cast<int>(kept.size()) < most) {
				for (int k = 1; k < kBodySlots; ++k) {
					if (!taken[k]) {
						b = k;
						break;
					}
				}
			} else if (c.follower) {
				// a follower takes the slot of the farthest one who is not
				auto farthest = kept.end();
				for (auto it = kept.begin(); it != kept.end(); ++it) {
					if (!it->follower && (farthest == kept.end() || it->dist > farthest->dist)) {
						farthest = it;
					}
				}
				if (farthest != kept.end()) {
					NpcSlot& o = g_npc[farthest->index];
					b = o.see;
					drop(o, "a follower needs it");
					kept.erase(farthest);
				}
			}
			if (b <= 0) {
				continue;
			}
			NpcSlot& s = g_npc[c.index];
			s.see = b;
			s.seeAsked = s.hash;
			taken[b] = true;
			kept.push_back(c);
			SendSee(b, &s);
			Log("see-through: {:08X} gets body slot {} ({:.1f} m{}, thinnest {:.2f}, {} skin shapes, {} thin cloth)", s.id, b, c.dist / 70.0f,
				c.follower ? ", follower" : "", s.maxThin, s.seeSkin.size(), s.seeCloth.size());
		}
	}

	// which NPCs are tracked now (about once a second), and their shapes (a few per call; a new one at once)
	// an NPC slot let go: her partner water, her body slot, and what the API was told (a_tell: not on a load, the old game is gone)
	void FreeNpcSlot(NpcSlot& s, bool a_tell)
	{
		wetnet::Forget(s.id);
		wetapi::Forget(s.id);
		if (s.who) {
			wetfluid::Release(s.who);
			Log("partner water: actor {} gone (NPC slot freed)", s.who);
		}
		if (s.see) {
			SendSee(s.see, nullptr);
			Log("see-through: {:08X} left (body slot {} freed)", s.id, s.see);
		}
		if (s.apiSeeOn && a_tell) {
			if (auto a = s.handle.get()) {
				wetapi::SeeThrough(a.get(), false, 0.0f);
			}
		}
		s = NpcSlot();
		g_npcChanged = true;
	}

	void SelectNpcs()
	{
		const bool on = g_npcOn.load() && g_npcMax.load() > 0;
		std::vector<std::pair<float, RE::Actor*>> cands;
		auto player = RE::PlayerCharacter::GetSingleton();
		if (on && player) {
			const auto  ppos = player->GetPosition();
			const float range = std::clamp(g_npcRange.load(), 1.0f, 200.0f) * 70.0f;  // (70 game units a metre)
			if (auto pl = RE::ProcessLists::GetSingleton()) {
				for (auto& h : pl->highActorHandles) {
					auto a = h.get().get();
					if (!NpcEligible(a)) {
						continue;
					}
					const float d = a->GetPosition().GetDistance(ppos);
					if (d <= range) {
						cands.emplace_back(d, a);
					}
				}
			}
			std::sort(cands.begin(), cands.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
			const auto most = static_cast<std::size_t>(std::clamp(g_npcMax.load(), 0, kMaxNpc));
			if (cands.size() > most) {
				cands.resize(most);
			}
		}
		++g_npcRound;
		// (12-20) a choice on the page "See-through check" (or itemTable / slaSheer) changed: judge their clothes again, a few a round
		static int seenGeneration = itemthin::Generation();
		if (seenGeneration != itemthin::Generation()) {
			seenGeneration = itemthin::Generation();
			for (auto& s : g_npc) {
				if (s.id != 0) {
					s.hash = 0;
					s.scanned = g_npcRound - 3;
				}
			}
		}
		// keep the slots of the NPCs that stay; free the others; give the new ones a free slot
		std::unordered_map<RE::FormID, RE::Actor*> want;
		for (auto& [d, a] : cands) {
			want.emplace(a->GetFormID(), a);
		}
		for (auto& s : g_npc) {
			if (s.id != 0 && !want.contains(s.id)) {
				FreeNpcSlot(s, true);
			}
		}
		int scans = 0;
		for (auto& [d, a] : cands) {
			const auto id = a->GetFormID();
			int        index = -1;
			for (int i = 0; i < kMaxNpc; ++i) {
				if (g_npc[i].id == id) {
					index = i;
					break;
				}
			}
			if (index < 0) {
				for (int i = 0; i < kMaxNpc; ++i) {
					if (g_npc[i].id == 0) {
						index = i;
						break;
					}
				}
				if (index < 0) {
					continue;
				}
				g_npc[index] = NpcSlot();
				g_npc[index].id = id;
				g_npc[index].handle = a->GetHandle();
				g_npcChanged = true;
			}
			NpcSlot& s = g_npc[index];
			if (s.handle.get().get() != a) {
				// (12-19 review) the same FormID came back as a new reference (a load, a respawned temporary NPC): the kept handle went
				// dead and the slot was skipped for good. Take the new one and look at her again
				s.handle = a->GetHandle();
				s.hash = 0;
				s.blobs.clear();
			}
			// new ones at once; the others every few rounds, a few at a time (their clothes may change)
			if (s.blobs.empty() || (g_npcRound - s.scanned >= 3 && scans < 6)) {
				ScanNpc(a, s, index);
				s.scanned = g_npcRound;
				++scans;
			}
		}
	}

	// the NPC part of a snapshot: their shapes (the player's come first) and blobs
	void AddNpcs(Snapshot& a_snap)
	{
		int used = 0;
		a_snap.npcBlobs.assign(static_cast<std::size_t>(kMaxBlobs) * kMaxNpc, BlobGPU{});
		for (int i = 0; i < kMaxNpc; ++i) {
			const NpcSlot& s = g_npc[i];
			if (s.id == 0 || s.blobs.empty()) {
				continue;
			}
			used = i + 1;
			a_snap.npcBlobCount[i] = static_cast<std::uint32_t>(s.blobs.size());
			a_snap.slickGeo[1 + i] = s.geo;
			a_snap.gen01[1 + i] = s.gen01;
			a_snap.gen06[1 + i] = s.gen06;
			std::copy(s.blobs.begin(), s.blobs.end(), a_snap.npcBlobs.begin() + static_cast<std::ptrdiff_t>(i) * kMaxBlobs);
			for (const auto& [geo, di] : s.shapes) {
				a_snap.map.emplace(geo, di);  // (a shape the player's pass already took stays the player's)
			}
		}
		a_snap.npcUsed = used;
		a_snap.npcBlobs.resize(static_cast<std::size_t>(kMaxBlobs) * used);
	}

	// how deep the actor stands in water (the surface above its feet), in its bind space (as the zone heights): the water the
	// game itself tracks for it (rivers, lakes, the sea; the cell's water when nothing nearer). 0 = not in water.
	float WaterDepth(RE::Actor* a_actor, bool a_swimming)
	{
		if (!a_actor) {
			return 0.0f;
		}
		const float surface = a_actor->GetWaterHeight();
		if (!(surface > -1.0e8f) || !(surface < 1.0e8f)) {
			return 0.0f;
		}
		const float depth = surface - a_actor->GetPositionZ();
		if (depth <= 0.0f) {
			return 0.0f;
		}
		// deeper than a body and not swimming: not the water it stands in (a cell's water plane over dry ground, say)
		if (depth > 140.0f && !a_swimming) {
			return 0.0f;
		}
		const float scale = std::max(a_actor->GetScale(), 0.1f);
		return std::min(depth / scale, 300.0f);
	}

	// every state step: each tracked NPC's own state (as the player's, from its own situation)
	// (stage A1) her scene partners get water on their skin (wetfluid's actors 1 ..), nearest first, up to partnerFluidMax. One that
	// left her scene keeps it for a few seconds (the scene's factions flicker between stages); one that has it is not swapped out.
	void AssignPartnerWater(float a_dt)
	{
		auto       player = RE::PlayerCharacter::GetSingleton();
		const bool on = g_partnerWaterOn.load() && g_waterOn.load() > 0.5f && player;
		const int  most = on ? std::clamp(g_partnerWaterMax.load(), 0, wetfluid::kWho - 1) : 0;
		std::vector<std::pair<float, int>> cands;
		for (int i = 0; i < kMaxNpc; ++i) {
			auto&       s = g_npc[i];
			auto        a = s.id ? s.handle.get() : nullptr;
			const float d = a ? a->GetPosition().GetDistance(player ? player->GetPosition() : a->GetPosition()) : 1e9f;
			// (12-20) a woman with the climax fluids still on or in her keeps her water until they are gone (the user: 消えるまで残す)
			const bool  in = on && a && ((s.acts.inScene && d < 300.0f) || (s.who && wetfluid::ClimaxBusy(s.who))) && !s.waterSkin.empty();
			s.partnerHold = in ? 5.0f : std::max(s.partnerHold - a_dt, 0.0f);
			if (on && a && s.partnerHold > 0.0f && !s.waterSkin.empty()) {
				cands.emplace_back(d - (s.who ? 1.0e6f : 0.0f), i);
			}
		}
		std::sort(cands.begin(), cands.end());
		bool keep[kMaxNpc]{};
		for (int n = 0; n < static_cast<int>(cands.size()) && n < most; ++n) {
			keep[cands[n].second] = true;
		}
		bool used[wetfluid::kWho]{};
		for (int i = 0; i < kMaxNpc; ++i) {
			auto& s = g_npc[i];
			if (s.who && !keep[i]) {
				Log("partner water: actor {} (NPC slot {}, {:08X}) left her scene", s.who, i, s.id);
				wetfluid::Release(s.who);
				s.who = 0;
				s.waterAsked = 0;
			}
			if (s.who) {
				used[s.who] = true;
			}
		}
		for (int i = 0; i < kMaxNpc; ++i) {
			auto& s = g_npc[i];
			if (!keep[i] || s.who) {
				continue;
			}
			for (int w = 1; w < wetfluid::kWho; ++w) {
				if (!used[w]) {
					used[w] = true;
					s.who = w;
					s.waterAsked = 0;
					auto        a = s.handle.get();
					const char* name = a ? a->GetName() : nullptr;
					Log("partner water: actor {} = NPC slot {} ({:08X} {}): {} skin shapes, {} cloth, {} hair", w, i, s.id, name ? name : "?", s.waterSkin.size(),
						s.waterCloth.size(), s.waterHair.size());
					break;
				}
			}
		}
		for (int i = 0; i < kMaxNpc; ++i) {
			auto& s = g_npc[i];
			if (!s.who || s.waterAsked == s.hash) {
				continue;
			}
			if (auto a = s.handle.get(); !a || a->Get3D(false) != s.root3d.get()) {
				continue;  // (12-18 CTD) his 3D was made again since the scan: ask from the next scan's shapes
			}
			s.waterAsked = s.hash;
			wetfluid::SetSize(std::min(g_partnerWaterSize.load(), g_waterSize.load()), s.who);
			auto req = std::make_shared<wetfluid::Request>();
			req->id = ++g_partnerAskId;
			req->skin = s.waterSkin;
			req->cloth = s.waterCloth;
			req->hair = s.waterHair;
			req->blobs = s.blobRig;
			req->root = s.root3d;
			wetfluid::Ask(std::move(req), s.who);
		}
	}

	// (stage A1) a partner's water follows his own state as hers follows hers (the same formulas), and her settings
	void PartnerWaterEnv(const NpcSlot& a_s, const wet::Env& a_e, int a_index)
	{
		float rsum = 0, rw = 0, ssum = 0, sw = 0;
		for (int z = 0; z < wet::ZoneCount; ++z) {
			const auto& d = wet::Def(z);
			rsum += a_s.state.z[z].skin * d.rain;
			rw += d.rain;
			ssum += a_s.state.z[z].sweat * d.sweat;
			sw += d.sweat;
		}
		const float   rainDrv = std::clamp(rsum / std::max(rw, 1e-3f) / 0.35f, 0.0f, 1.0f);
		const float   sweatDrv = std::clamp(ssum / std::max(sw, 1e-3f) / 0.45f, 0.0f, 1.0f);
		auto          lim = [](float v, float lo, float hi) { return (lo + (hi - lo) * v) * std::min(1.0f, v * 10.0f); };
		wetfluid::Env we = g_playerWaterEnv;
		we.skin[3] = 0.0f;   // (its skin's colour is not known here: the beads on it take a plain skin colour)
		we.enabled = g_waterOn.load() > 0.5f && !wetapi::Suspended(a_s.id);
		we.rain = a_e.sheltered ? 0.0f : a_e.rain;
		we.sweat = std::clamp((a_s.state.heat - 0.3f) * 2.2f, 0.0f, 1.0f);
		we.swimming = a_e.swimming;
		we.rainLimit = lim(rainDrv, g_waterLim[0], g_waterLim[1]);
		we.sweatLimit = lim(sweatDrv, g_waterLim[2], g_waterLim[3]);
		we.every = std::max(g_partnerWaterEvery.load(), g_waterEvery.load());
		we.zoneBase = static_cast<unsigned>((a_index + 1) * wet::ZoneCount);
		we.npcSlot = a_index;
		wetfluid::SetEnv(we, a_s.who);
	}

	// ---- (12-19, the user: "このmodの機能を別のmodからトリガーできる口を作って") what other mods asked for (wetapi::Command)
	struct ApiClimax
	{
		int        squirts = 0;          // her squirts asked for (the player)
		float      squirtArousal = 0.8f;
		struct Cum { int where = 0; float ml = 0.0f; RE::FormID from = 0; };
		std::vector<Cum> cum;            // (the player receives)
		// (12-20) .. and for her female partners (with "partnerClimax"): whose, and what
		std::vector<std::pair<RE::FormID, float>> npcSquirt;
		std::vector<std::pair<RE::FormID, Cum>>   npcCum;
	};
	ApiClimax g_apiClimax;   // (main thread)

	// at this actor's step: the water, the sweat, the heat and the slick other mods asked for
	void ApplyApi(RE::FormID a_id, wet::State& a_st, bool a_player)
	{
		for (const auto& c : wetapi::Take(a_id)) {
			const float a = c.amount;
			auto        each = [&](auto&& a_fn) {
				for (int z = 0; z < wet::ZoneCount; ++z) {
					if (c.zones == 0 || (c.zones & (1u << z))) {
						a_fn(z, a_st.z[z]);
					}
				}
			};
			switch (c.type) {
			case wetapi::Cmd::Soak:
				if (a > 0.0f) {
					const float k = std::min(a, 1.0f);
					if (c.zones == 0 && c.where == 0) {
						wet::AddWater(a_st, k, true);
					} else {
						each([&](int z, wet::ZoneState& zs) {
							const float cov = std::clamp(zs.covered, 0.0f, 1.0f);
							if (c.where == 1) {
								zs.skin = std::min(1.0f, zs.skin + k);
							} else if (c.where == 2) {
								zs.cloth = std::min(1.0f, zs.cloth + k * cov);
								zs.outer = std::min(zs.cloth, zs.outer + k * cov);
							} else {
								wet::AddWaterZone(a_st, z, k);
							}
						});
					}
				}
				break;
			case wetapi::Cmd::Dry:
				if (a > 0.0f) {
					const float keep = 1.0f - std::min(a, 1.0f);
					if (c.zones == 0 && keep <= 0.0f) {
						wet::DryAll(a_st);
					} else {
						each([&](int, wet::ZoneState& zs) {
							zs.skin *= keep;
							zs.sweat *= keep;
							zs.cloth *= keep;
							zs.outer *= keep;
						});
						if (c.zones == 0) {
							a_st.soakAmount *= keep;
						}
					}
				}
				break;
			case wetapi::Cmd::SweatBurst:
				if (a > 0.0f) {
					wet::Burst(a_st, std::min(a, 1.0f));
				}
				break;
			case wetapi::Cmd::Heat:
				a_st.heat = std::clamp(a_st.heat + std::clamp(a, -1.0f, 1.0f), 0.0f, 1.0f);
				break;
			case wetapi::Cmd::Slick:
				if (a > 0.0f) {
					a_st.slickBurst = std::min(1.0f, a_st.slickBurst + std::min(a, 1.0f));
				}
				break;
			case wetapi::Cmd::Squirt:
				if (a_player) {
					++g_apiClimax.squirts;
					g_apiClimax.squirtArousal = std::clamp(a, 0.0f, 1.0f);
				} else {
					g_apiClimax.npcSquirt.emplace_back(a_id, std::clamp(a, 0.0f, 1.0f));
				}
				break;
			case wetapi::Cmd::Cum:
				if (a_player) {
					g_apiClimax.cum.push_back({ std::clamp(c.where, 0, 2), std::clamp(a, 0.0f, 60.0f), c.from });
				} else {
					g_apiClimax.npcCum.emplace_back(a_id, ApiClimax::Cum{ std::clamp(c.where, 0, 2), std::clamp(a, 0.0f, 60.0f), c.from });
				}
				break;
			default:
				break;
			}
			Log("another mod: {} for {:08X} ({:.2f}{}{})", wetapi::CommandName(c.type), a_id, a, c.zones ? std::format(", parts {:07X}", c.zones) : "",
				c.where ? std::format(", where {}", c.where) : "");
		}
	}

	// Suspend: this actor's look shows nothing for now (its state goes on underneath)
	template <class T>
	void HideForApi(T& a_o)
	{
		for (auto& z : a_o.zones) {
			z[0] = z[1] = z[2] = z[3] = 0.0f;
		}
		for (auto& v : a_o.slick) {
			v = 0.0f;
		}
		a_o.skinActive = a_o.clothActive = a_o.hairActive = a_o.sweatSee = false;
	}

	void StepNpcs(float a_dt, bool a_rainy, const Control& a_ctl)
	{
		Stage("main: the NPCs' state");
		int used = 0;
		Shared::Npc out[kMaxNpc]{};
		float       seeWet = 0.75f, seeSweat = 0.0f;   // (stage A2) as the player's see-through reads them
		{
			std::scoped_lock l(g_sharedLock);
			for (int i = 0; i < kLookCount; ++i) {
				const std::string_view n = kLookNames[i];
				if (n == "seeWet") seeWet = g_shared.look[i];
				else if (n == "seeSweat") seeSweat = g_shared.look[i];
			}
		}
		for (int i = 0; i < kMaxNpc; ++i) {
			NpcSlot& s = g_npc[i];
			if (s.id == 0 || s.blobs.empty()) {
				continue;
			}
			auto a = s.handle.get();
			if (!a || !a->Get3D(false)) {
				continue;
			}
			used = i + 1;
			wet::Env e;
			auto       cell = a->GetParentCell();
			const bool interior = cell && cell->IsInteriorCell();
			e.rain = (!interior && a_rainy) ? 0.8f : 0.0f;
			e.sheltered = interior;
			if (e.rain > 0.0f) {
				UpdateRainCover(s.rainCover, a.get(), interior, a_dt, 0.5f);
				ApplyRainCover(e, s.rainCover);
			}
			else {
				s.rainCover = RainCover();   // (no rain: start from open sky when it comes)
			}
			Surroundings(a.get(), interior, e);
			if (auto as = a->AsActorState()) {
				e.swimming = as->IsSwimming();
				e.exertion = as->IsSprinting() ? 1.0f : (as->IsRunning() ? 0.45f : (as->IsWalking() ? 0.15f : 0.0f));
			}
			e.waterDepth = a_ctl.water >= 0 ? 0.0f : WaterDepth(a.get(), e.swimming);   // (the test's water is the player's)
			if (a->IsInCombat()) {
				e.exertion = std::max(e.exertion, 0.7f);
			}
			if (a_ctl.rain >= 0) {  // (the test control file's rain reaches everyone)
				e.rain = a_ctl.rain;
				e.sheltered = false;
			}
			e.arousal = wetbreath::Arousal(a.get());
			e.exertion = std::max(e.exertion, wetscene::Effort(a.get()));  // OStim (the player's scene) and mod events
			e.exertion = std::max(e.exertion, wetapi::Effort(s.id));        // (12-19) another mod's sweat
			ApplyApi(s.id, s.state, false);
			s.acts = wetscene::Actions(a.get());
			s.holdPen = HoldAct(s.acts.penetration, s.holdPen, a_dt);
			s.holdOralIn = HoldAct(s.acts.oralReceive, s.holdOralIn, a_dt);
			FluidEnv(e, s.acts, s.geo);
			if (const float b = wetscene::TakeBurst(s.id); b > 0.0f) {
				wet::Burst(s.state, b);
			}
			if (const float w = wetscene::TakeWater(s.id); w > 0.0f) {
				wet::AddWater(s.state, w, true);
			}
			for (int z = 0; z < wet::ZoneCount; ++z) {
				s.state.z[z].covered = s.covered[z];
				s.state.z[z].height = s.zoneHeight[z];
			}
			wet::Step(s.state, e, g_params, a_dt);
			if (a_ctl.penisSlick >= 0 && s.geo.penA[3] > 0.0f) {   // (a test: every tracked penis, with streaks as from a quick scene)
				s.state.penis = std::min(a_ctl.penisSlick, 1.0f);
				s.state.streak = 0.7f;
			}
			std::array<wet::ZoneOut, wet::ZoneCount> zo;
			wet::Output(s.state, zo);
			if (s.who) {
				PartnerWaterEnv(s, e, i);
			}
			Shared::Npc& o = out[i];
			float        skinMax = 0, clothMax = 0, sweatMax = 0;
			for (int z = 0; z < wet::ZoneCount; ++z) {
				o.zones[z][0] = zo[z].skin;
				o.zones[z][1] = zo[z].sweat;
				o.zones[z][2] = zo[z].cloth;
				o.zones[z][3] = std::clamp(s.state.z[z].outer, 0.0f, 1.0f);
				skinMax = std::max({ skinMax, zo[z].skin, zo[z].sweat });
				sweatMax = std::max(sweatMax, zo[z].sweat);
				clothMax = std::max(clothMax, zo[z].cloth);
			}
			o.sweatSee = sweatMax > 0.004f && seeSweat > 0.001f;
			const float rainOn = e.sheltered ? 0.0f : e.rain;
			s.rainShown += (rainOn - s.rainShown) * std::min(1.0f, a_dt * (rainOn > s.rainShown ? 1.0f : 0.15f));
			if (s.rainShown < 0.005f && rainOn <= 0.0f) {
				s.rainShown = 0.0f;
			}
			o.heat = s.state.heat;
			o.rainShown = s.rainShown;
			o.soakZ = s.state.soakHeight;
			o.soakAmount = s.state.soakAmount;
			o.slick[0] = s.state.slick;
			o.slick[1] = s.state.saliva;
			o.slick[2] = s.state.penis;
			o.slick[3] = s.state.streak;
			const bool fluids = s.state.slick > 0.004f || s.state.saliva > 0.004f || s.state.penis > 0.004f;
			o.skinActive = skinMax > 0.004f || clothMax > 0.004f || s.state.heat * 0.6f > 0.02f || s.state.soakAmount > 0.004f || fluids;
			o.clothActive = clothMax > 0.004f || s.state.soakAmount > 0.004f || s.rainShown > 0.02f;
			o.hairActive = skinMax > 0.004f;
			o.who = s.who;
			std::memcpy(o.creamA, s.creamA, sizeof(o.creamA));
			std::memcpy(o.creamB, s.creamB, sizeof(o.creamB));
			o.creamOk = s.creamOk;
			o.skinActive = o.skinActive || s.who != 0;   // (his skin's water steps at his skin draws, and its drops stay for a while)
			o.seeBlock = wetapi::SeeBlocked(s.id);
			if (wetapi::Suspended(s.id)) {
				HideForApi(o);   // (12-19) another mod asked
			}
			if (g_netAcc >= 0.5f) {
				// (stage A2) her see-through, as the player's: the top (breasts, belly) and the bottom (hips, buttocks, crotch), from
				// the thinness of what covers each part; only while she has a body slot (the shader shows nothing without one)
				auto seeAt = [&](int z) {
					if (s.zoneThin[z] <= 0.0f) {
						return 0.0f;
					}
					const float wetT = std::max(zo[z].cloth * seeWet / 0.75f, std::clamp(zo[z].sweat * 2.0f, 0.0f, 1.0f) * std::clamp(seeSweat, 0.0f, 2.0f) * 0.5f);
					return std::clamp(s.zoneThin[z] * wetT, 0.0f, 1.0f);
				};
				float seeTop = 0, seeBottom = 0;
				if (s.see) {
					for (int z : { wet::ChestL, wet::ChestR, wet::UnderBreast, wet::Belly }) seeTop = std::max(seeTop, seeAt(z));
					for (int z : { wet::Hips, wet::Butt, wet::Crotch }) seeBottom = std::max(seeBottom, seeAt(z));
				}
				const float see = std::max(seeTop, seeBottom);
				const bool  seeThrough = see > 0.5f;
				bool        now[3];
				wetnet::SetText(s.id, BodyPhrase(zo, seeTop, seeBottom, now, nullptr));
				auto v = ApiValues(zo, s.state.heat);
				v.seeTop = seeTop;
				v.seeBottom = seeBottom;
				wetapi::Publish(s.id, v);
				if (seeThrough && !s.apiSeeOn) {
					s.apiSeeOn = true;
					wetapi::SeeThrough(a.get(), true, see);
				} else if (s.apiSeeOn && see < 0.35f) {
					s.apiSeeOn = false;
					wetapi::SeeThrough(a.get(), false, see);
				}
				NoticeChanges(a.get(), s.told, now, zo, e.rain > 0.0f && !e.sheltered, seeTop, seeBottom);
				s.seeTopNow = seeTop;
				s.seeBottomNow = seeBottom;
			}
		}
		{
			auto in = [](const wetscene::Acts& a) { return a.excitement > 0.0f || a.oralReceive > 0.0f || a.oralGive > 0.0f || a.penetration > 0.0f || a.touched > 0.0f; };
			float vulva = in(g_playerActs) ? g_state.slick : 0.0f, saliva = in(g_playerActs) ? g_state.saliva : 0.0f;
			for (int i = 0; i < used; ++i) {
				if (g_npc[i].id != 0 && in(g_npc[i].acts)) {
					vulva = std::max(vulva, g_npc[i].state.slick);
					saliva = std::max(saliva, g_npc[i].state.saliva);
				}
			}
			g_sceneVulva = vulva;
			g_sceneSaliva = saliva;
		}
		Stage("main: assigning partner water");
		AssignPartnerWater(a_dt);
		Stage("main: assigning see-through");
		AssignSee();
		Stage("main: StepState (after the NPCs)");
		for (int i = 0; i < kMaxNpc; ++i) {
			out[i].who = g_npc[i].who;
			out[i].see = g_npc[i].see;
			out[i].id = g_npc[i].id;
		}
		std::scoped_lock l(g_sharedLock);
		std::copy(out, out + kMaxNpc, g_shared.npc);
		g_shared.npcUsed = used;
		for (int i = 0; i < used; ++i) {
			g_shared.npc[i].hairActive = g_shared.npc[i].hairActive && g_shared.look[kLookHairWet] > 0.001f;
		}
	}

	void Rebuild()
	{
		itemthin::Drain();   // (12-20) the choices made on the page "See-through check"
		const bool view = itemview::Wanted();
		std::vector<itemview::Item> playerView;
		auto snap = std::make_shared<Snapshot>();
		auto player = RE::PlayerCharacter::GetSingleton();
		auto root = player ? player->Get3D(false) : nullptr;
		if (!root) {
			g_snapshot.store(std::move(snap), std::memory_order_release);
		SoakTex::Sync();
			return;
		}
		using F = RE::BSShaderMaterial::Feature;
		using S = RE::BGSBipedObjectForm::BipedObjectSlot;
		auto lightingOf = [](RE::BSGeometry* a_geo) -> RE::BSLightingShaderProperty* {
			auto prop = a_geo->GetGeometryRuntimeData().shaderProperty.get();
			auto lsp = prop ? netimmerse_cast<RE::BSLightingShaderProperty*>(prop) : nullptr;
			return lsp && lsp->material ? lsp : nullptr;
		};

		LoadWfr();
		std::fill(g_covered, g_covered + wet::ZoneCount, 0.0f);
		std::fill(g_zoneThin, g_zoneThin + wet::ZoneCount, -1.0f);
		std::vector<std::pair<kk::Held<RE::BSGeometry>, kk::Held<RE::NiSourceTexture>>> clothTextures;  // see-through cloth, for its average colour
		std::vector<kk::Held<RE::BSGeometry>> clothShapes;  // every piece of clothing that is drawn (the water: what covers the skin)
		std::string logLines;
		const auto& biped = player->GetBiped(false);
		const auto  sex = player->GetActorBase() ? player->GetActorBase()->GetSex() : RE::SEX::kFemale;
		if (biped) {
			for (std::uint32_t slot = 0; slot < RE::BIPED_OBJECTS::kEditorTotal; ++slot) {
				auto& obj = biped->objects[slot];
				auto  armo = obj.item ? obj.item->As<RE::TESObjectARMO>() : nullptr;
				if (!armo || !obj.partClone) {
					continue;
				}
				const auto slots = armo->GetSlotMask().get();
				const bool headGear = (static_cast<std::uint32_t>(slots) &
										  (static_cast<std::uint32_t>(S::kHead) | static_cast<std::uint32_t>(S::kHair) | static_cast<std::uint32_t>(S::kLongHair) |
											  static_cast<std::uint32_t>(S::kCirclet) | static_cast<std::uint32_t>(S::kEars))) != 0;
				wet::ArmorType type = wet::ArmorType::Clothing;
				switch (armo->GetArmorType()) {
				case RE::BGSBipedObjectForm::ArmorType::kLightArmor: type = wet::ArmorType::Light; break;
				case RE::BGSBipedObjectForm::ArmorType::kHeavyArmor: type = wet::ArmorType::Heavy; break;
				default: break;
				}
				const std::string model = obj.addon ? obj.addon->bipedModels[sex].GetModel() : "";
				const auto        ov = itemthin::Find(armo);  // (stage B: keywords, tables, SLA_ArmorTransparent)
				bool              anyCloth = false;
				float             itemThin = 0.0f;   // (its thinnest-looking shape)
				RE::BSVisit::TraverseScenegraphGeometries(obj.partClone.get(), [&](RE::BSGeometry* a_geo) {
					auto lsp = lightingOf(a_geo);
					if (!lsp || snap->map.contains(a_geo)) {
						return RE::BSVisit::BSVisitControl::kContinue;
					}
					switch (lsp->material->GetFeature()) {
					case F::kFaceGen:
					case F::kFaceGenRGBTint:
					case F::kHairTint:
					case F::kEye:
						return RE::BSVisit::BSVisitControl::kContinue;  // skin and hair: the pass below
					default:
						break;
					}
					std::vector<std::string> tex;
					auto                     mat = static_cast<RE::BSLightingShaderMaterialBase*>(lsp->material);
					if (mat->textureSet) {
						for (std::uint32_t t = 0; t < 8; ++t) {
							if (t == 4) {
								continue;  // the environment map: its name is about the reflection, not the cloth
							}
							const char* p = mat->textureSet->GetTexturePath(static_cast<RE::BSTextureSet::Texture>(t));
							if (p && *p) {
								tex.emplace_back(p);
							}
						}
					}
					const std::string name = a_geo->name.c_str() ? a_geo->name.c_str() : "";
					auto              g = wet::GuessThinShape(model, name, tex, type, false);
					MarkUnderwear(g, armo, static_cast<std::uint32_t>(slots));
					UserUnderwear(g, ov.underwear, type == wet::ArmorType::Heavy);
					DrawInfo          di;
					di.kind = kCloth;
					const char*       why = g.reason;
					const float       thin = itemthin::Apply(ov, g.thin, g.hard || g.wetGloss < 0.5f, why);
					di.thin = headGear ? 0.0f : thin * (g.underwear ? 0.25f : 1.0f);
					if (view) {
						auto& e = itemview::Entry(playerView, armo, static_cast<std::uint32_t>(slots), headGear, ov);
						e.parts.push_back({ name, di.thin, why ? why : "", g.underwear, g.hard || g.wetGloss < 0.5f });
						e.thin = std::max(e.thin, di.thin);
						e.underwear = e.underwear || g.underwear;
						if (why && std::string_view(why) == "SLA_ArmorTransparent") {
							e.source = "SLA_ArmorTransparent";
						}
					}
					di.gloss = g.wetGloss;
					di.hard = g.hard ? 1.0f : 0.0f;
					Stamp(di, a_geo);
					snap->map.emplace(a_geo, di);
					anyCloth = true;
					itemThin = std::max(itemThin, di.thin);
					if (!a_geo->GetAppCulled()) {
						clothShapes.emplace_back(a_geo);
					}
					if (di.thin > 0.001f && mat->diffuseTexture) {
						clothTextures.emplace_back(kk::Held<RE::BSGeometry>(a_geo), mat->diffuseTexture);
					}
					logLines += std::format("  slot {:2} {:08X} '{}' thin {:.2f} ({}) gloss {:.0f}{}{}\n", slot, armo->GetFormID(), name, di.thin, why, di.gloss,
						g.underwear ? " underwear" : "", headGear ? " head gear" : "");
					return RE::BSVisit::BSVisitControl::kContinue;
				});
				if (anyCloth) {
					AddCover(slots, g_covered);
					float c[wet::ZoneCount]{};
					AddCover(slots, c);
					for (int z = 0; z < wet::ZoneCount; ++z) {
						if (c[z] >= 1.0f) {
							g_zoneThin[z] = g_zoneThin[z] < 0.0f ? itemThin : std::min(g_zoneThin[z], itemThin);
						}
					}
				}
			}
		}
		{
			// (12-20) a choice on the page "See-through check" (or itemTable / slaSheer) changed: the player's items as judged now
			static int loggedGeneration = itemthin::Generation();
			if (loggedGeneration != itemthin::Generation()) {
				loggedGeneration = itemthin::Generation();
				Log("see-through check: the player's items judged again\n{}", logLines);
			}
		}
		if (view) {
			// (12-20) the page "See-through check": the player, then the women nearby this mod follows
			std::vector<itemview::Person> people;
			people.push_back({ player->GetFormID(), "", true, std::move(playerView) });
			for (const auto& s : g_npc) {
				if (s.id != 0 && s.female && !s.view.empty()) {
					people.push_back({ s.id, s.viewName, false, s.view });
				}
			}
			itemview::Publish(std::move(people));
		}
		// skin and hair anywhere on the actor; and the bones of every skinned shape
		std::unordered_map<std::string, RE::NiPoint3> bones;
		std::unordered_map<std::string, wetfluid::BoneRef> boneRefs;
		std::vector<std::pair<kk::Held<RE::BSGeometry>, int>> waterShapes;  // skin with a water atlas: 1 body and feet, 2 hands, 3 head
		std::vector<kk::Held<RE::BSGeometry>>                 hairShapes;   // what covers the head (no drops on the scalp)
		kk::Held<RE::NiSourceTexture>                         skinTexture;  // the body's diffuse texture (the skin colour)
		std::size_t                                   hash = 0;
		std::vector<RE::BSGeometry*>                  skinShapes;
		RE::BSVisit::TraverseScenegraphGeometries(root, [&](RE::BSGeometry* a_geo) {
			CollectBones(a_geo, bones, boneRefs);
			auto lsp = lightingOf(a_geo);
			if (lsp) {
				// (12-19 review) only lit shapes: a spell's hand effects, a torch's flame and other effect shapes changed the hash, and
				// each change asked for the body's water and volume again (a GPU read and a worker)
				hash = hash * 1099511628211ull ^ reinterpret_cast<std::size_t>(a_geo);
			}
			if (!lsp || snap->map.contains(a_geo)) {
				return RE::BSVisit::BSVisitControl::kContinue;
			}
			DrawInfo di;
			switch (lsp->material->GetFeature()) {
			case F::kFaceGen:
			case F::kFaceGenRGBTint:
				di.kind = kSkin;
				di.cream = Lower(a_geo->name.c_str() ? a_geo->name.c_str() : "").find("vagina") != std::string::npos;
				{
					// which WFR pattern fits this part: told by its diffuse texture (the patterns are made for the CBBE layout)
					auto              sm = static_cast<RE::BSLightingShaderMaterialBase*>(lsp->material);
					const char*       dp = sm->textureSet ? sm->textureSet->GetTexturePath(RE::BSTextureSet::Texture::kDiffuse) : nullptr;
					const std::string d = Lower(dp ? dp : "");
					di.wfr = d.find("femalehands") != std::string::npos ? 2 : (d.find("femalebody") != std::string::npos ? 1 : 0);
				}
				// Only skin that is drawn counts as the body under the cloth. Outfits carry hidden skin-shaded helpers (soft body
				// collision copies of the breasts and the butt, a ground plane): larger than the body, they would read as skin
				// right under every cloth.
				if (!a_geo->GetAppCulled() && !HelperShape(a_geo)) {
					skinShapes.push_back(a_geo);
					if (di.wfr == 1 && !skinTexture) {
						skinTexture.reset(static_cast<RE::BSLightingShaderMaterialBase*>(lsp->material)->diffuseTexture.get());
					}
					if (di.wfr != 0) {
						waterShapes.emplace_back(kk::Held<RE::BSGeometry>(a_geo), di.wfr);
					} else if (a_geo->AsDynamicTriShape()) {
						waterShapes.emplace_back(kk::Held<RE::BSGeometry>(a_geo), 3);  // the face (FaceGen heads are dynamic shapes)
					}
				}
				break;
			case F::kHairTint:
				di.kind = kHair;
				if (!a_geo->GetAppCulled()) {
					hairShapes.emplace_back(a_geo);
				}
				break;
			default:
				return RE::BSVisit::BSVisitControl::kContinue;
			}
			Stamp(di, a_geo);
			snap->map.emplace(a_geo, di);
			return RE::BSVisit::BSVisitControl::kContinue;
		});
		std::vector<wetfluid::BlobRig> blobRig;
		snap->blobs = MakeBlobs(bones, g_zoneHeight, boneRefs, blobRig);
		{
			const auto sex = player->GetActorBase() ? player->GetActorBase()->GetSex() : RE::SEX::kFemale;
			const bool first = g_playerGeo.vulva[3] == 0.0f && g_playerGeo.penA[3] == 0.0f;
			g_playerGeo = SlickGeoOf(bones, sex);
			snap->slickGeo[0] = g_playerGeo;
			if (g_playerGeo.vulvaFromBones) {
				snap->openA.reset(root->GetObjectByName("Clitoral1"));
				snap->openB.reset(root->GetObjectByName("VaginaB1"));
			}
			snap->mouthA.reset(root->GetObjectByName("MouthU"));
			snap->mouthB.reset(root->GetObjectByName("MouthD"));
			{
				// her vagina (3BA): the entrance's ring of bones (03) and the one deeper in (01), front / right / back / left
				const char* sides[4]{ "VaginaDF0", "VaginaDR0", "VaginaDB0", "VaginaDL0" };
				float       a[3]{}, b[3]{};
				int         found = 0;
				for (int s = 0; s < 4; ++s) {
					const std::string n3 = std::string(sides[s]) + "3", n1 = std::string(sides[s]) + "1";
					g_playerRing3[s].reset(root->GetObjectByName(n3));
					g_playerRing1[s].reset(root->GetObjectByName(n1));
					auto i3 = bones.find(n3), i1 = bones.find(n1);
					if (i3 != bones.end() && i1 != bones.end()) {
						a[0] += i3->second.x * 0.25f; a[1] += i3->second.y * 0.25f; a[2] += i3->second.z * 0.25f;
						b[0] += i1->second.x * 0.25f; b[1] += i1->second.y * 0.25f; b[2] += i1->second.z * 0.25f;
						++found;
					}
				}
				snap->creamOk = found == 4;
				std::memcpy(snap->creamA, a, sizeof(a));
				std::memcpy(snap->creamB, b, sizeof(b));
				// the bones that open it (after him): each ring's four, and the labia
				const float depthOut[4]{ 0.0f, 0.12f, 0.3f, 0.55f };
				const float share[4]{ 0.6f, 1.0f, 1.2f, 1.0f };
				int         k = 0;
				// (a bone that is still the same node keeps what we know of it: its base and what we wrote. Each rebuild forgetting it
				// took our own offset as the base, and the offset piled up: test 45, her vagina's mesh grew out into a sheet)
				auto keep = [](GapeBone& gb, RE::NiAVObject* a_node, int a_ring, int a_side, float a_amount) {
					if (gb.node.get() != a_node) {
						gb = {};
						gb.node.reset(a_node);
					}
					gb.ring = a_ring;
					gb.side = a_side;
					gb.amount = a_amount;
				};
				for (int ring = 1; ring <= 3; ++ring) {
					for (int s = 0; s < 4; ++s) {
						keep(g_gapeBones[k++], root->GetObjectByName(std::string(sides[s]) + std::to_string(ring)), ring, s, depthOut[ring] * share[s]);
					}
				}
				for (int s = 0; s < 2; ++s) {
					keep(g_gapeBones[k++], root->GetObjectByName(s == 0 ? "NPC L Pussy02" : "NPC R Pussy02"), 0, s, 0.22f);
				}
				const int opening = static_cast<int>(std::count_if(g_gapeBones.begin(), g_gapeBones.end(), [](const GapeBone& g) { return g.node != nullptr; }));
				static int lastFound = -1, lastOpening = -1;
				if (found != lastFound || opening != lastOpening) {
					lastFound = found;
					lastOpening = opening;
					Log("climax fluids: her vagina's bones {} of 4 (bind), the opening's bones {}", found, opening);
				}
			}
			if (g_playerGeo.penA[3] > 0.0f) {
				snap->gen01[0].reset(root->GetObjectByName("NPC Genitals01 [Gen01]"));
				snap->gen06[0].reset(root->GetObjectByName("NPC Genitals06 [Gen06]"));
			}
			g_playerGen01.reset(g_playerGeo.penA[3] > 0.0f ? root->GetObjectByName("NPC Genitals01 [Gen01]") : nullptr);
			g_playerGen06.reset(g_playerGeo.penA[3] > 0.0f ? root->GetObjectByName("NPC Genitals06 [Gen06]") : nullptr);
			g_playerDripBone = {};
			if (g_playerGeo.dripBone) {
				if (auto it = boneRefs.find(g_playerGeo.dripBone); it != boneRefs.end()) {
					g_playerDripBone = it->second;
				}
			}
			if (first) {
				const auto& g = g_playerGeo;
				Log("fluids: vulva {} ({:.1f} {:.1f} {:.1f} r {:.1f}), runs ({:.2f} {:.2f} {:.2f}), strands from {}{}; mouth ({:.1f} {:.1f} {:.1f}); penis {}",
					g.vulva[3] > 0 ? (g.vulvaFromBones ? "from Clitoral1 and VaginaB1" : "from the pelvis") : "none", g.vulva[0], g.vulva[1], g.vulva[2], g.vulva[3],
					g.vulvaDown[0], g.vulvaDown[1], g.vulvaDown[2], g.dripBone ? g.dripBone : "-", g_playerDripBone.node ? "" : " (not found)", g.mouth[0], g.mouth[1], g.mouth[2],
					g.penA[3] > 0 ? "yes" : "none");
			}
		}
		bool seeWanted;
		{
			std::scoped_lock l(g_sharedLock);
			seeWanted = g_shared.tune[11] > 0.5f;
		}
		if (seeWanted != g_seeWanted || (seeWanted && hash != g_lastShapeHash)) {
			auto req = std::make_shared<BodyRequest>();
			req->id = ++g_bodyAskId;
			if (seeWanted) {
				for (auto g : skinShapes) {
					req->shapes.emplace_back(g);
				}
				req->cloth = clothTextures;
				req->skin = skinTexture;
			}
			g_body[0].request.store(std::move(req), std::memory_order_release);
		}
		g_seeWanted = seeWanted;
		g_playerMaxThin = 0.0f;
		for (const auto& [geo, di] : snap->map) {
			if (di.actor == 0 && di.kind == kCloth) {
				g_playerMaxThin = std::max(g_playerMaxThin, di.thin);
			}
		}
		if (hash != g_lastShapeHash) {
			auto water = std::make_shared<wetfluid::Request>();
			water->id = ++g_waterAskId;
			water->skin = std::move(waterShapes);
			water->cloth = std::move(clothShapes);
			water->hair = std::move(hairShapes);
			water->blobs = std::move(blobRig);
			water->root.reset(root);
			wetfluid::Ask(std::move(water));
			g_lastShapeHash = hash;
			++g_blobVersion;
			std::string cov;
			for (int z = 0; z < wet::ZoneCount; ++z) {
				if (g_covered[z] > 0) {
					cov += std::format("{} {:.1f}  ", wet::Def(z).id, g_covered[z]);
				}
			}
			Log("shapes changed: {} tracked, {} bones, {} blobs\n{}  covered: {}", snap->map.size(), bones.size(), snap->blobs.size(), logLines, cov);
		}
		if (++g_npcSlowTick % 3 == 0 || (g_npcOn.load() == false && g_npcRound != 0)) {
			SelectNpcs();
		}
		AddNpcs(*snap);
		if (g_npcChanged) {
			g_npcChanged = false;
			++g_blobVersion;
		}
		snap->blobVersion = g_blobVersion;
		g_snapshot.store(std::move(snap), std::memory_order_release);
		SoakTex::Sync();
	}

	void ReadControl()
	{
		Shared s;
		std::memcpy(s.look, kLookDefault, sizeof(s.look));
		Control       c;
		float         waterOn = 1.0f, waterBump = 2.0f, waterDrops = 1.0f, waterFilmNormal = 0.5f, waterInertia = 1.0f, waterDropNormal = 0.3f, waterLens = 1.0f;
		int           waterSize = 1024, waterEvery = 1;
		bool          waterFalls = true;
		bool          waterHead = true;
		bool          waterBeads = true;
		float         waterBeadMin = 0.2f, waterBeadHeight = 0.6f, waterRefract = 1.0f, waterDarken = 0.0f, waterShine = 2.0f;
		float         waterRim = 0.0f, waterSmallLens = 0.0f, waterShineMirror = 0.0f, waterDropRough = 0.0f, waterDropView = 0.0f, seeBlush = 2.0f, waterBeadMirror = 1.0f, waterDropVol = 1.0f, waterSizeSpread = 1.0f, waterShape = 1.0f, waterSmallStay = 0.5f, waterRealLight = 2.0f, waterGlintSoft = 1.0f, waterGlintArea = 0.0f, waterGlintVary = 1.0f;
		bool          partnerWater = true;
		int           partnerWaterMax = wetfluid::kWho - 1, partnerWaterSize = 512, partnerWaterEvery = 2;
		bool          npcSee = true;
		int           npcSeeMax = kBodySlots - 1;
		float         npcSeeRange = 15.0f;
		bool          steamOn = true, steamColdBreath = false, hazeOn = true;
		bool          xrayOn = true, xrayKeep = true, xrayAnim = true;   // (placed after the animation update, every frame: test 54)
		int           xrayStage = 0;
		float         hazeStrength = 1.0f;
		float         steamDensity = 2.0f, steamSize = 1.0f, steamTest = 0.0f, steamDebug = 0.0f, steamMat = 0.0f, steamMode = 1.0f, steamSoft = 6.0f, steamAmb = 1.0f, steamSun = -1.0f, steamShadowMap = 1.0f;
		bool          npcOn = true;
		int           npcMax = kMaxNpc;
		float         npcRange = 40.0f;
		float         fallGlint = 1.0f, fallSize = 1.0f;
		float         fallTune[8]{};
		int           fallReload = 0;
		wetbreath::Config breath;
		wetscene::Config  scene;
		bool              netDecorator = true, netEvents = true;
		float             netSeconds = 300.0f;
		bool          drySkip = true;
		bool          itemTable = true;   // (stage B) keywords and tables say how thin an item is
		float         slaSheer = 0.6f;    // SLA_ArmorTransparent: at least this thin (0 off)
		bool          fluidsOn = true;
		float         slickStrength = 1.0f, strandRate = 1.0f, strandCreep = 1.0f, strandBig = 1.0f;
		float         squirt = 1.0f;   // (stage D) the squirt's amount (0 none)
		bool          partnerClimax = true;   // (12-20)
		float         strandFwd = 1.0f, fallDepth = 1.0f, strandDepth = 1.0f;   // test switches (FluidGame.h SetTestSwitches)
		float         fallFwd = 1.0f;   // (after test 86) the falling drops over the lit scene (FluidGame.h SetFallFwd)
		float         fluidStats = 0.0f;  // (12-10 review) the drop counts in the log; tests set 1
		float         lookTrial[4]{ 0.0f, 1.0f, 0.0f, 1.0f };   // (test 105: + fluidCoatFix, 1 by default (user 12-12))
		float         waterAccFix = 0.0f, waterSlipSoft = 1.0f, waterWander = 1.0f, waterBeadLerp = 1.0f, waterFilmSplit = 0.0f, waterFlowView = 0.0f, waterBigFlow = 1.0f, waterTrail = 1.0f, waterTrailSec = 6.0f, waterTrailHeight = 0.22f, waterSpawnFix = 3.0f;   // (test 105; fluidSlipSoft + fluidBeadLerp 1 by default (user 12-13))
		// (12-10 review) lookTrial: fluidLobeFix, fluidSkyVis (user 12-10: 1 by default), clothWetPhys
		float         fluidDiag = 0.0f;   // (after test 86) the water's values gone bad in the log (FluidGame.h SetFluidDiag)
		float         strandFwdDbg = 0.0f, strandRefract = 2.0f, strandShine = 2.0f;   // strength 2 by default (the user, 2026-12-01, after test 41)
		float         milkShade = 0.4f, milkContact = 1.0f;   // (test 73) the white liquid's shading on her skin: diffuse tilt, contact darkening
		std::ifstream f(g_dir / L"WetG1.txt");
		std::string   key;
		float         v;
		// (12-20, tests) the page "See-through check" without the mouse: "itemUserId <decimal FormID> itemUserThin <-1 auto, 0..1>
		// itemUserUnder <-1, 0, 1>" asks as the page does (once each time the three change)
		float itemUserId = 0.0f, itemUserThin = -1.0f, itemUserUnder = 0.0f;
		// the mod's settings first (file and menu), then the test control file, which may override them and has more keys
		auto pairs = wetset::Pairs();
		while (f.is_open() && (f >> key >> v)) {
			pairs.emplace_back(key, v);
		}
		for (const auto& [pairKey, pairValue] : pairs) {
			key = pairKey;
			v = pairValue;
			// (a UTF-8 BOM before the first key: Windows PowerShell 5.1 writes one with -Encoding utf8, and the key then never
			// matched, so "on 0" on the first line was ignored in test 43)
			if (key.size() >= 3 && static_cast<unsigned char>(key[0]) == 0xEF && static_cast<unsigned char>(key[1]) == 0xBB && static_cast<unsigned char>(key[2]) == 0xBF) {
				key.erase(0, 3);
			}
			if (key == "itemUserId" || key == "itemUserThin" || key == "itemUserUnder") {
				(key == "itemUserId" ? itemUserId : (key == "itemUserThin" ? itemUserThin : itemUserUnder)) = v;
				continue;
			}
			// (2026-12-09, tuning the drops' look in the game) read here, apart: one more link in the chain below went past the
			// compiler's limit of nested blocks (C1061)
			{
				static const char* const kTune[]{ "fluidRim", "fluidSmallLens", "fluidShineMirror", "fluidDropRough", "fluidDropView", "fluidBeadMirror", "fluidDropVol", "fallTuneA", "fallTuneB",
					"fallTuneC", "fallTuneD", "fallTuneE", "fallTuneF", "fallTuneG", "fallTuneH", "fluidSizeSpread", "fluidShape", "fluidSmallStay", "fluidRealLight", "fluidGlintSoft", "fluidGlintArea", "fluidGlintVary",
					"fluidBigFlow", "fluidTrail", "fluidTrailSec", "fluidTrailHeight", "fluidSpawnFix", "seeBlush" };   // (12-18; fluidSpawnFix, seeBlush 12-19)
				float* const where[]{ &waterRim, &waterSmallLens, &waterShineMirror, &waterDropRough, &waterDropView, &waterBeadMirror, &waterDropVol, &fallTune[0], &fallTune[1], &fallTune[2], &fallTune[3],
					&fallTune[4], &fallTune[5], &fallTune[6], &fallTune[7], &waterSizeSpread, &waterShape, &waterSmallStay, &waterRealLight, &waterGlintSoft, &waterGlintArea, &waterGlintVary,
					&waterBigFlow, &waterTrail, &waterTrailSec, &waterTrailHeight, &waterSpawnFix, &seeBlush };
				bool done = false;
				for (std::size_t k = 0; k < std::size(where); ++k) {
					if (key == kTune[k]) {
						*where[k] = v;
						done = true;
					}
				}
				if (key == "fallReload") {
					fallReload = static_cast<int>(v);
					done = true;
				}
				if (done) {
					continue;
				}
			}
			if (key == "on") s.on = v > 0.5f;
			else if (key == "debug") s.look[14] = v;
			else if (key == "rain") c.rain = v;
			else if (key == "slick") c.slick = v;
			else if (key == "saliva") c.saliva = v;
			else if (key == "penisSlick") c.penisSlick = v;
			else if (key == "actOralReceive") c.actOralReceive = v;
			else if (key == "actOralGive") c.actOralGive = v;
			else if (key == "actPenetration") c.actPenetration = v;
			else if (key == "climaxOut") c.climaxOut = static_cast<int>(v);
			else if (key == "climaxIn") c.climaxIn = static_cast<int>(v);
			else if (key == "climaxPlug") c.climaxPlug = static_cast<int>(v);
			else if (key == "xrayScene") c.xrayScene = static_cast<int>(v);
			else if (key == "wombPoke") c.wombPoke = v;
			else if (key == "climaxMouth") c.climaxMouth = static_cast<int>(v);
			else if (key == "climaxSquirt") c.climaxSquirt = static_cast<int>(v);
			else if (key == "xray") xrayOn = v > 0.5f;
			else if (key == "xrayKeep") xrayKeep = v > 0.5f;
			else if (key == "xrayLen") wetinside::SetLength(v);
			else if (key == "xrayProbe") wetinside::SetProbe(static_cast<int>(v));
			else if (key == "poolLook") wetinside::SetPoolLook(static_cast<int>(v));
			else if (key == "wombTilt") wetinside::SetWombTilt(v);
			else if (key == "wombSink") wetinside::SetWombSink(v);
			else if (key == "xrayStage") xrayStage = static_cast<int>(v);
			else if (key == "xrayAnim") xrayAnim = v > 0.5f;
			else if (key == "climaxMl") c.climaxMl = v;
			else if (key == "climaxArousal") c.climaxArousal = v;
			else if (key == "climaxDebug") wetfluid::ClimaxDebug(static_cast<int>(v));
			else if (key == "fluids") fluidsOn = v > 0.5f;
			else if (key == "slickStrength") slickStrength = v;
			else if (key == "squirt" || key == "partnerClimax") {   // (one link: this chain is at the compiler's limit of nested blocks)
				if (key == "squirt") squirt = v;
				else partnerClimax = v > 0.5f;
			}
			else if (key == "strandRate") strandRate = v;
			else if (key == "strandCreep") strandCreep = v;
			else if (key == "strandBig") strandBig = v;
			else if (key == "strandFwd") strandFwd = v;
			else if (key == "fallDepth") fallDepth = v;
			else if (key == "fallFwd") fallFwd = v;
			else if (key == "fluidDiag") fluidDiag = v;
			else if (key == "fluidStats") fluidStats = v;
			else if (key == "fluidLobeFix") lookTrial[0] = v;
			else if (key == "fluidSkyVis") lookTrial[1] = v;
			else if (key == "clothWetPhys") lookTrial[2] = v;
			else if (key == "fluidCoatFix") lookTrial[3] = v;
			else if (key == "fluidAccFix") waterAccFix = v;
			else if (key == "fluidSlipSoft") waterSlipSoft = v;
			else if (key == "fluidWander") waterWander = v;
			// (test 105) fluidFilmSplit: the film runs the exact way down, split between two neighbours; fluidFlowView: check view in
			// debugView 12 (1 sideways share of the way down, 2 the film's error). One branch: the chain is at the compiler's nesting limit
			else if (key == "fluidBeadLerp" || key == "fluidFilmSplit" || key == "fluidFlowView") (key == "fluidBeadLerp" ? waterBeadLerp : (key == "fluidFilmSplit" ? waterFilmSplit : waterFlowView)) = v;
			else if (key == "strandDepth") strandDepth = v;
			else if (key == "strandFwdDbg") strandFwdDbg = v;
			else if (key == "strandRefract") strandRefract = v;
			else if (key == "strandShine") strandShine = v;
			else if (key == "milkShade") milkShade = v;
			else if (key == "milkContact") milkContact = v;
			else if (key == "exertion") c.exertion = v;
			else if (key == "arousal") c.arousal = v;
			else if (key == "water") c.water = v;
			else if (key == "timescale") c.timeScale = v;
			else if (key == "dry") c.dry = static_cast<int>(v);
			else if (key == "splash") c.splash = static_cast<int>(v);
			else if (key == "fluid") waterOn = v;
			else if (key == "fluidBump") waterBump = v;
			else if (key == "breath") breath.on = v > 0.5f;
			else if (key == "breathBase") breath.base = v > 0.5f;
			else if (key == "breathMouth") breath.mouth = v > 0.5f;
			else if (key == "breathDepth") breath.depth = v;
			else if (key == "ostim") scene.ostim = v > 0.5f;
			else if (key == "ostimBase") scene.base = v;
			else if (key == "ostimExcitement") scene.excitement = v;
			else if (key == "orgasmBurst") scene.burst = v;
			else if (key == "skyrimNet") netDecorator = v > 0.5f;
			else if (key == "skyrimNetEvents") netEvents = v > 0.5f;
			else if (key == "skyrimNetEventSeconds") netSeconds = v;
			else if (key == "fluidFilmNormal") waterFilmNormal = v;
			else if (key == "fluidInertia") waterInertia = v;
			else if (key == "fluidDropNormal") waterDropNormal = v;
			else if (key == "fluidLens") waterLens = v;
			else if (key == "fluidSize") waterSize = static_cast<int>(v);
			else if (key == "fluidEvery") waterEvery = std::max(1, static_cast<int>(v));
			else if (key == "fluidDrops") waterDrops = v;
			else if (key == "fluidFalls") waterFalls = v > 0.5f;
			else if (key == "fluidHead") waterHead = v > 0.5f;
			else if (key == "fluidBeads") waterBeads = v > 0.5f;
			else if (key == "fluidBeadMin") waterBeadMin = v;
			else if (key == "fluidBeadHeight") waterBeadHeight = v;
			else if (key == "fluidRefract") waterRefract = v;
			else if (key == "fluidDarken") waterDarken = v;
			else if (key == "fluidShine") waterShine = v;
			else if (key == "partnerFluid") partnerWater = v > 0.5f;
			else if (key == "partnerFluidMax") partnerWaterMax = static_cast<int>(v);
			else if (key == "partnerFluidSize") partnerWaterSize = static_cast<int>(v);
			else if (key == "partnerFluidEvery") partnerWaterEvery = std::max(1, static_cast<int>(v));
			else if (key == "npcSee") npcSee = v > 0.5f;
			else if (key == "npcSeeMax") npcSeeMax = static_cast<int>(v);
			else if (key == "npcSeeRange") npcSeeRange = v;
			else if (key == "steam") steamOn = v > 0.5f;
			else if (key == "steamColdBreath") steamColdBreath = v > 0.5f;
			else if (key == "steamDensity") steamDensity = v;
			else if (key == "steamSize") steamSize = v;
			else if (key == "steamTest") steamTest = v;
			else if (key == "steamDebug") steamDebug = v;
			else if (key == "steamMat") steamMat = v;
			else if (key == "steamMode") steamMode = v;
			else if (key == "steamSoft") steamSoft = v;
			else if (key == "steamAmbient") steamAmb = v;
			else if (key == "steamSun") steamSun = v;
			else if (key == "steamShadowMap") steamShadowMap = v;
			else if (key == "haze") hazeOn = v > 0.5f;
			else if (key == "hazeStrength") hazeStrength = v;
			else if (key == "npc") npcOn = v > 0.5f;
			else if (key == "npcMax") npcMax = std::clamp(static_cast<int>(v), 0, kMaxNpc);
			else if (key == "npcRange") npcRange = v;
			else if (key == "fallGlint") fallGlint = v;
			else if (key == "fallSize") fallSize = v;
			else if (key == "drySkip") drySkip = v > 0.5f;
			else if (key == "itemTable") itemTable = v > 0.5f;
			else if (key == "slaSheer") slaSheer = v;
			else if (key == "quality") {
				const int q = static_cast<int>(v);
				waterOn = q >= 1 ? 1.0f : 0.0f;
				waterSize = q >= 3 ? 1024 : (q == 2 ? 512 : 256);
				waterEvery = q >= 3 ? 1 : 2;
				waterDrops = q >= 3 ? 1.0f : (q == 2 ? 0.6f : 0.35f);
				s.tune[11] = q >= 1 ? 1.0f : 0.0f;  // see-through of thin wet cloth
			}
			else if (key.size() >= 5 && key.size() <= 6 && key.rfind("tune", 0) == 0 && std::isdigit(static_cast<unsigned char>(key[4]))) {
				const int i = std::atoi(key.c_str() + 4);
				if (i >= 0 && i < 12) {
					s.tune[i] = v;
				}
			}
			else {
				for (int i = 0; i < kLookCount; ++i) {
					if (key == kLookNames[i]) {
						s.look[i] = v;
					}
				}
			}
		}
		if (!s.on) {
			// the whole mod off (the menu's "Enabled"): not only the look on skin, cloth and hair (the draw hook), but the water
			// on the skin, the falling drops, the strands, the steam and haze, the breathing and the SkyrimNet text too
			waterOn = 0.0f;
			waterFalls = false;
			fluidsOn = false;
			steamOn = false;
			hazeOn = false;
			breath.on = false;
			netDecorator = false;
			netEvents = false;
		}
		if (!wetset::ExplicitInstalled()) {
			// (public build) the explicit parts belong to the optional file
			fluidsOn = false;
			squirt = 0.0f;
			strandRate = 0.0f;
			xrayOn = false;
			xrayKeep = false;
		}
		wetbreath::Configure(breath);
		wetscene::Configure(scene);
		wetnet::Configure(netDecorator, netEvents, netSeconds);
		g_waterOn.store(waterOn);
		g_waterBump.store(waterBump);
		g_waterFilmNormal.store(waterFilmNormal);
		g_waterInertia.store(waterInertia);
		g_waterDropNormal.store(waterDropNormal);
		g_waterLens.store(waterLens);
		g_waterSize.store(waterSize);
		wetfluid::SetSize(waterSize);
		g_waterEvery.store(waterEvery);
		g_waterDrops.store(waterDrops);
		g_waterFalls.store(waterFalls);
		g_waterHead.store(waterHead);
		g_waterBeads.store(waterBeads);
		g_waterBeadMin.store(std::clamp(waterBeadMin, 0.0f, 5.0f));
		g_waterBeadHeight.store(std::clamp(waterBeadHeight, 0.15f, 1.0f));
		g_waterRefract.store(std::clamp(waterRefract, 0.0f, 4.0f));
		g_waterDarken.store(std::clamp(waterDarken, 0.0f, 1.0f));
		g_waterShine.store(std::clamp(waterShine, 0.0f, 4.0f));
		g_waterRim.store(std::clamp(waterRim, 0.0f, 4.0f));
		g_waterSmallLens.store(std::clamp(waterSmallLens, 0.0f, 1.0f));
		g_waterShineMirror.store(std::clamp(waterShineMirror, 0.0f, 1.0f));
		g_waterDropRough.store(std::clamp(waterDropRough, 0.0f, 0.5f));
		g_waterDropView.store(std::clamp(waterDropView, 0.0f, 3.0f));
		g_seeBlush.store(std::clamp(seeBlush, 0.0f, 3.0f));
		g_partnerWaterOn.store(partnerWater);
		g_partnerWaterMax.store(std::clamp(partnerWaterMax, 0, wetfluid::kWho - 1));
		g_partnerWaterSize.store(partnerWaterSize >= 1024 ? 1024 : (partnerWaterSize >= 512 ? 512 : 256));
		g_partnerWaterEvery.store(partnerWaterEvery);
		g_npcSeeOn.store(npcSee);
		g_npcSeeMax.store(std::clamp(npcSeeMax, 0, kBodySlots - 1));
		g_npcSeeRange.store(std::clamp(npcSeeRange, 1.0f, 200.0f));
		g_steamOn.store(steamOn);
		g_steamColdBreath.store(steamColdBreath);
		g_steamDensity.store(steamDensity);
		g_steamSize.store(steamSize);
		g_steamTest.store(steamTest);
		g_steamDebug.store(steamDebug);
		g_steamMat.store(steamMat);
		g_steamMode.store(steamMode);
		g_steamSoft.store(steamSoft);
		g_steamAmb.store(steamAmb);
		g_steamSunForce.store(steamSun);
		g_steamShadowMap.store(steamShadowMap);
		g_hazeOn.store(hazeOn);
		g_hazeStrength.store(hazeStrength);
		g_xrayOn.store(xrayOn);
		g_xrayKeep.store(xrayKeep);
		wetinside::SetCheck(xrayStage, xrayAnim);
		g_npcOn.store(npcOn);
		g_npcMax.store(npcMax);
		g_npcRange.store(npcRange);
		itemthin::SetOptions(itemTable, slaSheer);
		{
			static float lastId = 0.0f, lastThin = -1.0f, lastUnder = 0.0f;
			if (itemUserId > 0.0f && (itemUserId != lastId || itemUserThin != lastThin || itemUserUnder != lastUnder)) {
				lastId = itemUserId, lastThin = itemUserThin, lastUnder = itemUserUnder;
				itemthin::AskUser(static_cast<RE::FormID>(itemUserId), { itemUserThin < 0.0f ? -1.0f : itemUserThin, static_cast<int>(std::round(itemUserUnder)) });
				Log("see-through check: asked {:08X} see-through {:.2f} underwear {} (control file)", static_cast<RE::FormID>(itemUserId), itemUserThin,
					static_cast<int>(std::round(itemUserUnder)));
			}
		}
		g_fallGlint.store(fallGlint);
		g_fallSize.store(fallSize);
		for (int k = 0; k < 8; ++k) g_fallTune[k].store(fallTune[k]);
		g_waterBeadMirror.store(std::clamp(waterBeadMirror, 0.0f, 1.0f));
		g_waterDropVol.store(std::clamp(waterDropVol, 0.25f, 4.0f));
		g_waterSizeSpread.store(std::clamp(waterSizeSpread, 0.0f, 1.0f));
		g_waterSmallStay.store(std::clamp(waterSmallStay, 0.0f, 1.0f));
		g_waterRealLight.store(std::clamp(waterRealLight, 0.0f, 2.0f));
		g_waterGlintSoft.store(std::clamp(waterGlintSoft, 0.0f, 1.0f));
		g_waterGlintArea.store(std::clamp(waterGlintArea, 0.0f, 1.0f));
		g_waterGlintVary.store(std::clamp(waterGlintVary, 0.0f, 2.0f));
		g_waterShape.store(std::clamp(waterShape, 0.0f, 2.0f));
		g_fallReload.store(fallReload);
		g_fluidsOn.store(fluidsOn);
		g_squirtAmount.store(std::clamp(squirt, 0.0f, 2.0f));
		g_partnerClimax.store(partnerClimax);
		g_strandRate.store(std::clamp(strandRate, 0.0f, 10.0f));  // (the menu goes to 3; more is for tests)
		g_strandCreep.store(std::clamp(strandCreep, 0.05f, 2.0f));
		g_strandBig.store(std::clamp(strandBig, 1.0f, 20.0f));
		wetfluid::SetTestSwitches(strandFwd > 0.5f ? 1 : 0, fallDepth > 0.5f ? 1 : 0, strandDepth > 0.5f ? 1 : 0, strandFwdDbg > 0.5f ? 1 : 0, std::clamp(strandRefract, 0.0f, 4.0f),
			std::clamp(strandShine, 0.0f, 4.0f));
		wetfluid::SetFallFwd(fallFwd > 0.5f ? 1 : 0);
		wetfluid::SetFluidDiag(fluidDiag > 0.5f ? 1 : 0);
		wetfluid::SetFluidStats(fluidStats > 0.5f ? 1 : 0);
		g_lookTrial[0].store(std::clamp(lookTrial[0], 0.0f, 100000.0f));
		g_lookTrial[1].store(std::clamp(lookTrial[1], 0.0f, 1.0f));
		g_lookTrial[2].store(std::clamp(lookTrial[2], 0.0f, 1.0f));
		g_lookTrial[3].store(std::clamp(lookTrial[3], 0.0f, 1.0f));
		g_waterAccFix.store(std::clamp(waterAccFix, 0.0f, 1.0f));
		g_waterSlipSoft.store(std::clamp(waterSlipSoft, 0.0f, 1.0f));
		g_waterBigFlow.store(std::clamp(waterBigFlow, 0.0f, 1.0f));
		g_waterTrail.store(std::clamp(waterTrail, 0.0f, 1.0f));
		g_waterTrailSec.store(std::clamp(waterTrailSec, 0.5f, 60.0f));
		g_waterTrailHeight.store(std::clamp(waterTrailHeight, 0.0f, 1.0f));
		g_waterSpawnFix.store(std::clamp(waterSpawnFix, 0.1f, 10.0f));
		g_waterWander.store(std::clamp(waterWander, 0.0f, 2.0f));
		g_waterBeadLerp.store(std::clamp(waterBeadLerp, 0.0f, 1.0f));
		g_waterFilmSplit.store(std::clamp(waterFilmSplit, 0.0f, 1.0f));
		g_waterFlowView.store(std::clamp(waterFlowView, 0.0f, 3.0f));
		wetfluid::SetMilkLook(milkShade, milkContact);
		std::scoped_lock l(g_sharedLock);
		g_ctl = c;
		if (std::clamp(slickStrength, 0.0f, 2.0f) != g_shared.slickStrength) {
			g_shared.slickStrength = std::clamp(slickStrength, 0.0f, 2.0f);
			++g_shared.version;
		}
		// the body heat (look[13]) is not a setting: the state step fills it in. Without this every read put it back to 0 for a
		// moment (every 0.3 s), and the heat flush blinked off until the next step.
		s.look[13] = g_shared.look[13];
		s.look[21] = g_shared.look[21];   // (the waterline too: filled in by the state step)
		s.look[22] = g_shared.look[22];
		if (drySkip != g_shared.drySkip) {
			g_shared.drySkip = drySkip;
			++g_shared.version;
		}
		if (s.on != g_shared.on || std::memcmp(s.look, g_shared.look, sizeof(s.look)) != 0 || std::memcmp(s.tune, g_shared.tune, sizeof(s.tune)) != 0) {
			g_shared.on = s.on;
			std::memcpy(g_shared.look, s.look, sizeof(s.look));
			std::memcpy(g_shared.tune, s.tune, sizeof(s.tune));
			++g_shared.version;
		}
	}

	std::chrono::steady_clock::time_point g_lastStep{};
	float                                 g_logTimer = 0.0f;

	// ------------------------------------------------------------------ main thread: steam and breath (where and when they come out)
	struct SteamHost
	{
		float lastPhase = 0.0f;
		float clumpWait = 0.5f;
		float strengthShown = 0.0f, skinShown = 0.0f;
		float sun = 1.0f, sunTarget = 1.0f, sunWait = 0.0f;   // how much of the sun reaches the steam (smoothed), what the last rays said
		float sunDir[3]{ 0, 0, 1 };                          // toward the sun (world), for the log
		int   sunRays = 0, sunClear = 0;
	} g_steamHost;

	float SteamSmooth(float e0, float e1, float x)
	{
		x = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
		return x * x * (3 - 2 * x);
	}

	// In the shade the steam should not shine as if the sun were on it (the user, after test 27: 「日陰では暗くする」). A few rays from
	// where the steam comes out (head, chest, hips) toward the sun: the share that reach open sky is how much of the sun lights it.
	// Trees, roofs, cliffs and buildings shade it; the body's own shadow is not counted (the rays start a little outside the body).
	// (The way a ray is cast is DripSim's sky check, core/World.cpp: kLOS, world scale, the world's read lock.)
	void SteamSunCheck(RE::Actor* a_player, RE::NiAVObject* a_root, bool a_interior, float a_dt)
	{
		auto& h = g_steamHost;
		h.sunWait -= a_dt;
		if (h.sunWait <= 0.0f) {
			h.sunWait = 0.2f;
			h.sunRays = h.sunClear = 0;
			auto* sky = RE::Sky::GetSingleton();
			auto* cell = a_player->GetParentCell();
			auto* physics = cell ? cell->GetbhkWorld() : nullptr;
			RE::NiPoint3 dir{ 0, 0, 0 };
			if (sky && sky->sun && sky->sun->sunBaseNode) {
				// the sun's disc sits on the sky around the camera: from the camera toward it is the way to the sun (test 28: from the
				// player it turned as she walked, as the sky is not far)
				auto* pc = RE::PlayerCamera::GetSingleton();
				const RE::NiPoint3 eye = pc && pc->cameraRoot ? pc->cameraRoot->world.translate : a_player->GetPosition();
				dir = sky->sun->sunBaseNode->world.translate - eye;
			}
			const float len = dir.Length();
			if (a_interior || !physics || len < 1.0f) {
				h.sunTarget = a_interior ? 0.0f : 1.0f;   // (indoors: no sun; no sky to read: as before)
			}
			else {
				dir /= len;
				h.sunDir[0] = dir.x; h.sunDir[1] = dir.y; h.sunDir[2] = dir.z;
				if (dir.z < 0.02f) {
					h.sunTarget = 1.0f;   // the sun is down: the light is the moon's or the sky's, leave it as it was
				}
				else {
					static const auto& names = *new std::array<RE::BSFixedString, 3>{ "NPC Head [Head]", "NPC Spine2 [Spn2]", "NPC Pelvis [Pelv]" };   // (left alive at exit)
					const float scale = RE::bhkWorld::GetWorldScale();
					RE::BSReadLockGuard lock(physics->worldLock);
					for (const auto& n : names) {
						auto node = a_root->GetObjectByName(n);
						if (!node) {
							continue;
						}
						const RE::NiPoint3 from = node->world.translate + dir * 35.0f;   // (out of the body's own collision)
						const RE::NiPoint3 to = node->world.translate + dir * 6000.0f;
						RE::bhkPickData pick;
						pick.rayInput.from = RE::hkVector4(from.x * scale, from.y * scale, from.z * scale, 0.0f);
						pick.rayInput.to = RE::hkVector4(to.x * scale, to.y * scale, to.z * scale, 0.0f);
						pick.rayInput.filterInfo.SetCollisionLayer(RE::COL_LAYER::kLOS);
						physics->PickObject(pick);
						++h.sunRays;
						if (!pick.rayOutput.HasHit()) {
							++h.sunClear;
						}
					}
					h.sunTarget = h.sunRays > 0 ? static_cast<float>(h.sunClear) / static_cast<float>(h.sunRays) : 1.0f;
				}
			}
		}
		// walking into a shadow dims it over about half a second (no flicker at a shadow's edge)
		h.sun += (h.sunTarget - h.sun) * (1.0f - std::exp(-a_dt / 0.4f));
	}

	void StepSteam(RE::Actor* a_player, float a_dt, const wet::Env& a_e, bool a_interior)
	{
		wetfluid::SteamEnv se;
		se.on = g_steamOn.load() && !wetbreath::Yielding();   // (Arousal Heat makes its own breath and steam)
		se.density = g_steamDensity.load();
		se.size = g_steamSize.load();
		se.debug = g_steamDebug.load();
		se.mat = g_steamMat.load();
		se.mode = g_steamMode.load();
		se.soft = g_steamSoft.load();
		se.ambient = g_steamAmb.load();
		auto root = a_player ? a_player->Get3D(false) : nullptr;
		if (se.on && root) {
			SteamSunCheck(a_player, root, a_interior, a_dt);
		}
		const float sunForce = g_steamSunForce.load();
		se.sun = sunForce >= 0.0f ? std::min(sunForce, 1.0f) : g_steamHost.sun;
		se.outdoors = a_interior ? 0.0f : 1.0f;
		se.shadowMap = sunForce >= 0.0f ? 0.0f : g_steamShadowMap.load();   // (a forced value is shown as it is)
		wetfluid::SteamSet(se);
		if (!se.on || !root) {
			return;
		}
		const float test = std::clamp(g_steamTest.load(), 0.0f, 1.0f);   // (the control file: steam at this strength whatever the body)
		// the breath: one puff each time an exhale starts. Strong breathing (arousal, heat, exertion: the breath's k), or the
		// cold (a setting: Cold Breath NG does the cold breath in the author's setup)
		const float ph = wetbreath::Phase(), ex = wetbreath::InhaleShare(), last = g_steamHost.lastPhase;
		const bool  exhale = (last < ex && ph >= ex) || (ph < last && ph >= ex);   // (the second: the phase wrapped and passed it)
		g_steamHost.lastPhase = ph;
		const float cold = a_interior ? 0.0f : SteamSmooth(6.0f, -6.0f, a_e.ambientC);
		const float k = wetbreath::Strength();
		float       breathS = std::max(SteamSmooth(0.3f, 0.95f, k), g_steamColdBreath.load() ? cold * 0.8f : 0.0f);
		breathS = std::max(breathS, test);
		static const RE::BSFixedString& headName = *new RE::BSFixedString("NPC Head [Head]");   // (left alive at exit)
		auto                           head = root->GetObjectByName(headName);
		if (exhale && breathS > 0.05f && head) {
			const auto  m = head->world;
			// (VR port) the player looks out of this head: the breath starts farther out and lower, not on the lenses
			const auto  mouth = m * (REL::Module::IsVR() ? RE::NiPoint3(0.0f, 18.0f, -7.0f) : RE::NiPoint3(0.0f, 9.4f, -0.9f));   // Arousal Heat's mouth (head bone space)
			auto        dir = m.rotate * RE::NiPoint3(0.0f, 1.0f, -0.35f);
			const float at[3]{ mouth.x, mouth.y, mouth.z }, d[3]{ dir.x, dir.y, dir.z };
			wetfluid::SteamPuff(at, d, breathS);
		}
		// steam off the skin: a hot body (the breath's k carries arousal, heat and exertion), or warm wet skin in the cold
		float wet = 0.0f;
		for (int z = 0; z < wet::ZoneCount; ++z) {
			wet = std::max(wet, std::min(1.0f, g_state.z[z].skin + g_state.z[z].sweat));
		}
		const float skinS = std::max({ SteamSmooth(0.45f, 1.0f, k) * 0.85f, wet * cold, test });
		g_steamHost.strengthShown = breathS;
		g_steamHost.skinShown = skinS;
		wethaze::Update(a_player, std::max(SteamSmooth(0.55f, 1.0f, k), test), g_hazeStrength.load(),
			g_hazeOn.load() && !REL::Module::IsVR());   // (VR port) the shimmering plate would hang in the player's own view
		if (skinS <= 0.05f) {
			g_steamHost.clumpWait = std::min(g_steamHost.clumpWait, 0.5f);
			return;
		}
		g_steamHost.clumpWait -= a_dt;
		if (g_steamHost.clumpWait > 0.0f) {
			return;
		}
		// the next lump after a random wait (exponential: no beat), shorter the stronger it is (Arousal Heat v7: 1.8 .. 0.7 s)
		static std::mt19937                   rng{ 1234567u };
		std::uniform_real_distribution<float> u(0.0f, 1.0f);
		const float                           mean = 1.7f + (0.6f - 1.7f) * skinS;   // (wisps; less often since test 19: the user wanted it more subtle, 2026-11-28)
		g_steamHost.clumpWait = std::clamp(-std::log(std::max(u(rng), 1e-4f)), 0.15f, 3.0f) * mean;
		// a place on the body (Arousal Heat v3: chest, belly, butt, collarbones, neck, arms, thighs, calves), pushed out from the
		// middle of the body (v5: 0.35 .. 1.5 x 6 units, some sideways and up and down)
		struct Spot
		{
			const char* name;
			float       weight;
		};
		static const Spot spots[] = { { "NPC Spine2 [Spn2]", 3.0f }, { "NPC Spine1 [Spn1]", 2.5f }, { "NPC L Breast", 1.5f }, { "NPC R Breast", 1.5f },
			{ "NPC L Butt", 0.6f }, { "NPC R Butt", 0.6f }, { "NPC Neck [Neck]", 1.0f }, { "NPC L Clavicle [LClv]", 0.8f }, { "NPC R Clavicle [RClv]", 0.8f },
			{ "NPC L UpperArm [LUar]", 0.8f }, { "NPC R UpperArm [RUar]", 0.8f }, { "NPC L Thigh [LThg]", 1.0f }, { "NPC R Thigh [RThg]", 1.0f } };   // (no calves since test 19: a tall wisp by the feet read as a white streak; less off the hips: white lumps there)
		float total = 0.0f;
		for (const auto& sp : spots) {
			total += sp.weight;
		}
		float       pick = u(rng) * total;
		const char* name = spots[0].name;
		for (const auto& sp : spots) {
			pick -= sp.weight;
			if (pick <= 0.0f) {
				name = sp.name;
				break;
			}
		}
		auto bone = root->GetObjectByName(RE::BSFixedString(name));
		static const RE::BSFixedString& midName = *new RE::BSFixedString("NPC Spine1 [Spn1]");   // (left alive at exit)
		auto                           mid = root->GetObjectByName(midName);
		if (!bone || !mid) {
			return;
		}
		const auto  bp = bone->world.translate, mp = mid->world.translate;
		RE::NiPoint3 out(bp.x - mp.x, bp.y - mp.y, 0.0f);
		float        len = std::sqrt(out.x * out.x + out.y * out.y);
		if (len < 2.0f) {
			// a bone on the body's middle line: out to the front or the back, by chance
			const auto fwd = root->world.rotate * RE::NiPoint3(0.0f, 1.0f, 0.0f);
			const float sgn = u(rng) < 0.6f ? 1.0f : -1.0f;
			out = RE::NiPoint3(fwd.x * sgn, fwd.y * sgn, 0.0f);
			len = std::sqrt(out.x * out.x + out.y * out.y);
		}
		if (len < 1e-3f) {
			return;
		}
		out.x /= len;
		out.y /= len;
		const float push = 6.0f * (0.35f + 1.15f * u(rng));
		const float side = (u(rng) - 0.5f) * 9.0f, up = (u(rng) - 0.5f) * 10.0f;
		const float at[3]{ bp.x + out.x * push - out.y * side, bp.y + out.y * push + out.x * side, bp.z + up };
		const float o[3]{ out.x, out.y, 0.0f };
		wetfluid::SteamClump(at, o, skinS);
	}

	// ------------------------------------------------------------------ climax fluids (SPEC_CLIMAX_FLUIDS.md C2 / C3): main thread
	// Her partner's climax (OStim's ostim_actor_orgasm): in her, she fills and it seeps out after him; outside her, it spurts from his
	// penis onto her. Her body for the white liquid to land on, run down and be shaded by: capsules from her bones.
	void StepClimax(RE::Actor* a_player, const Control& a_ctl)
	{
		static std::uint32_t                 spurtId = 0, seepId = 0, squirtId = 0;
		static float                         herPeak = -1.0f;   // her arousal lately (it drops at her climax: the squirt takes what it was)
		static kk::Held<RE::NiAVObject> penA, penB;
		static int                           outDone = -1, inDone = -1;
		static bool                          virt = false;
		static float                         virtTip[3]{}, virtDir[3]{};
		wetfluid::ClimaxEnv ce;
		ce.on = g_fluidsOn.load();
		ce.inserted = a_ctl.climaxPlug >= 0 ? a_ctl.climaxPlug > 0 : g_playerActs.penetration > 0.0f;
		ce.ring3 = g_playerRing3;
		ce.ring1 = g_playerRing1;
		ce.floorZ = a_player->GetPositionZ() - 2.0f;
		ce.sun = g_steamHost.sun;
		std::memcpy(ce.sunDir, g_steamHost.sunDir, sizeof(ce.sunDir));
		auto root = a_player->Get3D(false);
		auto cap = [&](const char* a_a, const char* a_b, float a_r, float a_extend, bool a_leg) {
			if (!root || ce.bodyCount >= static_cast<int>(ce.body.size())) {
				return;
			}
			auto na = root->GetObjectByName(a_a);
			auto nb = a_b ? root->GetObjectByName(a_b) : na;
			if (na && nb) {
				auto& c = ce.body[ce.bodyCount++];
				c.a.reset(na);
				c.b.reset(nb);
				c.r = a_r;
				c.extend = a_extend;
				c.leg = a_leg;
			}
		};
		cap("NPC Pelvis [Pelv]", "NPC Spine1 [Spn1]", 8.5f, 1.0f, false);
		cap("NPC Spine1 [Spn1]", "NPC Spine2 [Spn2]", 8.0f, 1.0f, false);
		cap("NPC Spine2 [Spn2]", "NPC Neck [Neck]", 7.5f, 1.0f, false);
		cap("NPC L Breast", "L Breast03", 4.5f, 1.0f, false);
		cap("NPC R Breast", "R Breast03", 4.5f, 1.0f, false);
		cap("NPC Head [Head]", nullptr, 7.5f, 1.0f, false);
		cap("NPC L UpperArm [LUar]", "NPC L Forearm [LLar]", 3.2f, 1.0f, false);
		cap("NPC R UpperArm [RUar]", "NPC R Forearm [RLar]", 3.2f, 1.0f, false);
		cap("NPC L Forearm [LLar]", "NPC L Hand [LHnd]", 2.6f, 1.0f, false);
		cap("NPC R Forearm [RLar]", "NPC R Hand [RHnd]", 2.6f, 1.0f, false);
		cap("NPC L Thigh [LThg]", "NPC L Calf [LClf]", 5.2f, 1.0f, true);
		cap("NPC R Thigh [RThg]", "NPC R Calf [RClf]", 5.2f, 1.0f, true);
		cap("NPC L Calf [LClf]", "NPC L Foot [Lft ]", 3.6f, 1.0f, true);
		cap("NPC R Calf [RClf]", "NPC R Foot [Rft ]", 3.6f, 1.0f, true);
		// the time step (the partners' arousal, her mouth)
		static auto last = std::chrono::steady_clock::now();
		const auto  now = std::chrono::steady_clock::now();
		const float dt = std::clamp(std::chrono::duration<float>(now - last).count(), 0.0f, 1.0f);
		last = now;
		const float baseMl = a_ctl.climaxMl > 0.0f ? a_ctl.climaxMl : ce.seepMl;
		// each partner's arousal lately: its peak, fading slowly (his arousal may drop the moment he comes - SLO and OStim lower it
		// at an orgasm - so the climax takes what it was just before)
		for (auto& s : g_npc) {
			auto a = s.id ? s.handle.get() : nullptr;
			if (!a || (!s.gen01 && !s.female) || !wetbreath::ArousalKnown()) {   // (12-20: a woman partner's too, for her squirt)
				s.arousalPeak = -1.0f;
				continue;
			}
			const float v = wetbreath::Arousal(a.get());
			s.arousalPeak = std::max(v, s.arousalPeak < 0.0f ? v : s.arousalPeak - 0.5f * dt);
		}
		// (12-18 the user: "the white liquid and the squirt were not seen in the game") each OStim orgasm event, and what would let
		// it through or stop it, goes to the log
		{
			static std::uint32_t seenEvents = 0;
			RE::FormID           who = 0;
			bool                 taken = false;
			const std::uint32_t  n = wetscene::OrgasmEvents(&who, &taken);
			if (n != seenEvents) {
				seenEvents = n;
				if (who == a_player->GetFormID()) {
					const auto base = a_player->GetActorBase();
					Log("climax fluids: OStim orgasm #{} from the player (taken {}; female {}, squirt amount {:.2f}, her vulva bones {}, fluids {})", n, taken,
						!base || base->GetSex() == RE::SEX::kFemale, g_squirtAmount.load(), g_playerGeo.vulva[3] > 0.0f, ce.on);
				}
				else {
					const NpcSlot* slot = nullptr;
					for (const auto& s : g_npc) {
						if (s.id != 0 && s.id == who) {
							slot = &s;
						}
					}
					if (!slot) {
						Log("climax fluids: OStim orgasm #{} from {:08X} (taken {}): not one of the NPCs followed (npc {}, range {:.0f} m, max {})", n, who, taken,
							g_npcOn.load(), g_npcRange.load(), g_npcMax.load());
					}
					else {
						auto        a = slot->handle.get();
						const float dist = a ? a->GetPosition().GetDistance(a_player->GetPosition()) : -1.0f;
						Log("climax fluids: OStim orgasm #{} from {:08X} (taken {}): penis {} (bones 01 {}, 06 {}), {:.0f} units from her (150 at most), acts: his pen {:.2f} oral in {:.2f} / hers pen {:.2f} oral out {:.2f} (held {:.1f}/{:.1f} s, hers {:.1f}/{:.1f} s), fluids {}",
							n, who, taken, slot->geo.penA[3] > 0.0f, static_cast<bool>(slot->gen01), static_cast<bool>(slot->gen06), dist,
							slot->acts.penetration, slot->acts.oralReceive, g_playerActs.penetration, g_playerActs.oralGive, slot->holdPen, slot->holdOralIn, g_holdPen, g_holdOralOut, ce.on);
					}
				}
			}
		}
		// (12-20, SPEC_PARTNER_CLIMAX.md) the women who take a man's climax: the player, and her female partners with water on their
		// skin (wetfluid's actors 1 ..: the white liquid is laid on that water). Each NPC woman's own ids and what is in her.
		struct NpcHer
		{
			RE::FormID               id = 0;
			std::uint32_t            spurtId = 0, seepId = 0, squirtId = 0;
			float                    seepTotal = 0.0f, mouthMl = 0.0f, squirtExcite = 0.7f;
			bool                     inserted = false;   // a man in her now (last step)
			kk::Held<RE::NiAVObject> inA, inB;           // .. his genital bones
			kk::Held<RE::NiAVObject> penA, penB;
		};
		static std::array<NpcHer, kMaxNpc> nher;
		for (int i = 0; i < kMaxNpc; ++i) {
			if (nher[i].id != g_npc[i].id) {
				nher[i] = {};
				nher[i].id = g_npc[i].id;
			}
		}
		const bool   partnersToo = g_partnerClimax.load();
		const auto   pbase = a_player->GetActorBase();
		const bool   playerFemale = !pbase || pbase->GetSex() == RE::SEX::kFemale;
		auto         ringMid = [](const std::array<kk::Held<RE::NiAVObject>, 4>& a_r, RE::NiPoint3& o_p) {
            if (!a_r[0] || !a_r[1] || !a_r[2] || !a_r[3]) {
                return false;
            }
            o_p = (a_r[0]->world.translate + a_r[1]->world.translate + a_r[2]->world.translate + a_r[3]->world.translate) * 0.25f;
            return true;
		};
		auto ringOf = [](RE::NiAVObject* a_root, std::array<kk::Held<RE::NiAVObject>, 4>& o_r3, std::array<kk::Held<RE::NiAVObject>, 4>* o_r1) {
			const char* sides[4]{ "VaginaDF0", "VaginaDR0", "VaginaDB0", "VaginaDL0" };
			for (int s = 0; s < 4; ++s) {
				o_r3[s].reset(a_root ? a_root->GetObjectByName(std::string(sides[s]) + "3") : nullptr);
				if (o_r1) {
					(*o_r1)[s].reset(a_root ? a_root->GetObjectByName(std::string(sides[s]) + "1") : nullptr);
				}
			}
		};
		struct Recv
		{
			int          slot = -1;   // -1 the player, else her NPC slot
			RE::NiPoint3 ring{}, mouth{}, body{};
			bool         haveRing = false, haveMouth = false;
			bool         pen = false, oral = false;   // what she does now (or did in the last 3 s)
		};
		std::vector<Recv> recv;
		auto              mouthAt = [](RE::NiAVObject* a_root, RE::NiPoint3& o_p) {
            auto u = a_root ? a_root->GetObjectByName("MouthU") : nullptr;
            auto d = a_root ? a_root->GetObjectByName("MouthD") : nullptr;
            if (u && d) {
                o_p = (u->world.translate + d->world.translate) * 0.5f;
                return true;
            }
            auto h = a_root ? a_root->GetObjectByName("NPC Head [Head]") : nullptr;
            if (h) {
                o_p = h->world.translate;
                return true;
            }
            return false;
		};
		if (playerFemale || !partnersToo) {   // (setting off: as before, the player takes it whatever she is)
			Recv r;
			r.haveRing = ringMid(g_playerRing3, r.ring);
			r.haveMouth = mouthAt(root, r.mouth);
			auto pel = root ? root->GetObjectByName("NPC Pelvis [Pelv]") : nullptr;
			r.body = pel ? pel->world.translate : a_player->GetPosition();
			r.pen = g_playerActs.penetration > 0.0f || g_holdPen > 0.0f;
			r.oral = g_playerActs.oralGive > 0.0f || g_holdOralOut > 0.0f;
			recv.push_back(r);
		}
		auto npcWoman = [&](const NpcSlot& s) {
			auto a = s.id ? s.handle.get() : nullptr;
			return partnersToo && a && s.female && s.who > 0 && !s.gen01 && (s.acts.inScene || s.partnerHold > 0.0f || wetfluid::ClimaxBusy(s.who));
		};
		std::array<std::array<kk::Held<RE::NiAVObject>, 4>, kMaxNpc> npcRing3{};
		for (int i = 0; i < kMaxNpc; ++i) {
			const auto& s = g_npc[i];
			if (!npcWoman(s)) {
				continue;
			}
			auto a = s.handle.get();
			auto r3 = a ? a->Get3D(false) : nullptr;
			if (!r3) {
				continue;
			}
			ringOf(r3, npcRing3[i], nullptr);
			Recv r;
			r.slot = i;
			r.haveRing = ringMid(npcRing3[i], r.ring);
			r.haveMouth = mouthAt(r3, r.mouth);
			auto pel = r3->GetObjectByName("NPC Pelvis [Pelv]");
			r.body = pel ? pel->world.translate : a->GetPosition();
			r.pen = s.acts.penetration > 0.0f || s.holdPen > 0.0f;
			r.oral = s.acts.oralGive > 0.0f;
			recv.push_back(r);
		}
		// (12-20, the user: one woman only) Pseudo X-Ray follows the woman with the most in her (canal and mouth; the followed one's
		// womb too). She keeps it unless another has clearly more (half again, and 1 ml); a new one starts empty (Reset).
		static int        xrayAt = -1;   // -1 the player, else her NPC slot
		static RE::FormID xrayId = 0;    // .. and who she is (her slot may go to another)
		{
			const bool playerCand = playerFemale || !partnersToo;
			auto       totOf = [&](int a_at) {
                if (a_at < 0) {
                    return wetfluid::ClimaxInside(0) + g_mouthMl + (xrayAt < 0 ? wetinside::WombMl() : 0.0f);
                }
                return wetfluid::ClimaxInside(g_npc[a_at].who) + nher[a_at].mouthMl + (xrayAt == a_at ? wetinside::WombMl() : 0.0f);
			};
			const bool curOk = xrayAt < 0 ? playerCand : (g_npc[xrayAt].id == xrayId && npcWoman(g_npc[xrayAt]));
			int        best = playerCand ? -1 : -2;
			float      bestTot = playerCand ? totOf(-1) : -1.0f;
			for (int i = 0; i < kMaxNpc; ++i) {
				if (i != xrayAt && npcWoman(g_npc[i])) {
					if (const float v = totOf(i); v > bestTot && v > 0.02f) {
						bestTot = v;
						best = i;
					}
				}
			}
			int next = xrayAt;
			if (!curOk) {
				next = best == -2 ? -1 : best;
			} else if (best != xrayAt && best != -2 && bestTot > totOf(xrayAt) * 1.5f + 1.0f) {
				next = best;
			}
			if (next != xrayAt) {
				Log("climax fluids: Pseudo X-Ray now follows {} ({:.1f} ml in her)", next < 0 ? std::string("the player") : std::format("{:08X}", g_npc[next].id),
					next < 0 ? totOf(-1) : bestTot);
				wetinside::Leave(xrayAt < 0 ? a_player->GetFormID() : xrayId);
				wetinside::Reset();
				xrayAt = next;
			}
			xrayId = xrayAt < 0 ? 0 : g_npc[xrayAt].id;
			wetinside::SetWho(xrayAt < 0 ? 0 : g_npc[xrayAt].who);
			g_xrayFollow.store(xrayAt < 0 ? a_player->GetFormID() : g_npc[xrayAt].id);
		}
		const bool xrayPlayer = xrayAt < 0;
		// a man's climax: in / in the mouth of the nearest woman to his tip doing that with him, else outside, at the woman nearest
		// his tip (what flies lands on whoever it meets)
		auto manClimax = [&](const char* a_name, RE::NiAVObject* a_g1, RE::NiAVObject* a_g6, float a_arousal, bool a_pen, bool a_oral) {
			const RE::NiPoint3 p1 = a_g1->world.translate, p6 = a_g6->world.translate;
			const RE::NiPoint3 tip = p1 + (p6 - p1) * 1.8f;
			const Recv*        best = nullptr;
			int                kind = 0;   // 0 outside, 1 in her, 2 in her mouth
			float              bd = 150.0f;
			for (const auto& r : recv) {
				if (a_pen && r.pen) {   // (a body without the vagina's bones: her pelvis, as before)
					if (const float d = ((r.haveRing ? r.ring : r.body) - tip).Length(); d < bd) { bd = d; best = &r; kind = 1; }
				}
			}
			const bool inHer = best != nullptr;   // (in her first, as before: a mouth only when no one takes him in)
			for (const auto& r : recv) {
				if (!inHer && a_oral && r.oral && r.haveMouth) {
					if (const float d = (r.mouth - tip).Length(); d < bd) { bd = d; best = &r; kind = 2; }
				}
			}
			if (!best) {
				for (const auto& r : recv) {
					if (const float d = (r.body - tip).Length(); d < bd) { bd = d; best = &r; kind = 0; }
				}
			}
			if (!best) {
				Log("climax fluids: {} came, no woman within reach of his tip", a_name);
				return;
			}
			const float ml = ClimaxMl(baseMl, a_arousal);
			if (best->slot < 0) {
				if (kind == 1) {
					++seepId;
					g_seepTotal += ml * (1.0f - (xrayPlayer ? wetinside::WombShare() : 0.0f));   // (test 72: the rest stays in her womb and overflows into her canal)
					if (xrayPlayer) {
						wetinside::Climax(0, a_g1, a_g6, ml, a_arousal);
					}
				} else if (kind == 2) {
					g_mouthMl = std::min(g_mouthMl + ml, 30.0f);
					if (xrayPlayer) {
						wetinside::Climax(1, a_g1, a_g6, ml, a_arousal);
					}
				} else {
					++spurtId;
					penA.reset(a_g1);
					penB.reset(a_g6);
				}
			} else {
				auto&      h = nher[best->slot];
				const bool followed = xrayAt == best->slot;   // (Pseudo X-Ray is on her: her womb keeps its share)
				if (kind == 1) {
					++h.seepId;
					h.seepTotal += ml * (1.0f - (followed ? wetinside::WombShare() : 0.0f));
					if (followed) {
						wetinside::Climax(0, a_g1, a_g6, ml, a_arousal);
					}
				} else if (kind == 2) {
					h.mouthMl = std::min(h.mouthMl + ml, 30.0f);
					if (followed) {
						wetinside::Climax(1, a_g1, a_g6, ml, a_arousal);
					}
				} else {
					++h.spurtId;
					h.penA.reset(a_g1);
					h.penB.reset(a_g6);
				}
			}
			Log("climax fluids: {} came {} {} ({:.1f} ml, his arousal {:.0f}, {:.0f} units from his tip)", a_name, kind == 1 ? "in" : (kind == 2 ? "in the mouth of" : "outside"),
				best->slot < 0 ? std::string("the player") : std::format("NPC slot {} ({:08X})", best->slot, g_npc[best->slot].id), ml, a_arousal, bd);
		};
		// who squirted last (the partners it hit are told so, once a squirt)
		static RE::FormID      squirterId = 0;
		static std::uint32_t   squirtSeq = 0;
		// her partners' climaxes: the NPCs next to her with a penis (TNG)
		// her own climax: a squirt (stage D, the user 12-05: every time she comes, more and harder the more aroused she is)
		{
			if (wetbreath::ArousalKnown()) {
				const float v = wetbreath::Arousal(a_player);
				herPeak = std::max(v, herPeak < 0.0f ? v : herPeak - 0.5f * dt);
			}
			static int squirtDone = -1;
			if (squirtDone < 0) {
				squirtDone = a_ctl.climaxSquirt;
			}
			bool test = a_ctl.climaxSquirt != squirtDone;
			squirtDone = a_ctl.climaxSquirt;
			const bool came = wetscene::TakeClimax(a_player->GetFormID());
			// (12-19) another mod asked for her squirt (wetapi Squirt: how aroused, 0..1)
			const bool apiSquirt = g_apiClimax.squirts > 0;
			if (apiSquirt) {
				g_apiClimax.squirts = 0;
				if (!test && !came) {
					herPeak = g_apiClimax.squirtArousal * 100.0f;
				}
			}
			if (apiSquirt && (g_squirtAmount.load() <= 0.0f || g_playerGeo.vulva[3] <= 0.0f || !playerFemale)) {
				Log("another mod: squirt not done ({})", g_squirtAmount.load() <= 0.0f ? "the squirt setting is 0" : "no vulva found on her");
			}
			if ((came || test || apiSquirt) && playerFemale && g_squirtAmount.load() > 0.0f && g_playerGeo.vulva[3] > 0.0f) {
				const float arousal = test && a_ctl.climaxArousal >= 0.0f ? a_ctl.climaxArousal : (herPeak >= 0.0f ? herPeak : 70.0f);
				ce.squirtExcite = std::clamp(arousal / 100.0f, 0.0f, 1.0f);
				++squirtId;
				++squirtSeq;
				squirterId = a_player->GetFormID();
				// her own crotch and inner thighs: what runs down after each pulse (the cloth over them takes it first)
				const float k = g_squirtAmount.load() * (0.5f + 0.5f * ce.squirtExcite);
				wet::AddWaterZone(g_state, wet::Crotch, 0.35f * k);
				wet::AddWaterZone(g_state, wet::ThighL, 0.2f * k);
				wet::AddWaterZone(g_state, wet::ThighR, 0.2f * k);
				Log("climax fluids: she came, a squirt ({}; arousal {:.0f}, amount {:.2f})", test ? "control file" : (came ? "OStim" : "another mod"), arousal, g_squirtAmount.load());
				// (C1, C3 12-06) other mods and SkyrimNet hear of it
				wetapi::Squirted(a_player, k);
				const char* herName = a_player->GetDisplayFullName();
				wetnet::Tell(a_player, "squirt", std::format("{} squirts as she comes.", herName && *herName ? herName : "She"));
			} else if (came && !playerFemale && partnersToo && g_playerGen01 && g_playerGen06) {
				// (12-20) the player is a man: his climax goes to the woman nearest his tip
				const float peak = herPeak;   // (the player's arousal lately: the same peak as hers would be)
				manClimax("the player", g_playerGen01.get(), g_playerGen06.get(), peak, g_playerActs.penetration > 0.0f || g_holdPen > 0.0f,
					g_playerActs.oralReceive > 0.0f);
			}
		}
		// (12-20) a woman partner's squirt (her water on her skin takes it; the same setting as the player's)
		auto npcSquirt = [&](int i, float a_arousal, const char* a_why) {
			auto& s = g_npc[i];
			auto  a = s.handle.get();
			if (!a || !npcWoman(s) || g_squirtAmount.load() <= 0.0f || s.geo.vulva[3] <= 0.0f) {
				Log("climax fluids: {:08X} came ({}), no squirt (partners {}, her water {}, vulva {}, squirt {:.2f})", s.id, a_why, partnersToo, s.who,
					s.geo.vulva[3] > 0.0f, g_squirtAmount.load());
				return;
			}
			auto& h = nher[i];
			h.squirtExcite = std::clamp(a_arousal / 100.0f, 0.0f, 1.0f);
			++h.squirtId;
			++squirtSeq;
			squirterId = s.id;
			const float k = g_squirtAmount.load() * (0.5f + 0.5f * h.squirtExcite);
			wet::AddWaterZone(s.state, wet::Crotch, 0.35f * k);
			wet::AddWaterZone(s.state, wet::ThighL, 0.2f * k);
			wet::AddWaterZone(s.state, wet::ThighR, 0.2f * k);
			Log("climax fluids: {:08X} came, a squirt ({}; arousal {:.0f}, her water {})", s.id, a_why, a_arousal, s.who);
			wetapi::Squirted(a.get(), k);
			const char* herName = a->GetDisplayFullName();
			wetnet::Tell(a.get(), "squirt", std::format("{} squirts as she comes.", herName && *herName ? herName : "She"));
		};
		for (int i = 0; i < kMaxNpc; ++i) {
			auto& s = g_npc[i];
			if (s.id == 0 || !wetscene::TakeClimax(s.id)) {
				continue;
			}
			auto a = s.handle.get();
			if (!a) {
				continue;
			}
			if (s.geo.penA[3] > 0.0f && s.gen01 && s.gen06) {
				if (a->GetPosition().GetDistance(a_player->GetPosition()) > 300.0f) {
					continue;
				}
				manClimax(std::format("{:08X}", s.id).c_str(), s.gen01.get(), s.gen06.get(), s.arousalPeak, s.acts.penetration > 0.0f || s.holdPen > 0.0f,
					s.acts.oralReceive > 0.0f || s.holdOralIn > 0.0f);
				continue;
			}
			if (s.female) {
				npcSquirt(i, s.arousalPeak >= 0.0f ? s.arousalPeak : 70.0f, "OStim");
			}
		}
		// (12-20) another mod asked: a woman partner's squirt, or a man's climax on her, in her or in her mouth
		for (const auto& [id, arousal01] : g_apiClimax.npcSquirt) {
			for (int i = 0; i < kMaxNpc; ++i) {
				if (g_npc[i].id == id && id != 0) {
					npcSquirt(i, arousal01 * 100.0f, "another mod");
				}
			}
		}
		g_apiClimax.npcSquirt.clear();
		for (const auto& [id, c] : g_apiClimax.npcCum) {
			int at = -1;
			for (int i = 0; i < kMaxNpc; ++i) {
				if (g_npc[i].id == id && id != 0) {
					at = i;
				}
			}
			if (at < 0 || !npcWoman(g_npc[at])) {
				Log("another mod: Cum on {:08X} not done (not a woman partner with water on her skin, or \"partnerClimax\" is off)", id);
				continue;
			}
			const float ml = c.ml > 0.0f ? c.ml : ClimaxMl(baseMl, 70.0f);
			RE::NiAVObject* g1 = nullptr;
			RE::NiAVObject* g6 = nullptr;
			if (c.from != 0 && c.from == a_player->GetFormID()) {
				g1 = g_playerGen01.get();
				g6 = g_playerGen06.get();
			}
			for (const auto& m : g_npc) {
				if (c.from != 0 && m.id == c.from && m.gen01 && m.gen06) {
					g1 = m.gen01.get();
					g6 = m.gen06.get();
				}
			}
			auto&      h = nher[at];
			const bool followed = xrayAt == at;
			if (c.where == 1) {
				++h.seepId;
				h.seepTotal += ml * (1.0f - (followed ? wetinside::WombShare() : 0.0f));
				if (followed) {
					wetinside::Climax(0, g1, g6, ml, 70.0f);
				}
			} else if (c.where == 2) {
				h.mouthMl = std::min(h.mouthMl + ml, 30.0f);
				if (followed) {
					wetinside::Climax(1, g1, g6, ml, 70.0f);
				}
			} else if (g1 && g6) {
				++h.spurtId;
				h.penA.reset(g1);
				h.penB.reset(g6);
			} else {
				Log("another mod: Cum outside {:08X} not done (no tracked penis of the one it is from)", id);
				continue;
			}
			Log("climax fluids: another mod - {} {:08X} ({:.1f} ml)", c.where == 1 ? "in" : (c.where == 2 ? "in the mouth of" : "outside"), id, ml);
		}
		g_apiClimax.npcCum.clear();
		// (12-19) another mod asked: his climax on her, in her or in her mouth (wetapi Cum: ml, 0 = as a climax; from: his penis
		// when he is near and tracked, else a virtual one in front of her)
		for (const auto& c : g_apiClimax.cum) {
			const float ml = c.ml > 0.0f ? c.ml : ClimaxMl(baseMl, 70.0f);
			const NpcSlot* him = nullptr;
			if (c.from != 0) {
				for (const auto& s : g_npc) {
					if (s.id == c.from && s.gen01 && s.gen06 && s.geo.penA[3] > 0.0f) {
						if (auto a = s.handle.get(); a && a->GetPosition().GetDistance(a_player->GetPosition()) <= 150.0f) {
							him = &s;
						}
						break;
					}
				}
			}
			if (c.where == 1) {
				++seepId;
				g_seepTotal += ml * (1.0f - (xrayPlayer ? wetinside::WombShare() : 0.0f));
				if (xrayPlayer) {
					wetinside::Climax(0, him ? him->gen01.get() : nullptr, him ? him->gen06.get() : nullptr, ml, 70.0f);
				}
				Log("climax fluids: another mod - in her ({:.1f} ml{})", ml, him ? ", his penis" : "");
			} else if (c.where == 2) {
				g_mouthMl = std::min(g_mouthMl + ml, 30.0f);
				if (xrayPlayer) {
					wetinside::Climax(1, him ? him->gen01.get() : nullptr, him ? him->gen06.get() : nullptr, ml, 70.0f);
				}
				Log("climax fluids: another mod - in her mouth ({:.1f} ml{})", ml, him ? ", his penis" : "");
			} else if (him) {
				++spurtId;
				penA = him->gen01;
				penB = him->gen06;
				Log("climax fluids: another mod - {:08X} came outside her", him->id);
			} else {
				auto pel = root ? root->GetObjectByName("NPC Pelvis [Pelv]") : nullptr;
				auto chest = root ? root->GetObjectByName("NPC Spine2 [Spn2]") : nullptr;
				if (pel && chest) {
					const float        h = a_player->data.angle.z;
					const RE::NiPoint3 fwd{ std::sin(h), std::cos(h), 0.0f };
					const RE::NiPoint3 tip = pel->world.translate + fwd * 30.0f + RE::NiPoint3{ 0.0f, 0.0f, -4.0f };
					RE::NiPoint3       aim = chest->world.translate + RE::NiPoint3{ 0.0f, 0.0f, 10.0f } - tip;
					aim = aim * (1.0f / std::max(aim.Length(), 1e-3f));
					virtTip[0] = tip.x; virtTip[1] = tip.y; virtTip[2] = tip.z;
					virtDir[0] = aim.x; virtDir[1] = aim.y; virtDir[2] = aim.z;
					virt = true;
					penA.reset();
					penB.reset();
					++spurtId;
					Log("climax fluids: another mod - outside her (no penis near: in front of her)");
				}
			}
		}
		g_apiClimax.cum.clear();
		// the control file's test keys
		if (outDone < 0) {
			outDone = a_ctl.climaxOut;
			inDone = a_ctl.climaxIn;
		}
		if (a_ctl.climaxOut != outDone) {
			outDone = a_ctl.climaxOut;
			auto pel = root ? root->GetObjectByName("NPC Pelvis [Pelv]") : nullptr;
			auto chest = root ? root->GetObjectByName("NPC Spine2 [Spn2]") : nullptr;
			if (pel && chest) {
				const float  h = a_player->data.angle.z;
				const RE::NiPoint3 fwd{ std::sin(h), std::cos(h), 0.0f };
				const RE::NiPoint3 tip = pel->world.translate + fwd * 30.0f + RE::NiPoint3{ 0.0f, 0.0f, -4.0f };
				RE::NiPoint3       aim = chest->world.translate + RE::NiPoint3{ 0.0f, 0.0f, 10.0f } - tip;
				aim = aim * (1.0f / std::max(aim.Length(), 1e-3f));
				virtTip[0] = tip.x; virtTip[1] = tip.y; virtTip[2] = tip.z;
				virtDir[0] = aim.x; virtDir[1] = aim.y; virtDir[2] = aim.z;
				virt = true;
				penA.reset();
				penB.reset();
				++spurtId;
				Log("climax fluids: test climax outside her (control file)");
			}
		}
		if (a_ctl.climaxIn != inDone) {
			inDone = a_ctl.climaxIn;
			++seepId;
			const float ml = ClimaxMl(baseMl, a_ctl.climaxArousal);
			g_seepTotal += ml * (1.0f - (xrayPlayer ? wetinside::WombShare() : 0.0f));
			if (xrayPlayer) {
				wetinside::Climax(0, nullptr, nullptr, ml, a_ctl.climaxArousal);
			}
			Log("climax fluids: test climax in her (control file, {:.1f} ml, arousal {:.0f})", ml, a_ctl.climaxArousal);
		}
		static int mouthDone = -1;
		if (mouthDone < 0) {
			mouthDone = a_ctl.climaxMouth;
		}
		if (a_ctl.climaxMouth != mouthDone) {
			mouthDone = a_ctl.climaxMouth;
			const float ml = ClimaxMl(baseMl, a_ctl.climaxArousal);
			g_mouthMl = std::min(g_mouthMl + ml, 30.0f);
			if (xrayPlayer) {
				wetinside::Climax(1, nullptr, nullptr, ml, a_ctl.climaxArousal);
			}
			Log("climax fluids: test climax in her mouth (control file, {:.1f} ml)", ml);
		}
		if (penA) {
			virt = false;
		}
		ce.seepMl = baseMl;
		ce.spurtId = spurtId;
		ce.seepId = seepId;
		{
			// (test 72, the user's A: what overflowed from her womb into her canal; 12-20: the followed woman's)
			const float over = wetinside::TakeOverflow();
			if (xrayPlayer) {
				g_seepTotal += over;
			} else {
				nher[xrayAt].seepTotal += over;
			}
		}
		ce.seepTotal = g_seepTotal;
		ce.penA = penA;
		ce.penB = penB;
		ce.virt = virt;
		std::memcpy(ce.tip, virtTip, sizeof(virtTip));
		std::memcpy(ce.dir, virtDir, sizeof(virtDir));
		{
			static float excite = 0.7f;
			if (ce.squirtExcite != 0.7f) excite = ce.squirtExcite;   // (set above only at her climax: the last one's stays)
			ce.squirtExcite = excite;
		}
		ce.squirtId = squirtId;
		ce.squirtAmount = g_squirtAmount.load();
		if (root) {
			ce.clit.reset(root->GetObjectByName("Clitoral1"));
			ce.pelvis.reset(root->GetObjectByName("NPC Pelvis [Pelv]"));
		}
		// her partners near her (in her scene, within reach): their bodies, for what of her squirt hits them. (12-20) For a woman
		// partner's own squirt: the player too (slot 32), and the others but her
		auto addPartners = [&](wetfluid::ClimaxEnv& o_env, int a_skip, const RE::NiPoint3& a_at, bool a_player) {
			auto pcapOf = [&](RE::NiAVObject* r, int a_slot) {
				auto pcap = [&](const char* a_a, const char* a_b, float a_r, int a_zone) {
					if (o_env.partnerCount >= static_cast<int>(o_env.partner.size())) {
						return;
					}
					auto na = r->GetObjectByName(a_a);
					auto nb = a_b ? r->GetObjectByName(a_b) : na;
					if (na && nb) {
						auto& c = o_env.partner[o_env.partnerCount++];
						c.a.reset(na);
						c.b.reset(nb);
						c.r = a_r;
						c.slot = a_slot;
						c.zone = a_zone;
					}
				};
				pcap("NPC Pelvis [Pelv]", "NPC Spine1 [Spn1]", 9.0f, wet::Crotch);
				pcap("NPC Spine1 [Spn1]", "NPC Spine2 [Spn2]", 8.5f, wet::Belly);
				pcap("NPC Spine2 [Spn2]", "NPC Neck [Neck]", 8.5f, wet::ChestL);
				pcap("NPC L Thigh [LThg]", "NPC L Calf [LClf]", 5.5f, wet::ThighL);
				pcap("NPC R Thigh [RThg]", "NPC R Calf [RClf]", 5.5f, wet::ThighR);
				pcap("NPC Head [Head]", nullptr, 8.0f, wet::Face);
			};
			if (a_player && root) {
				pcapOf(root, 32);
			}
			for (int i = 0; i < kMaxNpc; ++i) {
				const auto& s = g_npc[i];
				auto        a = s.id ? s.handle.get() : nullptr;
				if (i == a_skip || !a || !s.acts.inScene || a->GetPosition().GetDistance(a_at) > 150.0f) {
					continue;
				}
				if (auto r = a->Get3D(false)) {
					pcapOf(r, i);
				}
			}
		};
		addPartners(ce, -1, a_player->GetPosition(), false);
		ce.owner = a_player->GetFormID();
		wetfluid::ClimaxSet(ce, 0);
		// (12-20) her female partners' own: each by her water's actor slot (one with none of hers gets an empty one: what was there goes)
		{
			bool set[wetfluid::kWho]{};
			for (int i = 0; i < kMaxNpc; ++i) {
				auto& s = g_npc[i];
				if (!npcWoman(s) || set[s.who]) {
					continue;
				}
				auto a = s.handle.get();
				auto r = a ? a->Get3D(false) : nullptr;
				if (!r) {
					set[s.who] = true;   // (12-20 review: her 3D made again - undressing, a new outfit: what is hers stays as it was)
					continue;
				}
				auto&               h = nher[i];
				wetfluid::ClimaxEnv ne;
				ne.owner = s.id;
				ne.on = ce.on;
				ne.amount = ce.amount;
				ne.seepMl = baseMl;
				ne.floorZ = a->GetPositionZ() - 2.0f;
				ne.sun = ce.sun;
				std::memcpy(ne.sunDir, ce.sunDir, sizeof(ne.sunDir));
				ringOf(r, ne.ring3, &ne.ring1);
				// a man in her now: his tip near her entrance while both do it
				{
					RE::NiPoint3 mid;
					const bool   ring = ringMid(ne.ring3, mid);
					const bool   hers = s.acts.penetration > 0.0f;
					auto         tipAt = [&](RE::NiAVObject* g1, RE::NiAVObject* g6) {
                        if (!g1 || !g6 || !ring) {
                            return false;
                        }
                        const RE::NiPoint3 p1 = g1->world.translate, p6 = g6->world.translate;
                        return (p1 + (p6 - p1) * 1.8f - mid).Length() < 14.0f;
					};
					bool in = hers && !playerFemale && g_playerActs.penetration > 0.0f && tipAt(g_playerGen01.get(), g_playerGen06.get());
					h.inA.reset(in ? g_playerGen01.get() : nullptr);
					h.inB.reset(in ? g_playerGen06.get() : nullptr);
					for (int j = 0; j < kMaxNpc && !in && hers; ++j) {
						const auto& m = g_npc[j];
						in = j != i && m.id && m.acts.penetration > 0.0f && tipAt(m.gen01.get(), m.gen06.get());
						if (in) {
							h.inA = m.gen01;
							h.inB = m.gen06;
						}
					}
					ne.inserted = in;
					h.inserted = in;
				}
				auto cap = [&](const char* a_a, const char* a_b, float a_r, float a_extend, bool a_leg) {
					if (ne.bodyCount >= static_cast<int>(ne.body.size())) {
						return;
					}
					auto na = r->GetObjectByName(a_a);
					auto nb = a_b ? r->GetObjectByName(a_b) : na;
					if (na && nb) {
						auto& c = ne.body[ne.bodyCount++];
						c.a.reset(na);
						c.b.reset(nb);
						c.r = a_r;
						c.extend = a_extend;
						c.leg = a_leg;
					}
				};
				cap("NPC Pelvis [Pelv]", "NPC Spine1 [Spn1]", 8.5f, 1.0f, false);
				cap("NPC Spine1 [Spn1]", "NPC Spine2 [Spn2]", 8.0f, 1.0f, false);
				cap("NPC Spine2 [Spn2]", "NPC Neck [Neck]", 7.5f, 1.0f, false);
				cap("NPC L Breast", "L Breast03", 4.5f, 1.0f, false);
				cap("NPC R Breast", "R Breast03", 4.5f, 1.0f, false);
				cap("NPC Head [Head]", nullptr, 7.5f, 1.0f, false);
				cap("NPC L UpperArm [LUar]", "NPC L Forearm [LLar]", 3.2f, 1.0f, false);
				cap("NPC R UpperArm [RUar]", "NPC R Forearm [RLar]", 3.2f, 1.0f, false);
				cap("NPC L Forearm [LLar]", "NPC L Hand [LHnd]", 2.6f, 1.0f, false);
				cap("NPC R Forearm [RLar]", "NPC R Hand [RHnd]", 2.6f, 1.0f, false);
				cap("NPC L Thigh [LThg]", "NPC L Calf [LClf]", 5.2f, 1.0f, true);
				cap("NPC R Thigh [RThg]", "NPC R Calf [RClf]", 5.2f, 1.0f, true);
				cap("NPC L Calf [LClf]", "NPC L Foot [Lft ]", 3.6f, 1.0f, true);
				cap("NPC R Calf [RClf]", "NPC R Foot [Rft ]", 3.6f, 1.0f, true);
				ne.spurtId = h.spurtId;
				ne.seepId = h.seepId;
				ne.seepTotal = h.seepTotal;
				ne.penA = h.penA;
				ne.penB = h.penB;
				ne.squirtId = h.squirtId;
				ne.squirtExcite = h.squirtExcite;
				ne.squirtAmount = g_squirtAmount.load();
				ne.clit.reset(r->GetObjectByName("Clitoral1"));
				ne.pelvis.reset(r->GetObjectByName("NPC Pelvis [Pelv]"));
				addPartners(ne, i, a->GetPosition(), true);
				wetfluid::ClimaxSet(ne, s.who);
				SetNpcGape(s.who, s.id, r);
				set[s.who] = true;
				// what is in her mouth goes (swallowed) as the player's
				if (h.mouthMl > 0.0f) {
					h.mouthMl = std::max(0.0f, h.mouthMl - dt * (s.acts.oralGive > 0.0f ? 0.05f : 0.4f));
				}
			}
			for (int w = 1; w < wetfluid::kWho; ++w) {
				if (!set[w]) {
					wetfluid::ClimaxSet(wetfluid::ClimaxEnv{}, w);   // (owner 0: nothing of a woman's here)
					SetNpcGape(w, 0, nullptr);
				}
			}
		}
		// what of a squirt hit her partners: water on them there (12-20: and on the player, from a woman partner's squirt)
		{
			static_assert(wet::ZoneCount == 26);
			static float pw[kMaxNpc][26];
			std::memset(pw, 0, sizeof(pw));
			wetfluid::SquirtTakePartnerWater(pw, kMaxNpc);
			float pp[26]{};
			wetfluid::SquirtTakePlayerWater(pp);
			auto  sq = squirterId ? RE::TESForm::LookupByID<RE::Actor>(squirterId) : nullptr;
			auto  tell = [&](RE::Actor* a_him, float a_water) {
                if (!a_him || !sq || a_him == sq) {
                    return;
                }
                wetapi::SplashedOn(a_him, sq, a_water);
                const char* hisName = a_him->GetDisplayFullName();
                const char* herName = sq->GetDisplayFullName();
                wetnet::Tell(a_him, "squirtedon", std::format("{} is splashed by {}'s squirt.", hisName && *hisName ? hisName : "Someone",
                    herName && *herName ? herName : "her"));
			};
			static std::uint32_t splashTold[kMaxNpc + 1]{};   // (C1, C3) the squirt each partner was last told of: once a squirt (kMaxNpc: the player)
			for (int i = 0; i < kMaxNpc; ++i) {
				float sum = 0.0f;
				for (int z = 0; z < wet::ZoneCount; ++z) {
					if (pw[i][z] > 0.0f && g_npc[i].id != 0) {
						wet::AddWaterZone(g_npc[i].state, z, pw[i][z]);
						sum += pw[i][z];
					}
				}
				if (sum > 0.0f && splashTold[i] != squirtSeq) {
					splashTold[i] = squirtSeq;
					if (auto him = g_npc[i].handle.get()) {
						tell(him.get(), sum);
					}
				}
			}
			float psum = 0.0f;
			for (int z = 0; z < wet::ZoneCount; ++z) {
				if (pp[z] > 0.0f) {
					wet::AddWaterZone(g_state, z, pp[z]);
					psum += pp[z];
				}
			}
			if (psum > 0.0f && splashTold[kMaxNpc] != squirtSeq) {
				splashTold[kMaxNpc] = squirtSeq;
				tell(a_player, psum);
			}
		}
		// Pseudo X-Ray: the white liquid inside her (swallowed: what is in her mouth goes in about half a minute once nothing is in it)
		if (g_mouthMl > 0.0f) {
			g_mouthMl = std::max(0.0f, g_mouthMl - dt * (g_playerActs.oralGive > 0.0f ? 0.05f : 0.4f));
		}
		// (test 73) the partner's penis in her (her womb is pushed by its tip) and whether she is in a scene (the cross-section shows
		// in a scene, and outside one only while her womb holds some)
		{
			RE::NiAVObject* g1 = nullptr;
			RE::NiAVObject* g6 = nullptr;
			for (const auto& s : g_npc) {
				auto a = s.id ? s.handle.get() : nullptr;
				if (a && s.gen01 && s.gen06 && s.acts.penetration > 0.0f && a->GetPosition().GetDistance(a_player->GetPosition()) < 150.0f) {
					g1 = s.gen01.get();
					g6 = s.gen06.get();
					break;
				}
			}
			if (!xrayPlayer) {   // (12-20) the followed woman: the man in her
				g1 = nher[xrayAt].inA.get();
				g6 = nher[xrayAt].inB.get();
			}
			wetinside::SetPenis(g1, g6, a_ctl.wombPoke);
		}
		if (xrayPlayer) {
			const bool inScene = a_ctl.xrayScene >= 0 ? a_ctl.xrayScene > 0 : g_playerActs.inScene;
			wetinside::Update(a_player, wetfluid::ClimaxInside(), g_mouthMl, ce.inserted, ce.on && g_xrayOn.load(), g_xrayKeep.load(), inScene);
		} else if (auto her = g_npc[xrayAt].handle.get()) {
			const bool inScene = a_ctl.xrayScene >= 0 ? a_ctl.xrayScene > 0 : g_npc[xrayAt].acts.inScene;
			wetinside::Update(her.get(), wetfluid::ClimaxInside(g_npc[xrayAt].who), nher[xrayAt].mouthMl, nher[xrayAt].inserted, ce.on && g_xrayOn.load(),
				g_xrayKeep.load(), inScene);
		}
	}

	// after each animation update of the player: the haze's plate, then her vagina's opening (it stays open a little after him and
	// closes; a wave clenches it, then pushes it open). What the animation or a physics mod set is the base each frame; ours goes on it.
	void PropagateDown(RE::NiAVObject* a_obj)
	{
		if (!a_obj || !a_obj->parent) {
			return;
		}
		a_obj->world = a_obj->parent->world * a_obj->local;
		if (auto node = a_obj->AsNode()) {
			for (auto& c : node->GetChildren()) {
				if (c) {
					PropagateDown(c.get());
				}
			}
		}
	}

	// her vagina's opening on its bones: it stays open a little after him and closes; a wave clenches it, then pushes it open
	void OpenVagina(std::array<GapeBone, 14>& a_bones, float gape, float push)
	{
		const float g = std::clamp(gape * (1.0f + push) + 0.12f * push * (gape > 0.01f ? 1.0f : 0.0f), -0.25f, 1.2f);
		// each bone's base: what is there now unless it is what we wrote last frame (then the base from before)
		for (auto& b : a_bones) {
			auto n = b.node.get();
			if (!n || !n->parent) {
				continue;
			}
			auto& lt = n->local.translate;
			if (!b.valid || (lt - b.written).Length() > 1e-4f) {
				b.base = lt;
				b.valid = true;
			}
		}
		if (std::fabs(g) < 1e-3f) {
			for (auto& b : a_bones) {
				if (auto n = b.node.get(); n && n->parent && b.valid && (n->local.translate - b.base).Length() > 1e-5f) {
					n->local.translate = b.base;
					b.written = b.base;
					PropagateDown(n);
				}
			}
			return;
		}
		auto baseWorld = [](const GapeBone& b) {
			auto n = b.node.get();
			const auto& pw = n->parent->world;
			return pw.translate + pw.rotate * (b.base * pw.scale);
		};
		// each ring's middle (from the bases) and the labia's line
		RE::NiPoint3 mid[4]{};
		int          cnt[4]{};
		for (const auto& b : a_bones) {
			if (b.node && b.node->parent && b.ring > 0) {
				mid[b.ring] += baseWorld(b);
				++cnt[b.ring];
			}
		}
		RE::NiPoint3 across{};
		{
			const auto& l = a_bones[12];
			const auto& r = a_bones[13];
			if (l.node && r.node && l.node->parent && r.node->parent) {
				across = baseWorld(r) - baseWorld(l);
				const float len = across.Length();
				across = len > 1e-3f ? across * (1.0f / len) : RE::NiPoint3{};
			}
		}
		for (auto& b : a_bones) {
			auto n = b.node.get();
			if (!n || !n->parent) {
				continue;
			}
			RE::NiPoint3 out{};
			if (b.ring > 0) {
				if (cnt[b.ring] != 4) {
					continue;
				}
				out = baseWorld(b) - mid[b.ring] * 0.25f;
				const float len = out.Length();
				if (len < 1e-4f) {
					continue;
				}
				out = out * (1.0f / len);
			} else {
				out = b.side == 0 ? across * -1.0f : across;
			}
			const auto& pw = n->parent->world;
			const float sc = pw.scale > 1e-4f ? pw.scale : 1.0f;
			const RE::NiPoint3 offW = out * (g * b.amount);
			n->local.translate = b.base + (pw.rotate.Transpose() * offW) * (1.0f / sc);
			b.written = n->local.translate;
			PropagateDown(n);
		}
	}

	void AfterAnim(RE::Actor* a_player)
	{
		wethaze::AfterAnim(a_player);
		if (!wetset::ExplicitInstalled()) {
			return;   // (public build: the opening is the optional file's)
		}
		if (g_xrayFollow.load(std::memory_order_relaxed) == a_player->GetFormID() || g_xrayFollow.load(std::memory_order_relaxed) == 0) {
			wetinside::AfterAnim(a_player);
		}
		float gape = 0.0f, push = 0.0f;
		wetfluid::ClimaxOpening(gape, push);
		OpenVagina(g_gapeBones, gape, push);
	}

	// (12-20) her female partners' openings: each by her water's actor slot, the bones found on the main thread (StepClimax), moved
	// after her own animation update (the hook on the NPCs' UpdateAnimation; the lock: that may run off the main thread)

	struct NpcAnimHook
	{
		static void thunk(RE::Actor* a_this, float a_delta)
		{
			func(a_this, a_delta);
			if (!a_this) {
				return;
			}
			const RE::FormID id = a_this->GetFormID();
			if (id != 0 && g_xrayFollow.load(std::memory_order_relaxed) == id) {
				wetinside::AfterAnim(a_this);   // (12-20) Pseudo X-Ray follows her
			}
			for (int w = 1; w < wetfluid::kWho; ++w) {
				if (g_npcGape[w].id.load(std::memory_order_relaxed) == id && id != 0) {
					float gape = 0.0f, push = 0.0f;
					wetfluid::ClimaxOpening(gape, push, w);
					std::scoped_lock l(g_npcGape[w].lock);
					if (g_npcGape[w].id.load() != id) {
						return;   // (12-20 review: the slot went to another woman meanwhile)
					}
					OpenVagina(g_npcGape[w].bones, gape, push);
					return;
				}
			}
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};
	void StepState()
	{
		const auto now = std::chrono::steady_clock::now();
		float      dt = g_lastStep.time_since_epoch().count() ? std::chrono::duration<float>(now - g_lastStep).count() : 0.0f;
		g_lastStep = now;
		auto player = RE::PlayerCharacter::GetSingleton();
		auto ui = RE::UI::GetSingleton();
		if (!player || !player->Get3D(false) || (ui && ui->GameIsPaused())) {
			return;
		}
		dt = std::min(dt, 0.5f);
		Control ctl;
		{
			std::scoped_lock l(g_sharedLock);
			ctl = g_ctl;
		}

		wet::Env e;
		// from the game
		auto cell = player->GetParentCell();
		auto sky = RE::Sky::GetSingleton();
		const bool interior = cell && cell->IsInteriorCell();
		if (!interior && sky && sky->currentWeather && sky->currentWeather->data.flags.any(RE::TESWeather::WeatherDataFlag::kRainy)) {
			e.rain = 0.8f;
		}
		e.sheltered = interior;
		if (e.rain > 0.0f) {
			UpdateRainCover(g_playerRainCover, player, interior, dt, 0.2f);
			ApplyRainCover(e, g_playerRainCover);
			auto& rc = g_playerRainCover;
			if (std::abs(rc.open - rc.logged) > 0.3f || (rc.open < 0.05f) != (rc.logged < 0.05f) || (rc.open > 0.95f) != (rc.logged > 0.95f)) {
				Log("rain cover: open sky {:.2f} (rays clear {:.2f}) -> rain {:.2f}{}", rc.open, rc.target, e.rain, e.sheltered ? " (sheltered)" : "");
				rc.logged = rc.open;
			}
		}
		else {
			g_playerRainCover = RainCover();
		}
		UpdateWorld(player, dt);
		Surroundings(player, interior, e);
		if (auto as = player->AsActorState()) {
			e.swimming = as->IsSwimming();
			e.exertion = as->IsSprinting() ? 1.0f : (as->IsRunning() ? 0.45f : (as->IsWalking() ? 0.15f : 0.0f));
		}
		if (player->IsInCombat()) {
			e.exertion = std::max(e.exertion, 0.7f);
		}
		// from the control file (-1 = leave the game's value)
		if (ctl.rain >= 0) { e.rain = ctl.rain; e.sheltered = false; }
		wetscene::Tick(dt);
		e.exertion = std::max(e.exertion, wetscene::Effort(player));  // OStim scene, mod events
		if (const float b = wetscene::TakeBurst(player->GetFormID()); b > 0.0f) {
			wet::Burst(g_state, b);
			Log("a flush of sweat: {:.2f}", b);
		}
		if (const float w = wetscene::TakeWater(player->GetFormID()); w > 0.0f) {
			wet::AddWater(g_state, w, true);
		}
		e.exertion = std::max(e.exertion, wetapi::Effort(player->GetFormID()));   // (12-19) another mod's sweat
		ApplyApi(player->GetFormID(), g_state, true);
		if (ctl.exertion >= 0) e.exertion = ctl.exertion;
		if (ctl.arousal >= 0) e.arousal = ctl.arousal;
		else e.arousal = wetbreath::Arousal(player);  // SLO Aroused NG, when it is installed
		if (ctl.water >= 0) e.waterDepth = ctl.water;
		else e.waterDepth = WaterDepth(player, e.swimming);   // walking into water: wet up to the surface (the user, 12-01)
		g_waterDepthNow = e.waterDepth;
		if (ctl.dry != g_dryDone) {
			g_dryDone = ctl.dry;
			wet::DryAll(g_state);
			g_state.heat = 0;
		}
		if (ctl.splash != g_splashDone) {
			g_splashDone = ctl.splash;
			wet::AddWater(g_state, 0.8f, true);
		}
		if (g_coverFromId != g_waterAskId) {
			// the worn cloth's real cover of each zone, once the water has read the shapes (until then: the slots' guess)
			float share[wet::ZoneCount]{}, weight[wet::ZoneCount]{};
			const bool real = wetfluid::Coverage(g_waterAskId, share, weight, wet::ZoneCount);
			std::string line;
			for (int z = 0; z < wet::ZoneCount; ++z) {
				const bool use = real && weight[z] > 3.0f;  // enough skin of the zone on the shapes that were read
				g_coverNow[z] = use ? share[z] : g_covered[z];
				if (real) {
					line += std::format("{} {:.2f}{} ", wet::Def(z).id, g_coverNow[z], use ? "" : "*");
				}
			}
			if (real) {
				g_coverFromId = g_waterAskId;
				Log("covered (from the shapes; * = the slots' guess): {}", line);
			}
		}
		for (int z = 0; z < wet::ZoneCount; ++z) {
			g_state.z[z].covered = g_coverNow[z];
			g_state.z[z].height = g_zoneHeight[z];
		}
		g_params.timeScale = ctl.timeScale;
		g_playerActs = wetscene::Actions(player);
		if (ctl.actOralReceive >= 0) g_playerActs.oralReceive = ctl.actOralReceive;
		if (ctl.actOralGive >= 0) g_playerActs.oralGive = ctl.actOralGive;
		if (ctl.actPenetration >= 0) g_playerActs.penetration = ctl.actPenetration;
		g_holdPen = HoldAct(g_playerActs.penetration, g_holdPen, dt);
		g_holdOralOut = HoldAct(g_playerActs.oralGive, g_holdOralOut, dt);
		FluidEnv(e, g_playerActs, g_playerGeo);
		wet::Step(g_state, e, g_params, dt);
		if (ctl.slick >= 0) g_state.slick = std::min(ctl.slick, 1.0f);
		if (ctl.saliva >= 0) g_state.saliva = std::min(ctl.saliva, 1.0f);
		if (ctl.penisSlick >= 0) g_state.penis = std::min(ctl.penisSlick, 1.0f);
		{
			wetfluid::StrandEnv se;
			se.on = g_fluidsOn.load() && g_playerGeo.vulva[3] > 0.0f && g_playerDripBone.node;
			se.bone = g_playerDripBone;
			std::memcpy(se.point, g_playerGeo.drip, sizeof(se.point));
			std::memcpy(se.slit, g_playerGeo.slit, sizeof(se.slit));
			se.slick = g_state.slick;
			se.rate = g_strandRate.load();
			se.creep = g_strandCreep.load();
			se.big = g_strandBig.load();
			se.floorZ = player->GetPositionZ() - 2.0f;
			// what a falling drop sticks to: her legs, and her partner's penis, legs and belly (the user, 11-30: 「男性器や男性の
			// 体などにも反応するように」)
			auto addLimb = [&](RE::NiAVObject* a_root, const char* a_a, const char* a_b, float a_r, float a_extend) {
				if (!a_root || se.limbCount >= static_cast<int>(se.limbs.size())) {
					return;
				}
				auto na = a_root->GetObjectByName(a_a);
				auto nb = a_root->GetObjectByName(a_b);
				if (na && nb) {
					auto& l = se.limbs[se.limbCount++];
					l.a.reset(na);
					l.b.reset(nb);
					l.r = a_r;
					l.extend = a_extend;
				}
			};
			auto addLegs = [&](RE::NiAVObject* a_root) {
				addLimb(a_root, "NPC L Thigh [LThg]", "NPC L Calf [LClf]", 5.2f, 1.0f);
				addLimb(a_root, "NPC R Thigh [RThg]", "NPC R Calf [RClf]", 5.2f, 1.0f);
				addLimb(a_root, "NPC L Calf [LClf]", "NPC L Foot [Lft ]", 3.6f, 1.0f);
				addLimb(a_root, "NPC R Calf [RClf]", "NPC R Foot [Rft ]", 3.6f, 1.0f);
			};
			if (se.on) {
				addLegs(player->Get3D(false));
				// her partner: the NPC in her scene with a penis (in her, or her mouth on it)
				for (const auto& s : g_npc) {
					if (s.id == 0 || s.geo.penA[3] <= 0.0f || (s.acts.penetration <= 0.0f && s.acts.oralReceive <= 0.0f)) {
						continue;
					}
					auto a = s.handle.get();
					auto r = a ? a->Get3D(false) : nullptr;
					addLimb(r, "NPC Genitals01 [Gen01]", "NPC Genitals06 [Gen06]", 2.0f, 1.8f);
					addLimb(r, "NPC Pelvis [Pelv]", "NPC Spine1 [Spn1]", 9.0f, 1.0f);
					addLegs(r);
					break;
				}
			}
			wetfluid::StrandSet(se);
		}
		if (wetset::ExplicitInstalled()) {
			StepClimax(player, ctl);   // (public build: the optional file)
		}
		wetbreath::Drive(player, dt, e.arousal, g_state.heat, e.exertion);
		StepSteam(player, dt, e, interior);
		g_netAcc += dt;
		StepNpcs(dt, !interior && sky && sky->currentWeather && sky->currentWeather->data.flags.any(RE::TESWeather::WeatherDataFlag::kRainy), ctl);

		std::array<wet::ZoneOut, wet::ZoneCount> zo;
		wet::Output(g_state, zo);
		float rainLo = 0, rainHi = 1, sweatLo = 0, sweatHi = 1, seeWet = 0.75f, seeSweat = 1.0f;
		{
			std::scoped_lock l(g_sharedLock);
			for (int i = 0; i < kLookCount; ++i) {
				const std::string_view n = kLookNames[i];
				if (n == "rainLo") rainLo = g_shared.look[i];
				else if (n == "rainHi") rainHi = g_shared.look[i];
				else if (n == "sweatLo") sweatLo = g_shared.look[i];
				else if (n == "sweatHi") sweatHi = g_shared.look[i];
				else if (n == "seeWet") seeWet = g_shared.look[i];
				else if (n == "seeSweat") seeSweat = g_shared.look[i];
			}
		}
		if (g_netAcc >= 0.5f) {
			// SkyrimNet: the player's phrase, and the changes people would notice (twice a second, with the NPCs')
			g_netAcc = 0.0f;
			// (as the shader's see-through, roughly: thin cloth over the part, wet through or held on the skin by sweat; C1 12-06: by
			// part, the top - breasts and belly - and the bottom - hips, buttocks, crotch - with the thinness of what covers each)
			auto seeAt = [&](int z) {
				if (g_zoneThin[z] <= 0.0f) {
					return 0.0f;
				}
				const float wetT = std::max(zo[z].cloth * seeWet / 0.75f, std::clamp(zo[z].sweat * 2.0f, 0.0f, 1.0f) * std::clamp(seeSweat, 0.0f, 2.0f) * 0.5f);
				return std::clamp(g_zoneThin[z] * wetT, 0.0f, 1.0f);
			};
			float seeTop = 0, seeBottom = 0;
			if (g_seeWanted) {
				for (int z : { wet::ChestL, wet::ChestR, wet::UnderBreast, wet::Belly }) seeTop = std::max(seeTop, seeAt(z));
				for (int z : { wet::Hips, wet::Butt, wet::Crotch }) seeBottom = std::max(seeBottom, seeAt(z));
			}
			const float see = std::max(seeTop, seeBottom);
			const bool  seeThrough = see > 0.5f;
			{
				auto v = ApiValues(zo, g_state.heat);
				v.seeTop = seeTop;
				v.seeBottom = seeBottom;
				wetapi::Publish(player->GetFormID(), v);
				if (seeThrough && !g_apiSeeOn) {
					g_apiSeeOn = true;
					wetapi::SeeThrough(player, true, see);
				} else if (g_apiSeeOn && see < 0.35f) {
					g_apiSeeOn = false;
					wetapi::SeeThrough(player, false, see);
				}
			}
			bool        now[3];
			std::string kkds;
			wetnet::SetText(player->GetFormID(), BodyPhrase(zo, seeTop, seeBottom, now, &kkds));
			wetnet::SetKkdsSkin(kkds);
			NoticeChanges(player, g_playerNoticed, now, zo, e.rain > 0.0f && !e.sheltered, seeTop, seeBottom);
		}
		{
			// the water on the skin follows the same state (WetSim's App: how hard it rains and sweats, how many drops at most)
			float rsum = 0, rw = 0, ssum = 0, sw = 0;
			for (int z = 0; z < wet::ZoneCount; ++z) {
				const auto& d = wet::Def(z);
				rsum += g_state.z[z].skin * d.rain;
				rw += d.rain;
				ssum += g_state.z[z].sweat * d.sweat;
				sw += d.sweat;
			}
			const float rainDrv = std::clamp(rsum / std::max(rw, 1e-3f) / 0.35f, 0.0f, 1.0f);
			const float sweatDrv = std::clamp(ssum / std::max(sw, 1e-3f) / 0.45f, 0.0f, 1.0f);
			auto        lim = [](float v, float lo, float hi) { return (lo + (hi - lo) * v) * std::min(1.0f, v * 10.0f); };
			wetfluid::Env we;
			we.enabled = g_waterOn.load() > 0.5f && !wetapi::Suspended(0x14);
			we.rain = e.sheltered ? 0.0f : e.rain;
			we.sweat = std::clamp((g_state.heat - 0.3f) * 2.2f, 0.0f, 1.0f);
			we.swimming = e.swimming;
			we.rainLimit = lim(rainDrv, rainLo, rainHi);
			we.sweatLimit = lim(sweatDrv, sweatLo, sweatHi);
			we.bump = g_waterBump.load();
			we.filmNormal = g_waterFilmNormal.load();
			we.inertia = g_waterInertia.load();
			we.dropNormal = g_waterDropNormal.load();
			we.lens = g_waterLens.load();
			we.size = g_waterSize.load();
			we.every = g_waterEvery.load();
			we.drops = g_waterDrops.load();
			we.falls = g_waterFalls.load();
			we.head = g_waterHead.load();
			we.beads = g_waterBeads.load();
			we.beadMin = g_waterBeadMin.load();
			we.beadHeight = g_waterBeadHeight.load();
			we.beadBend = g_waterRefract.load();   // (the same setting as the refraction in the skin's own drops)
			std::memcpy(we.skin, g_body[0].skin, sizeof(we.skin));   // (her skin's colour, seen through a bead)
			we.fallGlint = g_fallGlint.load();
			we.fallSize = g_fallSize.load();
			for (int k = 0; k < 8; ++k) we.fallTune[k] = g_fallTune[k].load();
			we.beadMirror = g_waterBeadMirror.load();
			we.dropVol = g_waterDropVol.load();
			we.sizeSpread = g_waterSizeSpread.load();
			we.smallStay = g_waterSmallStay.load();
			we.realLight = g_waterRealLight.load();
			we.glintSoft = g_waterGlintSoft.load();
			we.glintArea = g_waterGlintArea.load();
			we.glintVary = g_waterGlintVary.load();
			we.accFix = g_waterAccFix.load();      // (test 105)
			we.slipSoft = g_waterSlipSoft.load();
			we.bigFlow = g_waterBigFlow.load();
			we.trailOn = g_waterTrail.load();
			we.trailSeconds = g_waterTrailSec.load();
			we.trailHeight = g_waterTrailHeight.load();
			we.spawnFix = g_waterSpawnFix.load();
			we.wander = g_waterWander.load();
			we.beadLerp = g_waterBeadLerp.load();
			we.filmSplit = g_waterFilmSplit.load();
			we.flowView = g_waterFlowView.load();
			we.shapeVary = g_waterShape.load();
			we.fallReload = g_fallReload.load();
			wetfluid::SetEnv(we);
			g_playerWaterEnv = we;
			g_waterLim[0] = rainLo;
			g_waterLim[1] = rainHi;
			g_waterLim[2] = sweatLo;
			g_waterLim[3] = sweatHi;
		}
		{
			std::scoped_lock l(g_sharedLock);
			for (int z = 0; z < wet::ZoneCount; ++z) {
				g_shared.zones[z][0] = zo[z].skin;
				g_shared.zones[z][1] = zo[z].sweat;
				g_shared.zones[z][2] = zo[z].cloth;
				g_shared.zones[z][3] = std::clamp(g_state.z[z].outer, 0.0f, 1.0f);
			}
			g_shared.look[13] = g_state.heat;
			g_shared.look[21] = g_state.soakHeight;   // the waterline (bind space, above the feet): the shader's gradient across it
			g_shared.look[22] = g_state.soakAmount;
			g_shared.slick[0] = g_state.slick;
			g_shared.slick[1] = g_state.saliva;
			g_shared.slick[2] = g_state.penis;
			g_shared.slick[3] = g_state.streak;
			g_shared.mouthOpening = g_playerActs.oralGive > 0.0f && g_playerActs.penetration <= 0.0f;
			float skinMax = 0, clothMax = 0, sweatMax = 0;
			for (int z = 0; z < wet::ZoneCount; ++z) {
				skinMax = std::max({ skinMax, zo[z].skin, zo[z].sweat });
				sweatMax = std::max(sweatMax, zo[z].sweat);
				clothMax = std::max(clothMax, zo[z].cloth);
			}
			// (water in the cloth shows on the skin under it too; the flush follows the heat)
			g_shared.skinActive = skinMax > 0.004f || clothMax > 0.004f || g_state.heat * g_shared.look[12] > 0.02f || g_state.soakAmount > 0.004f ||
			                      g_state.slick > 0.004f || g_state.saliva > 0.004f || g_state.penis > 0.004f || wetfluid::MilkOn();
			{
				const float rainOn = e.sheltered ? 0.0f : e.rain;
				g_shared.rainShown += (rainOn - g_shared.rainShown) * std::min(1.0f, dt * (rainOn > g_shared.rainShown ? 1.0f : 0.15f));
				if (g_shared.rainShown < 0.005f && rainOn <= 0.0f) {
					g_shared.rainShown = 0.0f;
				}
			}
			g_shared.clothActive = clothMax > 0.004f || g_state.soakAmount > 0.004f || g_shared.rainShown > 0.02f;
			g_shared.sweatSee = sweatMax > 0.004f && g_shared.look[kLookSeeSweat] > 0.001f;
			g_shared.hairActive = skinMax > 0.004f && g_shared.look[kLookHairWet] > 0.001f;
			g_shared.seeBlock = wetapi::SeeBlocked(0x14);
			if (wetapi::Suspended(0x14)) {
				HideForApi(g_shared);   // (12-19) another mod asked
			}
			++g_shared.version;
		}
		g_logTimer += dt;
		if (g_logTimer >= 60.0f) {   // (public build: once a minute)
			g_logTimer = 0.0f;
			Log("5s: draws {} (skin {} cloth {} hair {}, depth {})  env rain {:.2f} exertion {:.2f} swim {} interior {}  heat {:.2f}  chest skin {:.2f} sweat {:.2f} cloth {:.2f}  belly cloth {:.2f}  thigh skin {:.2f}",
				g_draws.exchange(0), g_hits[kSkin].exchange(0), g_hits[kCloth].exchange(0), g_hits[kHair].exchange(0), g_depthHits.exchange(0), e.rain, e.exertion, e.swimming, interior,
				g_state.heat, zo[wet::ChestL].skin, zo[wet::ChestL].sweat, zo[wet::ChestL].cloth, zo[wet::Belly].cloth, zo[wet::ThighL].skin);
			Log("    water: {}  | shown: skin {} cloth {}", wetfluid::Status(), g_shared.skinActive, g_shared.clothActive);
			std::string under;
			for (int z = 0; z < wet::ZoneCount; ++z) {
				if (g_state.z[z].height + 8.0f < g_waterDepthNow) {
					under += std::format("{} ", wet::Def(z).id);
				}
			}
			Log("    wading: depth {:.1f} (surface {:.1f}, feet {:.1f}), line {:.1f} amount {:.2f}  | zones under: {}  | mod {}",
				g_waterDepthNow, player->GetWaterHeight(), player->GetPositionZ(), g_state.soakHeight, g_state.soakAmount,
				under.empty() ? std::string("none") : under, g_shared.on ? "on" : "off");
			Log("    breath: {}  arousal {:.0f}  | {}", wetbreath::Status(), e.arousal, wetscene::Status());
			Log("    {}  (breath {:.2f}, skin {:.2f})  {}", wetfluid::SteamStatus(), g_steamHost.strengthShown, g_steamHost.skinShown, wethaze::Status());
			Log("    steam sun: {:.2f} (rays clear {}/{}, toward the sun {:.2f} {:.2f} {:.2f}{})", g_steamHost.sun, g_steamHost.sunClear, g_steamHost.sunRays,
				g_steamHost.sunDir[0], g_steamHost.sunDir[1], g_steamHost.sunDir[2], g_steamSunForce.load() >= 0.0f ? ", forced by the control file" : "");
			Log("    {}", wetfluid::ClimaxStatus());
			Log("    {}", wetinside::Status());
			Log("    air {:.0f} C  sun {:.1f}  wind {:.1f}  fire {:.2f} ({} near)  armour {:.2f}", e.ambientC, e.sun, e.wind, e.fire, g_world.fires.size(), e.armorWeight);
			Log("    fluids{}: slick {:.2f} saliva {:.2f} penis {:.2f} streak {:.2f}  acts: oral in {:.0f} out {:.0f} pen {:.0f} touch {:.0f}  scene vulva {:.2f} saliva {:.2f}  | {}  | {}",
				g_fluidsOn.load() ? "" : " (off)", g_state.slick, g_state.saliva, g_state.penis, g_state.streak, g_playerActs.oralReceive, g_playerActs.oralGive, g_playerActs.penetration,
				g_playerActs.touched, g_sceneVulva, g_sceneSaliva, wetfluid::StrandStatus(), wetscene::FactionStatus());
			{
				const auto pp = player->GetPosition();
				Log("    player at {:.0f} {:.0f} {:.0f} (the strands' anchor should be about 60-90 above it standing)", pp.x, pp.y, pp.z);
			}
			{
				int n = 0, wet = 0;
				float hottest = 0;
				for (const auto& s : g_npc) {
					if (s.id == 0) {
						continue;
					}
					++n;
					float m = 0;
					for (const auto& z : s.state.z) {
						m = std::max({ m, z.skin, z.sweat, z.cloth });
					}
					wet += m > 0.05f ? 1 : 0;
					hottest = std::max(hottest, s.state.heat);
				}
				Log("    npcs: {} tracked, {} wet or sweaty, hottest {:.2f}", n, wet, hottest);
				Log("    stale table entries (test 82): colour {} depth {} so far", g_stale[0].load(std::memory_order_relaxed), g_stale[1].load(std::memory_order_relaxed));
				const auto snapNow = g_snapshot.load(std::memory_order_acquire);   // (the see-through lines: each actor's blobs)
				{
					// (stage A3) the women with a body volume: who, how far, how see-through now, whether the volume is ready
					std::string see;
					int         women = 0, slots = 0, ready = 0;
					const auto  pp = player->GetPosition();
					for (const auto& s : g_npc) {
						if (s.id == 0 || !s.female) {
							continue;
						}
						++women;
						if (!s.see) {
							continue;
						}
						++slots;
						const float ms = g_bodyMs[s.see].load(std::memory_order_relaxed);
						ready += ms > 0.0f ? 1 : 0;
						auto        a = s.handle.get();
						const float d = a ? a->GetPosition().GetDistance(pp) / 70.0f : -1.0f;
						const auto  ai = static_cast<std::size_t>(&s - g_npc.data()) + 1;   // (the actor index the draws carry)
						std::uint32_t cd[8]{};
						for (int k = 0; k < 8; ++k) {
							cd[k] = ai < static_cast<std::size_t>(kActors) ? g_clothDraws[ai][k].load(std::memory_order_relaxed) : 0;
						}
						see += std::format(" [{:08X} slot {} {:.1f} m top {:.2f} bottom {:.2f} {} cloth draws: colour {} (colour known {}) dry {} depth {} refused {}; colour found {}, not an NPC {}, off/no blobs {} (blobs {})]", s.id,
							s.see, d, s.seeTopNow, s.seeBottomNow, ms > 0.0f ? std::format("volume {:.0f} ms", ms) : std::string("no volume yet"), cd[0], cd[1], cd[2],
							cd[3], cd[4], cd[5], cd[6], cd[7], snapNow && ai >= 1 && ai <= static_cast<std::size_t>(kMaxNpc) ? snapNow->npcBlobCount[ai - 1] : 0u);
					}
					Log("    see-through: npcSee {} max {} range {:.0f} m | {} women tracked, {} with a body slot, {} ready |{}", g_npcSeeOn.load() ? "on" : "off",
						g_npcSeeMax.load(), g_npcSeeRange.load(), women, slots, ready, see.empty() ? std::string(" none") : see);
					Log("    the player's cloth draws: colour {} (colour known {}) dry {} depth {} refused {}; colour found {}, off/no blobs {} (blobs {})",
						g_clothDraws[0][0].load(), g_clothDraws[0][1].load(), g_clothDraws[0][2].load(), g_clothDraws[0][3].load(), g_clothDraws[0][4].load(),
						g_clothDraws[0][5].load(), g_clothDraws[0][7].load(), snapNow ? snapNow->blobs.size() : std::size_t{ 0 });
					Log("    pixel shaders given back the Skinned flag: {} so far ({})", g_pixelSkinKept.load(), g_pixelHook);
					Log("    held: {} references to the game's objects given up on the main thread in 5 s, {} waiting", g_heldFreed.exchange(0), kk::HeldWaiting());
					for (auto& row : g_clothDraws) {
						for (auto& c : row) {
							c.store(0, std::memory_order_relaxed);
						}
					}
				}
				// her scene partners (any NPC in an act): whether his penis was found and how slick it is (test 31 could not tell)
				for (const auto& s : g_npc) {
					if (s.id == 0 || (s.acts.penetration <= 0.0f && s.acts.oralReceive <= 0.0f && s.acts.oralGive <= 0.0f)) {
						continue;
					}
					Log("    partner {:08X}: penis {} slick {:.2f} streak {:.2f}  acts: pen {:.0f} oral in {:.0f} out {:.0f}",
						s.id, s.geo.penA[3] > 0.0f ? "found" : "NOT FOUND", s.state.penis, s.state.streak, s.acts.penetration, s.acts.oralReceive, s.acts.oralGive);
				}
			}
		}
	}

	void Ticker()
	{
		int n = 0;
		// the watchdog (after test 76): when neither a draw nor a step of ours has come for 4 s, say once where the main thread and
		// the water's render side last were, and again when it goes on (a loading screen also stops both: then it says so as well)
		std::uint64_t lastDraws = 0, lastSteps = 0;
		auto          quietSince = std::chrono::steady_clock::now();
		bool          told = false;
		for (;;) {
			std::this_thread::sleep_for(100ms);
			++n;
			const bool slow = n % 3 == 0;
			if (slow) {
				wetset::Tick();
				ReadControl();  // here, not in a game task: the look can be changed while the game is frozen (tfc 1) to compare the same pose
			}
			{
				const auto now = std::chrono::steady_clock::now();
				const auto draws = g_drawsTotal.load(std::memory_order_relaxed), steps = g_stepsTotal.load(std::memory_order_relaxed);
				if (draws != lastDraws || steps != lastSteps) {
					if (told) {
						Log("watchdog: going on again after {:.1f} s (main thread at '{}', water at '{}')", std::chrono::duration<float>(now - quietSince).count(),
							g_mainStage.load(std::memory_order_relaxed), wetfluid::Stage());
						told = false;
					}
					lastDraws = draws;
					lastSteps = steps;
					quietSince = now;
				} else if (!told && lastSteps > 0 && now - quietSince > 4s) {
					told = true;
					Log("watchdog: no draw and no step for 4 s (a freeze, or a loading screen): the main thread was last at '{}', the water's render side at '{}'",
						g_mainStage.load(std::memory_order_relaxed), wetfluid::Stage());
				}
			}
			// (12-19 review) one step waits in the game's queue at a time: tasks do not run on a loading screen, and a 30 s load used to
			// queue about 300 of them, all run in the first frame after it (100 Rebuilds). A rebuild asked for meanwhile is kept
			static std::atomic<bool> s_pending{ false }, s_rebuild{ false };
			if (slow) {
				s_rebuild.store(true);
			}
			if (auto ti = SKSE::GetTaskInterface(); ti && !s_pending.exchange(true)) {
				ti->AddTask([] {
					if (s_rebuild.exchange(false)) {
						Stage("main: Rebuild");
						Rebuild();
					}
					Stage("main: our dropped references");
					g_heldFreed.fetch_add(kk::ReleaseHeld(), std::memory_order_relaxed);   // (outside the game's draw: test 77)
					Stage("main: StepState");
					StepState();
					Stage("main: between steps");
					g_stepsTotal.fetch_add(1, std::memory_order_relaxed);
					s_pending.store(false);
				});
			}
		}
	}

	// the wet look in Community Shaders' Lighting.hlsl / Utility.hlsl, put in while they compile (WetInject.h);
	// [General] shaderInject=0 in WetAndSweat.ini turns it off (read at the start: Community Shaders compiles early)
	bool ShaderInjectOn()
	{
		std::error_code ec;
		const auto      ini = (std::filesystem::current_path(ec) / L"Data" / L"SKSE" / L"Plugins" / L"WetAndSweat.ini").wstring();
		return GetPrivateProfileIntW(L"General", L"shaderInject", 1, ini.c_str()) != 0;
	}

	void InjectLog(const std::string& a_line) { Log("{}", a_line); }

	// (12-19 review) a load or a new game: nothing of the last game's wetness carries over (there is no co-save: loading a dry save
	// while soaked kept her soaking, steaming and told SkyrimNet so). As at the first load after starting the game
	void ResetForLoad()
	{
		g_state = wet::State{};
		g_playerNoticed = Noticed{};
		g_apiSeeOn = false;
		g_holdPen = g_holdOralOut = 0.0f;
		g_sceneVulva = 0.0f;
		g_playerRainCover = RainCover{};
		for (auto& s : g_npc) {
			if (s.id != 0) {
				FreeNpcSlot(s, false);
			}
		}
		wetapi::Reset();
		wetnet::Reset();
		wetfluid::ResetAll();
		Log("a load or a new game: the last game's wetness, people and fluids let go");
	}

	void OnMessage(SKSE::MessagingInterface::Message* a_msg)
	{
		if (a_msg->type == SKSE::MessagingInterface::kPostLoad) {
			WetInject::Hook::Install(ShaderInjectOn(), &InjectLog, true);   // (Community Shaders may load after us)
			return;
		}
		if (a_msg->type == SKSE::MessagingInterface::kPostLoadGame) {
			Log("{}", WetInject::Hook::Summary());
			return;
		}
		if (a_msg->type == SKSE::MessagingInterface::kPreLoadGame || a_msg->type == SKSE::MessagingInterface::kNewGame) {
			wetscene::Reset();  // a scene or a source of the last game must not carry over
			wetinside::Reset();   // (nor what was in her)
			g_mouthMl = 0.0f;
			ResetForLoad();
			return;
		}
		if (a_msg->type == SKSE::MessagingInterface::kDataLoaded) {
			Log("{}", WetInject::Hook::Summary());
			{
				std::scoped_lock l(g_sharedLock);
				std::memcpy(g_shared.look, kLookDefault, sizeof(g_shared.look));
			}
			wetfluid::SetLog([](const std::string& a_line) { Log("{}", a_line); });
			wetbreath::Install();
			wethaze::Install();
			if (wetset::ExplicitInstalled()) {
				wetinside::Install();   // (public build: the optional file)
			}
			wetbreath::SetAfterAnim(&AfterAnim);
			if (wetset::ExplicitInstalled()) {
				// (12-20) the NPCs' animation update: her female partners' openings after it (the player has her own, Breath.cpp; the
				// public build has no opening)
				REL::Relocation<std::uintptr_t> vChar{ RE::VTABLE_Character[0] };
				NpcAnimHook::func = vChar.write_vfunc(0x7D, NpcAnimHook::thunk);
			}
			wetscene::Install();
			wetapi::SetExplicit(wetset::ExplicitInstalled());   // (12-19) the commands: Squirt, Cum need the optional file
			wetapi::InstallEvents();
			wetnet::SetLog([](const std::string& a_line) { Log("{}", a_line); });
			wetnet::Register();
			wetset::Load();
			wetset::RegisterMenu();
			itemview::RegisterMenu();   // (12-20) the page "See-through check"
			itemthin::Load();
			Log("{}", itemthin::Summary());
			InstallHooks();
			std::thread(Ticker).detach();
		}
	}
}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
	SKSE::Init(a_skse, false);
	OpenLog();
	Log("Soaked Through 1.2.0 (explicit add-on: {}) runtime={}", wetset::ExplicitInstalled() ? "installed" : "not installed", REL::Module::get().version().string());
	WetInject::Hook::Install(ShaderInjectOn(), &InjectLog, false);
	SKSE::GetMessagingInterface()->RegisterListener(OnMessage);
	SKSE::GetPapyrusInterface()->Register(wetapi::RegisterPapyrus);   // (C1: WetAndSweat.psc)
	return true;
}
