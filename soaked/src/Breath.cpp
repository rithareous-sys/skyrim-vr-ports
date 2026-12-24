// SPDX-License-Identifier: GPL-3.0-or-later
// Wet and Sweat, game plugin: breathing. See Breath.h. The bone work (lifting the spine on what the animation left there,
// leaving alone the bones a physics plugin drives) is Arousal Heat's, where each line was checked in the game.
#include "Breath.h"

namespace wetbreath
{
	namespace
	{
		// Arousal Heat's numbers
		constexpr float kArousalStart = 30.0f, kArousalFull = 90.0f, kResponse = 0.35f;
		constexpr float kRestBpm = 15.0f, kMaxBpm = 34.0f, kInhaleShare = 0.42f, kBaseDepth = 0.25f;
		constexpr float kChestAngle = 4.5f, kSpineAngle = 1.5f, kShoulderLift = 2.5f, kBellySwell = 0.05f;
		constexpr float kMouthOpen = 0.38f, kMouthMin = 0.25f;

		std::mutex g_configLock;
		Config     g_config;
		bool       g_yield = false;  // Arousal Heat is loaded: it breathes for us
		void (*g_afterAnim)(RE::Actor*) = nullptr;

		using GetArousalFn = float (*)(RE::Actor*);
		GetArousalFn g_getArousal = nullptr;

		struct State
		{
			std::atomic<float> k{ 0.0f }, bpm{ kRestBpm }, depth{ 0.0f }, phase{ 0.0f };
			std::atomic<bool>  faceFree{ true };
			std::atomic<bool>  active{ false };
			// animation update only
			RE::NiMatrix3 s2Written{}, s1Written{}, clLWritten{}, clRWritten{};
			bool          bellyValid = false;
			float         bellyBase = 1.0f, bellyWritten = 1.0f;
			float         mouthWritten = -1.0f;
		} g_state;
		float      g_exertSmooth = 0.0f;  // main thread
		RE::FormID g_ostimFaction = 0;    // OStimExcitementFaction, 0 = not found

		RE::NiMatrix3 AxisAngle(const RE::NiPoint3& u, float a)
		{
			const float   c = std::cos(a), s = std::sin(a), t = 1 - c;
			RE::NiMatrix3 m;
			m.entry[0][0] = t * u.x * u.x + c;
			m.entry[0][1] = t * u.x * u.y - s * u.z;
			m.entry[0][2] = t * u.x * u.z + s * u.y;
			m.entry[1][0] = t * u.x * u.y + s * u.z;
			m.entry[1][1] = t * u.y * u.y + c;
			m.entry[1][2] = t * u.y * u.z - s * u.x;
			m.entry[2][0] = t * u.x * u.z - s * u.y;
			m.entry[2][1] = t * u.y * u.z + s * u.x;
			m.entry[2][2] = t * u.z * u.z + c;
			return m;
		}
		RE::NiPoint3 Norm(RE::NiPoint3 v)
		{
			const float l = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
			return l > 1e-6f ? v / l : RE::NiPoint3{ 1, 0, 0 };
		}
		float Smooth(float e0, float e1, float x)
		{
			x = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
			return x * x * (3 - 2 * x);
		}
		// chest fill over one breath (0..1): a smooth inhale, a slightly slower exhale
		float Fill(float ph, float inhale) { return ph < inhale ? Smooth(0.0f, inhale, ph) : 1.0f - Smooth(inhale, 1.0f, ph); }
		// how open the mouth is over one breath: it parts during the exhale
		float MouthCurve(float ph, float inhale)
		{
			if (ph < inhale) {
				return 0.25f * Smooth(inhale * 0.7f, inhale, ph);
			}
			const float x = (ph - inhale) / (1.0f - inhale);
			return std::sin(std::min(1.0f, x * 1.15f) * 3.14159f) * 0.75f + 0.25f * (1.0f - x);
		}
		bool SameM(const RE::NiMatrix3& a, const RE::NiMatrix3& b)
		{
			for (int i = 0; i < 3; ++i) {
				for (int j = 0; j < 3; ++j) {
					if (std::abs(a.entry[i][j] - b.entry[i][j]) > 1e-6f) {
						return false;
					}
				}
			}
			return true;
		}
		// A physics plugin (FSMP: breasts, hair) writes the world transform of its bones directly. NiAVObject::Update would
		// recompute the whole subtree from the locals and throw that away (the bones then shake). So the subtree is refreshed
		// by hand, and a bone whose world does not follow from its parent and local is left alone, with its children.
		bool NearT(const RE::NiTransform& a, const RE::NiTransform& b)
		{
			const auto d = a.translate - b.translate;
			if (std::abs(d.x) > 0.01f || std::abs(d.y) > 0.01f || std::abs(d.z) > 0.01f || std::abs(a.scale - b.scale) > 1e-4f) {
				return false;
			}
			for (int i = 0; i < 3; ++i) {
				for (int j = 0; j < 3; ++j) {
					if (std::abs(a.rotate.entry[i][j] - b.rotate.entry[i][j]) > 1e-4f) {
						return false;
					}
				}
			}
			return true;
		}
		void CollectDriven(RE::NiAVObject* a_obj, std::vector<RE::NiAVObject*>& o_driven)
		{
			if (!a_obj->parent || !NearT(a_obj->world, a_obj->parent->world * a_obj->local)) {
				o_driven.push_back(a_obj);
				return;
			}
			if (auto node = a_obj->AsNode()) {
				for (auto& c : node->GetChildren()) {
					if (c) {
						CollectDriven(c.get(), o_driven);
					}
				}
			}
		}
		void Propagate(RE::NiAVObject* a_obj, const std::vector<RE::NiAVObject*>& a_driven)
		{
			if (std::find(a_driven.begin(), a_driven.end(), a_obj) != a_driven.end()) {
				return;
			}
			a_obj->world = a_obj->parent->world * a_obj->local;
			if (auto node = a_obj->AsNode()) {
				for (auto& c : node->GetChildren()) {
					if (c) {
						Propagate(c.get(), a_driven);
					}
				}
			}
		}
		// The animation rewrites the spine every frame, so the lift goes on what it left there.
		void Lift(RE::Actor* a, RE::NiAVObject* bone, float angle, RE::NiMatrix3& written, bool aboutForward = false)
		{
			auto parent = bone ? bone->parent : nullptr;
			if (!parent || std::abs(angle) < 1e-5f) {
				return;
			}
			auto& lr = bone->local.rotate;
			if (SameM(lr, written)) {
				return;  // not re-posed since our last write (a frozen pose): leave it
			}
			const float        h = a->data.angle.z;
			const RE::NiPoint3 axis = aboutForward ? RE::NiPoint3{ std::sin(h), std::cos(h), 0 } : RE::NiPoint3{ std::cos(h), -std::sin(h), 0 };
			const auto         pt = parent->world.rotate.Transpose();
			lr = AxisAngle(Norm(pt * axis), angle) * lr;
			written = lr;
		}
		struct BoneNames  // made once, never freed (no string table work per frame or at exit)
		{
			RE::BSFixedString spine1{ "NPC Spine1 [Spn1]" };
			RE::BSFixedString spine2{ "NPC Spine2 [Spn2]" };
			RE::BSFixedString clavL{ "NPC L Clavicle [LClv]" };
			RE::BSFixedString clavR{ "NPC R Clavicle [RClv]" };
			RE::BSFixedString belly{ "NPC Belly" };
		};
		const BoneNames& Names()
		{
			static const BoneNames* names = new BoneNames();
			return *names;
		}

		void PostAnim(RE::Actor* a, float a_delta)
		{
			State& st = g_state;
			if (g_yield || !st.active.load(std::memory_order_relaxed)) {
				return;
			}
			Config cfg;
			{
				std::scoped_lock l(g_configLock);
				cfg = g_config;
			}
			const float k = st.k.load(std::memory_order_relaxed);
			if (!cfg.on || (k <= 0.001f && !cfg.base)) {
				return;
			}
			// the breath goes on in the game's time: it stops with the game and slows with slow motion
			float ph = st.phase.load(std::memory_order_relaxed);
			ph += std::clamp(a_delta, 0.0f, 0.1f) * st.bpm.load(std::memory_order_relaxed) / 60.0f;
			if (ph >= 1.0f) {
				ph -= std::floor(ph);
			}
			st.phase.store(ph, std::memory_order_relaxed);
			auto root = a->Get3D(false);
			if (!root) {
				return;
			}
			const float     depth = st.depth.load(std::memory_order_relaxed) * std::clamp(cfg.depth, 0.0f, 2.0f);
			const float     fill = Fill(ph, kInhaleShare) * depth;
			constexpr float kDeg = 3.14159265f / 180.0f;
			auto            s1 = root->GetObjectByName(Names().spine1);
			auto            s2 = root->GetObjectByName(Names().spine2);
			auto            top = s1 ? s1 : s2;
			thread_local std::vector<RE::NiAVObject*> driven;
			driven.clear();
			if (top) {
				CollectDriven(top, driven);  // before the lift changes any local
			}
			// positive about the actor's right axis leans the chest back
			Lift(a, s1, kSpineAngle * kDeg * fill, st.s1Written);
			Lift(a, s2, kChestAngle * kDeg * fill, st.s2Written);
			Lift(a, root->GetObjectByName(Names().clavL), kShoulderLift * kDeg * fill, st.clLWritten, true);
			Lift(a, root->GetObjectByName(Names().clavR), -kShoulderLift * kDeg * fill, st.clRWritten, true);
			if (auto belly = root->GetObjectByName(Names().belly)) {
				auto& sc = belly->local.scale;
				if (!st.bellyValid || std::abs(sc - st.bellyWritten) > 1e-5f) {
					st.bellyBase = sc;  // the animation (or another mod) set it: that is our base
				}
				sc = st.bellyBase * (1.0f + kBellySwell * fill);
				st.bellyWritten = sc;
				st.bellyValid = true;
			}
			if (top && top->parent) {
				Propagate(top, driven);
			}
			if (cfg.mouth && st.faceFree.load(std::memory_order_relaxed) && k > kMouthMin) {
				if (auto fg = a->GetFaceGenAnimationData(); fg && fg->phoneme3.values && fg->phoneme3.count > 1) {
					const float want = kMouthOpen * Smooth(kMouthMin, 1.0f, k) * MouthCurve(ph, kInhaleShare) * (0.5f + 0.5f * std::min(depth, 1.0f));
					float&      v = fg->phoneme3.values[0];  // "Aah"
					// someone else (lip sync, another mod) wrote it since our last frame: keep the larger of the two
					const float other = std::abs(v - st.mouthWritten) < 1e-5f ? 0.0f : v;
					v = std::max(other, want);
					st.mouthWritten = v;
					fg->phoneme3.isUpdated = true;
				}
			}
		}

		struct UpdateAnimHook
		{
			static void thunk(RE::Actor* a_this, float a_delta)
			{
				func(a_this, a_delta);
				if (a_this) {
					PostAnim(a_this, a_delta);
					if (g_afterAnim) {
						g_afterAnim(a_this);
					}
				}
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};
	}

	void Install()
	{
		g_yield = GetModuleHandleW(L"KKArousalHeat.dll") != nullptr || GetModuleHandleW(L"ArousalHeat.dll") != nullptr;
		if (auto m = GetModuleHandleW(L"SexlabArousedNG.dll")) {
			g_getArousal = reinterpret_cast<GetArousalFn>(GetProcAddress(m, "SLA_GetArousal"));
		}
		if (auto dh = RE::TESDataHandler::GetSingleton()) {
			if (auto f = dh->LookupForm<RE::TESFaction>(0xD93, "OStim.esp")) {
				g_ostimFaction = f->GetFormID();
			}
		}
		// (12-10) always: this mod replaces Arousal Heat; with both installed only the breathing yields (PostAnim returns), while the
		// hook still runs AfterAnim (the X-Ray's white liquid, the opening of the vagina), which Arousal Heat has nothing of. Before,
		// with Arousal Heat loaded the hook was not installed at all, and those never ran. (Arousal Heat hooks the same slot; the
		// later write calls the earlier one through func, so both run.)
		REL::Relocation<std::uintptr_t> vPlayer{ RE::VTABLE_PlayerCharacter[0] };
		UpdateAnimHook::func = vPlayer.write_vfunc(0x7D, UpdateAnimHook::thunk);
	}

	void Configure(const Config& a_c)
	{
		std::scoped_lock l(g_configLock);
		g_config = a_c;
	}

	// (12-20, test 156) SLO Aroused NG gave -44 and -92 just after a climax: a value below 0 read as "no arousal source" downstream
	// (ClimaxMl's plain ml, her squirt's 70), so it is 0 at least (and 0 when it is not a number)
	float Arousal(RE::Actor* a_actor)
	{
		if (!g_getArousal || !a_actor) {
			return 0.0f;
		}
		const float v = g_getArousal(a_actor);
		return std::isfinite(v) ? std::max(0.0f, v) : 0.0f;
	}
	bool  ArousalKnown() { return g_getArousal != nullptr; }
	float Phase() { return g_state.phase.load(std::memory_order_relaxed); }
	float InhaleShare() { return kInhaleShare; }
	float Strength() { return g_state.k.load(std::memory_order_relaxed); }
	bool  Yielding() { return g_yield; }
	void  SetAfterAnim(void (*a_fn)(RE::Actor*)) { g_afterAnim = a_fn; }

	void Drive(RE::Actor* a_player, float a_dt, float a_arousal, float a_heat, float a_exertion)
	{
		State& st = g_state;
		if (!a_player || g_yield) {
			st.active.store(false, std::memory_order_relaxed);
			return;
		}
		const float arousal = a_arousal >= 0.0f ? a_arousal : Arousal(a_player);
		// out of breath at once when running or fighting, and it lasts while the body is still hot
		g_exertSmooth += (a_exertion - g_exertSmooth) * std::min(1.0f, a_dt * (a_exertion > g_exertSmooth ? 0.5f : 0.12f));
		const float fromArousal = std::clamp((arousal - kArousalStart) / (kArousalFull - kArousalStart), 0.0f, 1.0f);
		const float fromHeat = Smooth(0.3f, 0.95f, a_heat);
		const float fromWork = std::clamp(g_exertSmooth * 0.9f, 0.0f, 1.0f);
		const float target = std::max({ fromArousal, fromHeat, fromWork });
		float       k = st.k.load(std::memory_order_relaxed);
		k += (target - k) * std::min(1.0f, a_dt * kResponse);
		if (target <= 0.0f && k < 0.01f) {
			k = 0.0f;
		}
		st.k.store(k, std::memory_order_relaxed);
		bool base;
		{
			std::scoped_lock l(g_configLock);
			base = g_config.base;
		}
		// deeper first, then faster: the depth climbs early, the rate mostly near the top
		const float rest = base ? kBaseDepth : (k > 0.0f ? 0.25f : 0.0f);
		st.depth.store(rest + (1.0f - rest) * Smooth(0.0f, 0.7f, k), std::memory_order_relaxed);
		st.bpm.store(kRestBpm + (kMaxBpm - kRestBpm) * std::pow(k, 1.6f), std::memory_order_relaxed);
		// the face belongs to a scene's own expressions while one runs
		bool scene = false;
		if (g_ostimFaction) {
			if (auto f = RE::TESForm::LookupByID<RE::TESFaction>(g_ostimFaction)) {
				scene = a_player->IsInFaction(f) && a_player->GetFactionRank(f, true) >= 0;
			}
		}
		st.faceFree.store(!scene, std::memory_order_relaxed);
		st.active.store(true, std::memory_order_relaxed);
	}

	std::string Status()
	{
		if (g_yield) {
			return "left to Arousal Heat";
		}
		return std::format("k {:.2f} depth {:.2f} {:.0f}/min{}", g_state.k.load(), g_state.depth.load(), g_state.bpm.load(), g_getArousal ? "" : " (no arousal source)");
	}
}
