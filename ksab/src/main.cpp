// Kagura Style Armor Break (KSAB) — worn clothing tears open as health (or, in durability mode, each piece's durability)
// drops, pieces break off on hits.
// Copyright (C) 2026 miyata0105
// SPDX-License-Identifier: GPL-3.0-or-later
// The DLL decides, per draw, whether a geometry is a tracked actor's worn armour and binds a small
// constant buffer (pixel-shader slot b13) carrying the tear threshold. The patched Community Shaders
// Lighting.hlsl discards fragments of that geometry where a bind-pose 3D noise field is below the
// threshold. Every other draw gets an all-zero buffer, which the shader treats as "no tearing".
// 1.3.0: the shader code is put into Community Shaders' own Lighting.hlsl / Utility.hlsl while it compiles them
// (ShaderInject.h), so no patched files per Community Shaders version are needed.
// 1.4.0: holes always there (fBaseCoverage) up to the upper limit (fMaxCoverage), holes per slot (sTearSlots) and the menu's
// slot table; the soft under-body never pushes off an outfit that also covers slot 55.
// 1.4.1: the shadow holes' KKModelPos moved to TEXCOORD9 (Open Shaders 2.27 / Bottled Shaders 2.0.19 shadows; ShaderInjectCore.h).

#include "MenuApi.h"
#include "ShaderInject.h"

namespace
{
	// ------------------------------------------------------------------ logging (wide path: safe on non-ASCII Documents)
	std::mutex    g_logLock;
	std::ofstream g_log;

	constexpr const char* kEsp = "KSAB.esp";

	void OpenLog()
	{
		auto dir = SKSE::log::log_directory();
		if (!dir) {
			return;
		}
		std::filesystem::create_directories(*dir);
		g_log.open(*dir / L"KSAB.log", std::ios::out | std::ios::trunc);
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

	// ------------------------------------------------------------------ language (sLanguage = en | ja)
	inline bool g_langJa = false;
	inline const char* TR(const char* a_en, const char* a_ja) { return g_langJa ? a_ja : a_en; }
	// texts drawn by SKSE Menu Framework's ImGui (settings page, cut-in caption): Japanese only when its font has the
	// glyphs (the framework's default font has none, "??" was shown). -1 not checked yet, 0 no, 1 yes. The vanilla HUD
	// messages use the game's own fonts and keep following sLanguage
	inline std::atomic<int> g_menuFontJa{ -1 };
	inline bool MenuJa() { return g_langJa && g_menuFontJa.load(std::memory_order_relaxed) != 0; }
	inline const char* TRM(const char* a_en, const char* a_ja) { return MenuJa() ? a_ja : a_en; }

	// ------------------------------------------------------------------ settings
	struct Settings
	{
		bool          enablePlayer = true;
		bool          enableFemaleNPC = true;  // women other than followers
		bool          enableFollower = true;   // female followers (player teammates)
		// 1.1.0: men. The player is tracked whatever the sex (bEnablePlayer); male followers on, other men off by default
		bool          enableMaleFollower = true;
		bool          enableMaleNPC = false;
		// 1.1.0: a man's genitals (TNG / SOS) show only once the piece covering them (slot 52, the body piece) is torn off
		bool          maleGenitalsOnBreak = true;
		bool          enableTear = true;
		float         maxDistance = 4096.0f;
		float         healthStart = 0.75f;  // holes begin below this health fraction
		float         healthFull = 0.15f;   // maximum tearing at/below this
		float         curve = 1.2f;         // >1: slow start, fast end
		float         maxCoverage = 0.40f;  // share of the garment surface torn away at maximum tearing (1.4.0: the hole's upper limit)
		// 1.4.0 (the user, 2026-12-05: "穴の上限と下限"): holes that are always there, also at full health / durability and after
		// mending (a worn look). 0 = none (as before). Never above fMaxCoverage; tearing grows from here up to fMaxCoverage
		float         baseCoverage = 0.0f;
		// 1.4.0: the slots whose pieces get holes (sTearSlots; "all" by default, as before). A piece covering several slots gets
		// holes when any of them is on, as sBreakSlots works for tearing off
		std::uint32_t tearSlotMask = 0xFFFFFFFFu;
		float         noiseFrequency = 0.08f;  // panel frequency (higher = smaller panels)
		float         edgeWidth = 0.08f;
		float         edgeDarkness = 0.85f;
		float         fibre = 0.06f;
		float         regionBias = 0.35f;   // how much sooner breasts / crotch / buttocks / thighs give way
		float         grain = 0.6f;         // 0..1: tears elongated vertically along the weave
		float         fringe = 0.55f;       // 0..1: frayed threads hanging at the rim
		float         grime = 0.6f;         // 0..1: dirt spreading over the remaining cloth as it tears
		float         breastRadius = 10.0f; // landmark blob radii (game units, bind pose)
		float         crotchRadius = 9.0f;
		float         buttRadius = 11.0f;
		float         thighRadius = 9.0f;
		float         underwearStart = 0.7f;  // outfit tear amount at which underwear starts to tear
		bool          enableBreak = true;      // hits can tear a whole piece off (visual only)
		float         breakChance = 0.06f;     // per hit
		float         breakChancePower = 0.13f; // per power-attack hit
		float         breakCooldown = 4.0f;    // seconds between breaks on one actor
		std::uint32_t breakSlotMask = 0;       // built from sBreakSlots
		bool          breakUnderwear = true;   // underwear can go too, once the body piece is gone
		bool          breakHelmet = true;      // helmets (light / heavy armour on the head or hair slot; not hoods or hats of cloth)
		bool          resetRefit = true;       // when the body piece is torn off, drop OBody's ORefit shape for that actor
		bool          cutinPlayer = true;      // cut-in when a piece is torn off the player
		bool          cutinFollower = true;    // ... off a female follower
		bool          cutinFemaleNPC = false;  // ... off another woman
		bool          cutinMalePlayer = true;    // 1.1.0: ... off a male player (bCutinPlayer is the female player's)
		bool          cutinMaleFollower = true;  // ... off a male follower
		bool          cutinMaleNPC = false;      // ... off another man
		float         cutinSlowMo = 0.10f;     // game speed during the cut-in
		int           holeMode = 0;            // (VR port) 0 = by itself, 1 = Community / Open Shaders, 2 = torn copies of the textures (ENB)
		int           texSizePlayer = 2048, texSizeOthers = 1024, texMaxPieces = 32;
		float         vrSlowMo = 0.35f;        // (VR port) game speed for a moment when a piece breaks (1 = no slow motion)
		float         vrSlowMoTime = 0.6f;     // (VR port) .. for this many real seconds
		float         cutinLength = 1.0f;      // timeline scale (1 = about 3.2 s real time)
		float         cutinPartDistance = 42.0f;  // camera distance in front of the torn-off part
		float         cutinFaceDistance = 75.0f;  // ... in front of the face
		float         cutinJiggle = 1.0f;      // bounce strength of the bared part (0 = none)
		bool          cutinExpression = true;  // embarrassed face
		bool          cutinBlush = true;       // blush (needs OBlush + RaceMenu)
		float         cutinBlushStrength = 0.45f;
		bool          wfrHeadFollowsBody = false;  // the player's face gets the body's specular strength (Wet Function Redux misses the head)
		bool          breakEffect = true;      // cloth shreds fly off when a piece is torn off
		float         breakEffectScale = 0.6f;
		float         ripSeconds = 0.6f;
		bool          clothShreds = true;
		float         cutinHitStop = 0.12f;    // seconds the world freezes at the tear before the slow motion
		bool          cutinFlash = true;       // white flash at the tear
		float         cutinFlashStrength = 0.6f;
		bool          cutinLetterbox = true;   // cinematic black bars during the cut-in
		bool          cutinBlur = true;        // radial blur while the camera rushes in
		float         cutinShake = 2.0f;       // camera shake at the tear (game units)
		bool          cutinRandomAngle = true; // a different camera angle each time
		bool          cutinFaceAction = true;  // on the face shot a startled little dip of the head and a tremble
		float         cutinDutch = 10.0f;      // dutch angle on the face shot (degrees)
		bool          cutinSpeedLines = false; // manga speed lines around the face
		bool          cutinCaption = false;    // "きゃっ！" style caption
		bool          cutinVignette = true;    // darkened screen edges on the face shot
		bool          arousalEnable = true;    // onlookers of the other sex who can see the torn clothes get aroused (SLO Aroused NG)
		float         arousalRange = 1500.0f;
		float         arousalPerSec = 0.6f;    // arousal per second at full exposure
		float         arousalOnBreak = 8.0f;   // one-off jump for men who see a piece torn off      // cloth scraps fly off the torn part (the dragon priest's robe-shred burst)       // how long a torn-off piece takes to rip apart before it is gone
		int           cutinJiggleMode = 2;     // 2 torso kick that CBPC turns into a bounce (1 bone offset / 3 draw-time shift: test only)
		float         cutinBounceSpeed = 1.0f; // game speed while the bared part bounces (her own animation stays slow)
		float         cutinExpressionHold = 4.0f;  // seconds the face is kept after the cut-in
		float         cutinCooldown = 15.0f;   // seconds between cut-ins
		float         cutinMaxDistance = 1500.0f;  // only for actors this close to the player
		// the slow motion shrinks the physics' time step to a hundredth (the hit-stop) or a tenth: Havok's character
		// controller misbehaves at such steps as it does at a very high frame rate, and a hit's stagger / push could
		// throw her far (2026-11-23). She is held where the cut-in began (within this many units)
		bool          cutinHold = true;
		float         cutinHoldRadius = 24.0f;
		std::uint32_t underwearSlotMask = 0;  // built from sUnderwearSlots
		bool          scrapEdge = true;       // thin black cloth along every rip, fading into the hole
		float         scrapLength = 0.35f;    // how far it hangs (panel units)
		float         scrapOpacity = 0.7f;    // 1 = solid, lower = sheerer
		float         scrapBrightness = 0.03f;
		float         restoreSeconds = 300.0f;  // out of combat this long after the last new tear -> mended
		bool          restoreOnSleep = true;
		bool          restoreOnlyInInn = true;
		// stage 3 (2026-11-25). OStim NG: while an actor is in a scene (OStimExcitementFaction), no further tearing, no piece
		// torn off, no cut-in, no mending by time; pieces OStim undresses stay remembered and are torn again when put back on.
		// On by default (the user chose it; a scene is not a fight)
		bool          pauseInOStim = true;
		// Acheron: when Acheron defeats a tracked woman (keyword AcheronDefeated), her clothes tear to fAcheronTear and, with
		// bAcheronBreakBody, the body piece is torn off (no cut-in); no cut-in and no mending by time while she is defeated.
		// Off by default (as before); the deploy INI turns it on
		bool          acheronDefeat = true;
		float         acheronTear = 1.0f;
		bool          acheronBreakBody = true;
		// 1.2.0: durability mode (iDamageMode=1). Each worn piece keeps its own durability (per actor and armour, saved in
		// the SKSE co-save); a hit wears down the piece over the body part it landed on, the holes follow that piece's
		// durability on the health curve above, and at 0 the piece tears off. 0 = health mode (1.1.0, the default)
		int           damageMode = 0;
		float         durPerHit = 6.0f;        // durability lost per hit (of 100, times the armour type's factor below)
		float         durPowerMult = 2.0f;     // power attacks
		float         durBlockMult = 0.25f;    // blocked hits
		float         durSpellMult = 1.0f;     // hits without a position (spells, area effects): a random body part
		float         durClothing = 1.0f;      // maximum durability factors (100 x this) by armour type
		float         durLight = 1.5f;
		float         durHeavy = 2.0f;
		bool          repairOnRest = true;     // sleeping / waiting mends (sleeping only at an inn with bRestoreOnlyInInn)
		float         repairPerHour = 0.25f;   // share of the maximum mended per game hour of sleep or wait
		bool          repairAtSmithing = true; // the player's pieces are mended at a grindstone or an armour workbench
		bool          repairOnReequip = true;  // a piece taken off and put on again is mended (the player and followers)
		float         reequipMinSeconds = 2.0f;  // ... when it was off at least this long (real seconds)
		bool          verboseLog = false;   // the 5 s diagnostics in the log
		// cycle forced tear 0/25/50/75/100%/auto. 0 = off (review 2026-11-25: the old default F10 is also Community Shaders'
		// overlay toggle, Auto Physics Reset and Wayfarer here, and never reached TG)
		std::uint32_t debugHotkey = 0;
		// [Test] — unattended visual checks only; all off by default
		bool        testAutoLoad = false;
		std::string testSaveName;
		std::string testOStimScene;  // test: OStim scene id to start in directly (empty = OStim's choice)
		int         testForceStep = -1;
		bool          testThirdPerson = false;
		std::uint32_t testEquipFormID = 0;  // Skyrim.esm armour to put on the player after the test load
		std::string   testEquipExtra;       // "Plugin.esp|0xLocalID" for a second test item
		float         testOpenMenu = 0;     // >0: seconds after the test load to open the SKSE Menu Framework window
		float         testBreakDelay = 0;   // >0: seconds after the test load to break two of the player's pieces
		float         testCutin = 0;        // >0: seconds after the test load to tear the player's body piece off (cut-in)
		float         testReequip = 0;      // >0: seconds after the test load to put a different body outfit on (outfit managers)
		std::uint32_t testReequipFormID = 0;
		std::uint32_t testBurstExplosion = 0;  // test only: detonate this explosion instead of the cloth burst
		std::string   testBurstModels;      // test only: spawn these effect models side by side on a break
		// the woman's under-body mesh (Data\meshes\...). The engine's femalebody here is GT Softbody (its breasts on SMP's
		// own grid bones) while the outfits are 3BA (CBPC's breast bones): through a hole the body moved apart from the
		// cloth (2026-11-23). A 3BA body from the same BodySlide output moves with it. Empty = the esp's FemaleBody_1.nif
		std::string   underBodyFemaleModel;
		// the user, 2026-11-23 ("3BA にして、胸が全部破れたら Softbody"): once nothing covers the chest any more (the body piece
		// torn off, no top of underwear left), the woman's under-body is the game's own body again (GT Softbody here):
		// KKTG_UnderBodySoft (slot 55) is put on, and once its 3D is there the 3BA body part is hidden (no blink)
		bool          underBodySoftWhenBare = false;
		int           testCutinPart = -1;
		int           testFaceShot = -1;     // test only: force the face shot framing (0..3)   // test only: force the cut-in's focus (0 chest, 1 buttocks, -1 from the torn slot)
		float         testOStimDelay = 0;   // >0: seconds after the test load to start an OStim scene with a male NPC
		std::uint32_t testOStimNpc = 0x1A670;  // base NPC spawned when no male is nearby (Mikael)
	} g_settings;

	// Own INI reader: GetPrivateProfile* keeps returning the first-read contents under MO2's virtual file system, which
	// would defeat live tuning. Keys are case-insensitive; values may be decimal or 0x hex.
	struct Ini
	{
		std::unordered_map<std::string, std::string> kv;  // "section.key" lowercase -> value

		explicit Ini(const std::filesystem::path& a_path)
		{
			std::ifstream f(a_path);
			std::string   line, section;
			while (std::getline(f, line)) {
				if (!line.empty() && line.back() == '\r') {
					line.pop_back();
				}
				const auto first = line.find_first_not_of(" \t");
				if (first == std::string::npos || line[first] == ';' || line[first] == '#') {
					continue;
				}
				if (line[first] == '[') {
					const auto end = line.find(']', first);
					section = Lower(line.substr(first + 1, end == std::string::npos ? std::string::npos : end - first - 1));
					continue;
				}
				const auto eq = line.find('=');
				if (eq == std::string::npos) {
					continue;
				}
				auto key = line.substr(first, eq - first);
				key.erase(key.find_last_not_of(" \t") + 1);
				auto val = line.substr(eq + 1);
				val.erase(0, val.find_first_not_of(" \t"));
				val.erase(val.find_last_not_of(" \t") + 1);
				kv[section + "." + Lower(key)] = val;
			}
		}

		static std::string Lower(std::string a_s)
		{
			for (auto& c : a_s) {
				c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
			}
			return a_s;
		}

		const std::string* Find(const char* a_section, const char* a_key) const
		{
			auto it = kv.find(Lower(a_section) + "." + Lower(a_key));
			return it == kv.end() || it->second.empty() ? nullptr : &it->second;
		}

		// like Find, but an empty value is returned too ("key=" written on purpose); nullptr only when the key is missing
		const std::string* Raw(const char* a_section, const char* a_key) const
		{
			auto it = kv.find(Lower(a_section) + "." + Lower(a_key));
			return it == kv.end() ? nullptr : &it->second;
		}

		float F(const char* a_s, const char* a_k, float a_def) const
		{
			auto v = Find(a_s, a_k);
			try {
				return v ? std::stof(*v) : a_def;
			} catch (...) {
				return a_def;
			}
		}

		std::int64_t I(const char* a_s, const char* a_k, std::int64_t a_def) const
		{
			auto v = Find(a_s, a_k);
			try {
				return v ? std::stoll(*v, nullptr, 0) : a_def;
			} catch (...) {
				return a_def;
			}
		}

		bool B(const char* a_s, const char* a_k, bool a_def) const { return I(a_s, a_k, a_def ? 1 : 0) != 0; }

		std::string S(const char* a_s, const char* a_k, const std::string& a_def) const
		{
			auto v = Find(a_s, a_k);
			return v ? *v : a_def;
		}
	};

	// 1.4.0: "all", slot numbers 30..61 and "-N" to leave one out ("all,-46,-47"). Only "-N" given: all but those
	std::uint32_t ParseSlotList(const std::string& a_text)
	{
		std::uint32_t      add = 0, drop = 0;
		bool               all = false, any = false;
		std::stringstream  ss(a_text);
		std::string        tok;
		while (std::getline(ss, tok, ',')) {
			tok.erase(0, tok.find_first_not_of(" \t"));
			tok.erase(tok.find_last_not_of(" \t") + 1);
			if (tok.empty()) {
				continue;
			}
			if (_stricmp(tok.c_str(), "all") == 0) {
				all = any = true;
				continue;
			}
			try {
				const int  n = std::stoi(tok);
				const int  slot = n < 0 ? -n : n;
				if (slot >= 30 && slot <= 61) {
					(n < 0 ? drop : add) |= 1u << (slot - 30);
					any = any || n > 0;
				}
			} catch (...) {
			}
		}
		const std::uint32_t base = all || (!any && drop) ? 0xFFFFFFFFu : 0u;
		return (base | add) & ~drop;
	}

	// 1.4.0: the shortest of "all", "all,-a,-b" and "a,b,c" (written by the menu)
	std::string SlotListText(std::uint32_t a_mask, bool a_allowAll)
	{
		if (a_allowAll && a_mask == 0xFFFFFFFFu) {
			return "all";
		}
		std::string on, off;
		int         nOff = 0;
		for (int slot = 30; slot <= 61; ++slot) {
			const bool set = (a_mask >> (slot - 30)) & 1u;
			auto&      s = set ? on : off;
			s += (s.empty() ? "" : ",") + std::string(set ? "" : "-") + std::to_string(slot);
			nOff += set ? 0 : 1;
		}
		return a_allowAll && nOff <= 8 ? "all," + off : on;
	}

	void LoadSettings()
	{
		const Ini ini(std::filesystem::absolute(L"Data\\SKSE\\Plugins\\KSAB.ini"));
		auto&     s = g_settings;
		const char* G = "General";
		s.enablePlayer = ini.B(G, "bEnablePlayer", s.enablePlayer);
		s.enableFemaleNPC = ini.B(G, "bEnableFemaleNPC", s.enableFemaleNPC);
		s.enableFollower = ini.B(G, "bEnableFollower", s.enableFollower);
		s.enableMaleFollower = ini.B(G, "bEnableMaleFollower", s.enableMaleFollower);
		s.enableMaleNPC = ini.B(G, "bEnableMaleNPC", s.enableMaleNPC);
		s.maleGenitalsOnBreak = ini.B(G, "bMaleGenitalsOnBreak", s.maleGenitalsOnBreak);
		s.enableTear = ini.B(G, "bEnableTear", s.enableTear);
		s.maxDistance = ini.F(G, "fMaxDistance", s.maxDistance);
		s.healthStart = ini.F(G, "fHealthStart", s.healthStart);
		s.healthFull = ini.F(G, "fHealthFull", s.healthFull);
		s.curve = ini.F(G, "fCurve", s.curve);
		s.maxCoverage = std::clamp(ini.F(G, "fMaxCoverage", s.maxCoverage), 0.0f, 0.79f);
		s.baseCoverage = std::clamp(ini.F(G, "fBaseCoverage", s.baseCoverage), 0.0f, s.maxCoverage);
		s.tearSlotMask = ParseSlotList(ini.S(G, "sTearSlots", "all"));
		s.noiseFrequency = ini.F(G, "fNoiseFrequency", s.noiseFrequency);
		s.edgeWidth = ini.F(G, "fEdgeWidth", s.edgeWidth);
		s.edgeDarkness = ini.F(G, "fEdgeDarkness", s.edgeDarkness);
		s.fibre = ini.F(G, "fFibre", s.fibre);
		s.regionBias = ini.F(G, "fRegionBias", s.regionBias);
		s.grain = ini.F(G, "fGrain", s.grain);
		s.fringe = ini.F(G, "fFringe", s.fringe);
		s.grime = ini.F(G, "fGrime", s.grime);
		s.breastRadius = ini.F(G, "fBreastRadius", s.breastRadius);
		s.crotchRadius = ini.F(G, "fCrotchRadius", s.crotchRadius);
		s.buttRadius = ini.F(G, "fButtRadius", s.buttRadius);
		s.thighRadius = ini.F(G, "fThighRadius", s.thighRadius);
		s.underwearStart = ini.F(G, "fUnderwearStart", s.underwearStart);
		s.enableBreak = ini.B(G, "bEnableBreak", s.enableBreak);
		s.breakChance = ini.F(G, "fBreakChance", s.breakChance);
		s.breakChancePower = ini.F(G, "fBreakChancePower", s.breakChancePower);
		s.breakCooldown = ini.F(G, "fBreakCooldown", s.breakCooldown);
		s.breakUnderwear = ini.B(G, "bBreakUnderwear", s.breakUnderwear);
		s.breakHelmet = ini.B(G, "bBreakHelmet", s.breakHelmet);
		s.resetRefit = ini.B(G, "bResetRefitOnBreak", s.resetRefit);
		s.cutinPlayer = ini.B(G, "bCutinPlayer", s.cutinPlayer);
		s.cutinFollower = ini.B(G, "bCutinFollower", s.cutinFollower);
		s.cutinFemaleNPC = ini.B(G, "bCutinFemaleNPC", s.cutinFemaleNPC);
		s.cutinMalePlayer = ini.B(G, "bCutinMalePlayer", s.cutinMalePlayer);
		s.cutinMaleFollower = ini.B(G, "bCutinMaleFollower", s.cutinMaleFollower);
		s.cutinMaleNPC = ini.B(G, "bCutinMaleNPC", s.cutinMaleNPC);
		s.cutinSlowMo = ini.F(G, "fCutinSlowMo", s.cutinSlowMo);
		s.holeMode = ini.I(G, "iHoleMode", s.holeMode);
		s.texSizePlayer = ini.I(G, "iTexSizePlayer", s.texSizePlayer);
		s.texSizeOthers = ini.I(G, "iTexSizeOthers", s.texSizeOthers);
		s.texMaxPieces = ini.I(G, "iTexMaxPieces", s.texMaxPieces);
		s.vrSlowMo = ini.F(G, "fVRSlowMo", s.vrSlowMo);
		s.vrSlowMoTime = ini.F(G, "fVRSlowMoTime", s.vrSlowMoTime);
		s.cutinLength = ini.F(G, "fCutinLength", s.cutinLength);
		s.cutinPartDistance = ini.F(G, "fCutinPartDistance", s.cutinPartDistance);
		s.cutinFaceDistance = ini.F(G, "fCutinFaceDistance", s.cutinFaceDistance);
		s.cutinJiggle = ini.F(G, "fCutinJiggle", s.cutinJiggle);
		s.cutinBounceSpeed = ini.F(G, "fCutinBounceSpeed", s.cutinBounceSpeed);
		s.cutinExpression = ini.B(G, "bCutinExpression", s.cutinExpression);
		s.cutinBlush = ini.B(G, "bCutinBlush", s.cutinBlush);
		s.breakEffect = ini.B(G, "bBreakEffect", s.breakEffect);
		s.breakEffectScale = ini.F(G, "fBreakEffectScale", s.breakEffectScale);
		s.ripSeconds = ini.F(G, "fRipSeconds", s.ripSeconds);
		s.clothShreds = ini.B(G, "bClothShreds", s.clothShreds);
		s.cutinHitStop = ini.F(G, "fCutinHitStop", s.cutinHitStop);
		s.cutinFlash = ini.B(G, "bCutinFlash", s.cutinFlash);
		s.cutinFlashStrength = ini.F(G, "fCutinFlashStrength", s.cutinFlashStrength);
		s.cutinLetterbox = ini.B(G, "bCutinLetterbox", s.cutinLetterbox);
		s.cutinBlur = ini.B(G, "bCutinBlur", s.cutinBlur);
		s.cutinShake = ini.F(G, "fCutinShake", s.cutinShake);
		s.cutinRandomAngle = ini.B(G, "bCutinRandomAngle", s.cutinRandomAngle);
		s.cutinFaceAction = ini.B(G, "bCutinFaceAction", s.cutinFaceAction);
		s.cutinDutch = ini.F(G, "fCutinDutch", s.cutinDutch);
		s.cutinSpeedLines = ini.B(G, "bCutinSpeedLines", s.cutinSpeedLines);
		s.cutinCaption = ini.B(G, "bCutinCaption", s.cutinCaption);
		s.cutinVignette = ini.B(G, "bCutinVignette", s.cutinVignette);
		s.arousalEnable = ini.B(G, "bArousal", s.arousalEnable);
		s.arousalRange = ini.F(G, "fArousalRange", s.arousalRange);
		s.arousalPerSec = ini.F(G, "fArousalPerSec", s.arousalPerSec);
		s.arousalOnBreak = ini.F(G, "fArousalOnBreak", s.arousalOnBreak);
		s.cutinBlushStrength = ini.F(G, "fCutinBlushStrength", s.cutinBlushStrength);
		s.wfrHeadFollowsBody = ini.B(G, "bWfrHeadFollowsBody", s.wfrHeadFollowsBody);
		s.cutinExpressionHold = ini.F(G, "fCutinExpressionHold", s.cutinExpressionHold);
		s.cutinCooldown = ini.F(G, "fCutinCooldown", s.cutinCooldown);
		s.cutinMaxDistance = ini.F(G, "fCutinMaxDistance", s.cutinMaxDistance);
		s.cutinHold = ini.B(G, "bCutinHold", s.cutinHold);
		s.cutinHoldRadius = ini.F(G, "fCutinHoldRadius", s.cutinHoldRadius);
		s.breakSlotMask = 0;
		{
			std::stringstream ss(ini.S(G, "sBreakSlots", "32,33,34,37,38,49,53,54"));
			std::string       tok;
			while (std::getline(ss, tok, ',')) {
				try {
					const int slot = std::stoi(tok);
					if (slot >= 30 && slot <= 61) {
						s.breakSlotMask |= 1u << (slot - 30);
					}
				} catch (...) {
				}
			}
		}
		{
			s.underwearSlotMask = 0;
			std::stringstream ss(ini.S(G, "sUnderwearSlots", "52,56"));
			std::string       tok;
			while (std::getline(ss, tok, ',')) {
				try {
					const int slot = std::stoi(tok);
					if (slot >= 30 && slot <= 61) {
						s.underwearSlotMask |= 1u << (slot - 30);
					}
				} catch (...) {
				}
			}
		}
		s.scrapEdge = ini.B(G, "bScrapEdge", s.scrapEdge);
		s.scrapLength = ini.F(G, "fScrapLength", s.scrapLength);
		s.scrapOpacity = ini.F(G, "fScrapOpacity", s.scrapOpacity);
		s.scrapBrightness = ini.F(G, "fScrapBrightness", s.scrapBrightness);
		s.restoreSeconds = ini.F(G, "fRestoreSeconds", s.restoreSeconds);
		s.restoreOnSleep = ini.B(G, "bRestoreOnSleep", s.restoreOnSleep);
		s.restoreOnlyInInn = ini.B(G, "bRestoreOnlyInInn", s.restoreOnlyInInn);
		s.pauseInOStim = ini.B(G, "bPauseInOStim", s.pauseInOStim);
		s.acheronDefeat = ini.B(G, "bAcheronDefeat", s.acheronDefeat);
		s.acheronTear = std::clamp(ini.F(G, "fAcheronTear", s.acheronTear), 0.0f, 1.0f);
		s.acheronBreakBody = ini.B(G, "bAcheronBreakBody", s.acheronBreakBody);
		s.damageMode = static_cast<int>(std::clamp<std::int64_t>(ini.I(G, "iDamageMode", s.damageMode), 0, 1));
		s.durPerHit = std::max(0.0f, ini.F(G, "fDurabilityPerHit", s.durPerHit));
		s.durPowerMult = std::max(0.0f, ini.F(G, "fDurabilityPowerMult", s.durPowerMult));
		s.durBlockMult = std::max(0.0f, ini.F(G, "fDurabilityBlockMult", s.durBlockMult));
		s.durSpellMult = std::max(0.0f, ini.F(G, "fDurabilitySpellMult", s.durSpellMult));
		s.durClothing = std::max(0.1f, ini.F(G, "fDurabilityClothing", s.durClothing));
		s.durLight = std::max(0.1f, ini.F(G, "fDurabilityLight", s.durLight));
		s.durHeavy = std::max(0.1f, ini.F(G, "fDurabilityHeavy", s.durHeavy));
		s.repairOnRest = ini.B(G, "bRepairOnRest", s.repairOnRest);
		s.repairPerHour = std::max(0.0f, ini.F(G, "fRepairPerHour", s.repairPerHour));
		s.repairAtSmithing = ini.B(G, "bRepairAtSmithing", s.repairAtSmithing);
		s.repairOnReequip = ini.B(G, "bRepairOnReequip", s.repairOnReequip);
		s.reequipMinSeconds = std::max(0.0f, ini.F(G, "fReequipMinSeconds", s.reequipMinSeconds));
		s.verboseLog = ini.B(G, "bVerboseLog", s.verboseLog);
		g_langJa = Ini::Lower(ini.S(G, "sLanguage", "en")) == "ja";
		// review 2026-11-25: "sUnderBodyFemaleModel=" (empty) or "none" = the esp's body (the game's own, GT Softbody here), as
		// NOTES_UNDERBODY.md says; before, an empty value fell back to the 3BA copy. A missing key keeps the 3BA default
		if (auto v = ini.Raw(G, "sUnderBodyFemaleModel")) {
			s.underBodyFemaleModel = _stricmp(v->c_str(), "none") == 0 ? std::string{} : *v;
		}
		s.underBodySoftWhenBare = ini.B(G, "bUnderBodySoftWhenBare", s.underBodySoftWhenBare);
		s.debugHotkey = static_cast<std::uint32_t>(ini.I(G, "iDebugHotkey", s.debugHotkey));
		if (s.testAutoLoad || s.testForceStep >= 0 || s.testThirdPerson) {
			Log("TEST MODE: autoLoad={} save='{}' forceStep={} thirdPerson={}", s.testAutoLoad, s.testSaveName, s.testForceStep,
				s.testThirdPerson);
		}
		Log("settings (1.2.0): damageMode={} ({}) perHit={} power x{} block x{} spell x{} max clothing/light/heavy x{}/{}/{} repair rest={} ({}/h) smithing={} reequip={} ({}s)",
			s.damageMode, s.damageMode == 1 ? "durability" : "health", s.durPerHit, s.durPowerMult, s.durBlockMult, s.durSpellMult, s.durClothing,
			s.durLight, s.durHeavy, s.repairOnRest, s.repairPerHour, s.repairAtSmithing, s.repairOnReequip, s.reequipMinSeconds);
		Log("settings (1.4.0): holes {}..{} (base..upper), tear slots {}, break slots {}, helmets={} underwear={}", s.baseCoverage,
			s.maxCoverage, SlotListText(s.tearSlotMask, true), SlotListText(s.breakSlotMask, false), s.breakHelmet, s.breakUnderwear);
		Log("settings (men): maleFollower={} maleNPC={} genitalsOnBreak={} cutin player/follower/NPC={}/{}/{}", s.enableMaleFollower,
			s.enableMaleNPC, s.maleGenitalsOnBreak, s.cutinMalePlayer, s.cutinMaleFollower, s.cutinMaleNPC);
		Log("settings: player={} femaleNPC={} tear={} dist={} health={}..{} curve={} maxCoverage={} freq={} edge={}/{} fibre={} restore={}s sleep={} innOnly={} debugKey=0x{:X}",
			s.enablePlayer, s.enableFemaleNPC, s.enableTear, s.maxDistance, s.healthStart, s.healthFull, s.curve, s.maxCoverage,
			s.noiseFrequency, s.edgeWidth, s.edgeDarkness, s.fibre, s.restoreSeconds, s.restoreOnSleep, s.restoreOnlyInInn,
			s.debugHotkey);
	}

	// ------------------------------------------------------------------ render-side snapshot
	struct TearCB
	{
		float params[4];  // threshold, frequency, edge width, edge darkness
		float seed[4];    // xyz offset, fine edge detail
		float style[4];   // region bias, vertical grain, thread fringe, grime x amount
		float breast[4];  // |x| y z radius (bind pose); radius 0 = unknown
		float butt[4];
		float crotch[4];
		float thigh[4];
		float scrap[4];   // chance per rip, length, opacity, brightness
		float blush[4];   // face draws only: blush strength, hatch-line strength, body specular strength (WFR), unused
	};
	static_assert(sizeof(TearCB) == 144);

	struct Snapshot
	{
		// A piece being torn off "rips away": its tear threshold climbs from thrFrom to thrTo over dur seconds (real time),
		// worked out per draw so it animates every frame although the snapshot is rebuilt only every 200 ms.
		struct Entry
		{
			TearCB                                cb{};
			std::chrono::steady_clock::time_point ripStart{};
			float                                 ripDur = 0.0f;
			float                                 thrFrom = 0.0f, thrTo = 0.0f;
		};
		std::unordered_map<const RE::BSGeometry*, Entry> map;
		std::vector<RE::NiPointer<RE::BSGeometry>>        keep;  // pins the geometries so a pointer is never reused while listed
	};

	std::atomic<std::shared_ptr<const Snapshot>> g_snapshot;
	std::atomic<std::uint64_t>                   g_tornDraws{ 0 };
	std::atomic<std::uint64_t>                   g_allDraws{ 0 };
	std::atomic<std::uint64_t>                   g_foreignB13Draws{ 0 };  // draws whose b13 another mod bound (Bottled Shaders' Fur Shells)

	// (VR port) b13 is the game's own VRValues in VR (stereo on, the eyes' offsets); b11 is free there
	inline UINT TearSlot()
	{
		static const UINT s = REL::Module::IsVR() ? 11u : 13u;
		return s;
	}

	ID3D11Buffer* g_cbZero = nullptr;
	ID3D11Buffer* g_cbDyn = nullptr;
	bool          g_d3dFailed = false;

	bool EnsureBuffers()
	{
		if (g_cbZero && g_cbDyn) {
			return true;
		}
		if (g_d3dFailed) {
			return false;
		}
		auto device = reinterpret_cast<ID3D11Device*>(RE::BSGraphics::Renderer::GetDevice());
		if (!device) {
			return false;
		}
		D3D11_BUFFER_DESC desc{};
		desc.ByteWidth = sizeof(TearCB);
		desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;

		TearCB                 zero{};
		D3D11_SUBRESOURCE_DATA init{ &zero, 0, 0 };
		desc.Usage = D3D11_USAGE_IMMUTABLE;
		if (FAILED(device->CreateBuffer(&desc, &init, &g_cbZero))) {
			g_d3dFailed = true;
		}
		desc.Usage = D3D11_USAGE_DYNAMIC;
		desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
		if (!g_d3dFailed && FAILED(device->CreateBuffer(&desc, nullptr, &g_cbDyn))) {
			g_d3dFailed = true;
		}
		Log("d3d: constant buffer creation {}", g_d3dFailed ? "FAILED" : "ok");
		return !g_d3dFailed;
	}

	namespace Cutin { inline void RenderTick(); }

#include "TexTear.h"

	// One instance per shader class (lighting pass, and utility = depth pre-pass / shadow maps): each keeps its own original.
	template <int Tag>
	struct SetupGeometryHook
	{
		static void thunk(RE::BSShader* a_this, RE::BSRenderPass* a_pass, std::uint32_t a_flags)
		{
			Cutin::RenderTick();  // cut-in bounce, once per frame before the first draw reads the bones
			auto rd = RE::BSGraphics::Renderer::GetRendererDataSingleton();
			auto ctx = rd ? reinterpret_cast<ID3D11DeviceContext*>(rd->context) : nullptr;
			// 1.2.0: Bottled Shaders' Fur Shells bind their own buffer to b13 for fur-shell draws (and leave it bound after).
			// b13 is emptied before the original runs; if something binds it during this draw, that draw is left alone
			// (its shader permutation has no KSAB part). KSAB's hook is installed last (kDataLoaded), so it is the outermost.
			if (ctx && g_cbZero && !TexTear::g_on) {
				ID3D11Buffer* none = nullptr;
				ctx->PSSetConstantBuffers(TearSlot(), 1, &none);
			}
			func(a_this, a_pass, a_flags);
			if (!ctx || (!TexTear::g_on && !EnsureBuffers())) {
				return;
			}
			if (!TexTear::g_on) {
				ID3D11Buffer* bound = nullptr;
				ctx->PSGetConstantBuffers(TearSlot(), 1, &bound);
				if (bound) {
					const bool ours = bound == g_cbZero || bound == g_cbDyn;
					bound->Release();
					if (!ours) {
						g_foreignB13Draws.fetch_add(1, std::memory_order_relaxed);
						return;
					}
				}
			}
			g_allDraws.fetch_add(1, std::memory_order_relaxed);
			const TearCB* data = nullptr;
			TearCB        rip;
			if (a_pass && a_pass->geometry) {
				auto snap = g_snapshot.load(std::memory_order_acquire);
				if (snap && !snap->map.empty()) {
					if (auto it = snap->map.find(a_pass->geometry); it != snap->map.end()) {
						const auto& e = it->second;
						data = &e.cb;
						if (e.ripDur > 0.0f) {
							float k = std::chrono::duration<float>(std::chrono::steady_clock::now() - e.ripStart).count() / e.ripDur;
							k = std::clamp(k, 0.0f, 1.0f);
							k = 1.0f - (1.0f - k) * (1.0f - k);  // fast start, easing out
							rip = e.cb;
							rip.params[0] = e.thrFrom + (e.thrTo - e.thrFrom) * k;
							data = &rip;
						}
					}
				}
				if (TexTear::g_on) {
					if (data) {
						TexTear::Draw(ctx, a_pass->geometry, *data);
					}
					return;
				}
				if (data) {
					D3D11_MAPPED_SUBRESOURCE ms{};
					if (SUCCEEDED(ctx->Map(g_cbDyn, 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
						std::memcpy(ms.pData, data, sizeof(TearCB));
						ctx->Unmap(g_cbDyn, 0);
						ctx->PSSetConstantBuffers(TearSlot(), 1, &g_cbDyn);
						g_tornDraws.fetch_add(1, std::memory_order_relaxed);
						return;
					}
				}
			}
			if (!TexTear::g_on) {
				ctx->PSSetConstantBuffers(TearSlot(), 1, &g_cbZero);
			}
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};

	// diagnostics: is our b13 still bound after the draw, and which pixel technique do torn draws use?
	std::atomic<std::uint64_t> g_diagChecked{ 0 };
	std::atomic<std::uint64_t> g_diagOverwritten{ 0 };
	std::atomic<std::uint32_t> g_diagLastPixelTech{ 0 };
	std::atomic<std::uint32_t> g_diagLastRawTech{ 0 };

	struct RestoreGeometryHook
	{
		static void thunk(RE::BSShader* a_this, RE::BSRenderPass* a_pass, std::uint32_t a_flags)
		{
			if (a_pass && a_pass->geometry && g_cbDyn) {
				auto snap = g_snapshot.load(std::memory_order_acquire);
				if (snap && snap->map.contains(a_pass->geometry)) {
					auto          rd = RE::BSGraphics::Renderer::GetRendererDataSingleton();
					auto          ctx = rd ? reinterpret_cast<ID3D11DeviceContext*>(rd->context) : nullptr;
					ID3D11Buffer* bound = nullptr;
					if (ctx) {
						ctx->PSGetConstantBuffers(TearSlot(), 1, &bound);
						g_diagChecked.fetch_add(1, std::memory_order_relaxed);
						if (bound != g_cbDyn) {
							g_diagOverwritten.fetch_add(1, std::memory_order_relaxed);
						}
						if (bound) {
							bound->Release();
						}
					}
					auto ls = static_cast<RE::BSLightingShader*>(a_this);
					g_diagLastRawTech = ls->currentRawTechnique;
					g_diagLastPixelTech = RE::BSLightingShader::GetPixelTechnique(ls->currentRawTechnique);
				}
			}
			TexTear::AfterDraw();  // before the original: undone in the reverse order of the set-up, other hooks included
			func(a_this, a_pass, a_flags);
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};

	struct RestoreUtilityHook  // (texture mode) the same for the depth and shadow passes
	{
		static void thunk(RE::BSShader* a_this, RE::BSRenderPass* a_pass, std::uint32_t a_flags)
		{
			TexTear::AfterDraw();
			func(a_this, a_pass, a_flags);
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};

	void InstallHooks()
	{
		REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_BSLightingShader[0] };
		SetupGeometryHook<0>::func = vtbl.write_vfunc(0x6, SetupGeometryHook<0>::thunk);
		RestoreGeometryHook::func = vtbl.write_vfunc(0x7, RestoreGeometryHook::thunk);
		REL::Relocation<std::uintptr_t> utilVtbl{ RE::VTABLE_BSUtilityShader[0] };
		SetupGeometryHook<1>::func = utilVtbl.write_vfunc(0x6, SetupGeometryHook<1>::thunk);
		if (TexTear::g_on) {
			RestoreUtilityHook::func = utilVtbl.write_vfunc(0x7, RestoreUtilityHook::thunk);
		}
		Log("hooks installed: BSLightingShader::SetupGeometry/RestoreGeometry, BSUtilityShader::SetupGeometry");
	}

	// ------------------------------------------------------------------ per-actor state (main thread only)
	using Clock = std::chrono::steady_clock;

	struct ActorState
	{
		float                          amount = 0.0f;  // 0..1, latched: only grows until mended
		Clock::time_point              lastRise{};
		std::unordered_set<RE::FormID> broken;           // armour shown as torn off (stats unchanged) until mended
		Clock::time_point              lastBreak{};
		bool                           unbreak = false;  // mend requested: show the broken items again
		Clock::time_point              reshapeAt{};
		struct HeadPiece
		{
			RE::NiPointer<RE::BSGeometry> geo;
			int                           slot = -1;  // -1: it was culled; else the dismember partition switched on
		};
		std::vector<HeadPiece>         hairShown;  // head part pieces shown while a helmet is torn off (hidden again when mended)
		bool                           hairDumped = false;
		bool                           inScene = false;   // in an OStim scene at the last update (bPauseInOStim)
		Clock::time_point              sceneSince{};
		Clock::time_point              sceneEnd{};   // OStim puts the clothes back on a moment after the scene ends
		bool                           defeated = false;  // defeated by Acheron at the last update (bAcheronDefeat)
		std::unordered_map<RE::FormID, Clock::time_point> ripStart;  // torn-off pieces still ripping apart on screen      // when set: drop OBody's refit again then (it re-applies on equip changes)
	};

	std::unordered_map<RE::FormID, ActorState> g_states;

	// ------------------------------------------------------------------ 1.2.0: durability per actor and armour
	// Durability is kept per actor and base armour (two of the same item share it), 0..1 of that piece's maximum; a piece
	// at full durability has no entry. Written on the main thread, read by Papyrus (VM threads), saved in the SKSE co-save.
	bool DurabilityMode() { return g_settings.damageMode == 1; }

	std::mutex                               g_durLock;
	std::unordered_map<std::uint64_t, float> g_dur;
	constexpr std::size_t                    kDurMaxEntries = 4000;

	constexpr std::uint64_t DurKey(RE::FormID a_actor, RE::FormID a_armo) { return (std::uint64_t(a_actor) << 32) | a_armo; }

	float DurGet(RE::FormID a_actor, RE::FormID a_armo)
	{
		std::scoped_lock l(g_durLock);
		auto it = g_dur.find(DurKey(a_actor, a_armo));
		return it == g_dur.end() ? 1.0f : it->second;
	}

	void DurSet(RE::FormID a_actor, RE::FormID a_armo, float a_value)
	{
		std::scoped_lock l(g_durLock);
		const auto key = DurKey(a_actor, a_armo);
		a_value = std::clamp(a_value, 0.0f, 1.0f);
		if (a_value >= 0.9999f) {
			g_dur.erase(key);
			return;
		}
		if (g_dur.size() >= kDurMaxEntries && !g_dur.contains(key)) {
			g_dur.erase(g_dur.begin());  // a cap, so the co-save cannot grow without end (one entry is dropped, i.e. mended)
		}
		g_dur[key] = a_value;
	}

	// mends every entry of one actor (0 = everyone); returns how many there were
	std::size_t DurMendActor(RE::FormID a_actor)
	{
		std::scoped_lock l(g_durLock);
		return std::erase_if(g_dur, [a_actor](const auto& a_kv) { return a_actor == 0 || (a_kv.first >> 32) == a_actor; });
	}

	// maximum durability factor by armour type: clothing / light / heavy
	float DurScale(const RE::TESObjectARMO* a_armo)
	{
		using T = RE::BGSBipedObjectForm::ArmorType;
		const auto& s = g_settings;
		switch (a_armo ? a_armo->GetArmorType() : T::kClothing) {
		case T::kLightArmor:
			return s.durLight;
		case T::kHeavyArmor:
			return s.durHeavy;
		default:
			return s.durClothing;
		}
	}

	bool BodyPieceBroken(const ActorState& a_st)
	{
		for (auto id : a_st.broken) {
			auto armo = RE::TESForm::LookupByID<RE::TESObjectARMO>(id);
			if (armo && (armo->bipedModelData.bipedObjectSlots.underlying() & (1u << 2))) {
				return true;
			}
		}
		return false;
	}
	std::atomic<int>                           g_debugStep{ -1 };  // -1 auto, 0..4 = 0/25/50/75/100%
	std::atomic<bool>                          g_mendAll{ false };
	std::atomic<bool>                          g_taskPending{ false };
	Clock::time_point                          g_lastStats{};

	float HealthFraction(RE::Actor* a_actor)
	{
		auto avo = a_actor->AsActorValueOwner();
		// 1.2.1 (Nexus report): the maximum includes the temporary modifier. Survival mods lower the maximum with a negative
		// temporary modifier (cold, hunger), and measured against the permanent value alone the clothes tore at full health.
		// A Fortify Health potion raises it the same way (full health stays 1); enchantments and abilities are in the
		// permanent value already
		const float maxHp = avo->GetPermanentActorValue(RE::ActorValue::kHealth) +
		                    a_actor->GetActorValueModifier(RE::ACTOR_VALUE_MODIFIER::kTemporary, RE::ActorValue::kHealth);
		if (maxHp <= 0.0f) {
			return 1.0f;
		}
		return std::clamp(avo->GetActorValue(RE::ActorValue::kHealth) / maxHp, 0.0f, 1.0f);
	}

	// Torn-area share for each panel threshold of the "torn panels" shader (tools/panel_cdf.py, Monte-Carlo, edge width
	// 0.08, no region bias). Inverting it makes "amount" scale the torn area roughly linearly.
	float ThresholdForCoverage(float a_cov)
	{
		static constexpr std::array<std::pair<float, float>, 11> kTable{ { { 0.000f, 0.00f }, { 0.093f, 0.05f }, { 0.185f, 0.10f },
			{ 0.269f, 0.15f }, { 0.346f, 0.20f }, { 0.420f, 0.25f }, { 0.493f, 0.30f }, { 0.553f, 0.35f }, { 0.609f, 0.40f },
			{ 0.710f, 0.50f }, { 0.791f, 0.60f } } };
		a_cov = std::clamp(a_cov, 0.0f, 0.79f);
		for (std::size_t i = 1; i < kTable.size(); ++i) {
			if (a_cov <= kTable[i].first) {
				const auto [c0, t0] = kTable[i - 1];
				const auto [c1, t1] = kTable[i];
				return t0 + (t1 - t0) * (a_cov - c0) / (c1 - c0);
			}
		}
		return kTable.back().second;
	}
	float TargetAmount(float a_hp)
	{
		const auto& s = g_settings;
		if (a_hp >= s.healthStart) {
			return 0.0f;
		}
		const float t = std::clamp((s.healthStart - a_hp) / std::max(s.healthStart - s.healthFull, 0.01f), 0.0f, 1.0f);
		return std::pow(t, s.curve);
	}

	// 1.4.0: the torn share of the surface for a tear amount 0..1: from the always-there holes (fBaseCoverage) at 0 up to
	// the upper limit (fMaxCoverage) at 1
	float CoverageFor(float a_amount)
	{
		const auto& s = g_settings;
		const float hi = std::clamp(s.maxCoverage, 0.0f, 0.79f);
		const float lo = std::clamp(s.baseCoverage, 0.0f, hi);
		return lo + (hi - lo) * std::clamp(a_amount, 0.0f, 1.0f);
	}

	// 1.4.0: holes always there (fBaseCoverage above 0, tearing on)
	bool BaseHoles() { return g_settings.enableTear && g_settings.baseCoverage > 0.0f && g_settings.maxCoverage > 0.0f; }

	// 1.4.0: sTearSlots: a piece gets holes when any of its slots is on
	bool TearSlotOn(const RE::TESObjectARMO* a_armo)
	{
		return a_armo && (a_armo->bipedModelData.bipedObjectSlots.underlying() & g_settings.tearSlotMask) != 0;
	}

	bool IsTracked(RE::Actor* a_actor, RE::PlayerCharacter* a_player)
	{
		if (!a_actor || !a_actor->Is3DLoaded()) {
			return false;
		}
		if (a_actor == a_player) {
			return g_settings.enablePlayer;
		}
		if (a_actor->IsChild()) {
			return false;
		}
		auto base = a_actor->GetActorBase();
		if (!base) {
			return false;
		}
		// followers (player teammates) and everyone else have separate switches, for women and (1.1.0) for men
		const bool mate = a_actor->IsPlayerTeammate();
		const auto sex = base->GetSex();
		const bool on = sex == RE::SEX::kFemale ? (mate ? g_settings.enableFollower : g_settings.enableFemaleNPC) :
		                sex == RE::SEX::kMale   ? (mate ? g_settings.enableMaleFollower : g_settings.enableMaleNPC) :
		                                          false;
		if (!on) {
			return false;
		}
		return a_actor->GetPosition().GetDistance(a_player->GetPosition()) <= g_settings.maxDistance;
	}

	bool IsMale(RE::Actor* a_actor)
	{
		auto base = a_actor ? a_actor->GetActorBase() : nullptr;
		return base && base->GetSex() == RE::SEX::kMale;
	}

	// 1.1.0: a genital item (SOS's schlongs and the like): a non-playable armour on slot 52 only. Part of the body, never
	// torn or torn off as underwear
	bool IsGenitalItem(const RE::TESObjectARMO* a_armo)
	{
		return a_armo && a_armo->bipedModelData.bipedObjectSlots.underlying() == (1u << 22) &&
		       (a_armo->formFlags & RE::TESObjectARMO::RecordFlags::kNonPlayable) != 0;
	}

	// Underwear: an armour that does not cover the body slot (32) and covers only slots from the underwear list.
	bool IsUnderwear(RE::TESObjectARMO* a_armo)
	{
		if (!a_armo || g_settings.underwearSlotMask == 0 || IsGenitalItem(a_armo)) {
			return false;
		}
		const auto mask = static_cast<std::uint32_t>(a_armo->bipedModelData.bipedObjectSlots.underlying());
		return mask != 0 && (mask & (1u << 2)) == 0 && (mask & ~g_settings.underwearSlotMask) == 0;
	}

	RE::TESObjectARMO* UnderBodySoftArmor();
	bool               IsGenitalCarrier(const RE::TESForm* a_item);

	struct ArmourGeo
	{
		RE::BSGeometry*    geo = nullptr;
		bool               underwear = false;
		RE::TESObjectARMO* armo = nullptr;  // 1.2.0: the piece it belongs to (durability mode)
	};

	void CollectArmourGeometry(RE::Actor* a_actor, std::vector<ArmourGeo>& a_out)
	{
		const auto& biped = a_actor->GetBiped(false);
		if (!biped) {
			return;
		}
		auto                                 skin = a_actor->GetSkin();
		std::unordered_set<RE::NiAVObject*> seen;
		for (std::uint32_t i = 0; i < RE::BIPED_OBJECTS::kEditorTotal; ++i) {
			if (i == RE::BIPED_OBJECTS::kHair || i == RE::BIPED_OBJECTS::kLongHair) {
				continue;
			}
			auto& obj = biped->objects[i];
			if (!obj.item || !obj.partClone || obj.item->GetFormType() != RE::FormType::Armor || obj.item == skin || obj.item == UnderBodySoftArmor() ||
				IsGenitalCarrier(obj.item) || IsGenitalItem(obj.item->As<RE::TESObjectARMO>()) || !TearSlotOn(obj.item->As<RE::TESObjectARMO>())) {
				continue;  // 1.4.0: and the pieces sTearSlots leaves out
			}
			auto root = obj.partClone.get();
			if (!seen.insert(root).second) {
				continue;
			}
			auto       armo = obj.item->As<RE::TESObjectARMO>();
			const bool underwear = IsUnderwear(armo);
			RE::BSVisit::TraverseScenegraphGeometries(root, [&](RE::BSGeometry* a_geo) {
				auto prop = a_geo->GetGeometryRuntimeData().shaderProperty.get();
				auto lsp = prop ? netimmerse_cast<RE::BSLightingShaderProperty*>(prop) : nullptr;
				if (!lsp || !lsp->material) {
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				using F = RE::BSShaderMaterial::Feature;
				switch (lsp->material->GetFeature()) {
				case F::kFaceGen:
				case F::kFaceGenRGBTint:  // skin-tint: the body that ships inside the outfit nif
				case F::kHairTint:
				case F::kEye:
					return RE::BSVisit::BSVisitControl::kContinue;
				default:
					break;
				}
				a_out.push_back({ a_geo, underwear, armo });
				return RE::BSVisit::BSVisitControl::kContinue;
			});
		}
	}

	// ------------------------------------------------------------------ under-body
	// Outfits that ship without a body under the cloth would show the world through a hole. For a torn actor wearing one,
	// the biped hook below also attaches the actor's own naked-body addon, cloned onto a spare slot so it does not
	// displace the outfit. Shared with loader threads, hence the lock.
	std::mutex                                                 g_ubLock;
	std::unordered_set<RE::FormID>                             g_ubActors;
	std::unordered_map<RE::TESObjectARMA*, RE::TESObjectARMA*> g_ubClones;  // skin body addon -> spare-slot clone
	constexpr std::uint32_t                                    kUnderBodySlotBit = 1u << 30;  // slot 60 (ModMisc2)
	std::mutex                                                 g_keepUbLock;  // actors whose under-body must stay shown
	std::unordered_set<RE::FormID>                             g_keepUb;
	std::atomic<int>                                           g_keepUbCount{ 0 };

	RE::TESObjectARMO* UnderBodyArmor();
	RE::TESObjectARMO* UnderBodySoftArmor();
	void               UncullUnderBody(RE::Actor* a_actor);
	void               UnlinkBodyOverlays(RE::FormID a_id);  // 1.2.3
	bool               IsUnderBodyBase(const RE::TESForm* a_item);  // KKTG_UnderBody or one of its variants without hands / feet
	bool               IsGenitalCarrier(const RE::TESForm* a_item);  // 1.1.0: KSAB_UnderGenitals1..4
	bool               IsUnderBodyItem(const RE::TESForm* a_item) { return a_item && (IsUnderBodyBase(a_item) || a_item == UnderBodySoftArmor() || IsGenitalCarrier(a_item)); }
	// BIPED_OBJECTS index of slot 55 (KKTG_UnderBodySoft). Not 59 / 60 (GT Softbody's own physics objects) nor 50 / 51 / 61
	// (the under-body); 55 is the least used of the rest (138 armours in Extended, 2026-11-23). What it pushes off while the
	// chest is bare is put back afterwards
	constexpr std::uint32_t kSoftSlotIndex = 25;
	std::unordered_map<RE::FormID, RE::FormID> g_softDisplaced;  // main thread: actor -> the item the soft under-body pushed off
	std::unordered_map<RE::FormID, RE::FormID> g_softBlocked;    // main thread (1.4.0): actor -> the item that kept it off, logged once
	std::unordered_map<RE::FormID, std::vector<RE::FormID>> g_ubDisplaced;  // main thread: actor -> items the under-body pushed off (50/51/61)
	std::mutex                     g_softLock;
	std::unordered_set<RE::FormID> g_softShown;  // actors whose GT Softbody under-body is attached: their 3BA body part stays hidden
	bool SoftShown(RE::FormID a_id)
	{
		std::scoped_lock l(g_softLock);
		return g_softShown.contains(a_id);
	}

	// kDataLoaded: the under-body's body part (the addon on slot 61 with the vanilla FemaleBody_1.nif) uses the woman's mesh
	// of sUnderBodyFemaleModel, when that file is there (MO2's virtual Data folder)
	bool g_underBodyModelApplied = false;  // the 3BA (or other) model of sUnderBodyFemaleModel is in use (set once at kDataLoaded)

	void UseUnderBodyModel()
	{
		const auto& path = g_settings.underBodyFemaleModel;
		auto        armo = UnderBodyArmor();
		if (!armo) {
			return;
		}
		if (path.empty()) {
			Log("under-body model: sUnderBodyFemaleModel empty / none, the esp's body stays (the game's own body)");
			return;
		}
		if (!std::filesystem::exists(std::filesystem::path("Data\\meshes") / path)) {
			Log("under-body model: Data\\meshes\\{} is not there, the esp's body stays", path);
			return;
		}
		for (auto aa : armo->armorAddons) {
			if (!aa || !(aa->bipedModelData.bipedObjectSlots.underlying() & (1u << 31))) {
				continue;  // the hands' and feet's parts stay
			}
			auto&       m = aa->bipedModels[RE::SEXES::kFemale];
			const char* was = m.GetModel();
			m.SetModel(path.c_str());
			g_underBodyModelApplied = true;
			Log("under-body model: woman's body {} -> {}", was ? was : "", path);
		}
	}

	// true when the actor wears an outfit (not its skin) in the body slot
	bool WearsBodyOutfit(RE::Actor* a_actor)
	{
		const auto& biped = a_actor->GetBiped(false);
		if (!biped) {
			return false;
		}
		auto& obj = biped->objects[RE::BIPED_OBJECTS::kBody];
		return obj.item && obj.partClone && obj.item != a_actor->GetSkin();
	}

	// Outfits usually carry only the skin that shows (neck, arms, legs) and cut the rest away. With the full under-body
	// attached, those skin fragments would sit exactly on top of it and flicker, so hide them while it is attached.
	// 1.2.1 (Nexus report): the fragments this hid are remembered per actor (main thread; the NiPointer keeps each shape
	// alive until it is shown again). Loading a save that wears the same outfit keeps its 3D, so the culled fragments came
	// back with no under-body under them (neck, chest and arms gone, hands floating) until the outfit was put on again.
	// Every path that drops the under-body or forgets the session now shows them again: ForgetSession, SetUnderBody, and
	// the sweep in Update for an under-body taken off by anything else
	std::unordered_map<RE::FormID, std::vector<RE::NiPointer<RE::BSGeometry>>> g_skinHidden;

	bool IsSkinShape(RE::BSGeometry* a_geo)
	{
		auto prop = a_geo->GetGeometryRuntimeData().shaderProperty.get();
		auto lsp = prop ? netimmerse_cast<RE::BSLightingShaderProperty*>(prop) : nullptr;
		return lsp && lsp->material && lsp->material->GetFeature() == RE::BSShaderMaterial::Feature::kFaceGenRGBTint;
	}

	// 1.2.1 (Nexus report "Feet in heels get replaced"): the skin feet a pair of shoes carries (a skin shape on the feet
	// partition 37). High heels carry feet in the tiptoe pose of the shoe; hiding them for the under-body's flat feet put
	// flat feet into the heels. These are no longer hidden: while they show, the under-body's feet part is hidden instead
	bool IsFeetSkin(RE::BSGeometry* a_geo)
	{
		if (!IsSkinShape(a_geo)) {
			return false;
		}
		auto skin = a_geo->GetGeometryRuntimeData().skinInstance.get();
		auto dism = skin ? netimmerse_cast<RE::BSDismemberSkinInstance*>(skin) : nullptr;
		if (!dism) {
			return false;
		}
		auto& rd = dism->GetRuntimeData();
		for (std::int32_t p = 0; p < rd.numPartitions; ++p) {
			if (rd.partitions[p].slot == 37) {
				return true;
			}
		}
		return false;
	}

	// an item on the feet slot (37) shows skin feet of its own: the under-body's feet part stays hidden then. Also called
	// from the animation worker threads (UncullUnderBody), on the caller's copy of the biped
	bool OutfitFeetShown(RE::Actor* a_actor, const RE::BSTSmartPointer<RE::BipedAnim>& a_bp)
	{
		if (!a_bp) {
			return false;
		}
		auto skin = a_actor->GetSkin();
		bool shown = false;
		for (std::uint32_t i = 0; i < RE::BIPED_OBJECTS::kEditorTotal && !shown; ++i) {
			auto& o = a_bp->objects[i];
			auto  armo = o.item ? o.item->As<RE::TESObjectARMO>() : nullptr;
			if (!armo || !o.partClone || armo == skin || IsUnderBodyItem(armo) || o.partClone->GetAppCulled() ||
				!(armo->bipedModelData.bipedObjectSlots.underlying() & (1u << 7))) {
				continue;
			}
			RE::BSVisit::TraverseScenegraphGeometries(o.partClone.get(), [&](RE::BSGeometry* a_geo) {
				if (!a_geo->GetAppCulled() && IsFeetSkin(a_geo)) {
					shown = true;
					return RE::BSVisit::BSVisitControl::kStop;
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
		}
		return shown;
	}

	void HideOutfitSkinFragments(RE::Actor* a_actor)
	{
		const auto& biped = a_actor->GetBiped(false);
		if (!biped) {
			return;
		}
		auto skin = a_actor->GetSkin();
		auto found = g_skinHidden.find(a_actor->GetFormID());
		std::vector<RE::NiPointer<RE::BSGeometry>> keep;  // what is hidden now (shapes of a 3D since rebuilt are let go)
		for (std::uint32_t i = 0; i < RE::BIPED_OBJECTS::kEditorTotal; ++i) {
			auto& obj = biped->objects[i];
			if (!obj.item || !obj.partClone || obj.item == skin || IsUnderBodyItem(obj.item) ||
				obj.item->GetFormType() != RE::FormType::Armor) {
				continue;
			}
			RE::BSVisit::TraverseScenegraphGeometries(obj.partClone.get(), [&](RE::BSGeometry* a_geo) {
				if (!IsSkinShape(a_geo)) {
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				const bool mine = found != g_skinHidden.end() &&
				                  std::ranges::any_of(found->second, [a_geo](const auto& p) { return p.get() == a_geo; });
				if (IsFeetSkin(a_geo)) {
					if (mine && a_geo->GetAppCulled()) {
						a_geo->SetAppCulled(false);  // hidden by an earlier version of this rule
					}
					return RE::BSVisit::BSVisitControl::kContinue;  // the shoes' own feet stay (see IsFeetSkin)
				}
				if (!a_geo->GetAppCulled()) {
					a_geo->SetAppCulled(true);
					keep.emplace_back(a_geo);
					Log("under-body: hid outfit skin fragment '{}' on {:08X}", a_geo->name.c_str() ? a_geo->name.c_str() : "", a_actor->GetFormID());
				} else if (mine) {
					keep.emplace_back(a_geo);  // culled by this earlier (one culled by the outfit itself is not ours to show)
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
		}
		if (!keep.empty()) {
			g_skinHidden[a_actor->GetFormID()] = std::move(keep);
		} else if (found != g_skinHidden.end()) {
			g_skinHidden.erase(found);
		}
	}

	// the under-body comes off: the outfit's own skin fragments must show again, or the legs / arms the outfit carries
	// stay invisible (2026-11-23: torn clothes swapped for another outfit, then mended → the thighs were gone).
	// 1.2.1: exactly the shapes HideOutfitSkinFragments hid, also when the actor has no 3D or another outfit now
	void ShowOutfitSkinFragments(RE::FormID a_id)
	{
		auto it = g_skinHidden.find(a_id);
		if (it == g_skinHidden.end()) {
			return;
		}
		int n = 0;
		for (auto& g : it->second) {
			if (g && g->GetAppCulled()) {
				g->SetAppCulled(false);
				++n;
			}
		}
		g_skinHidden.erase(it);
		if (n > 0) {
			Log("under-body: showed {} outfit skin fragment(s) again on {:08X}", n, a_id);
		}
	}
	void ShowOutfitSkinFragments(RE::Actor* a_actor) { ShowOutfitSkinFragments(a_actor->GetFormID()); }

	// The under-body is a non-playable, weightless armour on slot 60 (KSAB.esp) whose addon is the vanilla
	// naked-torso model, so the engine attaches the actor's own body (skin textures, weight) beneath the outfit.
	RE::TESObjectARMO* UnderBodyArmor()
	{
		static RE::TESObjectARMO* s_armo = [] {
			auto dh = RE::TESDataHandler::GetSingleton();
			auto file = dh ? dh->LookupModByName(kEsp) : nullptr;
			Log("KSAB.esp: {}", file ? std::format("loaded, compile index {:02X} light index {:03X} light={}", file->compileIndex,
													  file->smallFileCompileIndex, file->IsLight()) :
													"NOT in the load order"s);
			RE::TESObjectARMO* a = nullptr;
			if (file) {
				for (std::uint32_t local : { 0x801u, 0x800u, 0x802u }) {
					if (auto f = dh->LookupForm(local, kEsp); f && f->Is(RE::FormType::Armor)) {
						a = f->As<RE::TESObjectARMO>();
						break;
					}
				}
			}
			Log("under-body armour {}", a ? std::format("{:08X}", a->GetFormID()) : "NOT FOUND (KSAB.esp missing?)"s);
			return a;
		}();
		return s_armo;
	}

	// nothing covers the chest: the body piece is torn off and no top of underwear (slot 56) is worn untorn
	bool ChestBare(RE::Actor* a_actor, const ActorState& a_st)
	{
		if (!BodyPieceBroken(a_st)) {
			return false;
		}
		auto top = a_actor->GetWornArmor(static_cast<RE::BGSBipedObjectForm::BipedObjectSlot>(1u << 26));
		return !top || top == a_actor->GetSkin() || IsUnderBodyItem(top) || a_st.broken.contains(top->GetFormID());
	}

	// KSAB.esp 000807 (KKTG_UnderBodySoft, addon 000806): the woman's body only (the esp's FemaleBody_1.nif, slot 55), next to the 3BA under-body
	RE::TESObjectARMO* UnderBodySoftArmor()
	{
		static RE::TESObjectARMO* s_armo = [] {
			auto dh = RE::TESDataHandler::GetSingleton();
			auto f = dh ? dh->LookupForm(0x807, kEsp) : nullptr;  // (its addon is 000806)
			auto a = f ? f->As<RE::TESObjectARMO>() : nullptr;
			Log("soft under-body armour {}", a ? std::format("{:08X}", a->GetFormID()) : "not in the esp (bUnderBodySoftWhenBare has no effect)"s);
			return a;
		}();
		return s_armo;
	}

	void SetSoftShown(RE::Actor* a_actor, bool a_on)
	{
		std::scoped_lock l(g_softLock);
		if (a_on) {
			g_softShown.insert(a_actor->GetFormID());
		} else {
			g_softShown.erase(a_actor->GetFormID());
		}
	}

	// main thread: put the soft under-body on / take it off. On: once its 3D is attached, the 3BA body part is hidden
	// (UncullUnderBody keeps it so); off: the 3BA body part shows again first, then the soft one comes off
	void SetUnderBodySoft(RE::Actor* a_actor, bool a_want)
	{
		auto soft = UnderBodySoftArmor();
		auto mgr = RE::ActorEquipManager::GetSingleton();
		if (!soft || !mgr) {
			return;
		}
		const auto& bp = a_actor->GetBiped(false);
		const bool  worn = a_actor->GetWornArmor(static_cast<RE::BGSBipedObjectForm::BipedObjectSlot>(1u << kSoftSlotIndex)) == soft;
		if (a_want) {
			if (!worn) {
				if (auto prev = a_actor->GetWornArmor(static_cast<RE::BGSBipedObjectForm::BipedObjectSlot>(1u << kSoftSlotIndex)); prev && prev != soft) {
					// 1.4.0: an item that also covers other slots (an outfit on 32 + 55, often the very piece torn off) or has no
					// name (an effect / script item) is never pushed off: it came off whole and was "taken off" for other mods
					// (the Nexus report of 2026-12-05). The 3BA under-body stays instead
					const auto  other = prev->bipedModelData.bipedObjectSlots.underlying() & ~(1u << kSoftSlotIndex);
					const char* n = prev->GetName();
					if (other || !n || !*n) {
						if (auto& w = g_softBlocked[a_actor->GetFormID()]; w != prev->GetFormID()) {
							w = prev->GetFormID();
							Log("soft under-body not put on {:08X}: slot 55 is held by '{}' ({:08X}), which covers other slots too or has no name",
								a_actor->GetFormID(), n ? n : "", prev->GetFormID());
						}
						return;
					}
					g_softDisplaced[a_actor->GetFormID()] = prev->GetFormID();
					Log("soft under-body: '{}' ({:08X}) is in slot 55, put back afterwards", prev->GetName(), prev->GetFormID());
				}
				auto inv = a_actor->GetInventoryCounts();
				if (inv[soft] <= 0) {
					a_actor->AddObjectToContainer(soft, nullptr, 1, nullptr);
				}
				mgr->EquipObject(a_actor, soft, nullptr, 1, nullptr, false, true, false, true);
				Log("soft under-body on for {:08X} (the chest is bare)", a_actor->GetFormID());
				return;
			}
			const bool attached = bp && bp->objects[kSoftSlotIndex].item == soft && bp->objects[kSoftSlotIndex].partClone;
			if (attached && !SoftShown(a_actor->GetFormID())) {
				SetSoftShown(a_actor, true);
				UncullUnderBody(a_actor);
				Log("soft under-body shown for {:08X}", a_actor->GetFormID());
			}
			return;
		}
		if (SoftShown(a_actor->GetFormID())) {
			SetSoftShown(a_actor, false);
			UncullUnderBody(a_actor);  // the 3BA body part back first
		}
		if (worn) {
			mgr->UnequipObject(a_actor, soft, nullptr, 1, nullptr, false, true, false, true);  // 1.2.2: kept in the inventory (see SetUnderBody)
			Log("soft under-body off for {:08X}", a_actor->GetFormID());
		}
		if (auto it = g_softDisplaced.find(a_actor->GetFormID()); it != g_softDisplaced.end()) {
			auto prev = RE::TESForm::LookupByID<RE::TESObjectARMO>(it->second);
			g_softDisplaced.erase(it);
			auto inv = a_actor->GetInventoryCounts();
			if (prev && inv[prev] > 0 && !a_actor->GetWornArmor(static_cast<RE::BGSBipedObjectForm::BipedObjectSlot>(1u << kSoftSlotIndex))) {
				mgr->EquipObject(a_actor, prev, nullptr, 1, nullptr, false, false, false, true);
				Log("soft under-body: '{}' put back on {:08X}", prev->GetName(), a_actor->GetFormID());
			}
		}
	}

	// ---- under-body variants (review 2026-11-25, 段 1 の追加)
	// KKTG_UnderBody takes slots 50 (hands), 51 (feet) and 61 (body). Putting it on pushed off whatever was there, an outfit
	// included: [ELLE] Viper's "RGB" (slots 32 + 51) came off whole as soon as it started to tear. A slot an outfit (or an
	// effect / script item) holds is now left alone: the under-body without that part is put on instead (KSAB.esp
	// 000808 no hands, 000809 no feet, 00080A body only; tools\add_underbody_variants.py). Without them (an older esp), or
	// when slot 61 itself is held or the race has no body model (beast forms), no under-body is put on, and the body piece
	// is not torn off (BreakOne), which would leave nothing there.
	constexpr std::uint32_t kUbSlotMask = (1u << 20) | (1u << 21) | (1u << 31);  // slots 50, 51, 61

	// a_drop: bit 0 = without the hands part, bit 1 = without the feet part
	RE::TESObjectARMO* UnderBodyVariant(int a_drop)
	{
		static const std::array<RE::TESObjectARMO*, 4> s_v = [] {
			std::array<RE::TESObjectARMO*, 4> v{ UnderBodyArmor(), nullptr, nullptr, nullptr };
			auto                              dh = RE::TESDataHandler::GetSingleton();
			const std::uint32_t               ids[4] = { 0, 0x808, 0x809, 0x80A };
			for (int i = 1; i < 4; ++i) {
				auto f = dh && v[0] ? dh->LookupForm(ids[i], kEsp) : nullptr;
				v[i] = f ? f->As<RE::TESObjectARMO>() : nullptr;
			}
			auto id = [](RE::TESObjectARMO* a) { return a ? std::format("{:08X}", a->GetFormID()) : "missing (older esp)"s; };
			Log("under-body variants: no hands {}, no feet {}, body only {}", id(v[1]), id(v[2]), id(v[3]));
			return v;
		}();
		return s_v[a_drop & 3];
	}

	bool IsUnderBodyBase(const RE::TESForm* a_item)
	{
		if (!a_item) {
			return false;
		}
		for (int i = 0; i < 4; ++i) {
			if (auto v = UnderBodyVariant(i); v && v == a_item) {
				return true;
			}
		}
		return false;
	}

	// the under-body (any variant) the actor wears, by the inventory's worn flag
	RE::TESObjectARMO* WornUnderBody(RE::Actor* a_actor)
	{
		auto w = a_actor->GetWornArmor(RE::BGSBipedObjectForm::BipedObjectSlot::kFX01);
		return IsUnderBodyBase(w) ? w : nullptr;
	}

	// a worn item in slot 50 / 51 / 61 the under-body must not push off: part of a garment that covers other slots too (an
	// outfit), or an item with no name (an effect / script item: the werewolf's and werebear's transition skins, the Elder
	// Scroll held in the hand). Accessories only on these slots (toe nails, stickers, a cloak on 51) are pushed off and put
	// back afterwards
	bool HoldsItsSlot(RE::Actor* a_actor, RE::TESObjectARMO* a_item)
	{
		if (!a_item || a_item == a_actor->GetSkin() || IsUnderBodyItem(a_item)) {
			return false;
		}
		if (a_item->bipedModelData.bipedObjectSlots.underlying() & ~kUbSlotMask) {
			return true;
		}
		const char* n = a_item->GetName();
		return !n || !*n;
	}

	// which under-body this actor can wear now (nullptr: none; a_why says why)
	// 1.4.0 a_noDisplace: only for the always-there holes (fBaseCoverage, nothing torn yet): nothing worn is pushed off, an
	// accessory on 50 / 51 included (the part under it is left out); something on 61 means no under-body for now
	RE::TESObjectARMO* PickUnderBody(RE::Actor* a_actor, const char*& a_why, bool a_noDisplace = false)
	{
		a_why = "";
		auto full = UnderBodyArmor();
		if (!full) {
			a_why = "no under-body armour";
			return nullptr;
		}
		// the body part must have a model for the race: beast forms (werewolf, werebear, vampire lord) are not among the
		// addon's races, so the engine would draw nothing and the under-body would only take the slots (the transition skin's)
		// 1.2.0: several body parts can be there (KSAB's own and the UBE ones added at kDataLoaded): one must fit the race
		auto race = a_actor->GetRace();
		bool fits = false;
		for (auto aa : full->armorAddons) {
			if (aa && (aa->bipedModelData.bipedObjectSlots.underlying() & (1u << 31)) && race &&
				(aa->IsValidRace(race) || (race->armorParentRace && aa->IsValidRace(race->armorParentRace)))) {  // 1.2.1: or its armour race
				fits = true;
			}
		}
		if (!fits) {
			a_why = "the body part has no model for this race (a beast form?)";
			return nullptr;
		}
		using Slot = RE::BGSBipedObjectForm::BipedObjectSlot;
		auto held = [&](std::uint32_t a_bit) {
			auto w = a_actor->GetWornArmor(static_cast<Slot>(a_bit));
			return a_noDisplace ? (w && w != a_actor->GetSkin() && !IsUnderBodyItem(w)) : HoldsItsSlot(a_actor, w);
		};
		if (held(1u << 31)) {
			a_why = a_noDisplace ? "slot 61 is in use (always-there holes push nothing off)" : "slot 61 is held by an outfit or an effect item";
			return nullptr;
		}
		int drop = 0;
		if (held(1u << 20)) {
			drop |= 1;
		}
		if (held(1u << 21)) {
			drop |= 2;
		}
		auto v = UnderBodyVariant(drop);
		if (!v) {
			a_why = "slot 50 / 51 is held and the esp has no under-body without that part";
		}
		return v;
	}

	// ---- 1.2.0: UBE 2.0 (Ultimate Body Enhancer, Nexus 92989); 1.2.1: every other NPC race the under-body has no body for
	// UBE adds races of its own (UBE_AllRace.esp: the eight playable human and elf races and their vampires) whose skin
	// (WNAM) has its own body, hands and feet addons and meshes (meshes\!UBE\...), not 3BA's. KSAB's under-body addons list
	// only the vanilla human and elf races, so a UBE woman got no under-body and her body piece never tore off. At
	// kDataLoaded an addon per part of such a race's skin is made here (KSAB's slot, the race's own models, skin textures
	// and races) and added to every under-body variant; the engine attaches the addon that fits the race. KSAB.esp has no
	// UBE master.
	// 1.2.1 (the user's report: Argonians and Khajiit got no under-body either): the same is done for every race with the
	// ActorTypeNPC keyword (not a child race) that KSAB's own body part does not fit, directly or through its armour race:
	// the Argonian and Khajiit races and their vampires, and the races of race mods. Their skins carry their own textures
	// per addon (NakedTorsoArgonian ...), which is why the races are not simply added to KSAB's addons. Beast forms
	// (werewolf, werebear, vampire lord: ActorTypeCreature) stay without one.
	std::unordered_set<const RE::TESRace*> g_copiedRaces;  // set once at kDataLoaded (main thread), read only afterwards

	// the race's under-body parts are copies of its own skin (UBE, beast races, race mods): the GT Softbody switch is not
	// used for it (KSAB's soft body part is the vanilla races' only)
	bool IsCopiedSkinRace(const RE::TESRace* a_race) { return a_race && g_copiedRaces.contains(a_race); }

	void AddRaceSkinUnderBody()
	{
		auto dh = RE::TESDataHandler::GetSingleton();
		auto full = UnderBodyArmor();
		if (!dh || !full) {
			return;
		}
		auto ube = dh->LookupModByName("UBE_AllRace.esp");
		if (!ube) {
			Log("UBE: UBE_AllRace.esp is not loaded (no UBE)");
		}
		auto npcKw = RE::TESForm::LookupByID<RE::BGSKeyword>(0x13794);    // Skyrim.esm ActorTypeNPC
		auto beastKw = RE::TESForm::LookupByID<RE::BGSKeyword>(0xD61D1);  // Skyrim.esm IsBeastRace
		// KSAB's own parts: body (slot 61), hands (50), feet (51); the skin's parts: body (32), hands (33), feet (37)
		RE::TESObjectARMA*      own[3]{};
		constexpr std::uint32_t kOwnBit[3] = { 1u << 31, 1u << 20, 1u << 21 };
		constexpr std::uint32_t kSkinBit[3] = { 1u << 2, 1u << 3, 1u << 7 };
		constexpr const char*   kPart[3] = { "body", "hands", "feet" };
		for (auto aa : full->armorAddons) {
			for (int p = 0; aa && p < 3; ++p) {
				if (!own[p] && (aa->bipedModelData.bipedObjectSlots.underlying() & kOwnBit[p])) {
					own[p] = aa;
				}
			}
		}
		if (!own[0]) {
			return;
		}
		auto inUbe = [&](const RE::TESForm* f) {
			if (!ube) {
				return false;
			}
			const auto id = f->GetFormID();
			const auto pi = ube->GetPartialIndex();
			return ube->IsLight() ? (id >> 12) == pi : (id >> 24) == pi;
		};
		std::map<std::pair<RE::TESObjectARMA*, int>, std::vector<RE::TESRace*>> uses;  // (skin addon, part) -> races
		int nUbe = 0, nOther = 0;
		for (auto race : dh->GetFormArray<RE::TESRace>()) {
			if (!race || race->data.flags.any(RE::RACE_DATA::Flag::kChild) || !race->skin) {
				continue;
			}
			const bool fromUbe = inUbe(race);
			if (!fromUbe) {
				if (!npcKw || !race->HasKeyword(npcKw)) {
					continue;  // creatures and beast forms
				}
				// playable races (race mods) and the beast races with their vampires (IsBeastRace); seen in game 2026-11-27:
				// ActorTypeNPC alone also took in 54 races of creature mods (minotaurs, dreughs, skeletons ...), whose skin is
				// the whole creature
				if (!race->GetPlayable() && !(beastKw && race->HasKeyword(beastKw))) {
					continue;
				}
				if (own[0]->IsValidRace(race) || (race->armorParentRace && own[0]->IsValidRace(race->armorParentRace))) {
					continue;  // KSAB's own body part fits it
				}
			}
			bool hasBody = false;
			for (auto aa : race->skin->armorAddons) {
				hasBody = hasBody || (aa && (aa->bipedModelData.bipedObjectSlots.underlying() & kSkinBit[0]) && aa->IsValidRace(race));
			}
			if (!hasBody) {
				continue;  // nothing to copy
			}
			g_copiedRaces.insert(race);
			++(fromUbe ? nUbe : nOther);
			if (race->armorParentRace) {
				Log("race skin: race {:08X} '{}' takes armour as {:08X} '{}' (armour race)", race->GetFormID(), race->GetName(),
					race->armorParentRace->GetFormID(), race->armorParentRace->GetName());
			}
			if (!fromUbe) {
				Log("race skin: {:08X} '{}' has no KSAB body part: its own skin is copied", race->GetFormID(), race->GetName());
			}
			for (int p = 0; p < 3; ++p) {
				for (auto aa : race->skin->armorAddons) {
					if (aa && (aa->bipedModelData.bipedObjectSlots.underlying() & kSkinBit[p]) && aa->IsValidRace(race)) {
						uses[{ aa, p }].push_back(race);
						break;
					}
				}
			}
		}
		auto factory = RE::IFormFactory::GetConcreteFormFactoryByType<RE::TESObjectARMA>();
		std::vector<std::pair<int, RE::TESObjectARMA*>> made;
		for (auto& [key, races] : uses) {
			const auto [src, p] = key;
			if (!own[p] || !factory || races.empty()) {
				continue;
			}
			auto d = factory->Create();
			if (!d) {
				continue;
			}
			d->bipedModelData = own[p]->bipedModelData;  // KSAB's spare slot, so it does not push the outfit off
			d->data = src->data;
			for (std::size_t s = 0; s < RE::SEXES::kTotal; ++s) {
				d->bipedModels[s].SetModel(src->bipedModels[s].GetModel());
				d->bipedModels[s].alternateTextures = src->bipedModels[s].alternateTextures;
				d->bipedModels[s].numAlternateTextures = src->bipedModels[s].numAlternateTextures;
				d->bipedModel1stPersons[s].SetModel(src->bipedModel1stPersons[s].GetModel());
				d->skinTextures[s] = src->skinTextures[s];
				d->skinTextureSwapLists[s] = src->skinTextureSwapLists[s];
			}
			d->footstepSet = own[p]->footstepSet;
			d->race = races[0];
			for (std::size_t i = 1; i < races.size(); ++i) {
				d->additionalRaces.push_back(races[i]);
			}
			made.emplace_back(p, d);
			const char* fm = src->bipedModels[RE::SEXES::kFemale].GetModel();
			const char* mm = src->bipedModels[RE::SEXES::kMale].GetModel();
			Log("race skin: {} part from addon {:08X} for {} race(s): woman '{}', man '{}'", kPart[p], src->GetFormID(), races.size(), fm ? fm : "", mm ? mm : "");
		}
		int added = 0;
		for (int i = 0; i < 4; ++i) {
			auto v = UnderBodyVariant(i);
			if (!v) {
				continue;
			}
			for (auto [p, d] : made) {
				if (std::ranges::find(v->armorAddons, own[p]) != v->armorAddons.end()) {
					v->armorAddons.push_back(d);
					++added;
				}
			}
		}
		Log("race skin: {} UBE race(s), {} other race(s), {} part(s) made, added {} time(s) to the under-body variants", nUbe, nOther,
			made.size(), added);
	}

	// the actor has an under-body or one can be put on now; without one a torn-off body piece would leave nothing there
	bool UnderBodyPossible(RE::Actor* a_actor)
	{
		if (!UnderBodyArmor()) {
			return true;  // no esp: as before
		}
		const char* why = nullptr;
		return WornUnderBody(a_actor) || PickUnderBody(a_actor, why);
	}

	std::unordered_map<RE::FormID, std::string> g_ubBlockedWhy;  // main thread: logged once per actor and reason

	// main thread: put back what the under-body pushed off (when its slot is free)
	void PutBackUnderBodyDisplaced(RE::Actor* a_actor)
	{
		auto it = g_ubDisplaced.find(a_actor->GetFormID());
		auto mgr = RE::ActorEquipManager::GetSingleton();
		if (it == g_ubDisplaced.end() || !mgr) {
			return;
		}
		const auto ids = std::move(it->second);
		g_ubDisplaced.erase(it);
		auto inv = a_actor->GetInventoryCounts();
		for (auto pid : ids) {
			auto       prev = RE::TESForm::LookupByID<RE::TESObjectARMO>(pid);
			const auto slots = prev ? prev->bipedModelData.bipedObjectSlots.underlying() : 0u;
			const auto first = slots ? (slots & (~slots + 1)) : 0u;
			if (!prev || inv[prev] <= 0 || !first || a_actor->GetWornArmor(static_cast<RE::BGSBipedObjectForm::BipedObjectSlot>(first))) {
				continue;
			}
			mgr->EquipObject(a_actor, prev, nullptr, 1, nullptr, false, false, false, true);
			Log("under-body: '{}' put back on {:08X}", prev->GetName(), a_actor->GetFormID());
		}
	}

	// ---- 1.1.0: a man's genitals behind a torn-off body piece
	// TNG and SOS Full add slot 52 to every covering body armour, so the genitals (TNG: the skin's slot-52 addon; SOS: a
	// slot-52 item) are hidden while the outfit is worn, and a torn-off piece is only hidden here: it stays worn. Once the
	// item worn in slot 52 is torn off, a carrier (KSAB.esp 00080B..00080E, slot 48) is put on whose addon has been given
	// the man's own genital addon's model, races, skin textures and data (one carrier per genital addon in use). Through a
	// hole nothing changes: the under-body is the body mesh without genitals, and the outfit still covers slot 52.
	constexpr std::uint32_t kGenitalSlotBit = 1u << 22;  // slot 52
	constexpr std::uint32_t kCarrierSlotBit = 1u << 18;  // slot 48
	constexpr std::uint32_t kCarrierSlotIndex = 18;

	struct GenitalCarrier
	{
		RE::TESObjectARMO* armo = nullptr;
		RE::TESObjectARMA* aa = nullptr;
		RE::TESObjectARMA* source = nullptr;  // the genital addon it shows (set on first use)
	};

	std::array<GenitalCarrier, 4>& GenitalCarriers()
	{
		static std::array<GenitalCarrier, 4> s_c = [] {
			std::array<GenitalCarrier, 4> c{};
			auto                          dh = RE::TESDataHandler::GetSingleton();
			int                           n = 0;
			for (std::uint32_t i = 0; i < 4 && dh; ++i) {
				auto f = dh->LookupForm(0x80B + i, kEsp);
				auto g = dh->LookupForm(0x80F + i, kEsp);
				c[i].armo = f ? f->As<RE::TESObjectARMO>() : nullptr;
				c[i].aa = g ? g->As<RE::TESObjectARMA>() : nullptr;
				if (!c[i].armo || !c[i].aa) {
					c[i] = {};
				} else {
					++n;
				}
			}
			Log("genital carriers: {} of 4 in the esp{}", n, n ? "" : " (an older esp: a man's genitals do not show when his outfit is torn off)");
			return c;
		}();
		return s_c;
	}

	bool IsGenitalCarrier(const RE::TESForm* a_item)
	{
		if (!a_item) {
			return false;
		}
		for (auto& c : GenitalCarriers()) {
			if (c.armo && c.armo == a_item) {
				return true;
			}
		}
		return false;
	}

	// the man's own genital addon: the skin's slot-52 addon (TNG, custom race skins), else a genital item he carries (SOS)
	RE::TESObjectARMA* GenitalSource(RE::Actor* a_actor, const char*& a_from)
	{
		auto race = a_actor->GetRace();
		auto pick = [race](RE::TESObjectARMO* a_armo) -> RE::TESObjectARMA* {
			if (!a_armo || !race) {
				return nullptr;
			}
			for (auto aa : a_armo->armorAddons) {
				const char* m = aa ? aa->bipedModels[RE::SEXES::kMale].GetModel() : nullptr;
				if (aa && (aa->bipedModelData.bipedObjectSlots.underlying() & kGenitalSlotBit) && m && *m && aa->IsValidRace(race)) {
					return aa;
				}
			}
			return nullptr;
		};
		if (auto aa = pick(a_actor->GetSkin())) {
			a_from = "skin";
			return aa;
		}
		auto inv = a_actor->GetInventoryCounts([](RE::TESBoundObject& o) { return o.IsArmor(); });
		for (auto& [obj, n] : inv) {
			auto armo = obj ? obj->As<RE::TESObjectARMO>() : nullptr;
			if (n > 0 && IsGenitalItem(armo)) {
				if (auto aa = pick(armo)) {
					a_from = "item";
					return aa;
				}
			}
		}
		return nullptr;
	}

	GenitalCarrier* CarrierFor(RE::TESObjectARMA* a_src)
	{
		auto& cs = GenitalCarriers();
		for (auto& c : cs) {
			if (c.armo && c.source == a_src) {
				return &c;
			}
		}
		for (auto& c : cs) {
			if (!c.armo || c.source) {
				continue;
			}
			c.source = a_src;
			auto d = c.aa;
			d->data = a_src->data;
			for (std::size_t s = 0; s < RE::SEXES::kTotal; ++s) {
				d->bipedModels[s].SetModel(a_src->bipedModels[s].GetModel());
				d->bipedModels[s].alternateTextures = a_src->bipedModels[s].alternateTextures;
				d->bipedModels[s].numAlternateTextures = a_src->bipedModels[s].numAlternateTextures;
				d->skinTextures[s] = a_src->skinTextures[s];
				d->skinTextureSwapLists[s] = a_src->skinTextureSwapLists[s];
			}
			d->race = a_src->race;
			d->additionalRaces = a_src->additionalRaces;
			Log("genital carrier {:08X} now shows addon {:08X} ({})", c.armo->GetFormID(), a_src->GetFormID(),
				a_src->bipedModels[RE::SEXES::kMale].GetModel());
			return &c;
		}
		return nullptr;
	}

	std::unordered_set<RE::FormID>              g_genOn;   // main thread: men wearing a carrier we put on
	std::unordered_map<RE::FormID, std::string> g_genWhy;  // main thread: why not, logged once

	// main thread: the man's genitals shown (a_want) or not. Never pushes another item off slot 48
	void SetGenitalCarrier(RE::Actor* a_actor, bool a_want)
	{
		auto mgr = RE::ActorEquipManager::GetSingleton();
		if (!mgr) {
			return;
		}
		const auto id = a_actor->GetFormID();
		auto       inSlot = a_actor->GetWornArmor(static_cast<RE::BGSBipedObjectForm::BipedObjectSlot>(kCarrierSlotBit));
		auto       worn = IsGenitalCarrier(inSlot) ? inSlot : nullptr;
		auto       takeOff = [&](RE::TESObjectARMO* a_c) {
			if (a_c == worn) {
				mgr->UnequipObject(a_actor, a_c, nullptr, 1, nullptr, false, true, false, true);  // 1.2.2: kept in the inventory (see SetUnderBody)
			}
		};
		if (a_want) {
			const char* from = "";
			auto        src = GenitalSource(a_actor, from);
			auto        c = src ? CarrierFor(src) : nullptr;
			const char* why = !src ? "no genital addon (no TNG / SOS for this race?)" : !c ? "all four carriers show other genital addons" : nullptr;
			if (!why && worn && worn != c->armo) {
				takeOff(worn);
				worn = nullptr;
				inSlot = nullptr;
			}
			if (!why && !worn && inSlot) {
				why = "slot 48 is held by another item";
			}
			if (why) {
				if (auto& w = g_genWhy[id]; w != why) {
					w = why;
					Log("genitals not shown on {:08X}: {}", id, why);
				}
				return;
			}
			g_genWhy.erase(id);
			if (!worn) {
				auto inv = a_actor->GetInventoryCounts();
				if (inv[c->armo] <= 0) {
					a_actor->AddObjectToContainer(c->armo, nullptr, 1, nullptr);
				}
				mgr->EquipObject(a_actor, c->armo, nullptr, 1, nullptr, false, true, false, true);
				g_genOn.insert(id);
				Log("genitals shown on {:08X} (slot 52's piece torn off; {} addon {:08X})", id, from, src->GetFormID());
			}
			return;
		}
		g_genWhy.erase(id);
		if (!worn && !g_genOn.contains(id)) {
			return;
		}
		g_genOn.erase(id);
		for (auto& c : GenitalCarriers()) {
			if (c.armo) {
				takeOff(c.armo);
			}
		}
		Log("genitals hidden again on {:08X}", id);
	}

	// what hides the genitals is torn off. SOS Full adds slot 52 to the covering armour itself: that worn item torn off.
	// TNG (4.2.7, seen in game 2026-11-25) leaves the armour alone and, while a covering body armour is worn, puts its own
	// non-playable cover item (TNG_GenitalCover, slot 52 only) on the actor: the body piece torn off while such a cover
	// (not the genital item itself) holds slot 52. Without TNG / SOS nothing holds slot 52 and nothing happens
	bool GenitalsBared(RE::Actor* a_actor, const ActorState& a_st)
	{
		auto skin = a_actor->GetSkin();
		auto g = a_actor->GetWornArmor(static_cast<RE::BGSBipedObjectForm::BipedObjectSlot>(kGenitalSlotBit));
		if (!g || g == skin || IsUnderBodyItem(g)) {
			return false;
		}
		if (a_st.broken.contains(g->GetFormID())) {
			return true;  // the slot-52 item itself torn off (SOS Full's covering armour, underwear on slot 52)
		}
		if (!IsGenitalItem(g) || !BodyPieceBroken(a_st)) {
			return false;  // a real garment (untorn underwear) still covers, or the body piece is still there
		}
		const char* from = "";
		auto        src = GenitalSource(a_actor, from);
		return src && std::ranges::find(g->armorAddons, src) == g->armorAddons.end();  // a cover, not the genitals themselves
	}

	// a man's body piece torn off: what holds slot 52, logged once per change (how TNG / SOS hide the genitals differs)
	std::unordered_map<RE::FormID, std::string> g_genDiag;  // main thread
	void LogGenitalState(RE::Actor* a_actor, const ActorState& a_st)
	{
		if (!IsMale(a_actor) || !BodyPieceBroken(a_st)) {
			return;
		}
		auto        worn = a_actor->GetWornArmor(static_cast<RE::BGSBipedObjectForm::BipedObjectSlot>(kGenitalSlotBit));
		const auto& biped = a_actor->GetBiped(false);
		const auto* o = biped ? &biped->objects[RE::BIPED_OBJECTS::kModPelvisSecondary] : nullptr;
		const char* from = "";
		auto        src = GenitalSource(a_actor, from);
		auto        skin = a_actor->GetSkin();
		auto        s = std::format("worn52={:08X} biped52 item={:08X} addon={:08X} part={} skin={:08X} source={} {:08X} bared={}",
					   worn ? worn->GetFormID() : 0, o && o->item ? o->item->GetFormID() : 0, o && o->addon ? o->addon->GetFormID() : 0,
					   o && o->partClone ? "yes" : "no", skin ? skin->GetFormID() : 0, from, src ? src->GetFormID() : 0, GenitalsBared(a_actor, a_st));
		if (auto& w = g_genDiag[a_actor->GetFormID()]; w != s) {
			w = s;
			Log("genitals check {:08X}: {}", a_actor->GetFormID(), s);
			if (src) {
				Log("  source addon slots 0x{:08X} model '{}'", src->bipedModelData.bipedObjectSlots.underlying(),
					src->bipedModels[RE::SEXES::kMale].GetModel());
			}
			for (auto id : a_st.broken) {
				auto armo = RE::TESForm::LookupByID<RE::TESObjectARMO>(id);
				if (!armo || !(armo->bipedModelData.bipedObjectSlots.underlying() & ((1u << 2) | kGenitalSlotBit))) {
					continue;
				}
				std::string aas;
				for (auto aa : armo->armorAddons) {
					aas += aa ? std::format("{:08X}(0x{:08X}) ", aa->GetFormID(), aa->bipedModelData.bipedObjectSlots.underlying()) : "";
				}
				Log("  torn {:08X} slots 0x{:08X} addons {}", id, armo->bipedModelData.bipedObjectSlots.underlying(), aas);
			}
		}
	}

	// 1.1.0 (seen in game 2026-11-25): mended by time while the health stayed low, the under-body came off and was put on
	// again one update later; the engine's taking-off of the old 3D then ran after the new equip, and the under-body stayed
	// "worn" with no 3D (holes showed the room behind). It is now put on again only a moment after it came off, and an
	// under-body worn without its 3D for a few seconds is taken off to be put on again
	std::unordered_map<RE::FormID, std::chrono::steady_clock::time_point> g_ubOffAt;      // main thread
	std::unordered_map<RE::FormID, std::chrono::steady_clock::time_point> g_ubNo3DSince;  // main thread
	// 1.2.2: tries in a row of putting it on again (above), and the rest after 3 of them
	struct UbRetry
	{
		int                                   count = 0;
		std::chrono::steady_clock::time_point restUntil{};
	};
	std::unordered_map<RE::FormID, UbRetry> g_ubRetry;  // main thread

	// 1.2.2: footwear known to carry a heel height (HasHeelHeight found it once). Heels are never torn off, also in the
	// moment their 3D is not attached yet, and the under-body's flat feet stay hidden in them, also when the shoes have no
	// skin feet of their own. Read on the animation worker threads too (UncullUnderBody)
	std::mutex                     g_heelLock;
	std::unordered_set<RE::FormID> g_heelArmo;
	bool IsKnownHeels(const RE::TESObjectARMO* a_armo)
	{
		if (!a_armo) {
			return false;
		}
		std::scoped_lock l(g_heelLock);
		return g_heelArmo.contains(a_armo->GetFormID());
	}

	// main thread: put the under-body on or take it off (1.2.2: it stays in the inventory when taken off)
	void SetUnderBody(RE::Actor* a_actor, bool a_want, bool a_noDisplace = false)
	{
		if (!a_want) {
			SetGenitalCarrier(a_actor, false);
		} else if (auto it = g_ubOffAt.find(a_actor->GetFormID()); it != g_ubOffAt.end()) {
			if (std::chrono::steady_clock::now() - it->second < 1500ms) {
				return;
			}
			g_ubOffAt.erase(it);
		}
		auto mgr = RE::ActorEquipManager::GetSingleton();
		if (!UnderBodyArmor() || !mgr) {
			return;
		}
		auto worn = WornUnderBody(a_actor);
		if (a_want && !worn) {
			const char* why = nullptr;
			auto        pick = PickUnderBody(a_actor, why, a_noDisplace);
			if (!pick) {
				if (auto& w = g_ubBlockedWhy[a_actor->GetFormID()]; w != why) {
					w = why;
					Log("under-body not put on {:08X}: {}", a_actor->GetFormID(), why);
				}
				return;
			}
			g_ubBlockedWhy.erase(a_actor->GetFormID());
			// what the under-body pushes off is remembered and put back when it comes off (accessories only: what holds its
			// slot is never in the way, see PickUnderBody)
			const auto use = pick->bipedModelData.bipedObjectSlots.underlying() & kUbSlotMask;
			for (auto bit : { 1u << 20, 1u << 21, 1u << 31 }) {
				if (!(use & bit)) {
					continue;
				}
				auto prev = a_actor->GetWornArmor(static_cast<RE::BGSBipedObjectForm::BipedObjectSlot>(bit));
				if (!prev || prev == a_actor->GetSkin() || IsUnderBodyItem(prev) || HoldsItsSlot(a_actor, prev)) {
					continue;
				}
				auto& v = g_ubDisplaced[a_actor->GetFormID()];
				if (std::ranges::find(v, prev->GetFormID()) == v.end()) {
					v.push_back(prev->GetFormID());
					Log("under-body: '{}' ({:08X}) is in slot 50/51/61, put back afterwards", prev->GetName(), prev->GetFormID());
				}
			}
			// 1.2.2: other variants stay in the inventory, unworn (non-playable and weightless, never shown). Taking items
			// out of the inventory sends OnItemRemoved to other mods' scripts; Molag Bal's Inferno answered every one with
			// a message box ("You cannot remove souls.") and put the item back (2026-11-30)
			auto inv = a_actor->GetInventoryCounts();
			if (inv[pick] <= 0) {
				a_actor->AddObjectToContainer(pick, nullptr, 1, nullptr);
			}
			mgr->EquipObject(a_actor, pick, nullptr, 1, nullptr, false, true, false, true);
			Log("under-body on for {:08X}{}", a_actor->GetFormID(),
				pick == UnderBodyArmor() ? ""s : std::format(" (variant {:08X}: slot 50 / 51 is held)", pick->GetFormID()));
		} else if (!a_want) {
			if (worn) {
				{
					std::scoped_lock l(g_keepUbLock);
					if (g_keepUb.erase(a_actor->GetFormID())) {
						--g_keepUbCount;
					}
				}
				UnlinkBodyOverlays(a_actor->GetFormID());  // 1.2.3: before its 3D goes
				SetUnderBodySoft(a_actor, false);
				mgr->UnequipObject(a_actor, worn, nullptr, 1, nullptr, false, true, false, true);  // 1.2.2: kept in the inventory
				ShowOutfitSkinFragments(a_actor);
				g_ubOffAt[a_actor->GetFormID()] = std::chrono::steady_clock::now();
				g_ubNo3DSince.erase(a_actor->GetFormID());
				Log("under-body off for {:08X}", a_actor->GetFormID());
			} else if (g_skinHidden.contains(a_actor->GetFormID())) {
				ShowOutfitSkinFragments(a_actor);  // 1.2.1: the engine (or another mod) had taken the under-body off already
			}
			UnlinkBodyOverlays(a_actor->GetFormID());  // 1.2.3: also when it was taken off by something else
			g_ubBlockedWhy.erase(a_actor->GetFormID());
			PutBackUnderBodyDisplaced(a_actor);  // also when the engine had taken the under-body off already
		}
	}

	// the under-body's body part has its 3D attached (equipping is asynchronous, and very slow under slow motion)
	bool UnderBodyReady(RE::Actor* a_actor)
	{
		const auto& biped = a_actor->GetBiped(false);
		auto        armo = UnderBodyArmor();
		if (!biped || !armo) {
			return true;  // nothing to wait for
		}
		const auto& obj = biped->objects[RE::BIPED_OBJECTS::kFX01];
		return IsUnderBodyBase(obj.item) && obj.partClone;
	}

	void UncullUnderBody(RE::Actor* a_actor)
	{
		auto armo = UnderBodyArmor();
		// a copy (not a reference): this also runs on the animation worker threads (KeepUnderBodyShown), and holding the
		// biped keeps it alive should the main thread replace the actor's biped meanwhile (review 2026-11-25)
		const auto bp = a_actor->GetBiped(false);
		if (!armo || !bp) {
			return;
		}
		const bool soft = SoftShown(a_actor->GetFormID());
		// 1.2.1: the shoes' own skin feet show (heels): not the flat ones. 1.2.2: nor in footwear with a heel height that has
		// no skin feet of its own (closed heels, heeled boots: the flat feet poked out of the tiptoe shoe)
		const auto& feetObj = bp->objects[RE::BIPED_OBJECTS::kFeet];
		const bool  heels = feetObj.partClone && !feetObj.partClone->GetAppCulled() && feetObj.item &&
		                    IsKnownHeels(feetObj.item->As<RE::TESObjectARMO>());
		const bool  shoeFeet = heels || OutfitFeetShown(a_actor, bp);
		for (std::uint32_t i = 0; i < RE::BIPED_OBJECTS::kEditorTotal; ++i) {
			auto& o = bp->objects[i];
			if (!o.partClone || !IsUnderBodyItem(o.item)) {
				continue;
			}
			const bool hide = (soft && IsUnderBodyBase(o.item) && i == RE::BIPED_OBJECTS::kFX01) ||
			                  (shoeFeet && IsUnderBodyBase(o.item) && i == 21);  // 21: slot 51, the under-body's feet part
			if (o.partClone->GetAppCulled() != hide) {
				o.partClone->SetAppCulled(hide);
				if (i == 21 && g_settings.verboseLog) {
					Log("under-body feet part of {:08X} {} ({})", a_actor->GetFormID(), hide ? "hidden" : "shown",
						heels ? "heels" : shoeFeet ? "the shoes' own feet show" : "the shoes' own feet do not show");
				}
			}
		}
	}

	// after each animation update (Cutin's UpdateAnimation hook): a transmog mod may hide every real item that is not
	// part of the look, including the under-body; it is what shows through the holes, so it is switched back on
	void KeepUnderBodyShown(RE::Actor* a_actor)
	{
		if (g_keepUbCount.load(std::memory_order_relaxed) <= 0) {
			return;
		}
		{
			std::scoped_lock l(g_keepUbLock);
			if (!g_keepUb.contains(a_actor->GetFormID())) {
				return;
			}
		}
		UncullUnderBody(a_actor);
	}

	// ------------------------------------------------------------------ 1.2.3: RaceMenu body overlays on the under-body
	// RaceMenu (skee) draws each body overlay ("Body [Ovl#]", the spell ones "Body [SOvl#]") as a shape of its own under
	// "NPC Root [Root]", sharing the skin of the first skin shape (FaceGenRGBTint) of the item on the body slot (32): the
	// outfit. An outfit that carries only part of the skin (neck, arms) had the tattoos, body paints, dirt and the like only
	// there, and the under-body (slots 50 / 51 / 61, never a source for skee) showed none through the holes or once the
	// outfit was torn off. Outfits that carry the whole body (GT Softbody conversions) already showed them, through the copy
	// skee keeps of the hidden body. While the under-body has its 3D, the overlay shapes take the under-body's body shape
	// instead (its skin instance and vertex layout, the way skee's own RelinkOverlay does); what skee had set is remembered
	// and put back when the under-body comes off. Without RaceMenu there are no such shapes and nothing happens.
	struct OverlayLink
	{
		RE::NiPointer<RE::BSGeometry>     shape;     // skee's overlay shape
		RE::NiPointer<RE::NiSkinInstance> skeeSkin;  // what skee had linked it to (put back afterwards)
		RE::BSGraphics::VertexDesc        skeeDesc;
		RE::NiPointer<RE::NiSkinInstance> ubSkin;    // the under-body's, set by this
		RE::NiPointer<RE::NiAVObject>     ubRoot;    // the under-body part it belongs to, kept alive while linked
	};
	std::unordered_map<RE::FormID, std::vector<OverlayLink>> g_overlayLinks;  // main thread

	bool IsBodyOverlayName(std::string_view a_name)
	{
		return a_name.starts_with("Body [Ovl") || a_name.starts_with("Body [SOvl");
	}

	bool IsPlainTriShape(RE::BSGeometry* a_geo)  // skee's body overlay shapes
	{
		return a_geo && a_geo->GetType() == RE::BSGeometry::Type::kTriShape;
	}

	bool IsStaticTriShape(RE::BSGeometry* a_geo)  // a body: plain, or with segments (skee links overlays to either)
	{
		return a_geo && (a_geo->GetType() == RE::BSGeometry::Type::kTriShape || a_geo->GetType() == RE::BSGeometry::Type::kSubIndexTriShape);
	}

	// what an unlinked overlay last used is let go 2 s later, not at once: the render thread may still draw with it this
	// frame, and the under-body's own 3D may be gone already
	struct OverlayGrave
	{
		std::chrono::steady_clock::time_point at;
		RE::NiPointer<RE::NiSkinInstance>     skin;
		RE::NiPointer<RE::NiAVObject>         root;
	};
	std::vector<OverlayGrave> g_overlayGraves;  // main thread

	// the node skee hangs the body overlays on (third person)
	RE::NiNode* OverlayParent(RE::Actor* a_actor)
	{
		auto root = a_actor->Get3D(false);
		auto node = root ? root->GetObjectByName("NPC Root [Root]"sv) : nullptr;
		return node ? node->AsNode() : nullptr;
	}

	// the under-body part that shows the body (the soft one while it is shown) and its first skin shape, the way skee picks
	// the source on an outfit
	RE::BSGeometry* UnderBodySkinShape(RE::Actor* a_actor, RE::NiPointer<RE::NiAVObject>& o_root)
	{
		const auto& bp = a_actor->GetBiped(false);
		if (!bp) {
			return nullptr;
		}
		const bool  soft = SoftShown(a_actor->GetFormID());
		const auto& o = bp->objects[soft ? kSoftSlotIndex : static_cast<std::uint32_t>(RE::BIPED_OBJECTS::kFX01)];
		if (!o.partClone || !(soft ? o.item == UnderBodySoftArmor() : IsUnderBodyBase(o.item))) {
			return nullptr;
		}
		RE::BSGeometry* found = nullptr;
		RE::BSVisit::TraverseScenegraphGeometries(o.partClone.get(), [&](RE::BSGeometry* a_geo) {
			if (IsSkinShape(a_geo) && IsStaticTriShape(a_geo) && a_geo->GetGeometryRuntimeData().skinInstance) {
				found = a_geo;
				return RE::BSVisit::BSVisitControl::kStop;
			}
			return RE::BSVisit::BSVisitControl::kContinue;
		});
		if (found) {
			o_root = o.partClone;
		}
		return found;
	}

	// main thread, each update while the under-body has its 3D: link every body overlay shape that is not on it yet (new
	// shapes, shapes skee linked back to an outfit put on meanwhile, a rebuilt under-body)
	void LinkBodyOverlays(RE::Actor* a_actor)
	{
		RE::NiPointer<RE::NiAVObject> ubRoot;
		auto                          src = UnderBodySkinShape(a_actor, ubRoot);
		auto                          parent = OverlayParent(a_actor);
		if (!src || !parent) {
			return;
		}
		const auto& srcRd = src->GetGeometryRuntimeData();
		auto&       links = g_overlayLinks[a_actor->GetFormID()];
		std::erase_if(links, [&](const OverlayLink& l) {  // skee took them away
			if (l.shape && l.shape->parent == parent) {
				return false;
			}
			g_overlayGraves.push_back({ std::chrono::steady_clock::now(), l.ubSkin, l.ubRoot });
			return true;
		});
		int linked = 0;
		for (auto& child : parent->GetChildren()) {
			auto geo = child ? child->AsGeometry() : nullptr;
			if (!geo || !geo->name.c_str() || !IsBodyOverlayName(geo->name.c_str()) || !IsPlainTriShape(geo)) {
				continue;
			}
			auto& rd = geo->GetGeometryRuntimeData();
			if (rd.skinInstance.get() == srcRd.skinInstance.get()) {
				continue;
			}
			auto it = std::ranges::find_if(links, [geo](const OverlayLink& l) { return l.shape.get() == geo; });
			if (it == links.end()) {
				links.push_back({ RE::NiPointer<RE::BSGeometry>(geo), rd.skinInstance, rd.vertexDesc, nullptr, nullptr });
				it = std::prev(links.end());
			} else if (rd.skinInstance.get() != it->ubSkin.get()) {
				it->skeeSkin = rd.skinInstance;  // skee linked it anew (an outfit put on): that is what goes back
				it->skeeDesc = rd.vertexDesc;
			} else if (it->ubSkin) {
				g_overlayGraves.push_back({ std::chrono::steady_clock::now(), it->ubSkin, it->ubRoot });  // a rebuilt under-body
			}
			rd.vertexDesc = srcRd.vertexDesc;
			rd.skinInstance = srcRd.skinInstance;
			it->ubSkin = srcRd.skinInstance;
			it->ubRoot = ubRoot;
			++linked;
		}
		if (links.empty()) {
			g_overlayLinks.erase(a_actor->GetFormID());
		} else if (linked > 0) {
			Log("overlays: {} RaceMenu body overlay shape(s) of {:08X} now on the under-body's '{}'", linked, a_actor->GetFormID(),
				src->name.c_str() ? src->name.c_str() : "");
			if (g_settings.verboseLog) {  // which overlays an actor carries (each shape's diffuse texture; empty = a free slot)
				for (const auto& l : links) {
					auto        prop = l.shape->GetGeometryRuntimeData().shaderProperty.get();
					auto        lsp = prop ? netimmerse_cast<RE::BSLightingShaderProperty*>(prop) : nullptr;
					auto        mat = lsp ? static_cast<RE::BSLightingShaderMaterialBase*>(lsp->material) : nullptr;
					const char* tex = mat && mat->textureSet ? mat->textureSet->GetTexturePath(RE::BSTextureSet::Texture::kDiffuse) : nullptr;
					Log("  overlay '{}' texture '{}'{}", l.shape->name.c_str() ? l.shape->name.c_str() : "", tex ? tex : "",
						l.shape->GetAppCulled() ? " (hidden)" : "");
				}
			}
		}
	}

	// the under-body comes off (or loses its 3D, or the session is forgotten): what skee had set goes back. A shape skee has
	// linked anew meanwhile, or taken away, is left as it is
	void UnlinkBodyOverlays(RE::FormID a_id)
	{
		auto it = g_overlayLinks.find(a_id);
		if (it == g_overlayLinks.end()) {
			return;
		}
		int back = 0;
		for (auto& l : it->second) {
			if (!l.shape) {
				continue;
			}
			auto& rd = l.shape->GetGeometryRuntimeData();
			if (rd.skinInstance.get() == l.ubSkin.get()) {
				rd.skinInstance = l.skeeSkin;
				rd.vertexDesc = l.skeeDesc;
				++back;
			}
			if (l.ubSkin || l.ubRoot) {
				g_overlayGraves.push_back({ std::chrono::steady_clock::now(), l.ubSkin, l.ubRoot });
			}
		}
		g_overlayLinks.erase(it);
		if (back > 0) {
			Log("overlays: {} RaceMenu body overlay shape(s) of {:08X} back on the outfit", back, a_id);
		}
	}

	// The engine switches off the body-skin partitions that another worn item covers (that is how skin under armour is
	// normally skipped). On the under-body that would hide exactly the parts we want behind the holes, so turn them on.
	void ShowUnderBodyPartitions(RE::Actor* a_actor)
	{
		const auto& biped = a_actor->GetBiped(false);
		auto        armo = UnderBodyArmor();
		if (!biped || !armo) {
			return;
		}
		// the under-body armour carries three parts: body (slot 61), hands (slot 50), feet (slot 51)
		for (std::uint32_t slot : { static_cast<std::uint32_t>(RE::BIPED_OBJECTS::kFX01), static_cast<std::uint32_t>(RE::BIPED_OBJECTS::kDecapitateHead),
				 static_cast<std::uint32_t>(RE::BIPED_OBJECTS::kDecapitate), kSoftSlotIndex, kCarrierSlotIndex }) {
			auto& obj = biped->objects[slot];
			if (!obj.partClone || !IsUnderBodyItem(obj.item)) {
				continue;
			}
			RE::BSVisit::TraverseScenegraphGeometries(obj.partClone.get(), [&](RE::BSGeometry* a_geo) {
				auto skin = a_geo->GetGeometryRuntimeData().skinInstance.get();
				auto dism = skin ? netimmerse_cast<RE::BSDismemberSkinInstance*>(skin) : nullptr;
				if (dism) {
					auto& rd = dism->GetRuntimeData();
					for (std::int32_t p = 0; p < rd.numPartitions; ++p) {
						if (!rd.partitions[p].visible) {
							dism->UpdateDismemberPartion(rd.partitions[p].slot, true);
						}
					}
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
		}
	}

	// ------------------------------------------------------------------ Papyrus calls into other mods (OBody)
	using VmThen = std::function<void(RE::BSScript::Variable)>;

	class VmCallback : public RE::BSScript::IStackCallbackFunctor
	{
	public:
		explicit VmCallback(VmThen a_then) : m_then(std::move(a_then)) {}
		void operator()(RE::BSScript::Variable a_result) override
		{
			if (m_then) {
				m_then(a_result);
			}
		}
		void SetObject(const RE::BSTSmartPointer<RE::BSScript::Object>&) override {}

	private:
		VmThen m_then;
	};

	void CallStatic(const char* a_class, const char* a_fn, RE::BSScript::IFunctionArguments* a_args, VmThen a_then = {})
	{
		auto vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
		if (!vm) {
			delete a_args;
			return;
		}
		RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> cb(new VmCallback(std::move(a_then)));
		if (!vm->DispatchStaticCall(a_class, a_fn, a_args, cb)) {
			Log("papyrus call {}.{} failed to dispatch", a_class, a_fn);
		}
		delete a_args;
	}

	// OBody NG's ORefit reshapes the body while slot 32 is "worn". A torn-off (hidden) body piece is still worn, so
	// rebuild that actor's morphs with ORefit switched off for the moment, or back with it on when mended.
	void ResetBodyShape(RE::Actor* a_actor, bool a_naked)
	{
		if (!g_settings.resetRefit || !GetModuleHandleW(L"OBody")) {
			return;
		}
		const RE::ActorHandle h = a_actor->GetHandle();
		auto reapply = [h](VmThen a_then) {
			auto a = h.get();
			if (a) {
				CallStatic("OBodyNative", "ReapplyActorOBodyMorphs", RE::MakeFunctionArguments(static_cast<RE::Actor*>(a.get())), std::move(a_then));
			}
		};
		if (a_naked) {
			CallStatic("OBodyNative", "SetORefit", RE::MakeFunctionArguments(false), [reapply](RE::BSScript::Variable) {
				reapply([](RE::BSScript::Variable) { CallStatic("OBodyNative", "SetORefit", RE::MakeFunctionArguments(true)); });
			});
		} else {
			reapply({});
		}
		Log("OBody: body shape {} for {:08X}", a_naked ? "reset to naked" : "refit restored", a_actor->GetFormID());
	}

	// ---- stage 3 (2026-11-25): OStim NG scenes and Acheron's defeat
	// OStim NG puts the actors of a running scene in OStimExcitementFaction (OStim.esp 000D93, rank >= 0), as KK Arousal Heat reads it
	RE::TESFaction* OStimSceneFaction()
	{
		static RE::TESFaction* s_f = [] {
			auto dh = RE::TESDataHandler::GetSingleton();
			auto f = dh ? dh->LookupForm<RE::TESFaction>(0xD93, "OStim.esp") : nullptr;
			Log("OStim scene faction {}", f ? std::format("{:08X}", f->GetFormID()) : "not found (OStim.esp missing): bPauseInOStim has no effect"s);
			return f;
		}();
		return s_f;
	}

	// main thread
	bool InOStimScene(RE::Actor* a_actor)
	{
		auto f = g_settings.pauseInOStim && a_actor ? OStimSceneFaction() : nullptr;
		return f && a_actor->IsInFaction(f) && a_actor->GetFactionRank(f, a_actor->IsPlayerRef()) >= 0;
	}

	// Acheron (Acheron.psc): "All defeated actors carry the AcheronDefeated keyword" (Acheron.esm 000801). Acheron has no C++
	// interface and its events are Papyrus registrations, so the keyword is read each update
	RE::BGSKeyword* AcheronDefeatedKeyword()
	{
		static RE::BGSKeyword* s_k = [] {
			auto dh = RE::TESDataHandler::GetSingleton();
			auto k = dh ? dh->LookupForm<RE::BGSKeyword>(0x801, "Acheron.esm") : nullptr;
			Log("Acheron keyword AcheronDefeated {}", k ? std::format("{:08X}", k->GetFormID()) : "not found (Acheron.esm missing): bAcheronDefeat has no effect"s);
			return k;
		}();
		return s_k;
	}

	// main thread
	bool AcheronDefeated(RE::Actor* a_actor)
	{
		auto k = g_settings.acheronDefeat && a_actor ? AcheronDefeatedKeyword() : nullptr;
		return k && a_actor->HasKeyword(k);
	}

	void CheckMenuFont();  // below, with the settings menu (Cutin's HUD callback calls it too)

#include "Cutin.h"

	void ArousalBurst(RE::Actor* a_target);  // below, with the other onlooker code

	// ------------------------------------------------------------------ equipment break (visual only)
	std::mt19937 g_rng{ std::random_device{}() };

	float Roll() { return std::uniform_real_distribution<float>(0.0f, 1.0f)(g_rng); }

	// the user, 2026-11-23: "兜だけ壊れるようにして". Armour (not clothing) on the head (30) or hair (31) slot: cloth hoods
	// and hats stay on, circlets (42 only) too
	bool IsHelmet(const RE::TESObjectARMO* a_armo)
	{
		if (!g_settings.breakHelmet || !a_armo) {
			return false;
		}
		const auto slots = a_armo->bipedModelData.bipedObjectSlots.underlying();
		return (slots & 0b11u) != 0 && a_armo->GetArmorType() != RE::BGSBipedObjectForm::ArmorType::kClothing;
	}

	// 1.4.0 (test 2026-12-05): what covers the hair slot (31) makes the engine hide the hair, a helmet or a cloth hood
	// alike. A torn-off cloth hood (head option "全部", or 31 in sBreakSlots) left the head bald when only helmets counted
	bool HidesHair(const RE::TESObjectARMO* a_armo)
	{
		return a_armo && (a_armo->bipedModelData.bipedObjectSlots.underlying() & 0b10u) != 0;
	}

	// A helmet on the hair slot makes the engine hide the hair. Torn off, the helmet is only not drawn (it is still worn),
	// so the hair head parts are shown while it is gone and hidden again when it is mended
	void ShowHairUnderHelmet(RE::Actor* a_actor, ActorState& a_st, bool a_show)
	{
		if (!a_show) {
			for (const auto& h : a_st.hairShown) {
				if (!h.geo) {
					continue;
				}
				if (h.slot < 0) {
					h.geo->SetAppCulled(true);
				} else if (auto skin = h.geo->GetGeometryRuntimeData().skinInstance.get()) {
					if (auto dism = netimmerse_cast<RE::BSDismemberSkinInstance*>(skin)) {
						dism->UpdateDismemberPartion(static_cast<std::uint16_t>(h.slot), false);
					}
				}
			}
			if (!a_st.hairShown.empty()) {
				Log("helmet back: {} head part piece(s) hidden again on {:08X}", a_st.hairShown.size(), a_actor->GetFormID());
			}
			a_st.hairShown.clear();
			a_st.hairDumped = false;
			return;
		}
		// The engine hides the head parts under a helmet the way it hides the body under armour: the parts' dismember
		// partitions for the helmet's slots (hair 31 = partition 131, ...) are switched off. Editor IDs are not loaded in
		// the game, so every hidden piece under the face node is shown (and remembered, to hide it again when mended)
		auto face = a_actor->GetFaceNodeSkinned();
		if (!face) {
			return;
		}
		auto remember = [&](RE::BSGeometry* a_geo, int a_slot) {
			for (const auto& h : a_st.hairShown) {
				if (h.geo.get() == a_geo && h.slot == a_slot) {
					return;
				}
			}
			a_st.hairShown.push_back({ RE::NiPointer<RE::BSGeometry>(a_geo), a_slot });
			Log("helmet torn off: '{}' {} shown on {:08X}", a_geo->name.c_str() ? a_geo->name.c_str() : "",
				a_slot < 0 ? "(culled)"s : std::format("partition {}", a_slot), a_actor->GetFormID());
		};
		std::string dump;
		RE::BSVisit::TraverseScenegraphGeometries(face, [&](RE::BSGeometry* a_geo) {
			std::string parts;
			if (a_geo->GetAppCulled()) {
				a_geo->SetAppCulled(false);
				remember(a_geo, -1);
			}
			auto skin = a_geo->GetGeometryRuntimeData().skinInstance.get();
			auto dism = skin ? netimmerse_cast<RE::BSDismemberSkinInstance*>(skin) : nullptr;
			if (dism) {
				auto& rd = dism->GetRuntimeData();
				for (std::int32_t p = 0; p < rd.numPartitions; ++p) {
					const auto slot = rd.partitions[p].slot;
					if (!a_st.hairDumped) {
						parts += std::format("{}{} ", slot, rd.partitions[p].visible ? "" : "(off)");
					}
					if (!rd.partitions[p].visible) {
						dism->UpdateDismemberPartion(slot, true);
						remember(a_geo, slot);
					}
				}
			}
			if (!a_st.hairDumped) {
				dump += std::format("'{}'[{}] ", a_geo->name.c_str() ? a_geo->name.c_str() : "", parts);
			}
			return RE::BSVisit::BSVisitControl::kContinue;
		});
		if (!a_st.hairDumped) {
			a_st.hairDumped = true;
			Log("helmet torn off: face of {:08X}: {}", a_actor->GetFormID(), dump);
		}
	}

	// The engine keeps the blood on a body under the actor's "SkinnedDecalNode", each splash skinned to the bones of the body
	// it landed on, not under that body: hiding a body does not hide its blood. While TG's under-body is on, the blood of the
	// body not shown is hidden: on the 3BA body (CBPC's L/R Breast01-03) while the soft one shows, on the soft one (GT
	// Softbody's Soft_ grid) while the 3BA one shows. Off the under-body, all of it shows again (2026-11-23: the blood moved
	// apart from the body that shows).
	// main thread, per actor (review 2026-11-25: one global set kept the faded-out blood's stale pointers for ever, so every
	// tracked woman's whole 3D was walked every 250 ms from the first hidden splash on; now pruned to the shapes still there)
	std::unordered_map<RE::FormID, std::unordered_set<RE::BSGeometry*>> g_bodyDecalsHidden;

	int BodyDecalKind(RE::BSGeometry* a_geo)  // 0 either body, 1 the 3BA body's breasts, 2 GT Softbody's
	{
		auto skin = a_geo->GetGeometryRuntimeData().skinInstance.get();
		auto data = skin ? skin->skinData.get() : nullptr;
		if (!data || !skin->bones) {
			return 0;
		}
		for (std::uint32_t i = 0; i < data->GetBoneCount(); ++i) {
			auto b = skin->bones[i];
			const std::string_view n = b && b->name.c_str() ? b->name.c_str() : "";
			if (n.starts_with("Soft_")) {
				return 2;
			}
			if (n == "L Breast01" || n == "L Breast02" || n == "L Breast03" || n == "R Breast01" || n == "R Breast02" || n == "R Breast03") {
				return 1;
			}
		}
		return 0;
	}

	std::unordered_map<RE::FormID, std::chrono::steady_clock::time_point> g_bodyDecalsAt;  // throttle per actor
	std::unordered_set<RE::FormID>                                       g_bodyDecalsDiag;

	void SyncBodyDecals(RE::Actor* a_actor)
	{
		auto root = a_actor->Get3D(false);
		if (!root) {
			return;
		}
		const bool ub = WornUnderBody(a_actor) != nullptr;
		if (!ub) {
			auto hit = g_bodyDecalsHidden.find(a_actor->GetFormID());
			if (hit == g_bodyDecalsHidden.end() || hit->second.empty()) {
				return;
			}
		}
		const auto now = std::chrono::steady_clock::now();
		auto&      at = g_bodyDecalsAt[a_actor->GetFormID()];
		if (now - at < std::chrono::milliseconds(250)) {
			return;
		}
		at = now;
		auto&      hiddenSet = g_bodyDecalsHidden[a_actor->GetFormID()];
		std::unordered_set<RE::BSGeometry*> seen;
		const bool soft = ub && SoftShown(a_actor->GetFormID());
		int        hid = 0, shown = 0, kinds[3] = { 0, 0, 0 };
		std::string parents;
		// the blood's shapes are skinned decal shapes somewhere under the actor's 3D (found by their type, not a node name)
		RE::BSVisit::TraverseScenegraphGeometries(root, [&](RE::BSGeometry* a_geo) {
			if (!a_geo->AsSkinnedDecalTriShape()) {
				return RE::BSVisit::BSVisitControl::kContinue;
			}
			const int  k = ub ? BodyDecalKind(a_geo) : 0;
			++kinds[k];
			seen.insert(a_geo);
			if (!g_bodyDecalsDiag.contains(a_actor->GetFormID()) && parents.size() < 200 && a_geo->parent) {
				parents += std::format("'{}' ", a_geo->parent->name.c_str() ? a_geo->parent->name.c_str() : "");
			}
			const bool hide = ub && ((soft && k == 1) || (!soft && k == 2));
			if (hide) {
				if (!a_geo->GetAppCulled()) {
					a_geo->SetAppCulled(true);
					hiddenSet.insert(a_geo);
					++hid;
				}
			} else if (hiddenSet.erase(a_geo)) {
				a_geo->SetAppCulled(false);
				++shown;
			}
			return RE::BSVisit::BSVisitControl::kContinue;
		});
		std::erase_if(hiddenSet, [&](RE::BSGeometry* g) { return !seen.contains(g); });  // faded out or gone with the 3D
		if (hiddenSet.empty()) {
			g_bodyDecalsHidden.erase(a_actor->GetFormID());  // (hiddenSet is not used after this)
		}
		if (kinds[0] + kinds[1] + kinds[2] > 0 && g_bodyDecalsDiag.insert(a_actor->GetFormID()).second) {
			Log("blood on {:08X}: decal shapes either body {}, 3BA breasts {}, GT Softbody {} (under {})", a_actor->GetFormID(), kinds[0], kinds[1], kinds[2], parents);
		}
		if (hid || shown) {
			Log("blood on {:08X}: {} hidden (the body not shown), {} shown again", a_actor->GetFormID(), hid, shown);
		}
	}

	// Blood on the skin (the engine's skinned decals) sits on the shape that was hit and moves with that shape's bones. When
	// TG hides a shape (a torn-off piece, the 3BA body while the soft one shows) or takes it off, its blood stayed and
	// floated off the body that shows now (the user, 2026-11-23: "付着した血のテクスチャとずれてしまっている"). Each update,
	// blood on a hidden or detached skinned shape is hidden too, and shown again when the shape is.
	std::unordered_set<RE::BSGeometry*> g_decalsHidden;  // main thread: decal shapes this hid (shown again when their shape shows)

	void SyncSkinDecals()
	{
		auto dm = RE::BGSDecalManager::GetSingleton();
		if (!dm) {
			return;
		}
		// the scene's top node, found from the player's 3D: a shape whose climb ends elsewhere is no longer in the scene
		RE::NiAVObject* world = nullptr;
		if (auto pl = RE::PlayerCharacter::GetSingleton(); pl && pl->Get3D(false)) {
			for (RE::NiAVObject* o = pl->Get3D(false); o; o = o->parent) {
				world = o;
			}
		}
		std::unordered_set<RE::BSGeometry*> alive;
		int hid = 0, shown = 0;
		for (auto& e : dm->decals) {
			if (!e || e->GetType() != RE::TEMP_EFFECT_TYPE::kGeometryDecal) {
				continue;
			}
			auto d = static_cast<RE::BSTempEffectGeometryDecal*>(e.get());
			auto shape = d->decal.get();
			auto on = d->attachedGeometry.get();
			if (!shape || !on || !on->GetGeometryRuntimeData().skinInstance) {
				continue;  // decals on the world (walls, floors) are not ours
			}
			alive.insert(shape);
			// hidden: the shape or any node above it is culled; detached: the climb ends at a node with no parent below the world
			bool hide = false;
			RE::NiAVObject* top = on;
			for (RE::NiAVObject* o = on; o; o = o->parent) {
				if (o->GetAppCulled()) {
					hide = true;
					break;
				}
				top = o;
			}
			if (!hide && world && top != world) {
				hide = true;  // the shape is no longer in the scene (an item taken off)
			}
			const bool wasHidden = g_decalsHidden.contains(shape);
			if (hide && !wasHidden) {
				shape->SetAppCulled(true);
				g_decalsHidden.insert(shape);
				++hid;
			} else if (!hide && wasHidden) {
				shape->SetAppCulled(false);
				g_decalsHidden.erase(shape);
				++shown;
			}
		}
		std::erase_if(g_decalsHidden, [&](RE::BSGeometry* g) { return !alive.contains(g); });
		// diagnosis (2026-11-23): what the blood is on, every 5 s while there is any
		static auto s_lastDiag = std::chrono::steady_clock::now();
		if (std::chrono::steady_clock::now() - s_lastDiag > std::chrono::seconds(5)) {
			s_lastDiag = std::chrono::steady_clock::now();
			std::map<int, int> types;
			std::string        on;
			int                n = 0;
			for (auto& e : dm->decals) {
				if (!e) {
					continue;
				}
				++types[static_cast<int>(e->GetType())];
				if (e->GetType() == RE::TEMP_EFFECT_TYPE::kGeometryDecal && n < 12) {
					auto d = static_cast<RE::BSTempEffectGeometryDecal*>(e.get());
					if (auto g = d->attachedGeometry.get()) {
						bool culled = false;
						for (RE::NiAVObject* o = g; o; o = o->parent) {
							culled = culled || o->GetAppCulled();
						}
						on += std::format("'{}'{}{} ", g->name.c_str() ? g->name.c_str() : "", g->GetGeometryRuntimeData().skinInstance ? "(skin)" : "",
							culled ? "(hidden)" : "");
						++n;
					}
				}
			}
			if (!dm->decals.empty()) {
				std::string ts;
				for (auto& [t, c] : types) {
					ts += std::format("{}x{} ", t, c);
				}
				Log("skin decals diag: {} decal(s), types [{}], on: {}", dm->decals.size(), ts, on);
			}
		}
		if (hid || shown) {
			Log("skin decals: {} hidden with their shape, {} shown again", hid, shown);
		}
	}

	void SetBrokenVisible(RE::Actor* a_actor, ActorState& a_st, bool a_hidden)
	{
		const auto& biped = a_actor->GetBiped(false);
		if (!biped || a_st.broken.empty()) {
			return;
		}
		// Transmog mods (Outfit Gallery) draw other models: the torn item's biped entry gets the look's addon, and the same
		// addon can also be attached to spare slots under a runtime item that is not really worn. So besides the torn items'
		// own entries, any entry of an item that is not worn for real is hidden when its addon covers a torn item's slots.
		std::uint32_t brokenSlots = 0;
		for (auto id : a_st.broken) {
			if (auto armo = RE::TESForm::LookupByID<RE::TESObjectARMO>(id)) {
				brokenSlots |= armo->bipedModelData.bipedObjectSlots.underlying();
			}
		}
		auto under = UnderBodyArmor();
		auto wornForReal = [a_actor](RE::TESObjectARMO* a_armo) {
			const auto slots = a_armo->bipedModelData.bipedObjectSlots.underlying();
			const auto first = slots ? (slots & (~slots + 1)) : 0u;
			return first && a_actor->GetWornArmor(static_cast<RE::BGSBipedObjectForm::BipedObjectSlot>(first)) == a_armo;
		};
		// a torn-off body piece stays visible until the naked body under it has its 3D, or the body blinks out for a moment
		bool bodyReady = false, bodyChecked = false;
		for (std::uint32_t i = 0; i < RE::BIPED_OBJECTS::kEditorTotal; ++i) {
			auto& obj = biped->objects[i];
			if (!obj.item || !obj.partClone || obj.partClone->GetAppCulled() == a_hidden) {
				continue;
			}
			auto      armo = obj.item->As<RE::TESObjectARMO>();
			const bool own = a_st.broken.contains(obj.item->GetFormID());
			const bool look = !own && armo && !IsUnderBodyItem(armo) && obj.addon &&
			                  (obj.addon->bipedModelData.bipedObjectSlots.underlying() & brokenSlots) != 0 && !wornForReal(armo);
			if (own || look) {
				const auto slots = own ? armo ? armo->bipedModelData.bipedObjectSlots.underlying() : 0u
				                       : obj.addon->bipedModelData.bipedObjectSlots.underlying();
				if (a_hidden && (slots & (1u << 2))) {
					if (!bodyChecked) {
						bodyChecked = true;
						bodyReady = UnderBodyReady(a_actor);
						if (bodyReady) {
							ShowUnderBodyPartitions(a_actor);
						}
					}
					if (!bodyReady) {
						continue;
					}
				}
				// rip it apart on screen first (the tear shader opens it up), then hide it
				if (a_hidden && g_settings.breakEffect && g_settings.ripSeconds > 0.0f) {
					auto [rs, fresh] = a_st.ripStart.try_emplace(obj.item->GetFormID(), Clock::now());
					if (fresh || std::chrono::duration<float>(Clock::now() - rs->second).count() < g_settings.ripSeconds) {
						continue;
					}
				}
				obj.partClone->SetAppCulled(a_hidden);
			}
		}
		bool helmetGone = false;
		if (a_hidden) {
			for (auto id : a_st.broken) {
				auto armo = RE::TESForm::LookupByID<RE::TESObjectARMO>(id);
				if (HidesHair(armo)) {
					helmetGone = true;
				}
			}
		}
		if (helmetGone || !a_st.hairShown.empty()) {
			ShowHairUnderHelmet(a_actor, a_st, helmetGone);
		}
	}

	// test/diagnostics: what the actor's biped and 3D actually hold (outfit managers can draw other models)
	void DumpBiped(RE::Actor* a_actor, const char* a_when)
	{
		const auto& biped = a_actor->GetBiped(false);
		if (!biped) {
			return;
		}
		Log("DUMP {} biped of {:08X}:", a_when, a_actor->GetFormID());
		for (std::uint32_t i = 0; i < RE::BIPED_OBJECTS::kEditorTotal; ++i) {
			auto& obj = biped->objects[i];
			if (!obj.item && !obj.partClone) {
				continue;
			}
			Log("  [{}] item={:08X} '{}' addon={:08X} clone='{}' culled={}", i, obj.item ? obj.item->GetFormID() : 0,
				obj.item ? obj.item->GetName() : "", obj.addon ? obj.addon->GetFormID() : 0,
				obj.partClone && obj.partClone->name.c_str() ? obj.partClone->name.c_str() : "",
				obj.partClone ? obj.partClone->GetAppCulled() : false);
		}
		if (auto root = a_actor->Get3D(false); root && root->AsNode()) {
			std::string names;
			for (auto& c : root->AsNode()->GetChildren()) {
				if (c) {
					names += std::format("'{}'{} ", c->name.c_str() ? c->name.c_str() : "", c->GetAppCulled() ? "(culled)" : "");
				}
			}
			Log("  3D root children: {}", names);
		}
	}

	std::string SlotName(std::uint32_t a_mask)
	{
		if (a_mask & (1u << 2)) return TR("Outfit", "服");
		if (a_mask & (1u << 3)) return TR("Gloves", "手袋");
		if (a_mask & (1u << 7)) return TR("Boots", "靴");
		if (a_mask & (1u << 4)) return TR("Arm guards", "腕");
		if (a_mask & (1u << 8)) return TR("Greaves", "すね");
		if (a_mask & (1u << 19)) return TR("Waist garment", "腰の装備");
		if (a_mask & ((1u << 23) | (1u << 24))) return TR("Leg garment", "脚の装備");
		if (a_mask & 0b11u) return TR("Helmet", "兜");
		return TR("Underwear", "下着");
	}

	// 1.2.1: footwear with a heel height (RaceMenu / NiOverride: "HH_OFFSET", or the "SDTA" transform data, on the mesh's
	// root). A torn-off piece is only hidden and stays worn, so its height would stay too and the actor would float on flat
	// feet: heels get holes but are not torn off
	std::unordered_map<RE::FormID, RE::FormID> g_heelLogged;  // main thread: actor -> the heels last logged

	// seen in game 2026-11-27: the attached shoes' root did not carry HH_OFFSET (the heels were torn off); it sits deeper
	// in the attached 3D, which is searched whole now (found there for Cosplay Gala's heels)
	bool HasHeelHeight([[maybe_unused]] RE::Actor* a_actor, const RE::BSTSmartPointer<RE::BipedAnim>& a_bp, const RE::TESObjectARMO* a_armo)
	{
		if (!a_bp || !a_armo || !(a_armo->bipedModelData.bipedObjectSlots.underlying() & (1u << 7))) {
			return false;
		}
		if (IsKnownHeels(a_armo)) {
			return true;  // 1.2.2: known from an earlier look, also while its 3D is not attached
		}
		static const RE::BSFixedString kHH{ "HH_OFFSET" };
		static const RE::BSFixedString kSdta{ "SDTA" };
		bool found = false;
		for (std::uint32_t i = 0; i < RE::BIPED_OBJECTS::kEditorTotal && !found; ++i) {
			auto& o = a_bp->objects[i];
			if (o.item != a_armo || !o.partClone) {
				continue;
			}
			std::function<void(RE::NiAVObject*)> visit = [&](RE::NiAVObject* a_obj) {
				if (!a_obj || found) {
					return;
				}
				if (a_obj->GetExtraData(kHH) || a_obj->GetExtraData(kSdta)) {
					found = true;
					return;
				}
				if (auto node = a_obj->AsNode()) {
					for (auto& c : node->GetChildren()) {
						visit(c.get());
					}
				}
			};
			visit(o.partClone.get());
		}
		// (a fallback on the skeleton's "NPC" node height was tried and dropped: it is 7 with plain boots too)
		if (found) {
			std::scoped_lock l(g_heelLock);
			if (g_heelArmo.insert(a_armo->GetFormID()).second) {
				Log("heels {:08X} '{}': heel height found, remembered", a_armo->GetFormID(), a_armo->GetName());
			}
		}
		return found;
	}

	// 1.2.2 (main thread): looks at the actor's footwear once its 3D is attached, so the heels are known before the first
	// hit (UncullUnderBody hides the under-body's flat feet in them). Footwear seen without a heel height is not looked at
	// again
	std::unordered_set<RE::FormID> g_noHeelArmo;  // main thread
	void NoteHeels(RE::Actor* a_actor)
	{
		const auto& biped = a_actor->GetBiped(false);
		if (!biped) {
			return;
		}
		const auto& o = biped->objects[RE::BIPED_OBJECTS::kFeet];
		auto        armo = o.item ? o.item->As<RE::TESObjectARMO>() : nullptr;
		if (!armo || !o.partClone || armo == a_actor->GetSkin() || IsUnderBodyItem(armo) || IsKnownHeels(armo) ||
			g_noHeelArmo.contains(armo->GetFormID())) {
			return;
		}
		if (!HasHeelHeight(a_actor, biped, armo)) {
			g_noHeelArmo.insert(armo->GetFormID());
		}
	}

	// Picks one worn piece and marks it torn off. Outer pieces first; underwear only once the body piece is gone.
	// a_cutin false: no cut-in (Acheron's defeat); a_onlyPrefer: nothing else when no piece covers a_prefer
	// 1.2.0: a_force: that piece only (durability mode, its durability is 0); a_quiet: no message, effects, cut-in or event
	// and no ripping on screen (a piece at 0 put on again, or after loading a save)
	bool BreakOne(RE::Actor* a_actor, ActorState& a_st, const char* a_why, std::uint32_t a_prefer = 0, bool a_cutin = true, bool a_onlyPrefer = false,
		RE::TESObjectARMO* a_force = nullptr, bool a_quiet = false)
	{
		const auto& biped = a_actor->GetBiped(false);
		if (!biped) {
			return false;
		}
		auto skin = a_actor->GetSkin();
		auto under = UnderBodyArmor();
		bool bodyGone = false;
		for (auto id : a_st.broken) {
			auto armo = RE::TESForm::LookupByID<RE::TESObjectARMO>(id);
			if (armo && (armo->bipedModelData.bipedObjectSlots.underlying() & (1u << 2))) {
				bodyGone = true;
			}
		}
		std::vector<RE::TESObjectARMO*> candidates;
		for (std::uint32_t i = 0; i < RE::BIPED_OBJECTS::kEditorTotal; ++i) {
			auto armo = biped->objects[i].item ? biped->objects[i].item->As<RE::TESObjectARMO>() : nullptr;
			if (!armo || armo == skin || IsUnderBodyItem(armo) || IsGenitalItem(armo) || a_st.broken.contains(armo->GetFormID()) ||
				std::find(candidates.begin(), candidates.end(), armo) != candidates.end()) {
				continue;
			}
			const auto mask = armo->bipedModelData.bipedObjectSlots.underlying();
			const bool outer = (mask & g_settings.breakSlotMask) != 0 && !IsUnderwear(armo);
			const bool lastLayer = IsUnderwear(armo) && g_settings.breakUnderwear && bodyGone;
			if ((mask & (1u << 2)) && (outer || lastLayer) && !UnderBodyPossible(a_actor)) {
				continue;  // no under-body can go under it (slot 61 held, a beast form, an older esp): nothing would be left there
			}
			if (HasHeelHeight(a_actor, biped, armo)) {
				if (auto& w = g_heelLogged[a_actor->GetFormID()]; w != armo->GetFormID()) {
					w = armo->GetFormID();
					Log("heels {:08X} '{}' on {:08X}: not torn off (heel height)", armo->GetFormID(), armo->GetName(), a_actor->GetFormID());
				}
				continue;
			}
			// 1.2.2: footwear whose 3D is not attached yet (just put on, a save just loaded, 3D being rebuilt) cannot be
			// looked at for a heel height: not this time. Durability mode tries again on its next update
			if (const auto& fo = biped->objects[RE::BIPED_OBJECTS::kFeet]; (mask & (1u << 7)) && fo.item == armo && !fo.partClone) {
				if (g_settings.verboseLog) {
					Log("footwear {:08X} '{}' on {:08X}: no 3D yet, not torn off this time", armo->GetFormID(), armo->GetName(), a_actor->GetFormID());
				}
				continue;
			}
			if (outer || lastLayer || IsHelmet(armo)) {
				candidates.push_back(armo);
			}
		}
		if (a_force) {
			if (std::ranges::find(candidates, a_force) == candidates.end()) {
				return false;  // not a piece that can tear off now (no under-body possible, a slot not in sBreakSlots ...)
			}
			candidates.assign(1, a_force);
		}
		if (candidates.empty()) {
			return false;
		}
		if (a_prefer) {
			std::vector<RE::TESObjectARMO*> pick;
			for (auto c : candidates) {
				if (c->bipedModelData.bipedObjectSlots.underlying() & a_prefer) {
					pick.push_back(c);
				}
			}
			if (!pick.empty()) {
				candidates.swap(pick);
			} else if (a_onlyPrefer) {
				return false;
			}
		}
		auto armo = candidates[std::uniform_int_distribution<std::size_t>(0, candidates.size() - 1)(g_rng)];
		const auto mask = armo->bipedModelData.bipedObjectSlots.underlying();
		a_st.broken.insert(armo->GetFormID());
		if (DurabilityMode()) {
			DurSet(a_actor->GetFormID(), armo->GetFormID(), 0.0f);  // a torn-off piece is at 0 (Acheron's defeat too), or it would be mended at once
		}
		a_st.lastBreak = a_st.lastRise = Clock::now();
		if (a_quiet) {
			a_st.ripStart[armo->GetFormID()] = Clock::now() - std::chrono::duration_cast<Clock::duration>(std::chrono::duration<float>(g_settings.ripSeconds + 1.0f));
		}
		SetBrokenVisible(a_actor, a_st, true);
		Log("break ({}): {:08X} '{}' on {:08X}{}", a_why, armo->GetFormID(), armo->GetName(), a_actor->GetFormID(), a_quiet ? " (quiet)" : "");
		const bool bodyPiece = (mask & (1u << 2)) != 0;
		if (a_quiet) {
			if (bodyPiece) {
				SetUnderBody(a_actor, true);
				ResetBodyShape(a_actor, true);
				a_st.reshapeAt = Clock::now() + 300ms;
			}
			return true;
		}

		{
			SKSE::ModCallbackEvent ev{ "KSAB_EquipmentBroken", armo->GetName(), static_cast<float>(mask), a_actor };
			SKSE::GetModCallbackEventSource()->SendEvent(&ev);
		}
		if (bodyPiece) {
			SetUnderBody(a_actor, true);    // start loading the naked body now; the cut-in waits for it
			ResetBodyShape(a_actor, true);  // body piece gone: drop OBody's clothed refit shape
			a_st.reshapeAt = Clock::now() + 300ms;  // OBody refits again when the under-body's equip lands
		}
		if (a_actor->IsPlayerRef()) {
			RE::SendHUDMessage::ShowHUDMessage((g_langJa ? std::format("{}が破れ落ちた!", SlotName(mask)) : std::format("{} torn off!", SlotName(mask))).c_str());
		}
		Cutin::SpawnClothBurst(a_actor, mask);
		ArousalBurst(a_actor);
		if (a_cutin) {
			Cutin::Request(a_actor, mask, bodyPiece);
		}
		return true;
	}

	void Unbreak(RE::Actor* a_actor, ActorState& a_st)
	{
		bool bodyBack = false;
		for (auto id : a_st.broken) {
			auto armo = RE::TESForm::LookupByID<RE::TESObjectARMO>(id);
			bodyBack = bodyBack || (armo && (armo->bipedModelData.bipedObjectSlots.underlying() & (1u << 2)));
		}
		SetBrokenVisible(a_actor, a_st, false);
		if (bodyBack) {
			ResetBodyShape(a_actor, false);
		}
		if (!a_st.broken.empty()) {
			Log("unbroken: {} item(s) on {:08X}", a_st.broken.size(), a_actor->GetFormID());
			SKSE::ModCallbackEvent ev{ "KSAB_Mended", "", static_cast<float>(a_st.broken.size()), a_actor };
			SKSE::GetModCallbackEventSource()->SendEvent(&ev);
		}
		a_st.broken.clear();
		a_st.ripStart.clear();
		a_st.unbreak = false;
	}

	// ------------------------------------------------------------------ 1.2.0: durability mode (hits, pieces, mending)
	bool PlayerInInn(RE::PlayerCharacter* a_player);

	// One piece comes back (durability above 0 again): shown, its body shape / hair put back as Unbreak does for all
	void MendOne(RE::Actor* a_actor, ActorState& a_st, RE::FormID a_id)
	{
		if (!a_st.broken.erase(a_id)) {
			return;
		}
		a_st.ripStart.erase(a_id);
		auto       armo = RE::TESForm::LookupByID<RE::TESObjectARMO>(a_id);
		const auto slots = armo ? armo->bipedModelData.bipedObjectSlots.underlying() : 0u;
		std::uint32_t stillBroken = 0;
		for (auto id : a_st.broken) {
			if (auto b = RE::TESForm::LookupByID<RE::TESObjectARMO>(id)) {
				stillBroken |= b->bipedModelData.bipedObjectSlots.underlying();
			}
		}
		if (const auto& biped = a_actor->GetBiped(false)) {
			for (std::uint32_t i = 0; i < RE::BIPED_OBJECTS::kEditorTotal; ++i) {
				auto& obj = biped->objects[i];
				if (!obj.item || !obj.partClone || !obj.partClone->GetAppCulled()) {
					continue;
				}
				// its own entries, and a transmog look's entries over its slots that no other torn piece covers
				const bool own = obj.item->GetFormID() == a_id;
				const auto lookSlots = obj.addon ? obj.addon->bipedModelData.bipedObjectSlots.underlying() : 0u;
				const bool look = !own && !IsUnderBodyItem(obj.item) && (lookSlots & slots) && !(lookSlots & stillBroken);
				if (own || look) {
					obj.partClone->SetAppCulled(false);
				}
			}
		}
		if ((slots & (1u << 2)) && !BodyPieceBroken(a_st)) {
			ResetBodyShape(a_actor, false);
		}
		if (HidesHair(armo)) {
			bool otherHelmet = false;
			for (auto id : a_st.broken) {
				otherHelmet = otherHelmet || HidesHair(RE::TESForm::LookupByID<RE::TESObjectARMO>(id));
			}
			if (!otherHelmet) {
				ShowHairUnderHelmet(a_actor, a_st, false);
			}
		}
		Log("mended: {:08X} '{}' on {:08X} (durability above 0)", a_id, armo ? armo->GetName() : "", a_actor->GetFormID());
		SKSE::ModCallbackEvent ev{ "KSAB_Mended", armo ? armo->GetName() : "", 1.0f, a_actor };
		SKSE::GetModCallbackEventSource()->SendEvent(&ev);
	}

	enum class BodyPart
	{
		kHead,
		kChest,
		kHips,
		kArm,
		kHand,
		kThigh,
		kCalf,
		kFoot
	};

	const char* PartName(BodyPart a_p)
	{
		static constexpr const char* kNames[] = { "head", "chest", "hips", "arm", "hand", "thigh", "calf", "foot" };
		return kNames[static_cast<int>(a_p)];
	}

	// the body part nearest a world position: distance to each bone segment (bone origin to its child's origin)
	std::optional<BodyPart> NearestPart(RE::Actor* a_actor, const RE::NiPoint3& a_pos, float& a_dist)
	{
		struct Seg
		{
			const char* a;
			const char* b;  // nullptr: a point
			BodyPart    part;
		};
		static constexpr Seg kSegs[] = {
			{ "NPC Head [Head]", nullptr, BodyPart::kHead },
			{ "NPC Spine2 [Spn2]", "NPC Neck [Neck]", BodyPart::kChest },
			{ "NPC Spine1 [Spn1]", "NPC Spine2 [Spn2]", BodyPart::kChest },
			{ "NPC Pelvis [Pelv]", "NPC Spine1 [Spn1]", BodyPart::kHips },
			{ "NPC L UpperArm [LUar]", "NPC L Forearm [LLar]", BodyPart::kArm },
			{ "NPC R UpperArm [RUar]", "NPC R Forearm [RLar]", BodyPart::kArm },
			{ "NPC L Forearm [LLar]", "NPC L Hand [LHnd]", BodyPart::kArm },
			{ "NPC R Forearm [RLar]", "NPC R Hand [RHnd]", BodyPart::kArm },
			{ "NPC L Hand [LHnd]", nullptr, BodyPart::kHand },
			{ "NPC R Hand [RHnd]", nullptr, BodyPart::kHand },
			{ "NPC L Thigh [LThg]", "NPC L Calf [LClf]", BodyPart::kThigh },
			{ "NPC R Thigh [RThg]", "NPC R Calf [RClf]", BodyPart::kThigh },
			{ "NPC L Calf [LClf]", "NPC L Foot [Lft ]", BodyPart::kCalf },
			{ "NPC R Calf [RClf]", "NPC R Foot [Rft ]", BodyPart::kCalf },
			{ "NPC L Foot [Lft ]", nullptr, BodyPart::kFoot },
			{ "NPC R Foot [Rft ]", nullptr, BodyPart::kFoot },
		};
		auto root = a_actor->Get3D(false);
		if (!root) {
			return std::nullopt;
		}
		auto pos = [root](const char* a_name, RE::NiPoint3& a_out) {
			auto n = root->GetObjectByName(a_name);
			if (!n) {
				return false;
			}
			a_out = n->world.translate;
			return true;
		};
		std::optional<BodyPart> best;
		float                   bestD = 1e30f;
		for (const auto& s : kSegs) {
			RE::NiPoint3 a, b;
			if (!pos(s.a, a)) {
				continue;
			}
			float d;
			if (s.b && pos(s.b, b)) {
				const auto  v = b - a;
				const float len2 = v.Dot(v);
				const float t = len2 > 1e-4f ? std::clamp((a_pos - a).Dot(v) / len2, 0.0f, 1.0f) : 0.0f;
				d = a_pos.GetDistance(a + v * t);
			} else {
				d = a_pos.GetDistance(a);
			}
			if (d < bestD) {
				bestD = d;
				best = s.part;
			}
		}
		a_dist = bestD;
		return best;
	}

	// hits without a position (spells, area effects): a body part at random, weighted by its size
	BodyPart RandomPart()
	{
		static constexpr std::pair<BodyPart, float> kWeights[] = { { BodyPart::kHead, 5.0f }, { BodyPart::kChest, 30.0f }, { BodyPart::kHips, 20.0f },
			{ BodyPart::kArm, 12.0f }, { BodyPart::kHand, 5.0f }, { BodyPart::kThigh, 15.0f }, { BodyPart::kCalf, 8.0f }, { BodyPart::kFoot, 5.0f } };
		float r = Roll() * 100.0f;
		for (auto [p, w] : kWeights) {
			if (r < w) {
				return p;
			}
			r -= w;
		}
		return BodyPart::kChest;
	}

	// The worn piece a hit on this body part wears down: the outer pieces over that part in order, then the underwear
	// under them (chest: a top on slot 56; hips: the other underwear), then the body piece (32). nullptr: nothing there.
	// Only pieces armour break can take (sBreakSlots, helmets, underwear) wear down; cloaks, jewellery and the like do not.
	RE::TESObjectARMO* DurPick(RE::Actor* a_actor, const ActorState& a_st, BodyPart a_part)
	{
		using Slot = RE::BGSBipedObjectForm::BipedObjectSlot;
		auto usable = [&](RE::TESObjectARMO* a_armo) {
			return a_armo && a_armo != a_actor->GetSkin() && !IsUnderBodyItem(a_armo) && !IsGenitalItem(a_armo) &&
			       !a_st.broken.contains(a_armo->GetFormID());
		};
		auto outer = [&](int a_slot) -> RE::TESObjectARMO* {
			auto w = a_actor->GetWornArmor(static_cast<Slot>(1u << (a_slot - 30)));
			if (!usable(w) || IsUnderwear(w)) {
				return nullptr;
			}
			const auto m = w->bipedModelData.bipedObjectSlots.underlying();
			// 1.4.0: a piece with holes on (sTearSlots) wears down too, even when it does not tear off. Not on a head hit
			// (slots 30 / 31): a cloth hood (vanilla ones are 31 + 42) wore nothing before either
			const bool tearOnly = TearSlotOn(w) && a_slot != 30 && a_slot != 31;
			return ((m & g_settings.breakSlotMask) || IsHelmet(w) || tearOnly) ? w : nullptr;
		};
		auto under = [&](bool a_top) -> RE::TESObjectARMO* {
			for (int slot = 30; slot <= 61; ++slot) {
				const std::uint32_t bit = 1u << (slot - 30);
				if (!(g_settings.underwearSlotMask & bit)) {
					continue;
				}
				auto w = a_actor->GetWornArmor(static_cast<Slot>(bit));
				if (!usable(w) || !IsUnderwear(w) || !(TearSlotOn(w) || g_settings.breakUnderwear)) {
					continue;  // 1.4.0: underwear with neither holes nor tearing off does not wear down
				}
				const bool top = (w->bipedModelData.bipedObjectSlots.underlying() & (1u << 26)) != 0;  // slot 56
				if (top == a_top) {
					return w;
				}
			}
			return nullptr;
		};
		auto first = [&](std::initializer_list<int> a_slots) -> RE::TESObjectARMO* {
			for (int s : a_slots) {
				if (auto w = outer(s)) {
					return w;
				}
			}
			return nullptr;
		};
		RE::TESObjectARMO* w = nullptr;
		switch (a_part) {
		case BodyPart::kHead:
			w = first({ 30, 31 });
			break;
		case BodyPart::kChest:
			w = first({ 32 });
			if (!w) {
				w = under(true);
			}
			break;
		case BodyPart::kHips:
			w = first({ 32, 49, 53, 54 });
			if (!w) {
				w = under(false);
			}
			break;
		case BodyPart::kArm:
			w = first({ 34, 32 });
			break;
		case BodyPart::kHand:
			w = first({ 33, 34, 32 });
			break;
		case BodyPart::kThigh:
			w = first({ 32, 53, 54 });
			break;
		case BodyPart::kCalf:
			w = first({ 38, 32, 53, 54 });
			break;
		case BodyPart::kFoot:
			w = first({ 37, 38 });
			break;
		}
		return w ? w : first({ 32 });  // nothing over that part: the body piece, if worn
	}

	// main thread: one hit on a tracked actor in durability mode
	void DurHit(RE::Actor* a_actor, ActorState& a_st, std::optional<RE::NiPoint3> a_pos, bool a_power, bool a_blocked, const char* a_what)
	{
		const auto&             s = g_settings;
		float                   dist = 0.0f;
		std::optional<BodyPart> part = a_pos ? NearestPart(a_actor, *a_pos, dist) : std::nullopt;
		const bool              placed = part.has_value() && dist < 60.0f;  // further off: not a reliable position
		const BodyPart          p = placed ? *part : RandomPart();
		auto                    armo = DurPick(a_actor, a_st, p);
		if (!armo) {
			if (s.verboseLog) {
				Log("durability: {} hit on {:08X} at {} ({}): nothing worn there", a_what, a_actor->GetFormID(), PartName(p), placed ? "placed" : "random");
			}
			return;
		}
		const float loss = s.durPerHit * (a_power ? s.durPowerMult : 1.0f) * (a_blocked ? s.durBlockMult : 1.0f) * (a_pos ? 1.0f : s.durSpellMult);
		const float before = DurGet(a_actor->GetFormID(), armo->GetFormID());
		const float after = std::max(0.0f, before - loss / (100.0f * DurScale(armo)));
		DurSet(a_actor->GetFormID(), armo->GetFormID(), after);
		a_st.lastRise = Clock::now();
		if (s.verboseLog || after <= 0.0f) {
			Log("durability: {} hit on {:08X} at {} ({}{}): '{}' {:.2f} -> {:.2f}", a_what, a_actor->GetFormID(), PartName(p), placed ? "placed" : "random",
				placed ? std::format(", {:.0f} units", dist) : ""s, armo->GetName(), before, after);
		}
		if (after <= 0.0f && s.enableBreak) {
			BreakOne(a_actor, a_st, "durability 0", 0, true, false, armo);
		}
	}

	// sleeping / waiting: every remembered piece mends by hours x fRepairPerHour
	void DurRest(float a_hours, bool a_sleep)
	{
		const auto& s = g_settings;
		if (!DurabilityMode() || !s.repairOnRest) {
			return;
		}
		if (a_hours <= 0.0f) {
			Log("durability: {} but no game time passed: nothing mended", a_sleep ? "slept" : "waited");
			return;
		}
		auto player = RE::PlayerCharacter::GetSingleton();
		if (a_sleep && s.restoreOnlyInInn && !(player && PlayerInInn(player))) {
			Log("durability: slept {:.1f} h outside an inn: not mended", a_hours);
			return;
		}
		const float add = a_hours * s.repairPerHour;
		std::size_t n = 0, full = 0;
		{
			std::scoped_lock l(g_durLock);
			for (auto it = g_dur.begin(); it != g_dur.end();) {
				it->second += add;
				++n;
				if (it->second >= 0.9999f) {
					it = g_dur.erase(it);
					++full;
				} else {
					++it;
				}
			}
		}
		Log("durability: {} {:.1f} h: {} piece(s) mended by {:.2f} ({} fully)", a_sleep ? "slept" : "waited", a_hours, n, add, full);
		if (n > 0) {
			RE::SendHUDMessage::ShowHUDMessage(TR("Armor Break: your clothes were mended a little while you rested", "Armor Break: 休んでいる間に服が少し直った"));
		}
	}

	// a worn piece's tear amount from its durability, on the same curve as health (fHealthStart / fHealthFull / fCurve)
	float PieceAmount(RE::Actor* a_actor, RE::TESObjectARMO* a_armo)
	{
		return a_armo ? TargetAmount(DurGet(a_actor->GetFormID(), a_armo->GetFormID())) : 0.0f;
	}

	bool DurTracksPiece(RE::Actor* a_actor, RE::TESObjectARMO* a_armo)
	{
		return a_armo && a_armo != a_actor->GetSkin() && !IsUnderBodyItem(a_armo) && !IsGenitalItem(a_armo);
	}

	// Acheron's defeat in durability mode: every worn piece worn down to (at least) the given tear amount
	void DurDefeat(RE::Actor* a_actor, float a_tear)
	{
		const auto& s = g_settings;
		const float frac = s.healthStart - std::pow(std::clamp(a_tear, 0.0f, 1.0f), 1.0f / std::max(s.curve, 0.01f)) * (s.healthStart - s.healthFull);
		const auto& biped = a_actor->GetBiped(false);
		for (std::uint32_t i = 0; biped && i < RE::BIPED_OBJECTS::kEditorTotal; ++i) {
			auto armo = biped->objects[i].item ? biped->objects[i].item->As<RE::TESObjectARMO>() : nullptr;
			if (DurTracksPiece(a_actor, armo) && DurGet(a_actor->GetFormID(), armo->GetFormID()) > frac) {
				DurSet(a_actor->GetFormID(), armo->GetFormID(), frac);
			}
		}
	}

	// every update in durability mode: torn-off pieces whose durability is above 0 again come back; a worn piece at 0 that
	// is not torn off (put on again, or after loading a save) is torn off quietly. Sets the actor's overall tear amount
	// (the body piece's, else the most torn piece's) and returns the most torn worn piece's amount.
	float DurSync(RE::Actor* a_actor, ActorState& a_st, bool a_hold)
	{
		if (!a_hold) {
			std::vector<RE::FormID> back;
			for (auto id : a_st.broken) {
				if (DurGet(a_actor->GetFormID(), id) > 0.0f) {
					back.push_back(id);
				}
			}
			for (auto id : back) {
				MendOne(a_actor, a_st, id);
			}
		}
		float       most = 0.0f, body = -1.0f;
		const auto& biped = a_actor->GetBiped(false);
		std::unordered_set<RE::TESObjectARMO*> seen;
		for (std::uint32_t i = 0; biped && i < RE::BIPED_OBJECTS::kEditorTotal; ++i) {
			auto armo = biped->objects[i].item ? biped->objects[i].item->As<RE::TESObjectARMO>() : nullptr;
			if (!DurTracksPiece(a_actor, armo) || !seen.insert(armo).second) {
				continue;
			}
			const auto id = armo->GetFormID();
			const float f = DurGet(a_actor->GetFormID(), id);
			if (f <= 0.0f && !a_st.broken.contains(id) && !a_hold && g_settings.enableBreak && !a_actor->IsDead()) {
				BreakOne(a_actor, a_st, "durability 0, worn again", 0, false, false, armo, true);
			}
			if (a_st.broken.contains(id)) {
				continue;
			}
			const float pa = TargetAmount(f);
			most = std::max(most, pa);
			if (armo->bipedModelData.bipedObjectSlots.underlying() & (1u << 2)) {
				body = pa;
			}
		}
		a_st.amount = body >= 0.0f ? body : most;
		return most;
	}

	// ------------------------------------------------------------------ body landmarks for the region bias
	// Bone origins in the body mesh's skin space = bind-pose model space, the same space the shader samples.
	struct Landmarks
	{
		bool         ok = false;
		RE::NiPoint3 breast, butt, crotch, thigh;
	};
	std::unordered_map<RE::FormID, Landmarks> g_landmarks;  // main thread

	bool BonePos(RE::NiSkinInstance* a_skin, std::string_view a_name, RE::NiPoint3& a_out)
	{
		auto data = a_skin ? a_skin->skinData.get() : nullptr;
		if (!data || !a_skin->bones) {
			return false;
		}
		for (std::uint32_t i = 0; i < data->GetBoneCount(); ++i) {
			auto b = a_skin->bones[i];
			if (!b || b->name != a_name) {
				continue;
			}
			const auto&        t = data->GetBoneDataSkinToBone(i);  // skin -> bone: v_b = s R v + t
			const auto&        R = t.rotate;
			const RE::NiPoint3 m{ -t.translate.x, -t.translate.y, -t.translate.z };
			const float        s = t.scale != 0.0f ? t.scale : 1.0f;
			a_out = { (R.entry[0][0] * m.x + R.entry[1][0] * m.y + R.entry[2][0] * m.z) / s,
				(R.entry[0][1] * m.x + R.entry[1][1] * m.y + R.entry[2][1] * m.z) / s,
				(R.entry[0][2] * m.x + R.entry[1][2] * m.y + R.entry[2][2] * m.z) / s };
			return true;
		}
		return false;
	}

	bool PairPos(RE::NiSkinInstance* a_skin, std::string_view a_l, std::string_view a_r, RE::NiPoint3& a_out)
	{
		RE::NiPoint3 l, r;
		if (!BonePos(a_skin, a_l, l) || !BonePos(a_skin, a_r, r)) {
			return false;
		}
		a_out = { (std::abs(l.x) + std::abs(r.x)) * 0.5f, (l.y + r.y) * 0.5f, (l.z + r.z) * 0.5f };
		return true;
	}

	Landmarks MeasureLandmarks(RE::Actor* a_actor)
	{
		Landmarks   lm;
		const auto& biped = a_actor->GetBiped(false);
		if (!biped) {
			return lm;
		}
		// the under-body (slot 60) carries the full body skeleton weights; fall back to whatever is in the body slot
		for (std::uint32_t slot : { std::uint32_t(RE::BIPED_OBJECTS::kFX01), std::uint32_t(RE::BIPED_OBJECTS::kBody) }) {
			auto& obj = biped->objects[slot];
			if (!obj.partClone || lm.ok) {
				continue;
			}
			RE::BSVisit::TraverseScenegraphGeometries(obj.partClone.get(), [&](RE::BSGeometry* a_geo) {
				auto skin = a_geo->GetGeometryRuntimeData().skinInstance.get();
				Landmarks t;
				if (PairPos(skin, "L Breast02", "R Breast02", t.breast) && PairPos(skin, "NPC L Butt", "NPC R Butt", t.butt) &&
					PairPos(skin, "NPC L FrontThigh", "NPC R FrontThigh", t.thigh) &&
					(BonePos(skin, "Clitoral1", t.crotch) || BonePos(skin, "VaginaB1", t.crotch) || BonePos(skin, "NPC Pelvis [Pelv]", t.crotch))) {
					t.crotch.x = 0.0f;
					t.ok = true;
					lm = t;
					return RE::BSVisit::BSVisitControl::kStop;
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
		}
		if (lm.ok) {
			Log("landmarks {:08X}: breast ({:.1f},{:.1f},{:.1f}) butt ({:.1f},{:.1f},{:.1f}) crotch ({:.1f},{:.1f},{:.1f}) thigh ({:.1f},{:.1f},{:.1f})",
				a_actor->GetFormID(), lm.breast.x, lm.breast.y, lm.breast.z, lm.butt.x, lm.butt.y, lm.butt.z, lm.crotch.x, lm.crotch.y,
				lm.crotch.z, lm.thigh.x, lm.thigh.y, lm.thigh.z);
		}
		return lm;
	}

	void ApplyLandmarks(RE::Actor* a_actor, TearCB& a_cb)
	{
		auto& lm = g_landmarks[a_actor->GetFormID()];
		if (!lm.ok) {
			lm = MeasureLandmarks(a_actor);
		}
		const auto& s = g_settings;
		auto        put = [&](float* a_dst, const RE::NiPoint3& a_p, float a_r) {
            a_dst[0] = a_p.x;
            a_dst[1] = a_p.y;
            a_dst[2] = a_p.z;
            a_dst[3] = lm.ok ? a_r : 0.0f;
		};
		put(a_cb.breast, lm.breast, s.breastRadius);
		put(a_cb.butt, lm.butt, s.buttRadius);
		put(a_cb.crotch, lm.crotch, s.crotchRadius);
		put(a_cb.thigh, lm.thigh, s.thighRadius);
	}

	bool PlayerInInn(RE::PlayerCharacter* a_player)
	{
		auto loc = a_player->GetCurrentLocation();
		for (int depth = 0; loc && depth < 4; ++depth, loc = loc->parentLoc) {
			if (loc->HasKeywordString("LocTypeInn")) {
				return true;
			}
		}
		return false;
	}

	// ------------------------------------------------------------------ exposure, onlookers, outside interface
	// How bared an actor is, 0..1: the tear amount, plus a lot for the body piece gone and a little per other piece.
	float Exposure(const ActorState& a_st)
	{
		float e = a_st.amount * 0.6f;
		for (auto id : a_st.broken) {
			auto armo = RE::TESForm::LookupByID<RE::TESObjectARMO>(id);
			const auto m = armo ? armo->bipedModelData.bipedObjectSlots.underlying() : 0u;
			e += (m & (1u << 2)) ? 0.5f : (m & ((1u << 19) | (1u << 22) | (1u << 23) | (1u << 24))) ? 0.25f : 0.08f;
		}
		return std::clamp(e, 0.0f, 1.0f);
	}

	bool SloInstalled()
	{
		static const bool ok = [] {
			auto dh = RE::TESDataHandler::GetSingleton();
			return dh && dh->LookupModByName("SexLabAroused.esm") && (GetModuleHandleW(L"SexlabArousedNG") || GetModuleHandleW(L"OSLAroused"));
		}();
		return ok;
	}

	// Onlookers of the other sex who can see a_target: alive adults, in range, with line of sight. A woman's torn clothes
	// arouse the men who see her; a man's (1.1.0) the women who see him
	template <class F>
	void ForEachOnlooker(RE::Actor* a_target, F&& a_fn)
	{
		auto lists = RE::ProcessLists::GetSingleton();
		auto player = RE::PlayerCharacter::GetSingleton();
		auto tbase = a_target ? a_target->GetActorBase() : nullptr;
		if (!lists || !tbase) {
			return;
		}
		const auto tsex = tbase->GetSex();
		if (tsex != RE::SEX::kFemale && tsex != RE::SEX::kMale) {
			return;
		}
		const auto want = tsex == RE::SEX::kFemale ? RE::SEX::kMale : RE::SEX::kFemale;
		std::vector<RE::Actor*> obs;
		if (player) {
			obs.push_back(player);
		}
		for (auto& h : lists->highActorHandles) {
			if (auto o = h.get()) {
				obs.push_back(o.get());
			}
		}
		for (auto o : obs) {
			auto base = o ? o->GetActorBase() : nullptr;
			if (!base || o == a_target || base->GetSex() != want || o->IsDead() || o->IsChild()) {
				continue;
			}
			if (o->GetPosition().GetDistance(a_target->GetPosition()) > g_settings.arousalRange) {
				continue;
			}
			bool b = false;
			if (!o->HasLineOfSight(a_target, b)) {
				continue;
			}
			a_fn(o);
		}
	}

	void AddArousal(RE::Actor* a_who, float a_amount)
	{
		if (a_amount > 0.0f) {
			CallStatic("OSLArousedNative", "ModifyArousal", RE::MakeFunctionArguments(static_cast<RE::Actor*>(a_who), static_cast<float>(a_amount)));
		}
	}

	// main thread: a piece was torn off in front of these onlookers
	void ArousalBurst(RE::Actor* a_target)
	{
		if (!g_settings.arousalEnable || !SloInstalled() || g_settings.arousalOnBreak <= 0.0f) {
			return;
		}
		int n = 0;
		ForEachOnlooker(a_target, [&](RE::Actor* o) {
			AddArousal(o, g_settings.arousalOnBreak);
			++n;
		});
		if (n) {
			Log("arousal: +{:.1f} for {} onlooker(s) of {:08X}", g_settings.arousalOnBreak, n, a_target->GetFormID());
		}
	}

	// Read by the Papyrus functions below (VM threads), refreshed by Update (main thread).
	// SkyrimNet decorator ksab_tear: "" or e.g. "clothes torn (chest, hips); outfit, gloves torn off"
	const char* SlotNameEn(std::uint32_t a_mask)
	{
		if (a_mask & (1u << 2)) return "outfit";
		if (a_mask & (1u << 3)) return "gloves";
		if (a_mask & (1u << 7)) return "boots";
		if (a_mask & (1u << 4)) return "arm guards";
		if (a_mask & (1u << 8)) return "greaves";
		if (a_mask & (1u << 19)) return "waist garment";
		if (a_mask & ((1u << 23) | (1u << 24))) return "leg garments";
		if (a_mask & 0b11u) return "helmet";
		return "underwear";
	}

	std::string TearText(const ActorState& a_st)
	{
		std::string out;
		if (g_settings.enableTear && a_st.amount > 0.05f) {
			out = a_st.amount < 0.35f ? "clothes slightly torn" : a_st.amount < 0.7f ? "clothes torn" : "clothes badly torn";
			if (g_settings.regionBias > 0.0f) {
				out += " (chest, hips)";  // the region bias opens breasts, crotch, buttocks and thighs first
			}
		}
		std::vector<std::string_view> parts;
		for (auto id : a_st.broken) {
			auto armo = RE::TESForm::LookupByID<RE::TESObjectARMO>(id);
			const std::string_view n = SlotNameEn(armo ? armo->bipedModelData.bipedObjectSlots.underlying() : 0u);
			if (std::ranges::find(parts, n) == parts.end()) {
				parts.push_back(n);
			}
		}
		if (!parts.empty()) {
			std::string off;
			for (auto n : parts) {
				off += (off.empty() ? "" : ", ") + std::string(n);
			}
			out += (out.empty() ? "" : "; ") + off + " torn off";
		}
		return out;
	}

	struct PublicState
	{
		float         amount = 0.0f;
		std::uint32_t brokenMask = 0;
		float         exposure = 0.0f;
		std::string   text;  // SkyrimNet decorator ksab_tear
	};
	std::mutex                                     g_pubLock;
	std::unordered_map<RE::FormID, PublicState>    g_pub;

	PublicState GetPublic(RE::Actor* a)
	{
		std::scoped_lock l(g_pubLock);
		auto             it = a ? g_pub.find(a->GetFormID()) : g_pub.end();
		return it != g_pub.end() ? it->second : PublicState{};
	}

	// Scriptname KSAB: for SkyrimNet / other mods to read how undressed someone is
	float PapGetTearAmount(RE::StaticFunctionTag*, RE::Actor* a) { return GetPublic(a).amount; }
	std::int32_t PapGetBrokenSlotMask(RE::StaticFunctionTag*, RE::Actor* a) { return static_cast<std::int32_t>(GetPublic(a).brokenMask); }
	float PapGetExposure(RE::StaticFunctionTag*, RE::Actor* a) { return GetPublic(a).exposure; }
	bool PapIsBodyExposed(RE::StaticFunctionTag*, RE::Actor* a) { return (GetPublic(a).brokenMask & (1u << 2)) != 0; }
	// 1.2.0: 0..1 durability of that actor's piece (1 = intact or never hit; -1 = no actor / armour). Kept in health mode too
	float PapGetDurability(RE::StaticFunctionTag*, RE::Actor* a, RE::TESObjectARMO* b) { return a && b ? DurGet(a->GetFormID(), b->GetFormID()) : -1.0f; }
	// 1.2.0: 0 = health mode, 1 = durability mode
	std::int32_t PapGetDamageMode(RE::StaticFunctionTag*) { return g_settings.damageMode; }

	// SkyrimNet C++ API (PublicAPI.h, as KK Intimate Actions registers its kkdv_* decorators): ksab_tear. Called on
	// SkyrimNet's worker threads: it reads only g_pub (built on the main thread each update), never game data
	using SNRegisterDecorator = bool (*)(const char*, const char*, std::function<std::string(RE::Actor*)>);

	void RegisterTearDecorator()  // kDataLoaded
	{
		const auto dll = GetModuleHandleW(L"SkyrimNet.dll");
		if (!dll) {
			return;
		}
		const auto version = reinterpret_cast<int (*)()>(GetProcAddress(dll, "PublicGetVersion"));
		const auto reg = reinterpret_cast<SNRegisterDecorator>(GetProcAddress(dll, "PublicRegisterDecorator"));
		const int  v = version ? version() : 0;
		if (!reg || v < 5) {
			Log("SkyrimNet C++ API: no PublicRegisterDecorator (API v{}): ksab_tear not registered", v);
			return;
		}
		auto fn = [](RE::Actor* a) -> std::string {
			if (!a) {
				return "";
			}
			std::scoped_lock l(g_pubLock);
			auto             it = g_pub.find(a->GetFormID());
			return it == g_pub.end() ? std::string() : it->second.text;
		};
		const char* desc = "Kagura Style Armor Break: how torn this character's clothes are, e.g. 'clothes torn (chest, hips); outfit torn off', or empty";
		const bool  ok = reg("ksab_tear", desc, fn);
		Log("SkyrimNet C++ API v{}: decorator ksab_tear {}", v, ok ? "registered" : "NOT registered");
	}

	bool RegisterPapyrus(RE::BSScript::IVirtualMachine* a_vm)
	{
		a_vm->RegisterFunction("GetTearAmount", "KSAB", PapGetTearAmount);
		a_vm->RegisterFunction("GetBrokenSlotMask", "KSAB", PapGetBrokenSlotMask);
		a_vm->RegisterFunction("GetExposure", "KSAB", PapGetExposure);
		a_vm->RegisterFunction("IsBodyExposed", "KSAB", PapIsBodyExposed);
		a_vm->RegisterFunction("GetDurability", "KSAB", PapGetDurability);
		a_vm->RegisterFunction("GetDamageMode", "KSAB", PapGetDamageMode);
		Log("papyrus functions registered (KSAB)");
		return true;
	}

	// ------------------------------------------------------------------ loading a save
	// Loading a save can keep the player's (and nearby actors') biped 3D when the same items are worn in the save, so a
	// torn-off piece hidden here would stay hidden with nobody tracking it any more: the body vanished after a reload.
	// Before the load every torn piece is shown again and all state is forgotten; after it, the remembered pieces are
	// checked once more (the 3D may come back a little later).
	struct TornMemo
	{
		RE::FormID              actor = 0;
		std::vector<RE::FormID> items;
		bool                    body = false;
	};
	std::vector<TornMemo> g_tornAtLoad;  // main thread

	void ForgetSession(const char* a_why)
	{
		Cutin::Stop(a_why);
		for (auto& [id, st] : g_states) {
			if (st.broken.empty()) {
				continue;
			}
			auto a = RE::TESForm::LookupByID<RE::Actor>(id);
			g_tornAtLoad.push_back({ id, { st.broken.begin(), st.broken.end() }, BodyPieceBroken(st) });
			if (a) {
				SetBrokenVisible(a, st, false);
			}
			Log("{}: showing {} torn item(s) of {:08X} again", a_why, st.broken.size(), id);
		}
		// 1.2.1 (Nexus report): the outfit's skin fragments hidden over the under-body, and the blood hidden on the body not
		// shown, are shown again too: the loaded save may wear the same outfit with no under-body, and the engine then keeps
		// this 3D as it is
		{
			std::vector<RE::FormID> ids;
			for (auto& [id, geos] : g_skinHidden) {
				ids.push_back(id);
			}
			for (auto id : ids) {
				Log("{}: showing the outfit's skin fragments of {:08X} again", a_why, id);
				ShowOutfitSkinFragments(id);
			}
			g_skinHidden.clear();
		}
		// 1.2.3: the body overlays linked to an under-body go back to what skee had set
		{
			std::vector<RE::FormID> ids;
			for (auto& [id, links] : g_overlayLinks) {
				ids.push_back(id);
			}
			for (auto id : ids) {
				UnlinkBodyOverlays(id);
			}
			g_overlayLinks.clear();
		}
		for (auto& [id, hidden] : g_bodyDecalsHidden) {
			auto a = RE::TESForm::LookupByID<RE::Actor>(id);
			auto root = a ? a->Get3D(false) : nullptr;
			if (!root || hidden.empty()) {
				continue;
			}
			// only shapes still under the actor's 3D are touched (the remembered pointers may be gone)
			RE::BSVisit::TraverseScenegraphGeometries(root, [&](RE::BSGeometry* a_geo) {
				if (hidden.contains(a_geo)) {
					a_geo->SetAppCulled(false);
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
		}
		g_states.clear();
		g_landmarks.clear();
		g_mendAll = false;
		{
			std::scoped_lock l(g_keepUbLock);
			g_keepUb.clear();
			g_keepUbCount = 0;
		}
		{
			std::scoped_lock l(g_ubLock);
			g_ubActors.clear();
		}
		{
			std::scoped_lock l(g_pubLock);
			g_pub.clear();
		}
		// review 2026-11-25: these outlived the load too. A stale "soft under-body shown" hid the 3BA body part of the next
		// under-body for a moment, and a stale "pushed off" entry put an item from the other save back on
		{
			std::scoped_lock l(g_softLock);
			g_softShown.clear();
		}
		g_softDisplaced.clear();
		g_ubDisplaced.clear();
		g_ubBlockedWhy.clear();
		g_genOn.clear();
		g_genWhy.clear();
		g_genDiag.clear();
		g_ubOffAt.clear();
		g_ubNo3DSince.clear();
		g_ubRetry.clear();
		g_heelLogged.clear();
		g_bodyDecalsHidden.clear();
		g_bodyDecalsAt.clear();
		g_snapshot.store(std::make_shared<const Snapshot>(), std::memory_order_release);
	}

	// main thread, after the load: the remembered torn pieces are shown, and OBody's refit shape is back
	void ShowTornAfterLoad(bool a_last)
	{
		for (auto& m : g_tornAtLoad) {
			auto a = RE::TESForm::LookupByID<RE::Actor>(m.actor);
			const auto& biped = a ? a->GetBiped(false) : nullptr;
			if (!biped) {
				continue;
			}
			// 1.2.0: a piece torn off again after the load (durability mode: its durability is 0) stays hidden
			auto st = g_states.find(m.actor);
			for (std::uint32_t i = 0; i < RE::BIPED_OBJECTS::kEditorTotal; ++i) {
				auto& obj = biped->objects[i];
				if (obj.item && obj.partClone && obj.partClone->GetAppCulled() &&
					std::ranges::find(m.items, obj.item->GetFormID()) != m.items.end() &&
					!(st != g_states.end() && st->second.broken.contains(obj.item->GetFormID()))) {
					obj.partClone->SetAppCulled(false);
					Log("after load: showed {:08X} on {:08X} again", obj.item->GetFormID(), m.actor);
				}
			}
			if (a_last && m.body && !(st != g_states.end() && BodyPieceBroken(st->second))) {
				ResetBodyShape(a, false);
			}
		}
		if (a_last) {
			g_tornAtLoad.clear();
		}
	}

	void Update()
	{
		g_taskPending = false;
		Cutin::Poll();
		auto player = RE::PlayerCharacter::GetSingleton();
		auto lists = RE::ProcessLists::GetSingleton();
		if (!player || !lists) {
			return;
		}
		const auto now = Clock::now();
		if (g_mendAll.exchange(false)) {
			for (auto& [id, st] : g_states) {
				st.amount = 0.0f;
				st.unbreak = true;
			}
			const auto nDur = DurMendActor(0);  // 1.2.0: every remembered durability back to full
			Log("mended: all tracked actors ({} durability entr{} cleared)", nDur, nDur == 1 ? "y" : "ies");
		}

		std::vector<RE::Actor*> actors;
		actors.push_back(player);
		for (auto& h : lists->highActorHandles) {
			if (auto a = h.get(); a) {
				actors.push_back(a.get());
			}
		}

		const int   dbg = g_debugStep.load();
		auto        snap = std::make_shared<Snapshot>();
		std::size_t trackedActors = 0;
		for (auto a : actors) {
			if (!IsTracked(a, player)) {
				continue;
			}
			++trackedActors;
			auto& st = g_states[a->GetFormID()];
			// OStim scene (bPauseInOStim): everything holds still; the mend timer is moved on by the scene's length
			const bool inScene = InOStimScene(a);
			if (inScene != st.inScene) {
				st.inScene = inScene;
				if (inScene) {
					st.sceneSince = now;
				} else {
					st.lastRise += std::chrono::duration_cast<Clock::duration>(now - st.sceneSince);
					st.sceneEnd = now;
				}
				Log("OStim scene {} for {:08X} (tear {:.2f}, {} piece(s) torn off)", inScene ? "began" : "ended", a->GetFormID(), st.amount, st.broken.size());
			}
			// the torn pieces a scene took off are kept through it and for a few seconds after (OStim redresses then)
			const bool holdTorn = inScene || (st.sceneEnd.time_since_epoch().count() != 0 && now - st.sceneEnd < 4s);
			// Acheron's defeat (bAcheronDefeat): the clothes give way once when she goes down
			const bool defeated = AcheronDefeated(a);
			if (defeated != st.defeated) {
				st.defeated = defeated;
				Log("Acheron: {:08X} {}", a->GetFormID(), defeated ? "defeated" : "rescued");
				if (defeated && !inScene && !a->IsDead()) {
					if (g_settings.acheronTear > st.amount) {
						st.amount = g_settings.acheronTear;
					}
					if (DurabilityMode()) {
						DurDefeat(a, g_settings.acheronTear);  // 1.2.0: every worn piece worn down to that tear amount
					}
					st.lastRise = now;
					if (g_settings.acheronBreakBody && g_settings.enableBreak) {
						BreakOne(a, st, "Acheron defeat", 1u << 2, false, true);
					}
				}
			}
			if (st.defeated) {
				st.lastRise = now;  // not mended by time while defeated
			}
			if (!a->IsDead() && !inScene && !DurabilityMode()) {
				const float target = TargetAmount(HealthFraction(a));
				if (target > st.amount + 0.001f) {
					st.amount = target;
					st.lastRise = now;
				} else if ((st.amount > 0.0f || !st.broken.empty()) && !a->IsInCombat() &&
						   std::chrono::duration<float>(now - st.lastRise).count() > g_settings.restoreSeconds) {
					st.amount = 0.0f;
					st.unbreak = true;
					Log("mended by time: {:08X}", a->GetFormID());
				}
			}
			// clothes changed (outfit managers like Outfit Gallery, auto-outfits, the player's own equipping): a torn piece
			// that is no longer worn is forgotten, so the new clothes are not shown torn off. The worn flag comes from the
			// inventory, not the 3D, so a 3D rebuild (slot briefly empty) does not count as taking it off.
			// (not during an OStim scene: what the scene undresses is torn again when it is put back on)
			if (!st.broken.empty() && !st.unbreak && !holdTorn) {
				std::vector<RE::FormID> gone;
				bool                    bodyGone = false, helmetGone = false;
				for (auto id : st.broken) {
					auto       armo = RE::TESForm::LookupByID<RE::TESObjectARMO>(id);
					const auto slots = armo ? armo->bipedModelData.bipedObjectSlots.underlying() : 0u;
					const auto first = slots ? (slots & (~slots + 1)) : 0u;
					const bool worn = first && a->GetWornArmor(static_cast<RE::BGSBipedObjectForm::BipedObjectSlot>(first)) == armo;
					if (!worn) {
						gone.push_back(id);
						bodyGone = bodyGone || (slots & (1u << 2));
						helmetGone = helmetGone || (slots & 0b11u);
					}
				}
				// review 2026-11-25: a torn-off helmet really taken off: the engine shows the hair itself now. Forget the hair
				// pieces shown for it without hiding them again (SetBrokenVisible below would, and the hair vanished)
				if (helmetGone && !st.hairShown.empty()) {
					Log("torn helmet taken off {:08X}: {} hair piece(s) left to the engine", a->GetFormID(), st.hairShown.size());
					st.hairShown.clear();
					st.hairDumped = false;
				}
				for (auto id : gone) {
					st.broken.erase(id);
					st.ripStart.erase(id);
				}
				if (!gone.empty()) {
					Log("{} torn item(s) taken off {:08X} (changed clothes); {} still torn", gone.size(), a->GetFormID(), st.broken.size());
					if (bodyGone && !BodyPieceBroken(st)) {
						ResetBodyShape(a, false);
					}
				}
			}
			float durMax = 0.0f;  // 1.2.0: the most torn worn piece (durability mode)
			if (DurabilityMode() && !st.unbreak) {
				durMax = DurSync(a, st, holdTorn);
			}
			if (st.unbreak) {
				Unbreak(a, st);
			}
			SetBrokenVisible(a, st, true);  // 3D rebuilds bring broken pieces back; keep them hidden
			SyncBodyDecals(a);
			if (st.reshapeAt.time_since_epoch().count() != 0 && now >= st.reshapeAt) {
				st.reshapeAt = {};
				if (BodyPieceBroken(st)) {
					ResetBodyShape(a, true);
				}
			}

			const float amount = dbg >= 0 ? dbg * 0.25f : st.amount;
			const bool  realTear = g_settings.enableTear && (DurabilityMode() && dbg < 0 ? durMax : amount) > 0.0f;
			// 1.4.0: the always-there holes (fBaseCoverage) keep everyone "tearing"; with nothing torn yet (baseOnly) the
			// under-body pushes nothing off and the holes wait for it (no world showing through while it loads)
			const bool  tearing = realTear || BaseHoles();
			const bool  baseOnly = tearing && !realTear && st.broken.empty();
			if (!tearing && st.broken.empty()) {
				SetUnderBody(a, false);
				continue;
			}
			// 1.4.0: the body piece (by the inventory) and whether sTearSlots gives it holes. Without holes there and nothing
			// torn off, no under-body is needed
			auto       bodyWorn = a->GetWornArmor(RE::BGSBipedObjectForm::BipedObjectSlot::kBody);
			const bool bodyOutfit = bodyWorn && bodyWorn != a->GetSkin() && !IsUnderBodyItem(bodyWorn);
			const bool bodyHoles = bodyOutfit && TearSlotOn(bodyWorn);
			if (st.broken.empty() && bodyOutfit && !bodyHoles) {
				SetUnderBody(a, false);
			}
			// back to the always-there holes after a mend: the under-body put on for real tearing may have pushed accessories
			// off; take it off (they are put back) and on again without pushing anything off
			if (baseOnly && WornUnderBody(a) && g_ubDisplaced.contains(a->GetFormID())) {
				Log("always-there holes only on {:08X}: under-body put on again without pushing accessories off", a->GetFormID());
				SetUnderBody(a, false);
			}
			// clothes taken off while torn (nothing worn on the body by the inventory, nothing torn left): the actor's own
			// body is there again, so the under-body comes off now, not at the mend. With the 3BA / soft under-body it
			// otherwise lay on top of the real body (2026-11-23: two bodies, the blood on one moving apart from the other).
			// The worn flag comes from the inventory, not the 3D, so a 3D rebuild does not take it off.
			if (st.broken.empty()) {
				auto body = a->GetWornArmor(RE::BGSBipedObjectForm::BipedObjectSlot::kBody);
				if (!body || body == a->GetSkin() || IsUnderBodyItem(body)) {
					SetUnderBody(a, false);
				}
			}
			// only ever switched on here; it comes off when the actor is mended (amount 0). Turning it off whenever the
			// body slot looked empty made it flip every rebuild, because the slot is briefly empty while 3D reloads.
			// in an OStim scene with no body outfit on (undressed), the under-body would lie on the real body: off for now
			if (holdTorn && !WearsBodyOutfit(a)) {
				SetUnderBody(a, false);
			} else if ((WearsBodyOutfit(a) && bodyHoles) || !st.broken.empty()) {
				SetUnderBody(a, true, baseOnly);
				// worn by the inventory but no 3D for a while (not during a cut-in, whose slow motion holds equipping back):
				// take it off; it is put on again a moment later (see g_ubOffAt)
				// 1.2.2: not while the game is paused (a message box, a menu): 3D is not attached then, and this went on
				// counting, took the under-body off and on again and again (2026-11-30, a message box another mod showed on
				// every change of the inventory). The count starts again after the pause. At most 3 tries in a row, then a
				// rest of 60 s
				const bool paused = RE::UI::GetSingleton() && RE::UI::GetSingleton()->GameIsPaused();
				if (WornUnderBody(a) && !UnderBodyReady(a) && !Cutin::g.active && !paused) {
					auto [it, fresh] = g_ubNo3DSince.try_emplace(a->GetFormID(), now);
					auto& retry = g_ubRetry[a->GetFormID()];
					if (!fresh && now - it->second > 4s && now >= retry.restUntil) {
						if (++retry.count > 3) {
							retry.count = 0;
							retry.restUntil = now + 60s;
							g_ubNo3DSince.erase(it);
							Log("under-body of {:08X} still has no 3D after 3 tries: waiting 60 s before the next", a->GetFormID());
						} else {
							Log("under-body of {:08X} is worn but has no 3D: put on again (try {})", a->GetFormID(), retry.count);
							SetUnderBody(a, false);
						}
					}
				} else {
					g_ubNo3DSince.erase(a->GetFormID());
					if (!paused && WornUnderBody(a) && UnderBodyReady(a)) {
						g_ubRetry.erase(a->GetFormID());
					}
				}
				if (WornUnderBody(a)) {
					// 1.2.1: only once the under-body has its 3D. Worn by the inventory is not enough: under a cut-in's slow
					// motion the equip lags, and the neck, chest and arms were hidden with nothing under them for that time
					if (UnderBodyReady(a)) {
						HideOutfitSkinFragments(a);
					} else if (g_skinHidden.contains(a->GetFormID())) {
						ShowOutfitSkinFragments(a);  // the under-body's 3D is being rebuilt: the outfit's skin shows meanwhile
					}
					ShowUnderBodyPartitions(a);
					// a transmog mod can switch the under-body's 3D off with the rest of the real outfit; it is what shows
					// through the holes, so keep it on (also every frame after the animation update, see KeepUnderBodyShown)
					// the chest bare: the game's own body (GT Softbody) instead of the 3BA one (bUnderBodySoftWhenBare)
					SetUnderBodySoft(a, g_settings.underBodySoftWhenBare && g_underBodyModelApplied && !IsCopiedSkinRace(a->GetRace()) &&
										   (a->GetActorBase() && a->GetActorBase()->GetSex() == RE::SEX::kFemale) && ChestBare(a, st));
					// 1.1.0: a man's genitals only once the piece covering them is torn off (not through a hole)
					SetGenitalCarrier(a, g_settings.maleGenitalsOnBreak && IsMale(a) && GenitalsBared(a, st));
					LogGenitalState(a, st);
					NoteHeels(a);  // 1.2.2: known before the first hit, for the feet part below
					UncullUnderBody(a);
					// 1.2.3: RaceMenu's body overlays (tattoos and the like) on the under-body while it has its 3D
					if (UnderBodyReady(a)) {
						LinkBodyOverlays(a);
					} else {
						UnlinkBodyOverlays(a->GetFormID());
					}
					{
						std::scoped_lock l(g_keepUbLock);
						if (g_keepUb.insert(a->GetFormID()).second) {
							++g_keepUbCount;
						}
					}
				}
			}
			const auto& s = g_settings;
			TearCB      cb{};
			cb.params[0] = ThresholdForCoverage(CoverageFor(amount));  // 1.4.0: from the always-there holes to the upper limit
			cb.params[1] = s.noiseFrequency;
			cb.params[2] = s.edgeWidth;
			cb.params[3] = s.edgeDarkness;
			const std::uint32_t id = a->GetFormID();
			cb.seed[0] = static_cast<float>((id * 2654435761u) % 997u) * 0.731f;
			cb.seed[1] = static_cast<float>((id * 40503u) % 991u) * 0.577f;
			cb.seed[2] = static_cast<float>((id * 69069u) % 983u) * 0.419f;
			cb.seed[3] = s.fibre;
			cb.style[0] = s.regionBias;
			cb.style[1] = s.grain;
			cb.style[2] = s.fringe;
			cb.style[3] = s.grime * amount;
			cb.scrap[0] = s.scrapEdge ? 1.0f : 0.0f;
			cb.scrap[1] = s.scrapLength;
			cb.scrap[2] = s.scrapOpacity;
			cb.scrap[3] = s.scrapBrightness;
			ApplyLandmarks(a, cb);

			// underwear starts tearing only late, with its own pattern, so it shows through the outfit's holes first
			const float uwAmount = std::clamp((amount - s.underwearStart) / std::max(1.0f - s.underwearStart, 0.01f), 0.0f, 1.0f);
			TearCB      uw = cb;
			uw.params[0] = ThresholdForCoverage(CoverageFor(uwAmount));
			uw.seed[0] += 57.3f;
			uw.seed[1] += 21.9f;
			uw.seed[2] += 38.1f;
			uw.style[3] = s.grime * uwAmount;

			// pieces ripping away right now: every geometry of the piece, threshold racing up to almost all gone
			if (!st.ripStart.empty()) {
				const auto& biped = a->GetBiped(false);
				for (std::uint32_t i = 0; biped && i < RE::BIPED_OBJECTS::kEditorTotal; ++i) {
					auto& obj = biped->objects[i];
					if (!obj.item || !obj.partClone || obj.partClone->GetAppCulled()) {
						continue;
					}
					auto rs = st.ripStart.find(obj.item->GetFormID());
					if (rs == st.ripStart.end() || std::chrono::duration<float>(now - rs->second).count() >= s.ripSeconds) {
						continue;
					}
					Snapshot::Entry e;
					e.cb = cb;
					e.cb.scrap[0] = 1.0f;  // ragged black rims while it rips
					e.ripStart = rs->second;
					e.ripDur = s.ripSeconds;
					e.thrFrom = DurabilityMode() && dbg < 0 ? ThresholdForCoverage(CoverageFor(PieceAmount(a, obj.item->As<RE::TESObjectARMO>()))) : cb.params[0];
					e.thrTo = ThresholdForCoverage(0.97f);
					RE::BSVisit::TraverseScenegraphGeometries(obj.partClone.get(), [&](RE::BSGeometry* g) {
						if (snap->map.insert_or_assign(g, e).second) {
							snap->keep.emplace_back(g);
						}
						return RE::BSVisit::BSVisitControl::kContinue;
					});
				}
			}
			if (!tearing) {
				continue;  // only broken pieces: nothing else to tear
			}
			// 1.4.0: the always-there holes only once the under-body shows through them (none at all where none can be put on)
			if (baseOnly && bodyHoles && !UnderBodyReady(a)) {
				continue;
			}

			std::vector<ArmourGeo> geos;
			CollectArmourGeometry(a, geos);
			if (DurabilityMode()) {
				// 1.2.0: each piece by its own durability (underwear too), with its own pattern offset
				std::unordered_map<RE::TESObjectARMO*, TearCB> byPiece;
				for (const auto& ag : geos) {
					auto [it, fresh] = byPiece.try_emplace(ag.armo);
					if (fresh) {
						const float pa = dbg >= 0 ? dbg * 0.25f : PieceAmount(a, ag.armo);
						it->second = cb;
						it->second.params[0] = ThresholdForCoverage(CoverageFor(pa));  // 1.4.0: 0 only without always-there holes
						it->second.style[3] = s.grime * pa;
						const std::uint32_t h = ag.armo ? ag.armo->GetFormID() * 2246822519u : 0u;
						it->second.seed[0] += static_cast<float>(h % 101u) * 0.37f;
						it->second.seed[1] += static_cast<float>((h >> 8) % 103u) * 0.29f;
						it->second.seed[2] += static_cast<float>((h >> 16) % 107u) * 0.23f;
					}
					if (it->second.params[0] <= 0.0f) {
						continue;  // an intact piece: the normal draw
					}
					if (snap->map.emplace(ag.geo, Snapshot::Entry{ it->second }).second) {
						snap->keep.emplace_back(ag.geo);
					}
				}
				continue;
			}
			for (const auto& ag : geos) {
				if (ag.underwear && uw.params[0] <= 0.0f) {
					continue;  // intact underwear: leave it to the normal draw
				}
				if (snap->map.emplace(ag.geo, Snapshot::Entry{ ag.underwear ? uw : cb }).second) {
					snap->keep.emplace_back(ag.geo);
				}
			}
		}
		// cut-in blush: the actor's head parts get a buffer with only KKBlush set (the shader applies it to FaceGen draws)
		{
			RE::NiPointer<RE::Actor> ba;
			const float              lvl = Cutin::BlushLevel(ba);
			auto                     root = ba && lvl > 0.0f ? ba->Get3D(false) : nullptr;
			auto                     face = root ? root->GetObjectByName("BSFaceGenNiNodeSkinned"sv) : nullptr;
			if (face) {
				TearCB fc{};
				fc.blush[0] = lvl * std::clamp(g_settings.cutinBlushStrength, 0.0f, 1.0f);
				fc.blush[1] = 0.0f;  // no hatch lines
				RE::BSVisit::TraverseScenegraphGeometries(face, [&](RE::BSGeometry* g) {
					if (snap->map.emplace(g, Snapshot::Entry{ fc }).second) {
						snap->keep.emplace_back(g);
					}
					return RE::BSVisit::BSVisitControl::kContinue;
				});
			}
		}
		// Wet Function Redux on the head: WFR raises the body skin's specular strength but in this setup never finds the
		// head, so the neck shows a seam between wet body and dry head. The player's face draws get the body's strength
		// in KKBlush.z, and the patched shader uses it for the face when it is higher than the face's own.
		if (g_settings.wfrHeadFollowsBody) {
			auto  pc = RE::PlayerCharacter::GetSingleton();
			auto  root = pc ? pc->Get3D(false) : nullptr;
			auto  face = root ? root->GetObjectByName("BSFaceGenNiNodeSkinned"sv) : nullptr;
			float strength = 0.0f;
			if (face) {
				RE::BSVisit::TraverseScenegraphGeometries(root, [&](RE::BSGeometry* g) {
					auto prop = g->GetGeometryRuntimeData().shaderProperty.get();
					auto lsp = prop ? netimmerse_cast<RE::BSLightingShaderProperty*>(prop) : nullptr;
					if (lsp && lsp->material && lsp->material->GetFeature() == RE::BSShaderMaterial::Feature::kFaceGenRGBTint && !g->GetAppCulled()) {
						const auto m = static_cast<RE::BSLightingShaderMaterialBase*>(lsp->material);
						const float c = std::max({ m->specularColor.red, m->specularColor.green, m->specularColor.blue });
						strength = std::max(strength, m->specularColorScale * c);
					}
					return RE::BSVisit::BSVisitControl::kContinue;
				});
			}
			if (face && strength > 0.0f) {
				TearCB wc{};
				wc.blush[2] = strength;
				RE::BSVisit::TraverseScenegraphGeometries(face, [&](RE::BSGeometry* g) {
					auto [it, inserted] = snap->map.try_emplace(g, Snapshot::Entry{ wc });
					if (inserted) {
						snap->keep.emplace_back(g);
					} else {
						it->second.cb.blush[2] = strength;
					}
					return RE::BSVisit::BSVisitControl::kContinue;
				});
			}
		}
		g_snapshot.store(std::move(snap), std::memory_order_release);
		TexTear::Sync();

		// 1.2.1: any actor (tracked or not any more) whose outfit skin this hid but who no longer wears the under-body, taken
		// off by something else: the skin shows again
		if (!g_skinHidden.empty()) {
			std::vector<RE::FormID> stale;
			for (auto& [id, geos] : g_skinHidden) {
				auto a = RE::TESForm::LookupByID<RE::Actor>(id);
				if (!a || !WornUnderBody(a) || !UnderBodyReady(a)) {
					stale.push_back(id);
				}
			}
			for (auto id : stale) {
				Log("under-body of {:08X} gone (or without its 3D) but its outfit's skin hidden: shown again", id);
				ShowOutfitSkinFragments(id);
			}
		}
		// 1.2.3: the same for the body overlays linked to the under-body
		if (!g_overlayLinks.empty()) {
			std::vector<RE::FormID> stale;
			for (auto& [id, links] : g_overlayLinks) {
				auto a = RE::TESForm::LookupByID<RE::Actor>(id);
				if (!a || !WornUnderBody(a) || !UnderBodyReady(a)) {
					stale.push_back(id);
				}
			}
			for (auto id : stale) {
				UnlinkBodyOverlays(id);
			}
		}
		if (!g_overlayGraves.empty()) {
			std::erase_if(g_overlayGraves, [now = std::chrono::steady_clock::now()](const OverlayGrave& g) { return now - g.at > 2s; });
		}

		// public state for Papyrus, and onlookers' arousal every 2 s
		{
			std::scoped_lock l(g_pubLock);
			g_pub.clear();
			for (auto& [id, st] : g_states) {
				PublicState ps;
				ps.amount = st.amount;
				ps.exposure = Exposure(st);
				ps.text = TearText(st);
				for (auto bid : st.broken) {
					if (auto armo = RE::TESForm::LookupByID<RE::TESObjectARMO>(bid)) {
						ps.brokenMask |= armo->bipedModelData.bipedObjectSlots.underlying();
					}
				}
				g_pub.emplace(id, ps);
			}
		}
		static Clock::time_point s_lastArousal{};
		if (g_settings.arousalEnable && SloInstalled() && g_settings.arousalPerSec > 0.0f && now - s_lastArousal >= 2s) {
			s_lastArousal = now;
			std::unordered_map<RE::Actor*, float> best;  // each onlooker takes the most exposed actor of the other sex they can see
			for (auto a : actors) {
				auto it = g_states.find(a->GetFormID());
				const float e = it != g_states.end() ? Exposure(it->second) : 0.0f;
				if (e < 0.05f || !IsTracked(a, player)) {
					continue;
				}
				ForEachOnlooker(a, [&](RE::Actor* o) { best[o] = std::max(best[o], e); });
			}
			for (auto& [o, e] : best) {
				AddArousal(o, g_settings.arousalPerSec * 2.0f * e);
			}
		}

		// (SyncSkinDecals looked in the decal manager's list; the body's blood is not kept there but under each actor's
		// "Skinned Decal Node": SyncBodyDecals does it. Not called.)

		if (g_settings.verboseLog && now - g_lastStats > 5s) {
			g_lastStats = now;
			auto cur = g_snapshot.load();
			Log("stats: tracked actors={} torn geometries={} draws torn/all={}/{} b13 left to another mod={} debug={}", trackedActors,
				cur ? cur->map.size() : 0, g_tornDraws.exchange(0), g_allDraws.exchange(0), g_foreignB13Draws.exchange(0), dbg);
			if (TexTear::g_on) {
				Log("texture mode: {} garments known, {} paintings, {} draws", TexTear::g_pieces.size(), TexTear::g_bakes.exchange(0), TexTear::g_draws.exchange(0));
			}
			const auto pt = g_diagLastPixelTech.load();
			Log("diag: b13 checked={} overwritten-before-restore={} lastRawTech=0x{:08X} lastPixelTech=0x{:08X} pixelSkinnedBit={}",
				g_diagChecked.exchange(0), g_diagOverwritten.exchange(0), g_diagLastRawTech.load(), pt, (pt & 0x2) != 0);
			if (auto& biped = player->GetBiped(false); biped) {
				for (std::uint32_t i : { std::uint32_t(RE::BIPED_OBJECTS::kBody), std::uint32_t(RE::BIPED_OBJECTS::kFX01) }) {
					auto& o = biped->objects[i];
					Log("  biped[{}] item={:08X} addon={:08X} part={}", i, o.item ? o.item->GetFormID() : 0, o.addon ? o.addon->GetFormID() : 0,
						o.partClone ? "yes" : "no");
					if (o.partClone) {
						RE::BSVisit::TraverseScenegraphGeometries(o.partClone.get(), [&](RE::BSGeometry* g) {
							std::string parts;
							auto sk = g->GetGeometryRuntimeData().skinInstance.get();
							if (auto d = sk ? netimmerse_cast<RE::BSDismemberSkinInstance*>(sk) : nullptr) {
								auto& rd = d->GetRuntimeData();
								for (std::int32_t p = 0; p < rd.numPartitions; ++p) {
									parts += std::format(" {}:{}", rd.partitions[p].slot, rd.partitions[p].visible ? "on" : "off");
								}
							}
							Log("    geo '{}' culled={} partitions:{}", g->name.c_str() ? g->name.c_str() : "", g->GetAppCulled(), parts);
							return RE::BSVisit::BSVisitControl::kContinue;
						});
					}
				}
			}
			if (cur) {
				for (auto& [g, cb] : cur->map) {
					auto name = g->name.c_str();
					Log("  torn geo: '{}' threshold={:.3f}", name ? name : "", cb.cb.params[0]);
				}
			}
		}
	}

	// re-read the INI whenever it changes on disk, so tuning needs no restart
	void WatchIni()
	{
		static std::filesystem::file_time_type s_last{};
		static int                             s_tick = 0;
		if (++s_tick % 5 != 0) {
			return;
		}
		std::error_code ec;
		const auto      path = std::filesystem::absolute(L"Data\\SKSE\\Plugins\\KSAB.ini");
		const auto      t = std::filesystem::last_write_time(path, ec);
		if (ec) {
			return;
		}
		if (s_last == std::filesystem::file_time_type{}) {
			s_last = t;
			return;
		}
		if (t != s_last) {
			s_last = t;
			SKSE::GetTaskInterface()->AddTask([] {
				LoadSettings();
				g_debugStep = g_settings.testForceStep >= 0 ? std::clamp(g_settings.testForceStep, 0, 4) : g_debugStep.load();
				Log("ini reloaded (forced step {})", g_debugStep.load());
			});
		}
	}

	void MaybeSaveSettings();

	void Ticker()
	{
		for (;;) {
			std::this_thread::sleep_for(200ms);
			WatchIni();
			MaybeSaveSettings();
			if (!g_taskPending.exchange(true)) {
				SKSE::GetTaskInterface()->AddTask([] { Update(); });
			}
		}
	}

	// ------------------------------------------------------------------ events
	class InputSink : public RE::BSTEventSink<RE::InputEvent*>
	{
	public:
		RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const* a_event, RE::BSTEventSource<RE::InputEvent*>*) override
		{
			if (!a_event) {
				return RE::BSEventNotifyControl::kContinue;
			}
			for (auto e = *a_event; e; e = e->next) {
				if (e->GetEventType() != RE::INPUT_EVENT_TYPE::kButton || e->GetDevice() != RE::INPUT_DEVICE::kKeyboard) {
					continue;
				}
				auto b = e->AsButtonEvent();
				if (!b || g_settings.debugHotkey == 0 || !b->IsDown() || b->GetIDCode() != g_settings.debugHotkey) {
					continue;
				}
				auto ui = RE::UI::GetSingleton();
				if (ui && (ui->GameIsPaused() || ui->IsMenuOpen(RE::Console::MENU_NAME))) {
					continue;
				}
				int next = g_debugStep.load() + 1;
				if (next > 4) {
					next = -1;
				}
				g_debugStep = next;
				Log("debug hotkey: forced tear {}", next < 0 ? "off (auto)"s : std::format("{}%", next * 25));
				SKSE::GetTaskInterface()->AddTask([next] {
					const auto msg = next < 0 ? std::string(TR("Armor Break: by health", "Armor Break: 自動(HP連動)")) :
					                            (g_langJa ? std::format("Armor Break: 破れ {}%", next * 25) : std::format("Armor Break: torn {}%", next * 25));
					RE::SendHUDMessage::ShowHUDMessage(msg.c_str());
				});
			}
			return RE::BSEventNotifyControl::kContinue;
		}
	};

	// 1.2.0: game days when the Sleep/Wait menu opened; the hours rested are measured from there when the sleep / wait
	// ends (the menu stays open while the time passes, and closes only afterwards)
	std::atomic<float> g_restFromDays{ -1.0f };

	float GameDays()
	{
		auto c = RE::Calendar::GetSingleton();
		return c ? c->GetDaysPassed() : 0.0f;
	}

	float RestHours()
	{
		const float from = g_restFromDays.exchange(-1.0f);
		return from < 0.0f ? 0.0f : std::clamp((GameDays() - from) * 24.0f, 0.0f, 24.0f * 30.0f);
	}

	class SleepSink : public RE::BSTEventSink<RE::TESSleepStopEvent>
	{
	public:
		RE::BSEventNotifyControl ProcessEvent(const RE::TESSleepStopEvent*, RE::BSTEventSource<RE::TESSleepStopEvent>*) override
		{
			if (DurabilityMode()) {  // 1.2.0: by the hours slept
				const float hours = RestHours();
				SKSE::GetTaskInterface()->AddTask([hours] { DurRest(hours, true); });
				return RE::BSEventNotifyControl::kContinue;
			}
			if (!g_settings.restoreOnSleep) {
				return RE::BSEventNotifyControl::kContinue;
			}
			auto player = RE::PlayerCharacter::GetSingleton();
			if (g_settings.restoreOnlyInInn && !(player && PlayerInInn(player))) {
				Log("slept outside an inn: not mended");
				return RE::BSEventNotifyControl::kContinue;
			}
			g_mendAll = true;
			return RE::BSEventNotifyControl::kContinue;
		}
	};

	// 1.2.0: waiting mends in durability mode (anywhere; bRestoreOnlyInInn is for sleeping)
	class WaitSink : public RE::BSTEventSink<RE::TESWaitStopEvent>
	{
	public:
		RE::BSEventNotifyControl ProcessEvent(const RE::TESWaitStopEvent*, RE::BSTEventSource<RE::TESWaitStopEvent>*) override
		{
			if (DurabilityMode()) {
				const float hours = RestHours();
				SKSE::GetTaskInterface()->AddTask([hours] { DurRest(hours, false); });
			}
			return RE::BSEventNotifyControl::kContinue;
		}
	} g_waitSink;

	// 1.2.0: the player sitting down at a grindstone or an armour workbench mends the player's pieces (durability mode)
	class FurnitureSink : public RE::BSTEventSink<RE::TESFurnitureEvent>
	{
	public:
		RE::BSEventNotifyControl ProcessEvent(const RE::TESFurnitureEvent* a_event, RE::BSTEventSource<RE::TESFurnitureEvent>*) override
		{
			if (!a_event || !DurabilityMode() || !g_settings.repairAtSmithing || a_event->type != RE::TESFurnitureEvent::FurnitureEventType::kEnter ||
				!a_event->actor || !a_event->actor->IsPlayerRef() || !a_event->targetFurniture) {
				return RE::BSEventNotifyControl::kContinue;
			}
			auto base = a_event->targetFurniture->GetBaseObject();
			auto furn = base ? base->As<RE::TESFurniture>() : nullptr;
			// Skyrim.esm: CraftingSmithingSharpeningWheel 088108, CraftingSmithingArmorTable 0ADB78
			if (!furn || !(furn->HasKeywordID(0x088108) || furn->HasKeywordID(0x0ADB78))) {
				return RE::BSEventNotifyControl::kContinue;
			}
			SKSE::GetTaskInterface()->AddTask([] {
				auto player = RE::PlayerCharacter::GetSingleton();
				if (!player) {
					return;
				}
				const auto n = DurMendActor(player->GetFormID());
				Log("durability: the player used a grindstone / armour workbench: {} piece(s) mended", n);
				if (n > 0) {
					RE::SendHUDMessage::ShowHUDMessage(TR("Armor Break: your clothes and armour are mended", "Armor Break: 服と防具を直した"));
				}
			});
			return RE::BSEventNotifyControl::kContinue;
		}
	} g_furnitureSink;

	// ------------------------------------------------------------------ test only: start an OStim scene with a male partner
	void TestStartOStim()
	{
		auto player = RE::PlayerCharacter::GetSingleton();
		auto lists = RE::ProcessLists::GetSingleton();
		if (!player || !lists) {
			return;
		}
		RE::Actor* partner = nullptr;
		float      best = 0.0f;
		// always spawn a known vanilla male: nearby "males" can be invisible helper actors OStim rejects
		if (!partner) {
			auto npc = RE::TESForm::LookupByID<RE::TESNPC>(g_settings.testOStimNpc);
			if (!npc) {
				Log("TEST: ostim partner base {:08X} not found", g_settings.testOStimNpc);
				return;
			}
			auto ref = player->PlaceObjectAtMe(npc, false);
			partner = ref ? ref->As<RE::Actor>() : nullptr;
			Log("TEST: spawned partner {:08X}", partner ? partner->GetFormID() : 0);
		} else {
			Log("TEST: partner nearby {:08X} '{}' at {:.0f}", partner->GetFormID(), partner->GetName(), best);
		}
		if (!partner) {
			return;
		}
		const RE::ActorHandle ph = partner->GetHandle();
		std::thread([ph] {
			std::this_thread::sleep_for(5s);
			SKSE::GetTaskInterface()->AddTask([ph] {
				auto partner = ph.get();
				auto player = RE::PlayerCharacter::GetSingleton();
				auto vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
				if (!partner || !player || !vm) {
					Log("TEST: ostim start aborted (partner gone or no VM)");
					return;
				}
				// OThreadBuilder: Create -> NoFurniture -> Start (QuickStart opens the furniture picker and waits for input)
				using Fn = std::function<void(RE::BSScript::Variable)>;
				class Callback : public RE::BSScript::IStackCallbackFunctor
				{
				public:
					explicit Callback(Fn a_fn) : m_fn(std::move(a_fn)) {}
					void operator()(RE::BSScript::Variable a_result) override { m_fn(a_result); }
					void SetObject(const RE::BSTSmartPointer<RE::BSScript::Object>&) override {}

				private:
					Fn m_fn;
				};
				auto call = [vm](const char* a_fn, RE::BSScript::IFunctionArguments* a_args, Fn a_then) {
					RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> cb(new Callback(std::move(a_then)));
					const bool ok = vm->DispatchStaticCall("OThreadBuilder", a_fn, a_args, cb);
					delete a_args;
					if (!ok) {
						Log("TEST: OThreadBuilder.{} dispatch FAILED", a_fn);
					}
				};
				std::vector<RE::Actor*> actors{ player, partner.get() };
				call("Create", RE::MakeFunctionArguments(std::move(actors)), [call](RE::BSScript::Variable a_id) {
					const std::int32_t id = a_id.IsInt() ? a_id.GetSInt() : -1;
					Log("TEST: OThreadBuilder.Create -> builder {}", id);
					if (id < 0) {
						return;
					}
					call("NoFurniture", RE::MakeFunctionArguments(std::int32_t{ id }), [call, id](RE::BSScript::Variable) {
						auto start = [call, id] {
							call("Start", RE::MakeFunctionArguments(std::int32_t{ id }), [](RE::BSScript::Variable a_thread) {
								Log("TEST: OThreadBuilder.Start -> thread {}", a_thread.IsInt() ? a_thread.GetSInt() : -999);
							});
						};
						if (g_settings.testOStimScene.empty()) {
							start();
						} else {
							Log("TEST: starting animation '{}'", g_settings.testOStimScene);
							call("SetStartingAnimation", RE::MakeFunctionArguments(std::int32_t{ id }, RE::BSFixedString(g_settings.testOStimScene)),
								[start](RE::BSScript::Variable) { start(); });
						}
					});
				});
				Log("TEST: OStim start requested");
			});
		}).detach();
	}

	class MenuSink : public RE::BSTEventSink<RE::MenuOpenCloseEvent>
	{
	public:
		RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent* a_event, RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
		{
			if (a_event && a_event->opening && a_event->menuName == RE::SleepWaitMenu::MENU_NAME) {
				g_restFromDays = GameDays();  // 1.2.0 (durability mode: mending by the hours rested)
			}
			if (!a_event || !a_event->opening) {
				return RE::BSEventNotifyControl::kContinue;
			}
			if (a_event->menuName == RE::MainMenu::MENU_NAME && g_settings.testAutoLoad && !g_settings.testSaveName.empty() &&
				!m_loaded.exchange(true)) {
				std::thread([] {
					std::this_thread::sleep_for(4s);
					SKSE::GetTaskInterface()->AddTask([] {
						Log("TEST: loading save '{}'", g_settings.testSaveName);
						if (auto mgr = RE::BGSSaveLoadManager::GetSingleton()) {
							mgr->Load(g_settings.testSaveName.c_str());
						}
					});
				}).detach();
			}
			if (a_event->menuName == RE::LoadingMenu::MENU_NAME) {
				m_loadingSeen = true;
			}
			return RE::BSEventNotifyControl::kContinue;
		}

		std::atomic<bool> m_loaded{ false };
		std::atomic<bool> m_loadingSeen{ false };
	};

	class HitSink : public RE::BSTEventSink<RE::TESHitEvent>
	{
	public:
		RE::BSEventNotifyControl ProcessEvent(const RE::TESHitEvent* a_event, RE::BSTEventSource<RE::TESHitEvent>*) override
		{
			const auto& s = g_settings;
			if (!a_event || !a_event->target) {
				return RE::BSEventNotifyControl::kContinue;
			}
			auto actor = a_event->target->As<RE::Actor>();
			if (!actor) {
				return RE::BSEventNotifyControl::kContinue;
			}
			const bool            power = a_event->flags.any(RE::TESHitEvent::Flag::kPowerAttack);
			const bool            blocked = a_event->flags.any(RE::TESHitEvent::Flag::kHitBlocked);
			const RE::ActorHandle h = actor->GetHandle();
			if (DurabilityMode()) {
				// 1.2.0: where the hit landed. The target's last hit data (melee and arrows) is read here, at once, and only
				// used when it is this hit's (same attacker and weapon, near the target). Spells and scrolls have none: a
				// random body part. A weapon's enchantment or poison sends a second event for the same hit: ignored
				auto src = RE::TESForm::LookupByID(a_event->source);
				if (src && (src->Is(RE::FormType::Enchantment) || src->Is(RE::FormType::AlchemyItem) || src->Is(RE::FormType::Ingredient))) {
					return RE::BSEventNotifyControl::kContinue;
				}
				const bool                  magic = src && (src->Is(RE::FormType::Spell) || src->Is(RE::FormType::Scroll));
				std::optional<RE::NiPoint3> pos;
				const char*                 what = magic ? "spell" : a_event->projectile ? "ranged" : "melee";
				if (!magic) {
					auto proc = actor->GetActorRuntimeData().currentProcess;
					auto mh = proc ? proc->middleHigh : nullptr;
					auto hd = mh ? mh->lastHitData : nullptr;
					auto cause = a_event->cause ? a_event->cause->As<RE::Actor>() : nullptr;
					if (hd && cause && hd->aggressor.get().get() == cause && (!src || !hd->weapon || hd->weapon == src) &&
						(hd->hitPosition.x != 0.0f || hd->hitPosition.y != 0.0f || hd->hitPosition.z != 0.0f) &&
						hd->hitPosition.GetDistance(actor->GetPosition()) < 400.0f) {
						pos = hd->hitPosition;
					}
				}
				SKSE::GetTaskInterface()->AddTask([h, power, blocked, pos, what] {
					auto a = h.get();
					auto player = RE::PlayerCharacter::GetSingleton();
					if (!a || a->IsDead() || !DurabilityMode() || !IsTracked(a.get(), player) || InOStimScene(a.get())) {
						return;
					}
					auto& st = g_states[a->GetFormID()];
					if (st.defeated) {
						return;
					}
					DurHit(a.get(), st, pos, power, blocked, what);
				});
				return RE::BSEventNotifyControl::kContinue;
			}
			if (!s.enableBreak || blocked) {
				return RE::BSEventNotifyControl::kContinue;
			}
			// review 2026-11-25: g_states, the RNG and BreakOne's equipping are main-thread only; the hit event is not sure to
			// come on the main thread (projectile / Havok hits), so the rest runs as a main-thread task (a frame later)
			SKSE::GetTaskInterface()->AddTask([h, power] {
				const auto& s = g_settings;
				auto        a = h.get();
				auto        player = RE::PlayerCharacter::GetSingleton();
				if (!a || a->IsDead() || !IsTracked(a.get(), player) || InOStimScene(a.get())) {
					return;
				}
				const float chance = power ? s.breakChancePower : s.breakChance;
				auto&       st = g_states[a->GetFormID()];
				if (std::chrono::duration<float>(Clock::now() - st.lastBreak).count() < s.breakCooldown || Roll() >= chance) {
					return;
				}
				BreakOne(a.get(), st, "hit");
			});
			return RE::BSEventNotifyControl::kContinue;
		}
	};

	HitSink   g_hitSink;
	InputSink g_inputSink;
	SleepSink g_sleepSink;

	// 1.2.0 (durability mode, bRepairOnReequip): a piece the player or a follower took off and put on again, after at least
	// fReequipMinSeconds, is mended. Not during an OStim scene or the moment after it (OStim undresses and redresses)
	std::unordered_map<std::uint64_t, Clock::time_point> g_takenOffAt;  // main thread

	void ReequipRepair(RE::FormID a_actor, RE::FormID a_item, bool a_on)
	{
		const auto& s = g_settings;
		if (!DurabilityMode() || !s.repairOnReequip) {
			g_takenOffAt.clear();
			return;
		}
		auto a = RE::TESForm::LookupByID<RE::Actor>(a_actor);
		auto armo = RE::TESForm::LookupByID<RE::TESObjectARMO>(a_item);
		if (!a || !armo || !(a->IsPlayerRef() || a->IsPlayerTeammate()) || !DurTracksPiece(a, armo)) {
			return;
		}
		const auto key = DurKey(a_actor, a_item);
		const auto now = Clock::now();
		if (!a_on) {
			g_takenOffAt[key] = now;
			if (g_takenOffAt.size() > 512) {
				std::erase_if(g_takenOffAt, [&](const auto& a_kv) { return now - a_kv.second > 10min; });
			}
			return;
		}
		auto it = g_takenOffAt.find(key);
		if (it == g_takenOffAt.end()) {
			return;
		}
		const float off = std::chrono::duration<float>(now - it->second).count();
		g_takenOffAt.erase(it);
		auto st = g_states.find(a_actor);
		const bool scene = InOStimScene(a) || (st != g_states.end() && st->second.sceneEnd.time_since_epoch().count() != 0 && now - st->second.sceneEnd < 4s);
		if (off < s.reequipMinSeconds || scene || DurGet(a_actor, a_item) >= 0.9999f) {
			return;
		}
		DurSet(a_actor, a_item, 1.0f);
		Log("durability: '{}' put on again by {:08X} after {:.1f} s: mended", armo->GetName(), a_actor, off);
		if (a->IsPlayerRef()) {
			RE::SendHUDMessage::ShowHUDMessage((g_langJa ? std::format("{}を着け直した", armo->GetName()) : std::format("{} put on properly again", armo->GetName())).c_str());
		}
	}

	// OBody re-applies its clothed refit whenever an actor's equipment changes; while the body piece is torn off, put the
	// naked shape back a moment after any such change.
	class EquipSink : public RE::BSTEventSink<RE::TESEquipEvent>
	{
	public:
		RE::BSEventNotifyControl ProcessEvent(const RE::TESEquipEvent* a_event, RE::BSTEventSource<RE::TESEquipEvent>*) override
		{
			if (a_event && a_event->actor) {
				const auto id = a_event->actor->GetFormID();
				const auto item = a_event->baseObject;
				const bool on = a_event->equipped;
				SKSE::GetTaskInterface()->AddTask([id, item, on] {
					if (auto it = g_states.find(id); it != g_states.end() && BodyPieceBroken(it->second)) {
						it->second.reshapeAt = Clock::now() + 100ms;
					}
					ReequipRepair(id, item, on);
				});
			}
			return RE::BSEventNotifyControl::kContinue;
		}
	} g_equipSink;
	MenuSink  g_menuSink;

	// ------------------------------------------------------------------ settings UI (SKSE Menu Framework, F1 menu)
	// Edits g_settings directly (applied on the next 200 ms update) and writes the INI shortly after the last change,
	// keeping its comments: each "key=value" line is replaced in place, a missing key is added under [General].
	std::atomic<bool>                     g_saveRequested{ false };
	std::atomic<std::chrono::steady_clock::rep> g_lastEdit{ 0 };

	void MarkEdited()
	{
		g_lastEdit = Clock::now().time_since_epoch().count();
		g_saveRequested = true;
	}

	std::string Num(float a_v)
	{
		auto s = std::format("{:.3f}", a_v);
		s.erase(s.find_last_not_of('0') + 1);
		if (!s.empty() && s.back() == '.') {
			s.pop_back();
		}
		return s;
	}

	void SaveSettings()
	{
		const auto& s = g_settings;
		const std::vector<std::pair<std::string, std::string>> kv{
			{ "bEnablePlayer", s.enablePlayer ? "1" : "0" }, { "bEnableFemaleNPC", s.enableFemaleNPC ? "1" : "0" }, { "bEnableFollower", s.enableFollower ? "1" : "0" },
			{ "bEnableMaleFollower", s.enableMaleFollower ? "1" : "0" }, { "bEnableMaleNPC", s.enableMaleNPC ? "1" : "0" },
			{ "bMaleGenitalsOnBreak", s.maleGenitalsOnBreak ? "1" : "0" }, { "bCutinMalePlayer", s.cutinMalePlayer ? "1" : "0" },
			{ "bCutinMaleFollower", s.cutinMaleFollower ? "1" : "0" }, { "bCutinMaleNPC", s.cutinMaleNPC ? "1" : "0" },
			{ "bEnableTear", s.enableTear ? "1" : "0" }, { "fMaxDistance", Num(s.maxDistance) }, { "fHealthStart", Num(s.healthStart) },
			{ "fHealthFull", Num(s.healthFull) }, { "fCurve", Num(s.curve) }, { "fMaxCoverage", Num(s.maxCoverage) },
			{ "fBaseCoverage", Num(s.baseCoverage) }, { "sTearSlots", SlotListText(s.tearSlotMask, true) },
			{ "sBreakSlots", SlotListText(s.breakSlotMask, false) }, { "bBreakHelmet", s.breakHelmet ? "1" : "0" },
			{ "fNoiseFrequency", Num(s.noiseFrequency) }, { "fEdgeWidth", Num(s.edgeWidth) }, { "fEdgeDarkness", Num(s.edgeDarkness) },
			{ "fFibre", Num(s.fibre) }, { "fRegionBias", Num(s.regionBias) }, { "fGrain", Num(s.grain) }, { "fFringe", Num(s.fringe) },
			{ "fGrime", Num(s.grime) }, { "fBreastRadius", Num(s.breastRadius) }, { "fCrotchRadius", Num(s.crotchRadius) },
			{ "fButtRadius", Num(s.buttRadius) }, { "fThighRadius", Num(s.thighRadius) }, { "fUnderwearStart", Num(s.underwearStart) }, { "bEnableBreak", s.enableBreak ? "1" : "0" }, { "fBreakChance", Num(s.breakChance) }, { "fBreakChancePower", Num(s.breakChancePower) }, { "fBreakCooldown", Num(s.breakCooldown) }, { "bBreakUnderwear", s.breakUnderwear ? "1" : "0" }, { "bResetRefitOnBreak", s.resetRefit ? "1" : "0" }, { "bCutinPlayer", s.cutinPlayer ? "1" : "0" }, { "bCutinFollower", s.cutinFollower ? "1" : "0" }, { "bCutinFemaleNPC", s.cutinFemaleNPC ? "1" : "0" },
			{ "fVRSlowMo", Num(s.vrSlowMo) }, { "fVRSlowMoTime", Num(s.vrSlowMoTime) },
			{ "fCutinSlowMo", Num(s.cutinSlowMo) }, { "fCutinLength", Num(s.cutinLength) }, { "fCutinPartDistance", Num(s.cutinPartDistance) },
			{ "fCutinFaceDistance", Num(s.cutinFaceDistance) }, { "fCutinJiggle", Num(s.cutinJiggle) }, { "fCutinBounceSpeed", Num(s.cutinBounceSpeed) }, { "bCutinExpression", s.cutinExpression ? "1" : "0" }, { "bCutinBlush", s.cutinBlush ? "1" : "0" }, { "bBreakEffect", s.breakEffect ? "1" : "0" }, { "fRipSeconds", Num(s.ripSeconds) }, { "bClothShreds", s.clothShreds ? "1" : "0" },
			{ "fCutinHitStop", Num(s.cutinHitStop) }, { "bCutinFlash", s.cutinFlash ? "1" : "0" }, { "fCutinFlashStrength", Num(s.cutinFlashStrength) },
			{ "bCutinLetterbox", s.cutinLetterbox ? "1" : "0" }, { "bCutinBlur", s.cutinBlur ? "1" : "0" }, { "fCutinShake", Num(s.cutinShake) },
			{ "bCutinRandomAngle", s.cutinRandomAngle ? "1" : "0" },
			{ "bCutinFaceAction", s.cutinFaceAction ? "1" : "0" }, { "fCutinDutch", Num(s.cutinDutch) }, { "bCutinSpeedLines", s.cutinSpeedLines ? "1" : "0" },
			{ "bCutinCaption", s.cutinCaption ? "1" : "0" }, { "bCutinVignette", s.cutinVignette ? "1" : "0" }, { "bArousal", s.arousalEnable ? "1" : "0" }, { "fArousalRange", Num(s.arousalRange) },
			{ "fArousalPerSec", Num(s.arousalPerSec) }, { "fArousalOnBreak", Num(s.arousalOnBreak) }, { "fCutinBlushStrength", Num(s.cutinBlushStrength) },
			{ "fCutinExpressionHold", Num(s.cutinExpressionHold) }, { "fCutinCooldown", Num(s.cutinCooldown) }, { "fCutinMaxDistance", Num(s.cutinMaxDistance) },
			{ "bScrapEdge", s.scrapEdge ? "1" : "0" }, { "fScrapLength", Num(s.scrapLength) }, { "fScrapOpacity", Num(s.scrapOpacity) },
			{ "fScrapBrightness", Num(s.scrapBrightness) }, { "fRestoreSeconds", Num(s.restoreSeconds) },
			{ "bRestoreOnSleep", s.restoreOnSleep ? "1" : "0" }, { "bRestoreOnlyInInn", s.restoreOnlyInInn ? "1" : "0" },
			{ "bPauseInOStim", s.pauseInOStim ? "1" : "0" }, { "bAcheronDefeat", s.acheronDefeat ? "1" : "0" },
			{ "fAcheronTear", Num(s.acheronTear) }, { "bAcheronBreakBody", s.acheronBreakBody ? "1" : "0" },
			{ "iDamageMode", std::to_string(s.damageMode) }, { "fDurabilityPerHit", Num(s.durPerHit) },
			{ "fDurabilityPowerMult", Num(s.durPowerMult) }, { "fDurabilityBlockMult", Num(s.durBlockMult) },
			{ "fDurabilitySpellMult", Num(s.durSpellMult) }, { "fDurabilityClothing", Num(s.durClothing) },
			{ "fDurabilityLight", Num(s.durLight) }, { "fDurabilityHeavy", Num(s.durHeavy) },
			{ "bRepairOnRest", s.repairOnRest ? "1" : "0" }, { "fRepairPerHour", Num(s.repairPerHour) },
			{ "bRepairAtSmithing", s.repairAtSmithing ? "1" : "0" }, { "bRepairOnReequip", s.repairOnReequip ? "1" : "0" },
			{ "fReequipMinSeconds", Num(s.reequipMinSeconds) },
		};
		const auto path = std::filesystem::absolute(L"Data\\SKSE\\Plugins\\KSAB.ini");
		std::vector<std::string> lines;
		{
			std::ifstream f(path);
			std::string   l;
			while (std::getline(f, l)) {
				if (!l.empty() && l.back() == '\r') {
					l.pop_back();
				}
				lines.push_back(l);
			}
		}
		std::vector<bool> done(kv.size(), false);
		for (auto& l : lines) {
			const auto eq = l.find('=');
			if (eq == std::string::npos || l.starts_with(";")) {
				continue;
			}
			auto key = l.substr(0, eq);
			key.erase(key.find_last_not_of(" \t") + 1);
			for (std::size_t i = 0; i < kv.size(); ++i) {
				if (!done[i] && _stricmp(key.c_str(), kv[i].first.c_str()) == 0) {
					l = kv[i].first + "=" + kv[i].second;
					done[i] = true;
				}
			}
		}
		auto general = std::find(lines.begin(), lines.end(), "[General]");
		auto insertAt = general == lines.end() ? lines.end() : general + 1;
		for (std::size_t i = 0; i < kv.size(); ++i) {
			if (!done[i]) {
				insertAt = lines.insert(insertAt, kv[i].first + "=" + kv[i].second) + 1;
			}
		}
		std::ofstream out(path, std::ios::binary | std::ios::trunc);
		for (auto& l : lines) {
			out << l << "\r\n";
		}
		Log("settings saved from the menu");
	}

	// called from the ticker thread: write once the user has stopped dragging for a second
	void MaybeSaveSettings()
	{
		if (!g_saveRequested.load()) {
			return;
		}
		const auto since = Clock::now().time_since_epoch().count() - g_lastEdit.load();
		if (std::chrono::duration<double>(Clock::duration(since)).count() < 1.0) {
			return;
		}
		g_saveRequested = false;
		SaveSettings();
	}

	bool UiFloat(const char* a_label, float* a_v, float a_min, float a_max, const char* a_fmt, const char* a_tip)
	{
		const bool changed = KKMenu::SliderFloat(a_label, a_v, a_min, a_max, a_fmt);
		KKMenu::Tooltip(a_tip);
		if (changed) {
			MarkEdited();
		}
		return changed;
	}

	bool UiBool(const char* a_label, bool* a_v, const char* a_tip)
	{
		const bool changed = KKMenu::Checkbox(a_label, a_v);
		KKMenu::Tooltip(a_tip);
		if (changed) {
			MarkEdited();
		}
		return changed;
	}

	// 1.4.0 (the user, 2026-12-05: "スロットごとに破壊や穴を開けるかどうか"): holes (sTearSlots) and tearing off (sBreakSlots)
	// per slot. Head and hair (30 / 31) tear off by one three-way choice that keeps bBreakHelmet; the underwear slots by
	// bBreakUnderwear (all underwear together)
	void DrawSlotTable()
	{
		auto&                                         s = g_settings;
		static constexpr std::array<std::pair<const char*, const char*>, 32> kNames{ {
			{ "Head", "頭" }, { "Hair", "髪" }, { "Body", "胴" }, { "Hands", "手" }, { "Forearms", "前腕" }, { "Amulet", "首飾り" },
			{ "Ring", "指輪" }, { "Feet", "足" }, { "Calves", "すね" }, { "Shield", "盾" }, { "Tail", "尾" }, { "Long hair", "長い髪" },
			{ "Circlet", "サークレット" }, { "Ears", "耳" }, { "Face / mouth", "顔・口" }, { "Neck", "首" }, { "Chest outer / cape", "胸の外側・マント" },
			{ "Back", "背中" }, { "Misc / genitals", "その他・股" }, { "Pelvis outer", "腰の外側" }, { "Misc (KSAB under-body)", "その他(KSAB の下の体)" },
			{ "Misc (KSAB under-body)", "その他(KSAB の下の体)" }, { "Pelvis under", "下着の下" }, { "Leg outer", "脚の外側" }, { "Leg", "脚" },
			{ "Face jewellery", "顔の飾り" }, { "Chest under", "下着の上" }, { "Shoulder", "肩" }, { "Arm left", "腕(左)" }, { "Arm right", "腕(右)" },
			{ "Misc", "その他" }, { "FX (KSAB under-body)", "エフェクト(KSAB の下の体)" } } };
		KKMenu::TextWrapped(TRM("Holes: the piece can get holes. Tear off: it can tear off. A piece covering several slots counts when any of them is on. Pieces only on the hair slots (31 / 41) never get holes.",
			"穴: その防具に穴が開く。破れ落ち: その防具が破れ落ちる。いくつものスロットを使う防具は、どれか 1 つがオンなら対象。髪のスロット(31・41)だけの物には穴は開きません。"));
		// head and hair: off / helmets only (no cloth hoods or hats) / everything on 30 and 31
		constexpr std::uint32_t kHeadBits = 0b11u;
		int                     head = (s.breakSlotMask & kHeadBits) ? 2 : s.breakHelmet ? 1 : 0;
		const char*             headName = head == 2 ? TRM("everything (cloth hoods too)", "全部(布のフードも)") : head == 1 ? TRM("helmets only", "兜だけ") : TRM("off", "オフ");
		if (KKMenu::SliderInt(TRM("Head / hair (30, 31) tear off", "頭・髪(30・31)の破れ落ち"), &head, 0, 2, headName)) {
			s.breakSlotMask = (s.breakSlotMask & ~kHeadBits) | (head == 2 ? kHeadBits : 0u);
			s.breakHelmet = head >= 1;
			MarkEdited();
		}
		KKMenu::Tooltip(TRM("Helmets only: light / heavy armour on the head or hair slot; hoods, hats and circlets stay on", "兜だけ: 頭か髪のスロットの軽装・重装の防具。布のフード・帽子・サークレットは残る"));
		if (KKMenu::Button(TRM("Holes on every slot", "すべてのスロットに穴"))) {
			s.tearSlotMask = 0xFFFFFFFFu;
			MarkEdited();
		}
		KKMenu::Spacing();
		for (int slot = 30; slot <= 61; ++slot) {
			const std::uint32_t bit = 1u << (slot - 30);
			const auto& [en, ja] = kNames[slot - 30];
			const std::string   label = std::format("{} {}", slot, TRM(en, ja));
			KKMenu::Text(label.c_str());
			KKMenu::SameLineAt(260.0f);
			bool       tear = (s.tearSlotMask & bit) != 0;
			const auto tearId = std::format("{}##tear{}", TRM("Holes", "穴"), slot);
			if (KKMenu::Checkbox(tearId.c_str(), &tear)) {
				s.tearSlotMask = tear ? (s.tearSlotMask | bit) : (s.tearSlotMask & ~bit);
				MarkEdited();
			}
			if (bit & kHeadBits) {
				continue;  // the three-way choice above
			}
			KKMenu::SameLineAt(360.0f);
			if (s.underwearSlotMask & bit) {
				const auto id = std::format("{}##brk{}", TRM("Tear off (all underwear)", "破れ落ち(下着共通)"), slot);
				if (KKMenu::Checkbox(id.c_str(), &s.breakUnderwear)) {
					MarkEdited();
				}
				KKMenu::Tooltip(TRM("Underwear (sUnderwearSlots) tears off only after the body piece, and all together by this switch", "下着(sUnderwearSlots)は胴の服が破れ落ちたあとだけ。このスイッチで下着全部をまとめて切り替える"));
				continue;
			}
			bool       brk = (s.breakSlotMask & bit) != 0;
			const auto brkId = std::format("{}##brk{}", TRM("Tear off", "破れ落ち"), slot);
			if (KKMenu::Checkbox(brkId.c_str(), &brk)) {
				s.breakSlotMask = brk ? (s.breakSlotMask | bit) : (s.breakSlotMask & ~bit);
				MarkEdited();
			}
		}
	}

	// once, from the first ImGui frame we draw in (font atlas built by then): Japanese glyphs in the menu font?
	void CheckMenuFont()
	{
		if (g_menuFontJa.load(std::memory_order_relaxed) >= 0) {
			return;
		}
		if (!KKMenu::GlyphQueryAvailable()) {
			g_menuFontJa = 1;  // cannot tell: as before (sLanguage decides)
			if (g_langJa) {
				Log("menu font: Japanese glyphs cannot be checked (no ImFont_FindGlyphNoFallback): following sLanguage");
			}
			return;
		}
		const auto has = KKMenu::FontHasGlyphs({ 0x8A2D, 0x5B9A, 0x7834, 0x308C, 0x670D });  // 設 定 破 れ 服
		if (!has) {
			return;  // no font yet: try again next frame
		}
		g_menuFontJa = *has ? 1 : 0;
		if (g_langJa && !*has) {
			Log("Japanese glyphs not in the menu font: using English strings in the settings menu");
		}
	}

	void __stdcall RenderSettings()
	{
		CheckMenuFont();
		auto& s = g_settings;
		KKMenu::TextWrapped(TRM("Changes apply at once and are saved to KSAB.ini a moment later. Hover over an item for its description.", "変更はすぐに反映され、少し待つと KSAB.ini に保存されます。項目にカーソルを合わせると説明が出ます。"));
		KKMenu::Spacing();

		if (KKMenu::CollapsingHeader(TRM("Who", "対象"), true)) {
			UiBool(TRM("Enable tearing", "破れを有効にする"), &s.enableTear, TRM("When off, clothes do not tear (the current state is kept)", "オフにすると服は破れません(状態は保持)"));
			UiBool(TRM("Player", "プレイヤー"), &s.enablePlayer, TRM("The player's clothes can tear (female or male)", "プレイヤーの服を破れるようにする(女性・男性とも)"));
			UiBool(TRM("Female followers", "女性フォロワー"), &s.enableFollower, TRM("The clothes of female followers can tear", "仲間になっている女性フォロワーの服を破れるようにする"));
			UiBool(TRM("Other women", "その他の女性NPC"), &s.enableFemaleNPC, TRM("The clothes of other nearby women (never children) can tear", "フォロワー以外の近くの女性NPC(子供は除く)の服を破れるようにする"));
			UiBool(TRM("Male followers", "男性フォロワー"), &s.enableMaleFollower, TRM("The clothes of male followers can tear", "仲間になっている男性フォロワーの服を破れるようにする"));
			UiBool(TRM("Other men", "その他の男性NPC"), &s.enableMaleNPC, TRM("The clothes of other nearby men (never children) can tear. Off by default", "フォロワー以外の近くの男性NPC(子供は除く)の服を破れるようにする。初期値はオフ"));
			UiBool(TRM("Men's genitals when the outfit tears off", "服が破れ落ちたら男性の性器を見せる"), &s.maleGenitalsOnBreak,
				TRM("With TNG or SOS: a man's genitals show once the piece covering them (the body piece) is torn off. Never through a hole", "TNG か SOS があるとき、性器を覆う装備(胴の服)が破れ落ちたら男性の性器を見せる。穴からは見せない"));
			UiFloat(TRM("Range", "対象にする距離"), &s.maxDistance, 512.0f, 8192.0f, "%.0f", TRM("Only followers and NPCs within this distance of the player (game units)", "プレイヤーからこの距離以内のフォロワー・NPCだけを対象にする(ゲーム内単位)"));
		}
		if (KKMenu::CollapsingHeader(TRM("Damage mode", "破れ方の決まり"), true)) {
			bool dur = s.damageMode == 1;
			if (UiBool(TRM("Durability mode", "耐久値モード"), &dur,
					TRM("Off: health mode (the clothes tear as health drops). On: every worn piece has its own durability; a hit wears down the piece over the body part it lands on (spells: a random part), the holes follow that piece's durability on the curve below, and at 0 the piece tears off. Kept in the save",
						"オフ: 体力モード(HPが減るほど服が破れる)。オン: 着ている防具ごとに耐久値を持つ。攻撃が当たった体の部分を覆う防具が減り(魔法は無作為)、穴はその防具の耐久値で下の曲線どおりに空き、0 で破れ落ちる。セーブに残る"))) {
				s.damageMode = dur ? 1 : 0;
			}
			if (s.damageMode == 1) {
				UiFloat(TRM("Durability lost per hit", "1 回の当たりで減る量"), &s.durPerHit, 0.5f, 40.0f, "%.1f", TRM("Of 100, for clothing. Light and heavy armour last longer (factors below)", "100 のうち(服のとき)。軽装・重装は下の倍率の分だけ長持ちする"));
				UiFloat(TRM("Power attacks x", "強攻撃の倍率"), &s.durPowerMult, 1.0f, 5.0f, "%.2f", TRM("Power attacks wear this many times as much", "強攻撃はこの倍だけ減る"));
				UiFloat(TRM("Blocked hits x", "防いだ当たりの倍率"), &s.durBlockMult, 0.0f, 1.0f, "%.2f", TRM("Blocked hits wear this share", "防いだ当たりはこの割合だけ減る"));
				UiFloat(TRM("Spells x", "魔法の倍率"), &s.durSpellMult, 0.0f, 3.0f, "%.2f", TRM("Hits without a position (spells, area effects) wear a random part by this share", "位置のない当たり(魔法・範囲攻撃)は、無作為の部分がこの割合だけ減る"));
				UiFloat(TRM("Clothing durability x", "服の耐久の倍率"), &s.durClothing, 0.2f, 5.0f, "%.2f", TRM("Maximum durability of clothing (100 x this)", "服の耐久値の最大(100 × これ)"));
				UiFloat(TRM("Light armour durability x", "軽装の耐久の倍率"), &s.durLight, 0.2f, 5.0f, "%.2f", TRM("Maximum durability of light armour (100 x this)", "軽装の耐久値の最大(100 × これ)"));
				UiFloat(TRM("Heavy armour durability x", "重装の耐久の倍率"), &s.durHeavy, 0.2f, 5.0f, "%.2f", TRM("Maximum durability of heavy armour (100 x this)", "重装の耐久値の最大(100 × これ)"));
				UiBool(TRM("Mend by sleeping / waiting", "寝る・待つで直る"), &s.repairOnRest, TRM("Every piece mends by the hours rested. Sleeping only at an inn when 'Only at an inn' (Mending) is on; waiting anywhere", "休んだ時間に応じて全員の防具が直る。「宿屋で寝たときだけ」(修復)がオンなら寝るのは宿屋だけ。待つのはどこでも"));
				UiFloat(TRM("Mended per hour", "1 時間で直る量"), &s.repairPerHour, 0.01f, 1.0f, "%.2f", TRM("Share of the maximum mended per game hour (0.25 = fully in 4 hours)", "ゲーム内の 1 時間で最大の何割が直るか(0.25 で 4 時間で全快)"));
				UiBool(TRM("Mend at a grindstone / armour workbench", "砥石・作業台で直す"), &s.repairAtSmithing, TRM("Using a grindstone or an armour workbench mends all of the player's pieces (no materials)", "砥石か作業台を使うと、主人公の防具が全部直る(材料は要らない)"));
				UiBool(TRM("Mend by putting it on again", "着け直すと直る"), &s.repairOnReequip, TRM("A piece the player or a follower takes off and puts on again is mended (not during OStim scenes)", "主人公とフォロワーが外して着け直した防具は直る(OStim のシーン中は除く)"));
				UiFloat(TRM("Off at least (s)", "外していた時間(秒)"), &s.reequipMinSeconds, 0.0f, 30.0f, "%.0f", TRM("Only when it was off at least this long", "これより長く外していたときだけ直す"));
			}
		}
		if (KKMenu::CollapsingHeader(TRM("Health and tearing", "HPと破れ量"), true)) {
			UiFloat(TRM("Tearing starts at health", "破れ始めるHP"), &s.healthStart, 0.3f, 1.0f, "%.2f", TRM("Clothes start to tear below this health fraction", "HPの割合がこれより下がると破れ始める"));
			UiFloat(TRM("Fully torn at health", "最大まで破れるHP"), &s.healthFull, 0.0f, 0.6f, "%.2f", TRM("Clothes are fully torn at or below this health fraction", "HPの割合がこれ以下で最大まで破れる"));
			UiFloat(TRM("Curve", "進み方"), &s.curve, 0.5f, 3.0f, "%.2f", TRM("1 = linear. Higher: slow at first, then all at once near death", "1で比例。大きいほど序盤はゆっくり、瀕死で一気に破れる"));
			if (UiFloat(TRM("Hole upper limit", "穴の上限"), &s.maxCoverage, 0.1f, 0.79f, "%.2f", TRM("Share of the cloth surface gone when fully torn (looks a little more with the region bias)", "最大まで破れたとき、服の表面の何割が無くなるか(部位の偏りの分だけ多めに見える)")) &&
				s.baseCoverage > s.maxCoverage) {
				s.baseCoverage = s.maxCoverage;
			}
			UiFloat(TRM("Holes always there", "いつも開いている穴"), &s.baseCoverage, 0.0f, s.maxCoverage, "%.2f",
				TRM("Share of the cloth surface gone even at full health / durability and after mending (a worn look). 0 = none. Never above the upper limit. Puts the hidden under-body on everyone tracked; it pushes nothing off",
					"HP や耐久値が満タンでも、直したあとでも、服の表面のこの割合はいつも破れている(使い古しの見た目)。0 でなし。上限を超えない。対象の人には下の体をいつも着せる(ほかの物は外さない)"));
		}
		if (KKMenu::CollapsingHeader(TRM("Tear style", "破れ方"), false)) {
			UiFloat(TRM("Panel size", "布片の細かさ"), &s.noiseFrequency, 0.03f, 0.2f, "%.3f", TRM("Higher: many small panels, ragged. Lower: large rips", "大きいほど小さな布片に分かれてボロボロに、小さいほど大きく裂ける"));
			UiFloat(TRM("Region bias", "部位の偏り"), &s.regionBias, 0.0f, 0.8f, "%.2f", TRM("How much sooner breasts, crotch, buttocks and thighs give way. 0 = even everywhere", "胸・股・お尻・太ももの布片が先にちぎれる度合い。0で全体均一"));
			UiFloat(TRM("Vertical grain", "縦方向の裂け"), &s.grain, 0.0f, 1.0f, "%.2f", TRM("How much rips run vertically along the weave", "布目に沿って縦長に裂ける度合い"));
			UiFloat(TRM("Jagged rips", "裂け目のギザギザ"), &s.fibre, 0.0f, 0.3f, "%.2f", TRM("How ragged the rip lines are", "裂け目の線の荒れ具合"));
			UiFloat(TRM("Rim width", "裂け口の幅"), &s.edgeWidth, 0.02f, 0.2f, "%.3f", TRM("Width of the bitten, scorched rim", "裂け口のかじり跡・焦げの幅"));
			UiFloat(TRM("Scorch and fibre strength", "焦げ・繊維の濃さ"), &s.edgeDarkness, 0.0f, 1.0f, "%.2f", TRM("Strength of the scorched rim colour and the light fibres inside it", "裂け口の焦げ色と、内側の明るい繊維の強さ"));
			UiFloat(TRM("Frayed threads", "ほつれ糸"), &s.fringe, 0.0f, 1.0f, "%.2f", TRM("How many frayed threads hang from the rims", "裂け口から垂れるほつれ糸の多さ"));
			UiFloat(TRM("Grime", "汚れ"), &s.grime, 0.0f, 1.0f, "%.2f", TRM("How dirty the remaining cloth gets as it tears", "破れが進むほど残った布が汚れる度合い"));
		}
		if (KKMenu::CollapsingHeader(TRM("Region sizes", "部位の範囲"), false)) {
			UiFloat(TRM("Breasts", "胸"), &s.breastRadius, 3.0f, 25.0f, "%.1f", TRM("Size of the area over the breasts that tears first (game units)", "胸の布片を先にちぎる範囲の大きさ(ゲーム内単位)"));
			UiFloat(TRM("Crotch", "股"), &s.crotchRadius, 3.0f, 25.0f, "%.1f", TRM("Size of the crotch area", "股の範囲"));
			UiFloat(TRM("Buttocks", "お尻"), &s.buttRadius, 3.0f, 25.0f, "%.1f", TRM("Size of the buttocks area", "お尻の範囲"));
			UiFloat(TRM("Thighs", "太もも"), &s.thighRadius, 3.0f, 25.0f, "%.1f", TRM("Size of the thigh area", "太ももの範囲"));
		}
		if (KKMenu::CollapsingHeader(TRM("Dark cloth scraps", "黒い布の切れ端"), false)) {
			UiBool(TRM("Show along the rips", "破れの縁に表示する"), &s.scrapEdge, TRM("Thin dark cloth along every rip, fading into the hole", "破れた部分の縁全体に、穴の内側へ向かって薄れていく黒い布を表示する"));
			UiFloat(TRM("Reach into the hole", "穴への伸び"), &s.scrapLength, 0.05f, 1.0f, "%.2f", TRM("How far it reaches from the rim into the hole (share of a panel), fading out over it", "縁から穴の内側へ伸びる幅(布片の大きさに対する割合)。この幅で消えていく"));
			UiFloat(TRM("Opacity at the rim", "縁の濃さ"), &s.scrapOpacity, 0.1f, 1.0f, "%.2f", TRM("Opacity right at the rim. 1 = solid, lower = sheerer", "縁のすぐ際での濃さ。1で不透明、小さいほど薄く透ける"));
			UiFloat(TRM("Brightness", "明るさ"), &s.scrapBrightness, 0.0f, 0.3f, "%.2f", TRM("0 = black", "0で真っ黒"));
		}
		if (KKMenu::CollapsingHeader(TRM("Underwear", "下着"), false)) {
			UiFloat(TRM("Underwear starts tearing at", "下着が破れ始める服の破れ量"), &s.underwearStart, 0.0f, 1.0f, "%.2f",
				TRM("Underwear starts to tear once the outfit is torn beyond this (0.7 = from 70%)", "服の破れがこの割合を超えてから下着が破れ始める(0.7 = 服の破れ70%から)"));
			KKMenu::TextWrapped(TRM("The slots counted as underwear are set by sUnderwearSlots in the INI (default 52,56).", "下着とみなすスロットは INI の sUnderwearSlots で変更できます(初期値 52,56)。"));
		}
		if (KKMenu::CollapsingHeader(TRM("Armour break", "装備破壊"), false)) {
			UiBool(TRM("Enable armour break", "装備破壊を有効にする"), &s.enableBreak, TRM("On a hit, a worn piece may tear off (visual only; armour rating unchanged)", "被弾したとき確率で装備が1つ破れ落ちる(見た目だけ。防御力などはそのまま)"));
			UiFloat(TRM("Chance per hit", "通常攻撃での確率"), &s.breakChance, 0.0f, 1.0f, "%.2f", TRM("Chance that one hit tears a piece off", "1回の被弾で装備が破れ落ちる確率"));
			UiFloat(TRM("Chance per power attack", "強攻撃での確率"), &s.breakChancePower, 0.0f, 1.0f, "%.2f", TRM("Chance when hit by a power attack", "強攻撃を受けたときの確率"));
			UiFloat(TRM("Cooldown (s)", "連続で壊れない時間(秒)"), &s.breakCooldown, 0.0f, 30.0f, "%.1f", TRM("Shortest time between two breaks on one actor", "1人の装備が壊れてから次に壊れるまでの最短時間"));
			UiBool(TRM("Underwear can break", "下着も壊れる"), &s.breakUnderwear, TRM("Once the body piece is gone, underwear can break too", "服(胴体)が壊れたあと、下着も壊れる対象にする"));
			UiBool(TRM("Rip-away effect", "服が裂けて消える演出"), &s.breakEffect, TRM("A breaking piece rips open and vanishes instead of disappearing at once", "装備が破れ落ちるとき、一瞬で消さずに穴と裂け目が一気に広がって消える"));
			UiFloat(TRM("Rip-away time (s)", "裂けて消えるまでの時間(秒)"), &s.ripSeconds, 0.1f, 2.0f, "%.2f", TRM("Real time until the piece has ripped away", "穴が広がって消えきるまでの実時間"));
			UiBool(TRM("Cloth shreds", "布切れが飛び散る"), &s.clothShreds, TRM("Shreds of cloth fly off the torn part", "装備が破れ落ちたとき、その部位から布切れが舞い散る"));
			UiBool(TRM("Naked body shape when the outfit breaks", "服が壊れたら裸の体型に戻す"), &s.resetRefit, TRM("When the body piece breaks, OBody's ORefit (clothed shape) is dropped for the naked shape. Restored when mended", "胴体の服が壊れたとき、OBody の ORefit(服用の体型補正)を外して通常の裸の体型にする。修復で元に戻る"));
			KKMenu::TextWrapped(TRM("The slots that can break are chosen in \"Holes and tearing off by slot\" below (sBreakSlots in the INI). Waist (49), legs (53/54) and the lower underwear (52) give the buttocks cut-in.", "壊れる対象のスロットは、下の「スロットごとの穴と破れ落ち」で選べます(INI の sBreakSlots)。腰(49)・脚(53/54)・下着の下(52)が壊れるとお尻のカットインになります。"));
			if (KKMenu::Button(TRM("Test: break one of the player's pieces", "テスト: プレイヤーの装備を1つ壊す"))) {
				SKSE::GetTaskInterface()->AddTask([] {
					if (auto pl = RE::PlayerCharacter::GetSingleton()) {
						BreakOne(pl, g_states[pl->GetFormID()], "menu");
					}
				});
			}
		}
		if (KKMenu::CollapsingHeader(TRM("Holes and tearing off by slot", "スロットごとの穴と破れ落ち"), false)) {
			DrawSlotTable();
		}
		if (KKMenu::CollapsingHeader(TRM("Cut-in", "カットイン"), false)) {
			KKMenu::TextWrapped(TRM("When a piece tears off, the camera swoops in in slow motion. Choose for whom it plays.", "装備が破れ落ちたとき、スローモーションでカメラが寄る演出。誰のときに出すかを個別に切り替えられます。"));
			UiBool(TRM("Player (female)", "プレイヤー(女性)"), &s.cutinPlayer, TRM("Cut-in when a piece tears off a female player", "女性のプレイヤーの装備が壊れたときにカットインを出す"));
			UiBool(TRM("Female followers", "女性フォロワー"), &s.cutinFollower, TRM("Cut-in when a piece tears off a female follower", "女性フォロワーの装備が壊れたときにカットインを出す"));
			UiBool(TRM("Other women", "女性NPC"), &s.cutinFemaleNPC, TRM("Cut-in when a piece tears off another woman", "フォロワー以外の女性NPCの装備が壊れたときにカットインを出す"));
			UiBool(TRM("Player (male)", "プレイヤー(男性)"), &s.cutinMalePlayer, TRM("Cut-in when a piece tears off a male player", "男性のプレイヤーの装備が壊れたときにカットインを出す"));
			UiBool(TRM("Male followers", "男性フォロワー"), &s.cutinMaleFollower, TRM("Cut-in when a piece tears off a male follower", "男性フォロワーの装備が壊れたときにカットインを出す"));
			UiBool(TRM("Other men", "男性NPC"), &s.cutinMaleNPC, TRM("Cut-in when a piece tears off another man", "フォロワー以外の男性NPCの装備が壊れたときにカットインを出す"));
			if (REL::Module::IsVR()) {
				UiFloat("VR slow motion", &s.vrSlowMo, 0.05f, 1.0f, "%.2f", "Game speed for a moment when a piece breaks (1.00 = none). The camera cut-in does not run in VR.");
				UiFloat("VR slow motion length (s)", &s.vrSlowMoTime, 0.0f, 3.0f, "%.1f", "Real seconds");
			}
			UiFloat(TRM("Slow motion", "スローの速さ"), &s.cutinSlowMo, 0.02f, 1.0f, "%.2f", TRM("Game speed during the cut-in (0.10 = one tenth)", "カットイン中のゲーム速度(0.10 = 10分の1)"));
			UiFloat(TRM("Length", "長さ"), &s.cutinLength, 0.3f, 3.0f, "%.2f", TRM("Length multiplier (1.0 = about 3 seconds)", "演出全体の長さの倍率(1.0 で約3秒)"));
			UiFloat(TRM("Distance to the part", "部位へのカメラ距離"), &s.cutinPartDistance, 15.0f, 120.0f, "%.0f", TRM("Camera distance to the torn part", "破れた部位に寄るときの距離"));
			UiFloat(TRM("Distance to the face", "顔へのカメラ距離"), &s.cutinFaceDistance, 15.0f, 120.0f, "%.0f", TRM("Camera distance to the face", "顔に寄るときの距離"));
			UiFloat(TRM("Bounce", "揺れの強さ"), &s.cutinJiggle, 0.0f, 3.0f, "%.2f", TRM("How strongly the bared part bounces (0 = none)", "露出した部位がぶるんと揺れる強さ(0 で揺らさない)"));
			UiFloat(TRM("Speed while bouncing", "揺れている間の速さ"), &s.cutinBounceSpeed, 0.1f, 1.0f, "%.2f", TRM("Physics speed while it bounces (1.0 = normal). Her own motion stays slow; only the bounce runs at this speed", "揺れの間の物理の速さ(1.0 = 等速)。体の動きはスローのまま、胸の揺れだけこの速さになる"));
			UiBool(TRM("Embarrassed face", "恥じらいの表情"), &s.cutinExpression, TRM("An embarrassed expression on the face shot", "顔に寄るときに恥ずかしがる表情にする"));
			UiFloat(TRM("Hit-stop (s)", "ヒットストップ(秒)"), &s.cutinHitStop, 0.0f, 0.5f, "%.2f", TRM("How long time freezes at the tear (0 = none)", "破れた瞬間に時間が止まる長さ(0 でなし)"));
			UiBool(TRM("White flash", "白フラッシュ"), &s.cutinFlash, TRM("Flash the screen white at the tear", "破れた瞬間に画面を白く光らせる"));
			UiFloat(TRM("Flash strength", "フラッシュの強さ"), &s.cutinFlashStrength, 0.1f, 1.0f, "%.2f", TRM("Brightness of the white flash", "白フラッシュの明るさ"));
			UiBool(TRM("Letterbox", "上下の黒帯"), &s.cutinLetterbox, TRM("Black bars at the top and bottom during the cut-in", "カットイン中だけ画面の上下に黒帯を出す"));
			UiBool(TRM("Radial blur", "放射ブラー"), &s.cutinBlur, TRM("Radial blur while the camera rushes in", "カメラが寄る瞬間に放射状のブラーをかける"));
			UiFloat(TRM("Camera shake", "カメラの揺れ"), &s.cutinShake, 0.0f, 8.0f, "%.1f", TRM("Camera shake at the tear (0 = none)", "破れた瞬間のカメラの揺れの大きさ(0 で揺らさない)"));
			UiBool(TRM("Random angle", "アングルをランダムに"), &s.cutinRandomAngle, TRM("Each time a different framing: left or right, from below, level or slightly above", "毎回、左右・あおり・水平・やや上からのいずれかの構図にする"));
			KKMenu::SeparatorText(TRM("Face shot", "顔のアップ"));
			UiBool(TRM("Small reaction", "顔の小さな動き"), &s.cutinFaceAction, TRM("A startled little dip of the head, a fine tremble and one blink on the face shot", "顔に寄った瞬間に、びくっと少しうつむいて戻り、小刻みに震える。途中で一度まばたき"));
			UiFloat(TRM("Dutch angle (deg)", "カメラの傾き(度)"), &s.cutinDutch, 0.0f, 30.0f, "%.0f", TRM("Camera tilt on the face shot (0 = level)", "顔のアップでカメラを斜めに傾ける角度(0 で水平)"));
			UiBool(TRM("Speed lines", "集中線"), &s.cutinSpeedLines, TRM("Manga speed lines around the face", "顔の周りに放射状の線を出す"));
			UiBool(TRM("Caption", "セリフ文字"), &s.cutinCaption, TRM("A short caption such as \"Kyaa!\"", "「きゃっ！」などの文字を出す"));
			UiBool(TRM("Vignette", "周辺を暗く"), &s.cutinVignette, TRM("Darken the screen edges on the face shot", "顔のアップで画面の端を暗くする"));
			UiBool(TRM("Blush", "赤面"), &s.cutinBlush, TRM("A light blush on the cheeks (drawn by the shader)", "頬をほんのり赤らめる(シェーダーで描画)"));
			UiFloat(TRM("Blush strength", "赤面の濃さ"), &s.cutinBlushStrength, 0.1f, 1.0f, "%.2f", TRM("How red the blush is", "赤みの濃さ"));
			UiFloat(TRM("Keep the face for (s)", "表情を保つ時間(秒)"), &s.cutinExpressionHold, 0.0f, 20.0f, "%.1f", TRM("Seconds after the cut-in before the face relaxes", "カットインが終わってから表情を戻すまで"));
			UiFloat(TRM("Cut-in cooldown (s)", "次のカットインまで(秒)"), &s.cutinCooldown, 0.0f, 60.0f, "%.0f", TRM("Shortest time between two cut-ins", "連続で出ないようにする間隔"));
			UiFloat(TRM("Max distance for NPCs", "NPCに出す最大距離"), &s.cutinMaxDistance, 200.0f, 4096.0f, "%.0f", TRM("Only for NPCs within this distance of the player", "プレイヤーからこの距離以内のNPCだけ"));
		}
		if (KKMenu::CollapsingHeader(TRM("Onlookers", "周りの反応"), false)) {
			KKMenu::TextWrapped(TRM("Raises the arousal (OSL Aroused NG) of onlookers of the other sex, by how much is torn or broken: men who see a woman, women who see a man.", "破れや装備破壊の具合に応じて、見ている異性の興奮度(SLO Aroused NG)を上げます。女性の服なら見ている男性、男性の服なら見ている女性です。"));
			UiBool(TRM("Raise arousal", "興奮度を上げる"), &s.arousalEnable, TRM("Onlookers of the other sex who can see torn clothes get aroused", "破れた服が見える範囲の異性の興奮度を上げる"));
			UiFloat(TRM("Range", "届く距離"), &s.arousalRange, 200.0f, 4096.0f, "%.0f", TRM("Onlookers within this distance with a line of sight", "この距離以内で、視線が通る人が対象"));
			UiFloat(TRM("Per second", "毎秒の上昇量"), &s.arousalPerSec, 0.0f, 5.0f, "%.2f", TRM("Arousal per second at full exposure", "露出が最大のときに1秒あたり上がる量"));
			UiFloat(TRM("On a break", "装備が壊れた瞬間の上昇量"), &s.arousalOnBreak, 0.0f, 50.0f, "%.1f", TRM("One-off arousal for onlookers who see a piece torn off", "壊れた瞬間を見た人に一度だけ加える量"));
		}
		if (KKMenu::CollapsingHeader(TRM("Mending", "修復"), false)) {			UiFloat(TRM("Mend after (s)", "時間で修復(秒)"), &s.restoreSeconds, 30.0f, 1800.0f, "%.0f", TRM("Mended after this many seconds out of combat since the last new tear", "最後に破れてから戦闘外でこの秒数が経つと元に戻る"));
			UiBool(TRM("Mend on sleep", "寝ると修復"), &s.restoreOnSleep, TRM("Everyone's clothes are mended after sleeping", "寝て起きたら全員の服が元に戻る"));
			UiBool(TRM("Only at an inn", "宿屋で寝たときだけ"), &s.restoreOnlyInInn, TRM("When on, only sleeping at an inn mends", "オンなら宿屋で寝たときだけ修復する"));
			if (KKMenu::Button(TRM("Mend everyone now", "今すぐ全員を修復"))) {
				g_mendAll = true;
			}
		}
		if (KKMenu::CollapsingHeader(TRM("Other mods", "他の Mod との連携"), false)) {
			UiBool(TRM("Pause during OStim scenes", "OStim のシーン中は止める"), &s.pauseInOStim, TRM("During an OStim scene nothing tears further, nothing breaks, no cut-in, no mending by time. Torn clothes the scene takes off are torn again when put back on", "OStim のシーン中は、破れの進み・装備破壊・カットイン・時間での修復を止める。シーンで脱いだ破れた服は、着直すと破れたままに戻る"));
			UiBool(TRM("Tear on Acheron defeat", "Acheron の敗北で破れる"), &s.acheronDefeat, TRM("When Acheron defeats her, her clothes tear up to the amount below. No cut-in and no mending by time while she is defeated", "Acheron に無力化されたとき、服の破れを下の量まで進める。無力化されている間はカットインを出さず、時間でも修復しない"));
			UiFloat(TRM("Tear amount on defeat", "敗北したときの破れ量"), &s.acheronTear, 0.0f, 1.0f, "%.2f", TRM("1 = fully torn", "1 で最大まで破れる"));
			UiBool(TRM("Body piece tears off on defeat", "敗北で胴の服が破れ落ちる"), &s.acheronBreakBody, TRM("When Acheron defeats her, the body piece tears off (no cut-in; only with armour break on)", "Acheron に無力化されたとき、胴の服を破れ落ちさせる(カットインなし。装備破壊が有効なときだけ)"));
		}
		if (KKMenu::CollapsingHeader(TRM("Debug", "確認用"), false)) {
			int step = g_debugStep.load();
			if (KKMenu::SliderInt(TRM("Force tearing (-1 = by health)", "破れ量を固定 (-1=HP連動)"), &step, -1, 4, step < 0 ? TRM("by health", "HP連動") : "%d")) {
				g_debugStep = step;
			}
			KKMenu::Tooltip(TRM("For checking the look. 0-4 = 0/25/50/75/100%. A key set in iDebugHotkey (INI) cycles it too (default 0 = off)", "見た目の確認用。0〜4 = 0/25/50/75/100%。INI の iDebugHotkey にキーを割り当てると、そのキーでも切り替えられる(既定 0 = 無効)"));
		}
	}

	std::atomic<bool>* g_testWindow = nullptr;

	void __stdcall RenderSettingsWindow()
	{
		KKMenu::Begin("Kagura Style Armor Break");
		RenderSettings();
		KKMenu::End();
	}

	void RegisterMenu()
	{
		if (!KKMenu::Installed()) {
			Log("SKSE Menu Framework not loaded: settings menu not registered");
			return;
		}
		// always English: registered at kDataLoaded, before the menu font exists (its glyphs cannot be checked yet), and
		// the framework cannot rename an entry later; the framework's default font showed "??" for the Japanese name
		KKMenu::AddSectionItem("Kagura Style Armor Break/Settings", RenderSettings);
		if (!REL::Module::IsVR()) {
			KKMenu::RegisterHudElement(Cutin::DrawLetterbox);  // cut-in letterbox bars
		}
		if (g_settings.testOpenMenu > 0) {
			g_testWindow = KKMenu::AddWindow(RenderSettingsWindow);  // test only: shows the page without clicking
		}
		Log("settings menu registered (SKSE Menu Framework)");
	}

	// ------------------------------------------------------------------ 1.2.0: SKSE co-save (durability)
	// Record 'DURA' version 1: count, then per entry the actor's and the armour's FormID and the durability (0..1). An
	// actor or armour no longer in the load order is dropped on load. Without KSAB, SKSE skips the record.
	constexpr std::uint32_t kSerUid = 'KSAB';
	constexpr std::uint32_t kSerDur = 'DURA';
	constexpr std::uint32_t kSerDurVer = 1;

	void OnSave(SKSE::SerializationInterface* a_intfc)
	{
		std::scoped_lock l(g_durLock);
		if (!a_intfc->OpenRecord(kSerDur, kSerDurVer)) {
			Log("co-save: could not open the durability record");
			return;
		}
		const auto n = static_cast<std::uint32_t>(g_dur.size());
		a_intfc->WriteRecordData(n);
		for (const auto& [k, v] : g_dur) {
			const auto actor = static_cast<RE::FormID>(k >> 32);
			const auto armo = static_cast<RE::FormID>(k & 0xFFFFFFFFu);
			a_intfc->WriteRecordData(actor);
			a_intfc->WriteRecordData(armo);
			a_intfc->WriteRecordData(v);
		}
		Log("co-save: {} durability entr{} saved", n, n == 1 ? "y" : "ies");
	}

	void OnRevert(SKSE::SerializationInterface*)
	{
		std::scoped_lock l(g_durLock);
		g_dur.clear();
	}

	void OnLoad(SKSE::SerializationInterface* a_intfc)
	{
		std::uint32_t type = 0, version = 0, length = 0;
		std::size_t   kept = 0, dropped = 0;
		while (a_intfc->GetNextRecordInfo(type, version, length)) {
			if (type != kSerDur) {
				continue;
			}
			if (version != kSerDurVer) {
				Log("co-save: durability record version {} not known, skipped", version);
				continue;
			}
			std::uint32_t n = 0;
			if (!a_intfc->ReadRecordData(n)) {
				break;
			}
			std::scoped_lock l(g_durLock);
			for (std::uint32_t i = 0; i < n; ++i) {
				RE::FormID actor = 0, armo = 0;
				float      v = 1.0f;
				if (!a_intfc->ReadRecordData(actor) || !a_intfc->ReadRecordData(armo) || !a_intfc->ReadRecordData(v)) {
					break;
				}
				RE::FormID na = 0, nb = 0;
				if (!a_intfc->ResolveFormID(actor, na) || !a_intfc->ResolveFormID(armo, nb) || !RE::TESForm::LookupByID<RE::TESObjectARMO>(nb)) {
					++dropped;
					continue;
				}
				if (v < 0.9999f) {
					g_dur[DurKey(na, nb)] = std::clamp(v, 0.0f, 1.0f);
					++kept;
				}
			}
		}
		Log("co-save: {} durability entr{} loaded, {} dropped (no longer in the load order)", kept, kept == 1 ? "y" : "ies", dropped);
	}

	// 1.3.0: shader injection. Read before the game starts (Community Shaders compiles before kDataLoaded); a change needs a restart
	bool g_shaderInject = true;
	void InjectLog(const std::string& a_line) { Log("{}", a_line); }

	void OnMessage(SKSE::MessagingInterface::Message* a_msg)
	{
		switch (a_msg->type) {
		case SKSE::MessagingInterface::kPostLoad:  // 1.3.0: every plugin is loaded, Community Shaders too
			KSABInject::Hook::Install(g_shaderInject, InjectLog, true);
			break;
		case SKSE::MessagingInterface::kDataLoaded:
			Log("{}", KSABInject::Hook::Summary());
			LoadSettings();
			TexTear::Install();
			InstallHooks();
			Cutin::InstallHooks();
			Cutin::g_postAnimExtra = KeepUnderBodyShown;
			UseUnderBodyModel();
			UnderBodyVariant(0);  // looks the variants up here on the main thread (the worker threads only read them)
			UnderBodySoftArmor();
			AddRaceSkinUnderBody();  // 1.2.0 (UBE), 1.2.1 (every NPC race without a KSAB body part): after UseUnderBodyModel, which changes only KSAB's own body part
			GenitalCarriers();    // the same for the men's genital carriers (1.1.0)
			if (auto im = RE::BSInputDeviceManager::GetSingleton()) {
				im->AddEventSink(&g_inputSink);
			}
			if (auto src = RE::ScriptEventSourceHolder::GetSingleton()) {
				src->AddEventSink<RE::TESSleepStopEvent>(&g_sleepSink);
				src->AddEventSink<RE::TESHitEvent>(&g_hitSink);
				src->AddEventSink<RE::TESEquipEvent>(&g_equipSink);
				src->AddEventSink<RE::TESWaitStopEvent>(&g_waitSink);         // 1.2.0
				src->AddEventSink<RE::TESFurnitureEvent>(&g_furnitureSink);   // 1.2.0
			}
			if (auto ui = RE::UI::GetSingleton()) {
				ui->AddEventSink<RE::MenuOpenCloseEvent>(&g_menuSink);
			}
			if (g_settings.testForceStep >= 0) {
				g_debugStep = std::clamp(g_settings.testForceStep, 0, 4);
			}
			RegisterMenu();
			RegisterTearDecorator();
			OStimSceneFaction();
			AcheronDefeatedKeyword();
			std::thread(Ticker).detach();
			Log("ready");
			break;
		case SKSE::MessagingInterface::kPreLoadGame:
		case SKSE::MessagingInterface::kNewGame:
			// sent on the main thread before the load: show the torn pieces again while their 3D is still the old one
			ForgetSession("load");
			break;
		case SKSE::MessagingInterface::kPostLoadGame:
			Log("game loaded (ok={})", a_msg->data != nullptr);
			Log("{}", KSABInject::Hook::Summary());
			if (!g_tornAtLoad.empty()) {
				std::thread([] {
					for (int i = 0; i < 4; ++i) {
						std::this_thread::sleep_for(1500ms);
						SKSE::GetTaskInterface()->AddTask([i] { ShowTornAfterLoad(i == 3); });
					}
				}).detach();
			}
			if (g_settings.testThirdPerson) {
				std::thread([] {
					std::this_thread::sleep_for(3s);
					SKSE::GetTaskInterface()->AddTask([] {
						auto player = RE::PlayerCharacter::GetSingleton();
						if (g_settings.testEquipFormID && player) {
							auto armo = RE::TESForm::LookupByID<RE::TESObjectARMO>(g_settings.testEquipFormID);
							if (armo) {
								player->AddObjectToContainer(armo, nullptr, 1, nullptr);
								RE::ActorEquipManager::GetSingleton()->EquipObject(player, armo);
								Log("TEST: equipped {:08X} '{}'", g_settings.testEquipFormID, armo->GetName());
							}
						}
						// second test item from any plugin: sEquipExtra=Plugin.esp|0xLocalID
						if (const auto& ex = g_settings.testEquipExtra; player && !ex.empty() && ex.find('|') != std::string::npos) {
							const auto plugin = ex.substr(0, ex.find('|'));
							std::uint32_t local = 0;
							try {
								local = static_cast<std::uint32_t>(std::stoul(ex.substr(ex.find('|') + 1), nullptr, 0));
							} catch (...) {
							}
							auto dh = RE::TESDataHandler::GetSingleton();
							auto armo = dh ? dh->LookupForm<RE::TESObjectARMO>(local, plugin) : nullptr;
							if (armo) {
								player->AddObjectToContainer(armo, nullptr, 1, nullptr);
								RE::ActorEquipManager::GetSingleton()->EquipObject(player, armo);
								Log("TEST: equipped extra {:08X} '{}'", armo->GetFormID(), armo->GetName());
							} else {
								Log("TEST: extra item '{}' not found", ex);
							}
						}
						if (auto cam = RE::PlayerCamera::GetSingleton()) {
							cam->ForceThirdPerson();
							Log("TEST: forced third person");
						}
						if (g_settings.testBreakDelay > 0) {
							std::thread([] {
								for (int n = 0; n < 2; ++n) {
									std::this_thread::sleep_for(std::chrono::milliseconds(static_cast<int>(g_settings.testBreakDelay * 1000)));
									SKSE::GetTaskInterface()->AddTask([] {
										if (auto pl = RE::PlayerCharacter::GetSingleton()) {
											BreakOne(pl, g_states[pl->GetFormID()], "test");
										}
									});
								}
							}).detach();
						}
						if (g_settings.testCutin > 0) {
							std::thread([] {
								std::this_thread::sleep_for(std::chrono::milliseconds(static_cast<int>(g_settings.testCutin * 1000)));
								SKSE::GetTaskInterface()->AddTask([] {
									if (auto pl = RE::PlayerCharacter::GetSingleton()) {
										DumpBiped(pl, "before break");
										BreakOne(pl, g_states[pl->GetFormID()], "test cut-in", 1u << 2);
										std::thread([] {
											std::this_thread::sleep_for(std::chrono::milliseconds(6000));
											SKSE::GetTaskInterface()->AddTask([] {
												if (auto p2 = RE::PlayerCharacter::GetSingleton()) {
													DumpBiped(p2, "6s after break");
												}
											});
										}).detach();
									}
								});
							}).detach();
						}
						if (g_settings.testReequip > 0 && g_settings.testReequipFormID) {
							// what an outfit manager does: put a different body outfit on while the old one is torn off
							auto report = [](const char* a_when) {
								auto pl = RE::PlayerCharacter::GetSingleton();
								if (!pl) {
									return;
								}
								auto&       st = g_states[pl->GetFormID()];
								auto        body = pl->GetWornArmor(RE::BGSBipedObjectForm::BipedObjectSlot::kBody);
								const bool  ub = WornUnderBody(pl) != nullptr;
								std::string ids;
								for (auto id : st.broken) {
									ids += std::format("{:08X} ", id);
								}
								Log("TEST reequip {}: body={:08X} '{}' broken=[{}] bodyPieceBroken={} underBody={} amount={:.2f}", a_when,
									body ? body->GetFormID() : 0, body ? body->GetName() : "", ids, BodyPieceBroken(st), ub, st.amount);
							};
							std::thread([report] {
								std::this_thread::sleep_for(std::chrono::milliseconds(static_cast<int>(g_settings.testReequip * 1000)));
								SKSE::GetTaskInterface()->AddTask([report] {
									report("before");
									auto pl = RE::PlayerCharacter::GetSingleton();
									auto armo = RE::TESForm::LookupByID<RE::TESObjectARMO>(g_settings.testReequipFormID);
									if (pl && armo) {
										pl->AddObjectToContainer(armo, nullptr, 1, nullptr);
										RE::ActorEquipManager::GetSingleton()->EquipObject(pl, armo);
										Log("TEST: re-equipped {:08X} '{}'", armo->GetFormID(), armo->GetName());
									}
								});
								std::this_thread::sleep_for(std::chrono::milliseconds(3000));
								SKSE::GetTaskInterface()->AddTask([report] { report("3s after"); });
							}).detach();
						}
						if (g_settings.testOpenMenu > 0) {
							std::thread([] {
								std::this_thread::sleep_for(std::chrono::milliseconds(static_cast<int>(g_settings.testOpenMenu * 1000)));
								if (g_testWindow) {
									g_testWindow->store(true);
								} else {
									KKMenu::OpenMainWindow();
								}
								Log("TEST: opened the menu framework window");
							}).detach();
						}
						if (g_settings.testOStimDelay > 0) {
							std::thread([] {
								std::this_thread::sleep_for(std::chrono::milliseconds(static_cast<int>(g_settings.testOStimDelay * 1000)));
								SKSE::GetTaskInterface()->AddTask([] { TestStartOStim(); });
							}).detach();
						}
					});
				}).detach();
			}
			break;
		default:
			break;
		}
	}
}

// for Soaked Through (texture mode): the torn copy of this garment's texture, or null. Render thread
extern "C" __declspec(dllexport) void* KSAB_TornView(const void* a_geo, std::uint32_t* o_version)
{
	if (!TexTear::g_on) {
		return nullptr;
	}
	std::scoped_lock l(TexTear::g_lock);
	auto             it = TexTear::g_pieces.find(static_cast<const RE::BSGeometry*>(a_geo));
	if (it == TexTear::g_pieces.end() || !it->second->painted || !it->second->cut) {
		return nullptr;
	}
	if (o_version) {
		*o_version = it->second->version.load();
	}
	return it->second->out.view.Get();
}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
	SKSE::Init(a_skse, false);
	OpenLog();
	Log("Kagura Style Armor Break {} runtime={}", KSAB_VERSION_STRING, REL::Module::get().version().string());
	{
		const Ini   ini(std::filesystem::absolute(L"Data\\SKSE\\Plugins\\KSAB.ini"));
		const char* G = "General";
		g_shaderInject = ini.B(G, "bShaderInject", true);
		KSABInject::Hook::Install(g_shaderInject, InjectLog, false);  // again at kPostLoad if Community Shaders loads after KSAB
	}
	SKSE::GetMessagingInterface()->RegisterListener(OnMessage);
	SKSE::GetPapyrusInterface()->Register(RegisterPapyrus);
	if (auto ser = SKSE::GetSerializationInterface()) {  // 1.2.0: durability mode
		ser->SetUniqueID(kSerUid);
		ser->SetSaveCallback(OnSave);
		ser->SetLoadCallback(OnLoad);
		ser->SetRevertCallback(OnRevert);
	}
	return true;
}
