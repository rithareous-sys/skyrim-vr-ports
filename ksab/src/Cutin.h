#pragma once
// Break cut-in: heavy slow motion, the camera swoops in front of the torn-off part, the part bounces, then the camera
// moves up to an embarrassed face and back. Included inside main.cpp's anonymous namespace (uses g_settings / Log).
//
// The camera runs in the free-camera state, like KK OStim POV: third-person camera mods (SmoothCam) leave that state
// alone, so the transform reported from the hooks below is what renders. Both plugins hook the same three vfuncs; each
// one passes through unless its own effect is running.

namespace Cutin
{
	using SClock = std::chrono::steady_clock;

	// ---------------------------------------------------------------- math
	inline RE::NiPoint3 Norm(RE::NiPoint3 v)
	{
		const float l = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
		return l > 1e-5f ? RE::NiPoint3{ v.x / l, v.y / l, v.z / l } : RE::NiPoint3{ 0, 1, 0 };
	}
	inline RE::NiPoint3 Cross(const RE::NiPoint3& a, const RE::NiPoint3& b)
	{
		return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
	}
	// camera frame: column 0 = right, 1 = forward, 2 = up (the camera looks along local +Y)
	inline RE::NiMatrix3 Frame(RE::NiPoint3 fwd, RE::NiPoint3 up)
	{
		fwd = Norm(fwd);
		const auto right = Norm(Cross(fwd, up));
		up = Norm(Cross(right, fwd));
		RE::NiMatrix3 m;
		const RE::NiPoint3 c[3] = { right, fwd, up };
		for (int j = 0; j < 3; ++j) {
			m.entry[0][j] = c[j].x;
			m.entry[1][j] = c[j].y;
			m.entry[2][j] = c[j].z;
		}
		return m;
	}
	inline RE::NiQuaternion Slerp(const RE::NiQuaternion& a, RE::NiQuaternion b, float t)
	{
		float d = a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z;
		if (d < 0) {
			b = { -b.w, -b.x, -b.y, -b.z };
			d = -d;
		}
		RE::NiQuaternion r;
		if (d > 0.9995f) {
			r = { a.w + t * (b.w - a.w), a.x + t * (b.x - a.x), a.y + t * (b.y - a.y), a.z + t * (b.z - a.z) };
		} else {
			const float th = std::acos(d), s = std::sin(th);
			const float wa = std::sin((1 - t) * th) / s, wb = std::sin(t * th) / s;
			r = { wa * a.w + wb * b.w, wa * a.x + wb * b.x, wa * a.y + wb * b.y, wa * a.z + wb * b.z };
		}
		const float l = std::sqrt(r.w * r.w + r.x * r.x + r.y * r.y + r.z * r.z);
		return { r.w / l, r.x / l, r.y / l, r.z / l };
	}
	// Move the camera from a to b around c (angle and distance interpolated), so a move to the other side of the body
	// goes round it instead of straight through it.
	inline RE::NiPoint3 Orbit(const RE::NiPoint3& c, const RE::NiPoint3& a, const RE::NiPoint3& b, float k)
	{
		// horizontal: yaw and distance around c interpolated (shortest way round); height interpolated straight
		const float ax = a.x - c.x, ay = a.y - c.y, bx = b.x - c.x, by = b.y - c.y;
		const float ra = std::sqrt(ax * ax + ay * ay), rb = std::sqrt(bx * bx + by * by);
		if (ra < 1.0f || rb < 1.0f) {
			return a + (b - a) * k;
		}
		const float ya = std::atan2(ay, ax);
		float       dy = std::atan2(by, bx) - ya;
		while (dy > 3.14159265f) {
			dy -= 6.2831853f;
		}
		while (dy < -3.14159265f) {
			dy += 6.2831853f;
		}
		const float y = ya + dy * k, r = ra + (rb - ra) * k;
		return { c.x + r * std::cos(y), c.y + r * std::sin(y), a.z + (b.z - a.z) * k };
	}

	inline float Ease(float t)
	{
		t = std::clamp(t, 0.0f, 1.0f);
		return t * t * (3 - 2 * t);
	}

	// ---------------------------------------------------------------- what was torn off
	enum class Part
	{
		Chest,
		Crotch,
		Hands,
		Arms,
		Feet,
		Legs,
		Head  // a helmet
	};

	inline Part PartFromMask(std::uint32_t m)
	{
		auto has = [m](int slot) { return (m & (1u << (slot - 30))) != 0; };
		if (has(32) || has(56)) {
			return Part::Chest;
		}
		if (has(49) || has(52) || has(53) || has(54)) {  // waist, underwear bottom, leg garments: show the buttocks
			return Part::Crotch;
		}
		if (has(33)) {
			return Part::Hands;
		}
		if (has(34)) {
			return Part::Arms;
		}
		if (has(37)) {
			return Part::Feet;
		}
		if (has(30) || has(31)) {
			return Part::Head;
		}
		return Part::Legs;
	}

	inline RE::NiAVObject* Node(RE::Actor* a, std::string_view n)
	{
		auto root = a ? a->Get3D(false) : nullptr;
		return root ? root->GetObjectByName(n) : nullptr;
	}

	inline void FindAll(RE::NiAVObject* a_obj, std::string_view a_name, std::vector<RE::NiAVObject*>& o_out)
	{
		if (!a_obj) {
			return;
		}
		if (a_obj->name == a_name) {
			o_out.push_back(a_obj);
		}
		if (auto n = a_obj->AsNode()) {
			for (auto& c : n->GetChildren()) {
				FindAll(c.get(), a_name, o_out);
			}
		}
	}

	inline bool PairMid(RE::Actor* a, std::string_view l, std::string_view r, RE::NiPoint3& out)
	{
		auto nl = Node(a, l), nr = Node(a, r);
		if (!nl || !nr) {
			return false;
		}
		out = (nl->world.translate + nr->world.translate) * 0.5f;
		return true;
	}

	inline bool Anchor(RE::Actor* a, Part p, RE::NiPoint3& out)
	{
		switch (p) {
		case Part::Chest:
			if (PairMid(a, "NPC L Breast", "NPC R Breast", out)) {
				return true;
			}
			if (auto n = Node(a, "NPC Spine2 [Spn2]")) {
				out = n->world.translate;
				return true;
			}
			return false;
		case Part::Crotch:  // lower underwear: the buttocks, filmed from behind
			if (PairMid(a, "NPC L Butt", "NPC R Butt", out)) {
				return true;
			}
			if (auto n = Node(a, "NPC Pelvis [Pelv]")) {
				out = n->world.translate - RE::NiPoint3{ 0, 0, 5 };
				return true;
			}
			return false;
		case Part::Hands:
			return PairMid(a, "NPC L Hand [LHnd]", "NPC R Hand [RHnd]", out);
		case Part::Arms:
			return PairMid(a, "NPC L Forearm [LLar]", "NPC R Forearm [RLar]", out);
		case Part::Feet:
			return PairMid(a, "NPC L Foot [Lft ]", "NPC R Foot [Rft ]", out);
		case Part::Head:
			if (auto n = Node(a, "NPC Head [Head]")) {
				out = n->world.translate + RE::NiPoint3{ 0, 0, 6 };
				return true;
			}
			return false;
		default:
			return PairMid(a, "NPC L Calf [LClf]", "NPC R Calf [RClf]", out);
		}
	}

	// Skinned meshes are authored in the bind pose facing model +Y. The skin-to-bone rotation of the head bone therefore
	// says which head-bone axis points out of the face, whatever pose the head is in now.
	inline bool HeadLocalForward(RE::Actor* a, RE::NiPoint3& o_dir)
	{
		auto root = a ? a->Get3D(false) : nullptr;
		bool found = false;
		if (!root) {
			return false;
		}
		RE::BSVisit::TraverseScenegraphGeometries(root, [&](RE::BSGeometry* a_geo) {
			auto skin = a_geo->GetGeometryRuntimeData().skinInstance.get();
			auto data = skin ? skin->skinData.get() : nullptr;
			if (!data || !skin->bones) {
				return RE::BSVisit::BSVisitControl::kContinue;
			}
			for (std::uint32_t i = 0; i < data->GetBoneCount(); ++i) {
				auto b = skin->bones[i];
				if (b && b->name == "NPC Head [Head]") {
					const auto& R = data->GetBoneDataSkinToBone(i).rotate;
					o_dir = Norm(RE::NiPoint3{ R.entry[0][1], R.entry[1][1], R.entry[2][1] });
					found = true;
					return RE::BSVisit::BSVisitControl::kStop;
				}
			}
			return RE::BSVisit::BSVisitControl::kContinue;
		});
		return found;
	}

	inline const char* PartName(Part p)
	{
		switch (p) {
		case Part::Chest:
			return "chest";
		case Part::Crotch:
			return "butt";
		case Part::Hands:
			return "hands";
		case Part::Arms:
			return "arms";
		case Part::Feet:
			return "feet";
		case Part::Head:
			return "head";
		default:
			return "legs";
		}
	}

	// ---------------------------------------------------------------- cloth burst
	// Shreds of cloth flying off the torn part: the vanilla web-strip burst re-skinned with a cloth-shred texture.
	// Its particles run on game time, so under the cut-in they drift slowly.
	// Cloth scraps: the dragon priest's robe-shred burst (vanilla FXDragonPriestSmallExplosion.nif), detonated as our own
	// silent, harmless explosion (KKTG_ClothBurstExplosion: no damage, no push, no sound) on the torn part.
	inline RE::BGSExplosion* ClothBurstExplosion()
	{
		static RE::BGSExplosion* s_expl = [] {
			auto dh = RE::TESDataHandler::GetSingleton();
			auto e = dh ? dh->LookupForm<RE::BGSExplosion>(0x805, kEsp) : nullptr;
			Log("cloth burst explosion {}", e ? std::format("{:08X}", e->GetFormID()) : "NOT FOUND"s);
			return e;
		}();
		return s_expl;
	}

	inline void SpawnClothBurst(RE::Actor* a, std::uint32_t a_mask)
	{
		auto expl = g_settings.testBurstExplosion ? RE::TESForm::LookupByID<RE::BGSExplosion>(g_settings.testBurstExplosion) : ClothBurstExplosion();
		auto cell = a ? a->GetParentCell() : nullptr;
		auto dh = RE::TESDataHandler::GetSingleton();
		if (!g_settings.clothShreds || !expl || !cell || !dh) {
			return;
		}
		RE::NiPoint3 at;
		if (!Anchor(a, PartFromMask(a_mask), at)) {
			at = a->GetPosition() + RE::NiPoint3{ 0, 0, 80 };
		}
		// PlaceAtMe is what detonates an explosion properly; a temporary XMarker puts it at the part's height
		auto xmarker = RE::TESForm::LookupByID<RE::TESBoundObject>(0x3B);
		auto mh = xmarker ? dh->CreateReferenceAtLocation(xmarker, at, RE::NiPoint3{ 0, 0, a->data.angle.z }, cell, a->GetWorldspace(), nullptr, nullptr, {},
								false, false) :
							RE::ObjectRefHandle{};
		auto marker = mh.get();
		auto src = marker ? marker.get() : static_cast<RE::TESObjectREFR*>(a);
		auto boom = src->PlaceObjectAtMe(expl, false);
		Log("cloth burst at ({:.0f},{:.0f},{:.0f}) via {} {}", at.x, at.y, at.z, marker ? "marker" : "actor", boom ? "placed" : "FAILED");
		if (marker) {
			marker->Disable();
			marker->SetDelete(true);
		}
	}

	// ---------------------------------------------------------------- state (main thread only)
	struct Jig
	{
		RE::NiPointer<RE::NiAVObject> node;
		RE::NiPoint3                  want{};     // world offset planned for this frame
		float                         scale = 1.0f;  // kick strength for this bone
		RE::NiPoint3                  applied{};  // world offset added at the last draw
		RE::NiPoint3                  written{};  // world translate right after that
		bool                          valid = false;
		float                         phase = 0;  // left/right slightly out of step
		float                         wantAngle = 0;  // swing about the bone's root this frame (radians)
		RE::NiPoint3                  axisW{};        // world axis of that swing
		RE::NiMatrix3                 baseRot{};      // local rotation before our swing
		RE::NiMatrix3                 writtenRot{};   // local rotation right after it
		bool                          rotValid = false;
	};

	struct State
	{
		bool              active = false;
		RE::ActorHandle   target;
		Part              part = Part::Chest;
		SClock::time_point start, lastFrame;
		RE::NiPoint3      fromPos{};
		RE::NiQuaternion  fromRot{ 1, 0, 0, 0 };
		RE::NiPoint3      pos{};
		RE::NiQuaternion  rot{ 1, 0, 0, 0 };
		bool              have = false;
		bool              enteredFree = false;
		bool              wasFirstPerson = false;
		float             savedMult = 1.0f;
		bool              exprDone = false;
		float             exprAt = 0;
		int               jigMode = 2;
		float             curMult = 1.0f;
		RE::NiPoint3      faceLocal{};  // out-of-the-face direction in head-bone space (from the bind pose)
		bool              haveFaceLocal = false;
		// the shot of the bared part is aimed at a point fixed to a steady bone (spine / pelvis / limb), not at the
		// bouncing bones themselves, or the camera follows the bounce and the part looks still while the room shakes
		RE::NiPointer<RE::NiAVObject> aimNode;
		float             side = 0.22f, rise = 4.0f, faceSide = -0.12f;  // this cut-in's camera angle (randomised)
		float             faceRise = 1.0f, faceDistMul = 1.0f, faceAimDrop = 12.0f;  // the face shot's framing (randomised)
		float             hitStop = 0.0f;
		RE::NiPoint3      holdAt{};     // where she stood when the cut-in began (bCutinHold)
		bool              hold = false;
		int               held = 0;     // frames she had to be put back (logged at the end)
		float             heldMax = 0;  // the farthest she had been moved
		bool              blurOn = false;
		bool              faceFxOn = false;
		float             roll = 0.0f;        // dutch angle on the face shot (radians)
		float             headDir = 1.0f;     // which way she turns her face away
		RE::NiPointer<RE::NiAVObject> headNode;
		RE::NiMatrix3     headBase{}, headWritten{};
		bool              headValid = false;
		RE::NiPoint3      aimLocal{};
		std::vector<Jig>  jig;
	};

	inline State               g;
	inline bool                g_hidHud = false;
	inline std::atomic<float>  g_letterboxTarget{ 0.0f };
	// face shot overlays (render thread reads): intensity target, which line to show and since when (steady clock ns)
	inline std::atomic<float>         g_faceFxTarget{ 0.0f };
	inline std::atomic<int>           g_faceText{ 0 };
	inline std::atomic<long long>     g_faceStartNs{ 0 };  // 1 while a cut-in runs (bars slide in), read by the HUD callback
	inline std::atomic<RE::Actor*> g_animActor{ nullptr };  // whose UpdateAnimation gets the bounce / forced face
	inline std::atomic<float>      g_shyK{ -1.0f };
	inline std::atomic<int>        g_diagAnim{ 0 };
	inline std::atomic<float>      g_animScale{ 1.0f };  // her animation speed relative to game time (bounce window)
	struct Pending
	{
		RE::ActorHandle    actor;
		std::uint32_t      mask = 0;
		bool               waitBody = false;
		SClock::time_point since;
	};
	inline std::optional<Pending> g_pending;
	inline SClock::time_point  g_lastEnd{};
	inline RE::ActorHandle     g_exprActor;
	inline SClock::time_point  g_exprClearAt{};
	inline bool                g_exprPending = false;

	inline float Sec(SClock::time_point a_since) { return std::chrono::duration<float>(SClock::now() - a_since).count(); }

	inline bool InFreeCam(RE::PlayerCamera* c)
	{
		return c && c->currentState && c->currentState->id == RE::CameraState::kFree;
	}

	// timeline (real seconds, scaled by fCutinLength)
	struct Times
	{
		float in, partHold, toFace, faceHold, out;
	};
	inline Times T()
	{
		const float L = std::clamp(g_settings.cutinLength, 0.3f, 4.0f);
		Times t{ 0.35f * L, 1.50f * L, 1.90f * L, 2.90f * L, 3.25f * L };
		return t;
	}

	// ---------------------------------------------------------------- expression
	// Expression / modifier indices (vanilla MFG): 3 = dialogue sad; modifiers 4/5 brow in, 6/7 brow up, 8 look down,
	// 12/13 squint.
	// Embarrassed: worried brows (inner brows up and together), gaze lowered a little, lips slightly parted. Kept light on
	// the eyes (no blink / sideways look, little squint): strong values made them look half-shut and odd.
	// Modifiers: 4/5 brow in, 6/7 brow up, 8 look down, 12/13 squint. Phonemes: 6 "Eh", 12 "OohQ".
	constexpr std::pair<int, float> kShyMods[] = { { 4, 0.75f }, { 5, 0.75f }, { 6, 0.6f }, { 7, 0.6f }, { 8, 0.4f }, { 12, 0.15f }, { 13, 0.15f } };
	constexpr std::pair<int, float> kShyPhon[] = { { 6, 0.22f }, { 12, 0.18f } };
	constexpr int                   kShyExpr = 3;  // dialogue sad
	constexpr float                 kShyExprValue = 0.7f;

	inline void SetKey(RE::BSFaceGenKeyframeMultiple& a_k, int a_i, float a_v)
	{
		if (a_k.values && static_cast<std::uint32_t>(a_i) < a_k.count) {
			a_k.values[a_i] = a_v;
			a_k.isUpdated = true;
		}
	}

	inline void SetShy(RE::Actor* a, bool a_on)
	{
		auto fg = a ? a->GetFaceGenAnimationData() : nullptr;
		if (!fg) {
			return;
		}
		if (a_on) {
			fg->SetExpressionOverride(kShyExpr, kShyExprValue);
			for (auto [i, x] : kShyMods) {
				fg->modifierKeyFrame.SetValue(i, x);
			}
			for (auto [i, x] : kShyPhon) {
				fg->phenomeKeyFrame.SetValue(i, x);
			}
		} else {
			fg->ClearExpressionOverride();
			for (std::uint32_t i = 0; i < fg->modifierKeyFrame.count && i < 14; ++i) {
				fg->modifierKeyFrame.SetValue(i, 0.0f);
			}
			for (auto [i, x] : kShyPhon) {
				fg->phenomeKeyFrame.SetValue(i, 0.0f);
			}
		}
	}

	// The face eases towards its targets in game time, so under 1/10 speed it would barely move during the cut-in.
	// Push the current (final) values towards the targets in real time instead; a_k is 0..1.
	// seconds since the face shot began (real time), negative before it
	inline float FaceTime()
	{
		const long long ns = g_faceStartNs.load();
		if (ns == 0) {
			return -1.0f;
		}
		return static_cast<float>(static_cast<double>(SClock::now().time_since_epoch().count() - ns) * 1e-9);
	}

	inline void ForceShy(RE::Actor* a, float a_k)
	{
		auto fg = a ? a->GetFaceGenAnimationData() : nullptr;
		if (!fg) {
			return;
		}
		a_k = std::clamp(a_k, 0.0f, 1.0f);
		for (std::uint32_t i = 0; i < fg->expression3.count; ++i) {
			SetKey(fg->expression3, i, static_cast<int>(i) == kShyExpr ? kShyExprValue * a_k : fg->expression3.values[i] * (1 - a_k));
		}
		for (auto [i, x] : kShyMods) {
			SetKey(fg->modifier3, i, x * a_k);
		}
		for (auto [i, x] : kShyPhon) {
			SetKey(fg->phoneme3, i, x * a_k);
		}
		// one flustered blink a little after the face shot begins
		const float ft = FaceTime();
		if (ft > 0.5f && ft < 0.66f) {
			const float b = std::sin((ft - 0.5f) / 0.16f * 3.14159f);
			SetKey(fg->modifier3, 0, b);
			SetKey(fg->modifier3, 1, b);
		}
	}

	// ---------------------------------------------------------------- bounce
	// CBPC simulates the breast bones and rewrites them every frame after we could touch them, and it places them in
	// world space, so any change to them (or to their parents) before it runs is cancelled. So the bounce is added at
	// draw time instead: just before the first shader setup of a frame (shadow maps included) the bone and everything
	// under it is shifted in world space; skinning reads those world transforms. Next frame the game rebuilds them;
	// if it did not, our previous shift is taken back out first so nothing accumulates.
	inline std::mutex        g_jigLock;
	inline std::atomic<bool> g_jigDue{ false };

	inline void SetupJiggle(RE::Actor* a, Part p)
	{
		std::scoped_lock l(g_jigLock);
		g.jig.clear();
		std::vector<std::string_view> names;
		g.jigMode = std::clamp(g_settings.cutinJiggleMode, 1, 3);
		if (g.jigMode == 2 && (p == Part::Chest || p == Part::Crotch)) {
			// Kick the bone right above the simulated one (3BA: "NPC L Pre Breast" etc.) so CBPC bounces only the breasts /
			// buttocks; without such a bone fall back to the spine / pelvis, which moves the whole torso a little.
			const std::string_view sim[2] = { p == Part::Chest ? "NPC L Breast" : "NPC L Butt", p == Part::Chest ? "NPC R Breast" : "NPC R Butt" };
			const std::string_view torso = p == Part::Chest ? "NPC Spine2 [Spn2]" : "NPC Pelvis [Pelv]";
			// GT Softbody: SMP simulates the breasts (a grid of Soft_* bones) and buttocks ("NPC L/R Butt") against the body
			// mesh's own "NPC L/R PreBreast" / "NPC L/R PreButt" nodes (one set per body mesh worn: skin and under-body), not
			// the skeleton's "CME ..." bones. Swing those roots.
			{
				const bool chest = p == Part::Chest;
				for (auto nm : { chest ? "NPC L PreBreast"sv : "NPC L PreButt"sv, chest ? "NPC R PreBreast"sv : "NPC R PreButt"sv }) {
					std::vector<RE::NiAVObject*> found;
					FindAll(a->Get3D(false), nm, found);
					for (auto f : found) {
						Jig j;
						j.node.reset(f);
						j.scale = chest ? 1.0f : 2.2f;
						j.phase = nm[4] == 'R' ? (chest ? 0.05f : 0.12f) : 0.0f;
						g.jig.push_back(j);
					}
				}
			}
			for (auto s : g.jig.empty() ? std::vector<std::string_view>{ sim[0], sim[1] } : std::vector<std::string_view>{}) {
				auto b = Node(a, s);
				auto par = b ? b->parent : nullptr;
				if (par && par->name != torso && par->name != "NPC Spine1 [Spn1]" && par->name != "NPC Spine [Spn0]") {
					Jig j;
					j.node.reset(par);
					j.scale = p == Part::Crotch ? 1.8f : 1.0f;
					j.phase = g.jig.empty() ? 0.0f : 0.05f;
					g.jig.push_back(j);
				}
			}
			if (g.jig.empty()) {
				if (auto tn = Node(a, torso)) {
					Jig j;
					j.node.reset(tn);
					j.scale = 0.45f;
					g.jig.push_back(j);
				}
			}
			for (auto& j : g.jig) {
				Log("cut-in bounce kicks '{}' (x{:.2f})", j.node->name.c_str(), j.scale);
			}
			return;
		} else if (p == Part::Chest) {
			names = { "NPC L Breast", "NPC R Breast" };
		} else if (p == Part::Crotch) {
			names = { "NPC L Butt", "NPC R Butt" };
		} else if (p == Part::Legs) {
			names = { "NPC L FrontThigh", "NPC R FrontThigh" };
		}
		float ph = 0;
		for (auto n : names) {
			if (auto node = Node(a, n)) {
				Jig j;
				j.node.reset(node);
				j.phase = ph;
				ph += 0.06f;
				g.jig.push_back(j);
			}
		}
	}

	inline void Shift(RE::NiAVObject* a_obj, const RE::NiPoint3& a_d)
	{
		a_obj->world.translate += a_d;
		if (auto n = a_obj->AsNode()) {
			for (auto& c : n->GetChildren()) {
				if (c) {
					Shift(c.get(), a_d);
				}
			}
		}
	}

	inline bool Same(const RE::NiPoint3& a, const RE::NiPoint3& b)
	{
		return std::abs(a.x - b.x) < 1e-3f && std::abs(a.y - b.y) < 1e-3f && std::abs(a.z - b.z) < 1e-3f;
	}

	inline bool SameM(const RE::NiMatrix3& a, const RE::NiMatrix3& b)
	{
		for (int r = 0; r < 3; ++r) {
			for (int c = 0; c < 3; ++c) {
				if (std::abs(a.entry[r][c] - b.entry[r][c]) > 1e-4f) {
					return false;
				}
			}
		}
		return true;
	}

	// rotation by angle a about unit axis k (Rodrigues)
	inline RE::NiMatrix3 AxisAngle(const RE::NiPoint3& k, float a)
	{
		const float   c = std::cos(a), s = std::sin(a), v = 1 - c;
		RE::NiMatrix3 m;
		m.entry[0][0] = c + k.x * k.x * v;
		m.entry[0][1] = k.x * k.y * v - k.z * s;
		m.entry[0][2] = k.x * k.z * v + k.y * s;
		m.entry[1][0] = k.y * k.x * v + k.z * s;
		m.entry[1][1] = c + k.y * k.y * v;
		m.entry[1][2] = k.y * k.z * v - k.x * s;
		m.entry[2][0] = k.z * k.x * v - k.y * s;
		m.entry[2][1] = k.z * k.y * v + k.x * s;
		m.entry[2][2] = c + k.z * k.z * v;
		return m;
	}

	// main thread, camera update: work out this frame's world offsets
	inline void PlanJiggle(float a_t, const RE::NiPoint3& a_fwd)
	{
		std::scoped_lock l(g_jigLock);
		const float A = 6.0f * std::max(g_settings.cutinJiggle, 0.0f);
		for (auto& j : g.jig) {
			const float t = a_t - j.phase;
			RE::NiPoint3 off{};
			j.wantAngle = 0.0f;
			if (A > 0 && t > 0 && t < 2.5f && g.jigMode == 2 && j.scale >= 1.0f) {
				// Root of the breast (not simulated): we play the bounce ourselves - a damped spring, about three swings in a
				// second: up and down plus a pendulum swing about the root, so it reads as a soft mass flopping rather than a
				// stiff block sliding. Physics on the bones below adds its own wobble on top.
				const float env = std::exp(-t / (g.part == Part::Crotch ? 0.7f : 0.5f));
				// buttocks: the softbody holds them stiffly, so the swing itself has to read - bigger, slower, cheeks further out of step
				const float w = 6.2832f * (g.part == Part::Crotch ? 2.2f : 3.0f) * t;
				off = RE::NiPoint3{ 0, 0, 1 } * (0.55f * A * j.scale * env * std::sin(w)) + a_fwd * (0.15f * A * j.scale * env * std::sin(w + 0.8f));
				j.wantAngle = std::min(0.30f * j.scale, 0.45f) * std::max(g_settings.cutinJiggle, 0.0f) * env * std::sin(w - 0.7f);
				j.axisW = Norm(Cross(a_fwd, RE::NiPoint3{ 0, 0, 1 }));
			} else if (A > 0 && t > 0 && t < 2.5f && g.jigMode == 2) {
				// torso fallback: a sharp pop up, slammed down, then a second smaller pop timed with the swing back
				float s = 0.0f;
				if (t < 0.07f) {
					s = 1.0f;
				} else if (t < 0.16f) {
					s = -1.0f;
				} else if (t < 0.34f) {
					s = 0.0f;
				} else if (t < 0.41f) {
					s = 0.6f;
				} else if (t < 0.49f) {
					s = -0.6f;
				}
				off = RE::NiPoint3{ 0, 0, 1 } * (A * j.scale * s) + a_fwd * (0.35f * A * j.scale * s);
			} else if (A > 0 && t > 0 && t < 2.5f) {
				// a hard drop then a springy, decaying bounce, mostly vertical with a little forward sway
				const float k = A * std::exp(-t / 0.55f);
				const float s = std::sin(6.2832f * 2.6f * t);
				off = RE::NiPoint3{ 0, 0, 1 } * (k * s) + a_fwd * (0.4f * k * std::sin(6.2832f * 2.6f * t + 1.3f));
			}
			j.want = off;
		}
		g_jigDue = true;
	}

	// modes 1/2, right after the actor's animation update (before CBPC and skinning read the bones): write the offset into the bone's local transform (on top of whatever animation / CBPC
	// wrote, our previous offset taken back out when nobody rewrote it), then refresh the actor's whole scene graph so the
	// skinned meshes and anything reading world transforms later this frame (CBPC included) see it.
	inline void ApplyLocal(RE::Actor* a)
	{
		if (g.jigMode == 3) {
			return;
		}
		{
			std::scoped_lock l(g_jigLock);
			for (auto& j : g.jig) {
				auto node = j.node.get();
				auto parent = node ? node->parent : nullptr;
				if (!parent) {
					continue;
				}
				auto&        lt = node->local.translate;
				RE::NiPoint3 base = lt;
				if (j.valid && Same(lt, j.written)) {
					base = j.written - j.applied;
				}
				const float        sc = parent->world.scale > 1e-4f ? parent->world.scale : 1.0f;
				const RE::NiPoint3 off = (parent->world.rotate.Transpose() * j.want) / sc;
				lt = base + off;
				j.applied = off;
				j.written = lt;
				j.valid = true;
				{
					auto&         lr = node->local.rotate;
					RE::NiMatrix3 baseR = lr;
					if (j.rotValid && SameM(lr, j.writtenRot)) {
						baseR = j.baseRot;
					}
					const RE::NiPoint3 axisL = Norm(parent->world.rotate.Transpose() * j.axisW);
					lr = AxisAngle(axisL, j.wantAngle) * baseR;
					j.baseRot = baseR;
					j.writtenRot = lr;
					j.rotValid = true;
				}
				RE::NiUpdateData ud{};
				node->Update(ud);
			}
		}
	}

	// draw time (first shader setup of a frame)
	inline void RenderTick()
	{
		if (!g_jigDue.exchange(false) || g.jigMode != 3) {
			return;
		}
		std::scoped_lock l(g_jigLock);
		for (auto& j : g.jig) {
			auto node = j.node.get();
			if (!node) {
				continue;
			}
			if (j.valid && Same(node->world.translate, j.written)) {
				Shift(node, RE::NiPoint3{} - j.applied);
			}
			Shift(node, j.want);
			j.applied = j.want;
			j.written = node->world.translate;
			j.valid = true;
		}
	}

	inline void ClearJiggle()
	{
		std::scoped_lock l(g_jigLock);
		g_jigDue = false;
		for (auto& j : g.jig) {
			auto node = j.node.get();
			if (!node || !j.valid) {
				continue;
			}
			if (g.jigMode == 3 && Same(node->world.translate, j.written)) {
				Shift(node, RE::NiPoint3{} - j.applied);
			} else if (g.jigMode != 3) {
				if (Same(node->local.translate, j.written)) {
					node->local.translate = j.written - j.applied;
				}
				if (j.rotValid && SameM(node->local.rotate, j.writtenRot)) {
					node->local.rotate = j.baseRot;
				}
			}
		}
		g.jig.clear();
	}

	// ---------------------------------------------------------------- blush
	// Drawn by the patched Lighting shader on the face itself (FaceGen draws get KKBlush in b13): RaceMenu face overlays
	// came out black in this setup (Community Shaders + FaceGen tint). Main thread only; Update() reads the level.
	inline RE::ActorHandle    g_blushActor;
	inline SClock::time_point g_blushStart{}, g_blushEnd{};

	inline void BlushOn(RE::Actor* a)
	{
		if (!g_settings.cutinBlush) {
			return;
		}
		g_blushActor = a->GetHandle();
		g_blushStart = SClock::now();
		g_blushEnd = {};
		Log("blush on");
	}

	inline void BlushOff()
	{
		if (g_blushActor && g_blushEnd.time_since_epoch().count() == 0) {
			g_blushEnd = SClock::now();
			Log("blush fading");
		}
	}

	// 0..1, fading in over 0.6 s and out over 1.2 s; o_actor is the blushing actor (nullptr when none)
	inline float BlushLevel(RE::NiPointer<RE::Actor>& o_actor)
	{
		o_actor = g_blushActor.get();
		if (!o_actor) {
			g_blushActor = {};
			return 0.0f;
		}
		float k = std::clamp(Sec(g_blushStart) / 0.6f, 0.0f, 1.0f);
		if (g_blushEnd.time_since_epoch().count() != 0) {
			const float out = 1.0f - Sec(g_blushEnd) / 1.2f;
			if (out <= 0.0f) {
				g_blushActor = {};
				o_actor.reset();
				return 0.0f;
			}
			k = std::min(k, out);
		}
		return k;
	}
	// ---------------------------------------------------------------- screen effects
	inline RE::TESImageSpaceModifier* Imod(RE::FormID a_id)
	{
		return RE::TESForm::LookupByID<RE::TESImageSpaceModifier>(a_id);
	}
	constexpr RE::FormID kFlashImod = 0x0007E8FD;  // alduinExplosionFlashImod: white flash
	constexpr RE::FormID kBlurImod = 0x00101DAC;   // CGDragonBlurImod: radial blur

	inline void StopBlur()
	{
		if (g.blurOn) {
			if (auto im = Imod(kBlurImod)) {
				RE::ImageSpaceModifierInstanceForm::Stop(im);
			}
			g.blurOn = false;
		}
	}

	inline std::uint32_t Rgba(int r, int gg, int b, float a)
	{
		return (static_cast<std::uint32_t>(std::clamp(a, 0.0f, 1.0f) * 255.0f) << 24) | (static_cast<std::uint32_t>(b) << 16) |
		       (static_cast<std::uint32_t>(gg) << 8) | static_cast<std::uint32_t>(r);
	}

	// Face shot overlays: darkened edges, flickering manga speed lines converging on the face, a popping caption.
	inline void DrawFaceFx(void* dl, KKMenu::ImVec2 sz, float dt)
	{
		static float s_k = 0.0f;
		const float  target = g_faceFxTarget.load();
		s_k += std::clamp(target - s_k, -dt * 3.0f, dt * 6.0f);
		if (s_k <= 0.001f) {
			return;
		}
		const float W = sz.x, H = sz.y;
		if (g_settings.cutinVignette) {
			const float a = 0.55f * s_k;
			const auto  dark = Rgba(0, 0, 0, a), clear = Rgba(0, 0, 0, 0.0f);
			const float bw = W * 0.28f, bh = H * 0.32f;
			KKMenu::AddRectGradient(dl, { 0, 0 }, { bw, H }, dark, clear, clear, dark);
			KKMenu::AddRectGradient(dl, { W - bw, 0 }, { W, H }, clear, dark, dark, clear);
			KKMenu::AddRectGradient(dl, { 0, 0 }, { W, bh }, dark, dark, clear, clear);
			KKMenu::AddRectGradient(dl, { 0, H - bh }, { W, H }, clear, clear, dark, dark);
		}
		if (g_settings.cutinSpeedLines) {
			// re-dealt every 70 ms so the lines flicker like hand-drawn ones
			static std::uint32_t s_seed = 1;
			static float         s_acc = 0.0f;
			s_acc += dt;
			if (s_acc > 0.07f) {
				s_acc = 0.0f;
				s_seed = s_seed * 1664525u + 1013904223u;
			}
			std::uint32_t r = s_seed;
			auto          rnd = [&r]() { r = r * 1664525u + 1013904223u; return static_cast<float>((r >> 8) & 0xFFFF) / 65535.0f; };
			const KKMenu::ImVec2 c{ W * 0.5f, H * 0.45f };
			const float          R = std::sqrt(W * W + H * H) * 0.6f;
			for (int i = 0; i < 64; ++i) {
				const float ang = (i + rnd() * 0.8f) / 64.0f * 6.2831853f;
				const float dx = std::cos(ang), dy = std::sin(ang);
				const float inner = H * (0.30f + 0.12f * rnd());
				const float w = H * (0.004f + 0.010f * rnd());
				const KKMenu::ImVec2 o1{ c.x + dx * R - dy * w, c.y + dy * R + dx * w };
				const KKMenu::ImVec2 o2{ c.x + dx * R + dy * w, c.y + dy * R - dx * w };
				const KKMenu::ImVec2 in{ c.x + dx * inner, c.y + dy * inner };
				KKMenu::AddTriangleFilled(dl, o1, o2, in, Rgba(255, 255, 255, (0.35f + 0.3f * rnd()) * s_k));
			}
		}
		if (g_settings.cutinCaption) {
			static const char* kLinesEn[] = { "Kyaa!", "No...!", "D-don't look...!", "Nooo!", "Hyan!" };
			static const char* kLines[] = { "\xe3\x81\x8d\xe3\x82\x83\xe3\x81\xa3\xef\xbc\x81",                                   // きゃっ！
				"\xe3\x82\x84\xe3\x81\xa3\xe2\x80\xa6\xef\xbc\x81",                                                           // やっ…！
				"\xe3\x81\xbf\xe3\x80\x81\xe8\xa6\x8b\xe3\x81\xaa\xe3\x81\x84\xe3\x81\xa7\xe2\x80\xa6\xef\xbc\x81",  // み、見ないで…！
				"\xe3\x81\x84\xe3\x82\x84\xe3\x81\x81\xe3\x81\xa3\xef\xbc\x81",                                           // いやぁっ！
				"\xe3\x81\xb2\xe3\x82\x83\xe3\x82\x93\xe3\x81\xa3\xef\xbc\x81" };                                         // ひゃんっ！
			const float ft = FaceTime();
			if (ft >= 0.15f) {
				const float pop = ft < 0.3f ? 1.0f + 0.5f * (1.0f - (ft - 0.15f) / 0.15f) : 1.0f;  // pops in big, settles
				const float size = H * 0.075f * pop;
				const char* text = (MenuJa() ? kLines : kLinesEn)[std::clamp(g_faceText.load(), 0, 4)];
				const KKMenu::ImVec2 p{ W * 0.60f, H * 0.24f - (pop - 1.0f) * size * 0.3f };
				const auto outline = Rgba(40, 0, 20, s_k);
				const float o = std::max(2.0f, size * 0.06f);
				for (int dx = -1; dx <= 1; ++dx) {
					for (int dy = -1; dy <= 1; ++dy) {
						if (dx || dy) {
							KKMenu::AddText(dl, size, { p.x + dx * o, p.y + dy * o }, outline, text);
						}
					}
				}
				KKMenu::AddText(dl, size, p, Rgba(255, 120, 170, s_k), text);
			}
		}
	}

	// HUD callback (render thread): cinematic bars sliding in and out, and the face shot overlays
	inline void __stdcall DrawLetterbox()
	{
		CheckMenuFont();
		static float s_k = 0.0f;
		static auto  s_last = SClock::now();
		const auto   now = SClock::now();
		const float  dt = std::clamp(std::chrono::duration<float>(now - s_last).count(), 0.0f, 0.1f);
		s_last = now;
		const float target = g_letterboxTarget.load();
		s_k += std::clamp(target - s_k, -dt * 4.0f, dt * 4.0f);
		const auto size = KKMenu::MainViewportSize();
		auto       dl = KKMenu::ForegroundDrawList();
		if (!dl || size.x <= 0.0f) {
			return;
		}
		DrawFaceFx(dl, size, dt);
		if (s_k <= 0.001f) {
			return;
		}
		const float h = size.y * 0.11f * s_k;
		KKMenu::AddRectFilled(dl, { 0, 0 }, { size.x, h }, 0xFF000000u);
		KKMenu::AddRectFilled(dl, { 0, size.y - h }, { size.x, size.y }, 0xFF000000u);
	}

	// ---------------------------------------------------------------- start / stop (main thread)
	// down, thrown, in the air, in a killmove or on a horse: no cut-in (the slow motion would stretch the physics of it)
	inline const char* PhysicsBusy(RE::Actor* a)
	{
		if (a->IsInRagdollState()) {
			return "ragdoll";
		}
		if (auto st = a->AsActorState(); st && st->GetKnockState() != RE::KNOCK_STATE_ENUM::kNormal) {
			return "knocked down";
		}
		if (a->IsInKillMove()) {
			return "killmove";
		}
		if (a->IsOnMount()) {
			return "mounted";
		}
		if (a->IsInMidair()) {
			return "in the air";
		}
		return nullptr;
	}

	// no speed left in her character controller: what the hit or the slow motion built up is not let go at once
	inline void StillController(RE::Actor* a)
	{
		if (auto cc = a ? a->GetCharController() : nullptr) {
			cc->SetLinearVelocityImpl(RE::hkVector4(0.0f, 0.0f, 0.0f, 0.0f));
			cc->pushDelta = RE::hkVector4(0.0f, 0.0f, 0.0f, 0.0f);
			cc->fallTime = 0.0f;
		}
	}

	// main thread, every frame of the cut-in: she stays where she stood (a push, a stagger's slide, the controller's
	// misstep at the tiny time step); within fCutinHoldRadius she may move (a stagger's own small step)
	inline void Hold(RE::Actor* a)
	{
		if (!g.hold || !a || a->IsInRagdollState()) {
			return;
		}
		const RE::NiPoint3 at = a->GetPosition();
		RE::NiPoint3       d = at - g.holdAt;
		const float        dist = d.Length();
		const float        r = std::max(g_settings.cutinHoldRadius, 0.0f);
		if (dist <= r) {
			return;
		}
		g.heldMax = std::max(g.heldMax, dist);
		++g.held;
		a->SetPosition(g.holdAt + d * (r / dist), true);
		StillController(a);
	}

	// ---------------------------------------------------------------- (VR port)
	// The cut-in takes the camera away from the player and hides the HUD: not in a headset. In VR a break only slows the game
	// down for a moment; the view stays the player's own.
	inline bool              g_vrSlow = false;
	inline float             g_vrSaved = 1.0f;
	inline SClock::time_point g_vrUntil{};

	inline void VRSlowEnd()
	{
		if (!g_vrSlow) {
			return;
		}
		g_vrSlow = false;
		if (auto t = RE::BSTimer::GetSingleton()) {
			t->SetGlobalTimeMultiplier(g_vrSaved > 0.01f ? g_vrSaved : 1.0f, true);
		}
		g_lastEnd = SClock::now();
	}

	inline void VRSlowTick()
	{
		if (g_vrSlow && SClock::now() >= g_vrUntil) {
			VRSlowEnd();
		}
	}

	inline void Stop(const char* a_why)
	{
		VRSlowEnd();
		g_pending.reset();
		g_letterboxTarget = 0.0f;
		g_faceFxTarget = 0.0f;
		g_faceStartNs = 0;
		StopBlur();
		if (auto head = g.headNode.get(); head && g.headValid && SameM(head->local.rotate, g.headWritten)) {
			head->local.rotate = g.headBase;
		}
		g.headNode.reset();
		g.headValid = false;
		if (!g.active) {
			return;
		}
		g.active = false;
		if (g.hold) {
			if (auto a = g.target.get(); a && !a->IsInRagdollState()) {
				Hold(a.get());
				StillController(a.get());
			}
			if (g.held > 0) {
				Log("cut-in: held in place {} frame(s), moved up to {:.0f} units", g.held, g.heldMax);
			}
		}
		g_animActor = nullptr;
		g_animScale = 1.0f;
		g_shyK = -1.0f;
		ClearJiggle();
		if (auto t = RE::BSTimer::GetSingleton()) {
			t->SetGlobalTimeMultiplier(g.savedMult > 0.01f ? g.savedMult : 1.0f, true);
		}
		auto cam = RE::PlayerCamera::GetSingleton();
		if (cam && g.enteredFree && InFreeCam(cam)) {
			cam->ToggleFreeCameraMode(false);
		}
		g.enteredFree = false;
		if (g_hidHud) {
			if (auto ui = RE::UI::GetSingleton()) {
				ui->ShowMenus(true);
			}
			g_hidHud = false;
		}
		if (g.wasFirstPerson && cam) {
			cam->ForceFirstPerson();
		}
		if (g.exprDone || g_blushActor) {
			g_exprActor = g.target;
			g_exprClearAt = SClock::now() + std::chrono::milliseconds(static_cast<int>(g_settings.cutinExpressionHold * 1000));
			g_exprPending = true;
		}
		g.target = {};
		g_lastEnd = SClock::now();
		Log("cut-in end ({})", a_why);
	}

	// called from the ticker (main thread task): let the face go after the hold time
	inline void Tick()
	{
		// the cut-in is run from the free camera's update: if another mod takes the camera away (an OStim scene starting
		// right after the tear, 2026-11-23) that update stops coming and the cut-in never ended (letterbox, hidden HUD
		// and the blush stayed). End it here; the camera is left to whoever took it
		if (g.active) {
			const float t = Sec(g.start);
			const bool  taken = t > 0.0f && !InFreeCam(RE::PlayerCamera::GetSingleton());
			if (taken || t > T().out + 2.0f) {
				g.enteredFree = false;
				g.wasFirstPerson = false;
				Stop(taken ? "the camera was taken by something else" : "overran");
				return;
			}
		}
		if (g_exprPending && !g.active && SClock::now() >= g_exprClearAt) {
			g_exprPending = false;
			if (auto a = g_exprActor.get()) {
				SetShy(a.get(), false);
			}
			BlushOff();
			g_exprActor = {};
		}
	}

	inline bool Allowed(RE::Actor* a)
	{
		// 1.1.0: men have their own switches (player, followers, others); bCutinPlayer / bCutinFollower / bCutinFemaleNPC are the women's
		auto       base = a->GetActorBase();
		const bool male = base && base->GetSex() == RE::SEX::kMale;
		if (a->IsPlayerRef()) {
			return male ? g_settings.cutinMalePlayer : g_settings.cutinPlayer;
		}
		if (a->IsPlayerTeammate()) {
			return male ? g_settings.cutinMaleFollower : g_settings.cutinFollower;
		}
		return male ? g_settings.cutinMaleNPC : g_settings.cutinFemaleNPC;
	}

	// (VR port) a piece broke: slow motion for a moment, for the same people and as often as the cut-in would have run
	inline void VRSlowStart(RE::Actor* a)
	{
		auto       player = RE::PlayerCharacter::GetSingleton();
		auto       ui = RE::UI::GetSingleton();
		const float mult = std::clamp(g_settings.vrSlowMo, 0.05f, 1.0f), secs = std::clamp(g_settings.vrSlowMoTime, 0.0f, 3.0f);
		if (g_vrSlow || !player || mult >= 0.99f || secs <= 0.0f || (ui && ui->GameIsPaused()) || InOStimScene(a) || AcheronDefeated(a) || PhysicsBusy(a)) {
			return;
		}
		if (g_lastEnd.time_since_epoch().count() != 0 && Sec(g_lastEnd) < g_settings.cutinCooldown) {
			return;
		}
		if (!a->IsPlayerRef() && a->GetPosition().GetDistance(player->GetPosition()) > g_settings.cutinMaxDistance) {
			return;
		}
		if (auto t = RE::BSTimer::GetSingleton()) {
			g_vrSaved = RE::BSTimer::QGlobalTimeMultiplier();
			if (g_vrSaved < 0.99f) {
				return;  // slowed already (a shout, another mod): left alone
			}
			t->SetGlobalTimeMultiplier(mult, true);
			g_vrSlow = true;
			g_vrUntil = SClock::now() + std::chrono::milliseconds(static_cast<int>(secs * 1000.0f));
		}
	}

	inline void Start(RE::Actor* a, std::uint32_t a_mask)
	{
		auto player = RE::PlayerCharacter::GetSingleton();
		auto cam = RE::PlayerCamera::GetSingleton();
		auto ui = RE::UI::GetSingleton();
		if (!a || !player || !cam || !cam->cameraRoot || g.active || !Allowed(a) || !a->Is3DLoaded()) {
			return;
		}
		if (g_lastEnd.time_since_epoch().count() != 0 && Sec(g_lastEnd) < g_settings.cutinCooldown) {
			return;
		}
		if (ui && (ui->GameIsPaused() || ui->IsMenuOpen(RE::DialogueMenu::MENU_NAME))) {
			return;
		}
		if (!a->IsPlayerRef() && a->GetPosition().GetDistance(player->GetPosition()) > g_settings.cutinMaxDistance) {
			return;
		}
		if (InFreeCam(cam)) {
			return;  // someone else owns the free camera (OStim POV, the console tfc)
		}
		if (const char* busy = PhysicsBusy(a)) {
			Log("cut-in skipped: {}", busy);
			return;
		}
		if (InOStimScene(a)) {  // stage 3: bPauseInOStim
			Log("cut-in skipped: in an OStim scene");
			return;
		}
		if (AcheronDefeated(a)) {  // stage 3: bAcheronDefeat
			Log("cut-in skipped: defeated (Acheron)");
			return;
		}
		const Part p = g_settings.testCutinPart == 1 ? Part::Crotch : g_settings.testCutinPart == 0 ? Part::Chest : PartFromMask(a_mask);
		RE::NiPoint3 probe;
		if (!Anchor(a, p, probe)) {
			Log("cut-in skipped: no bone for {}", PartName(p));
			return;
		}
		g = State{};
		g.target = a->GetHandle();
		g.hold = g_settings.cutinHold;
		g.holdAt = a->GetPosition();
		g.part = p;
		g.fromPos = cam->cameraRoot->world.translate;
		g.fromRot = RE::NiQuaternion(cam->cameraRoot->world.rotate);
		g.wasFirstPerson = cam->IsInFirstPerson();
		if (g.wasFirstPerson) {
			cam->ForceThirdPerson();
		}
		cam->ToggleFreeCameraMode(false);
		g.enteredFree = true;
		// a different angle each time: from the left or right, from below, level or a little above
		if (g_settings.cutinRandomAngle) {
			static std::mt19937 s_rng{ std::random_device{}() };
			std::uniform_real_distribution<float> u(0.0f, 1.0f);
			const float sign = u(s_rng) < 0.5f ? -1.0f : 1.0f;
			g.side = sign * (0.12f + 0.28f * u(s_rng));
			const float r = u(s_rng);
			g.rise = r < 0.35f ? -12.0f : r < 0.75f ? 4.0f : 14.0f;  // low-angle / level / slightly above
			g.faceSide = -sign * (0.05f + 0.15f * u(s_rng));
			// face shot: one of four framings
			const int pick = g_settings.testFaceShot >= 0 ? g_settings.testFaceShot : static_cast<int>(u(s_rng) * 4.0f) % 4;
			switch (pick) {
			case 0:  // front bust shot
				g.faceRise = 1.0f, g.faceDistMul = 1.0f, g.faceAimDrop = 12.0f;
				break;
			case 1:  // low angle, looking up at her
				g.faceRise = -22.0f, g.faceDistMul = 0.95f, g.faceAimDrop = 10.0f;
				break;
			case 2:  // slightly from above, a little closer
				g.faceRise = 18.0f, g.faceDistMul = 0.8f, g.faceAimDrop = 6.0f;
				break;
			default:  // three-quarter view from the side
				g.faceSide = -sign * 0.38f, g.faceRise = 4.0f, g.faceDistMul = 0.95f, g.faceAimDrop = 10.0f;
				break;
			}
			g.roll = (u(s_rng) < 0.5f ? -1.0f : 1.0f) * (0.6f + 0.4f * u(s_rng));
			g.headDir = -sign;
		} else {
			g.roll = 1.0f;
		}
		g.roll *= std::clamp(g_settings.cutinDutch, 0.0f, 30.0f) * 0.0174533f;
		g.headNode.reset(Node(a, "NPC Head [Head]"));
		g_faceStartNs = 0;
		g_faceFxTarget = 0.0f;
		// hit-stop: the world all but freezes for a beat at the tear before the slow motion starts
		g.hitStop = std::clamp(g_settings.cutinHitStop, 0.0f, 0.5f);
		if (auto t = RE::BSTimer::GetSingleton()) {
			g.savedMult = RE::BSTimer::QGlobalTimeMultiplier();
			const float m = g.hitStop > 0.0f ? 0.01f : std::clamp(g_settings.cutinSlowMo, 0.02f, 1.0f);
			t->SetGlobalTimeMultiplier(m, true);
			g.curMult = m;
		}
		if (g_settings.cutinFlash) {
			if (auto im = Imod(kFlashImod)) {
				RE::ImageSpaceModifierInstanceForm::Trigger(im, std::clamp(g_settings.cutinFlashStrength, 0.0f, 1.0f), nullptr);
			}
		}
		g_letterboxTarget = g_settings.cutinLetterbox ? 1.0f : 0.0f;
		if (ui && ui->IsShowingMenus()) {
			ui->ShowMenus(false);  // no HUD over the cut-in
			g_hidHud = true;
		}
		g.haveFaceLocal = HeadLocalForward(a, g.faceLocal);
		{
			const std::string_view steady = p == Part::Chest ? "NPC Spine2 [Spn2]" : p == Part::Crotch ? "NPC Pelvis [Pelv]" : "";
			if (auto sn = steady.empty() ? nullptr : Node(a, steady)) {
				const float sc = sn->world.scale > 1e-4f ? sn->world.scale : 1.0f;
				g.aimNode.reset(sn);
				g.aimLocal = (sn->world.rotate.Transpose() * (probe - sn->world.translate)) / sc;
			}
		}
		SetupJiggle(a, p);
		BlushOn(a);
		g_shyK = -1.0f;
		g_animActor = a;
		g.start = g.lastFrame = SClock::now() + std::chrono::milliseconds(static_cast<int>(g.hitStop * 1000.0f));  // timeline starts after the hit-stop
		g.active = true;
		Log("cut-in start: {:08X} {} (mask 0x{:X}, {} bounce bone(s)) side={:.2f} rise={:.0f} face rise={:.0f} dist x{:.2f}", a->GetFormID(), PartName(p), a_mask, g.jig.size(), g.side, g.rise, g.faceRise, g.faceDistMul);
	}

	// a break asks for a cut-in; it starts once the naked body under a torn-off outfit has its 3D (slow motion would
	// otherwise stall that load for the whole cut-in)
	inline void Request(RE::Actor* a, std::uint32_t a_mask, bool a_waitBody)
	{
		if (!a || g.active || g_pending || !Allowed(a)) {
			return;
		}
		if (REL::Module::IsVR()) {
			VRSlowStart(a);
			return;
		}
		g_pending = Pending{ a->GetHandle(), a_mask, a_waitBody, SClock::now() };
	}

	// main thread, every ticker update
	inline void Poll()
	{
		VRSlowTick();
		Tick();
		if (!g_pending) {
			return;
		}
		auto a = g_pending->actor.get();
		if (!a) {
			g_pending.reset();
			return;
		}
		const bool ready = !g_pending->waitBody || UnderBodyReady(a.get());
		if (ready || Sec(g_pending->since) > 1.5f) {
			const auto mask = g_pending->mask;
			Log("cut-in request ready after {:.2f}s (body {})", Sec(g_pending->since), ready ? "loaded" : "timed out");
			g_pending.reset();
			Start(a.get(), mask);
		}
	}

	// ---------------------------------------------------------------- per frame (camera update, main thread)
	inline void Shot(RE::Actor* a, const RE::NiPoint3& a_at, float a_dist, float a_side, float a_rise, RE::NiPoint3& o_pos, RE::NiQuaternion& o_rot,
		const RE::NiPoint3* a_dir = nullptr)
	{
		const float        h = a->data.angle.z;
		const RE::NiPoint3 fwd = a_dir ? *a_dir : RE::NiPoint3{ std::sin(h), std::cos(h), 0 };
		const RE::NiPoint3 up{ 0, 0, 1 };
		const RE::NiPoint3 right = Cross(fwd, up);
		o_pos = a_at + fwd * a_dist + right * (a_dist * a_side) + up * a_rise;
		o_rot = RE::NiQuaternion(Frame(a_at - o_pos, up));
	}

	inline void Update(RE::FreeCameraState* a_free)
	{
		auto a = g.target.get();
		if (!a || !a->Is3DLoaded() || a->IsDead()) {
			SKSE::GetTaskInterface()->AddTask([] { Stop("target gone"); });
			return;
		}
		if (a->IsInRagdollState()) {  // thrown down after all: end the slow motion at once (a ragdoll at a tiny step flies)
			SKSE::GetTaskInterface()->AddTask([] { Stop("ragdoll"); });
			return;
		}
		Hold(a.get());
		const Times tm = T();
		const float t = Sec(g.start);  // negative during the hit-stop
		// camera shake from the tear: strong at the hit, gone in about half a second (real time)
		RE::NiPoint3 shake{};
		{
			const float ts = t + g.hitStop;
			const float amp = std::max(g_settings.cutinShake, 0.0f) * std::exp(-ts / 0.18f);
			if (amp > 0.02f) {
				shake = RE::NiPoint3{ std::sin(ts * 71.0f), std::sin(ts * 53.0f + 1.7f), std::sin(ts * 61.0f + 0.6f) } * amp;
			}
		}
		if (t < 0.0f) {  // hit-stop: hold the player's view, shaken
			g.pos = g.fromPos + shake;
			g.rot = g.fromRot;
			g.have = true;
			a_free->translation = g.pos;
			return;
		}
		if (g_settings.cutinBlur && !g.blurOn && t < tm.in) {  // radial blur while the camera rushes in
			if (auto im = Imod(kBlurImod)) {
				RE::ImageSpaceModifierInstanceForm::Trigger(im, 1.0f, nullptr);
				g.blurOn = true;
			}
		} else if (g.blurOn && t >= tm.in) {
			StopBlur();
		}
		if (t >= tm.out) {
			SKSE::GetTaskInterface()->AddTask([] { Stop("done"); });
			return;
		}

		RE::NiPoint3 partAt, faceAt;
		if (auto sn = g.aimNode.get()) {
			const float sc = sn->world.scale > 1e-4f ? sn->world.scale : 1.0f;
			partAt = sn->world.translate + (sn->world.rotate * g.aimLocal) * sc;
		} else if (!Anchor(a.get(), g.part, partAt)) {
			partAt = a->GetPosition() + RE::NiPoint3{ 0, 0, 90 };
		}
		auto head = Node(a.get(), "NPC Head [Head]");
		// "face" shot framed from the chest up: aim a little below the chin
		faceAt = head ? head->world.translate - RE::NiPoint3{ 0, 0, g.faceAimDrop } : partAt + RE::NiPoint3{ 0, 0, 12 };

		RE::NiPoint3     pPos, fPos;
		RE::NiQuaternion pRot, fRot;
		const bool       low = g.part == Part::Feet || g.part == Part::Legs;
		if (g.part == Part::Crotch) {
			// from behind and a little to the side, slightly above, looking at the buttocks
			const RE::NiPoint3 back{ -std::sin(a->data.angle.z), -std::cos(a->data.angle.z), 0 };
			Shot(a.get(), partAt, g_settings.cutinPartDistance * 1.1f, g.side, std::max(g.rise, 0.0f) + 2.0f, pPos, pRot, &back);
		} else {
			Shot(a.get(), partAt, g_settings.cutinPartDistance, g.side, low ? 18.0f : g.rise, pPos, pRot);
		}
		// face: follow where the face points (a bowed head is filmed from below), half-way towards the body's facing
		RE::NiPoint3 faceDir{ std::sin(a->data.angle.z), std::cos(a->data.angle.z), 0 };
		if (head && g.haveFaceLocal) {
			RE::NiPoint3 hf = Norm(head->world.rotate * g.faceLocal);
			hf.z = std::clamp(hf.z, -0.45f, 0.3f);  // never straight under the chin or over the crown
			faceDir = Norm(hf * 0.4f + faceDir * 0.6f);
			static int s_log = 0;
			if (s_log++ < 3) {
				Log("cut-in face dir ({:.2f},{:.2f},{:.2f}) local ({:.2f},{:.2f},{:.2f})", hf.x, hf.y, hf.z, g.faceLocal.x, g.faceLocal.y, g.faceLocal.z);
			}
		}
		Shot(a.get(), faceAt, g_settings.cutinFaceDistance * g.faceDistMul, g.faceSide, g.faceRise, fPos, fRot, &faceDir);

		RE::NiPoint3     pos;
		RE::NiQuaternion rot;
		if (t < tm.in) {
			const float k = Ease(t / tm.in);
			pos = Orbit(partAt, g.fromPos, pPos, k);
			rot = Slerp(g.fromRot, pRot, k);
		} else if (t < tm.partHold) {
			const float k = (t - tm.in) / (tm.partHold - tm.in);  // slow push-in while holding
			pos = pPos + (partAt - pPos) * (0.12f * k);
			rot = pRot;
		} else if (t < tm.toFace) {
			const float k = Ease((t - tm.partHold) / (tm.toFace - tm.partHold));
			const RE::NiPoint3 held = pPos + (partAt - pPos) * 0.12f;
			pos = Orbit((partAt + faceAt) * 0.5f, held, fPos, k);
			rot = Slerp(pRot, fRot, k);
		} else if (t < tm.faceHold) {
			const float k = (t - tm.toFace) / (tm.faceHold - tm.toFace);
			pos = fPos + (faceAt - fPos) * (0.22f * Ease(k));  // slow push-in on the face
			rot = fRot;
		} else {
			const float k = Ease((t - tm.faceHold) / (tm.out - tm.faceHold));
			const RE::NiPoint3 held = fPos + (faceAt - fPos) * 0.22f;
			pos = Orbit(faceAt, held, g.fromPos, k);
			rot = Slerp(fRot, g.fromRot, k);
		}
		// face shot: dutch angle and a slight handheld drift; the overlays (speed lines, caption, vignette) go with it
		if (t >= tm.partHold && t < tm.out) {
			const float in = std::clamp((t - tm.partHold) / std::max(tm.toFace - tm.partHold, 0.01f), 0.0f, 1.0f);
			const float outk = t > tm.faceHold ? 1.0f - std::clamp((t - tm.faceHold) / std::max(tm.out - tm.faceHold, 0.01f), 0.0f, 1.0f) : 1.0f;
			const float k = Ease(in) * outk;
			RE::NiMatrix3 R = rot.ToRotation();
			const RE::NiPoint3 camFwd{ R.entry[0][1], R.entry[1][1], R.entry[2][1] };
			rot = RE::NiQuaternion(AxisAngle(Norm(camFwd), g.roll * k) * R);
			pos += RE::NiPoint3{ std::sin(t * 1.3f) * 0.5f, std::sin(t * 1.7f + 1.0f) * 0.4f, std::sin(t * 1.1f + 2.0f) * 0.35f } * k;
			if (!g.faceFxOn && t >= tm.partHold) {
				g.faceFxOn = true;
				static std::mt19937 s_rng2{ std::random_device{}() };
				g_faceText = static_cast<int>(s_rng2() % 5);
				g_faceStartNs = SClock::now().time_since_epoch().count();
				g_faceFxTarget = 1.0f;
			}
			if (t >= tm.faceHold) {
				g_faceFxTarget = 0.0f;
			}
		}
		pos += shake;
		g.pos = pos;
		g.rot = rot;
		g.have = true;
		a_free->translation = pos;

		if (!g.exprDone && g_settings.cutinExpression && t >= tm.partHold - 0.45f * g_settings.cutinLength) {
			SetShy(a.get(), true);
			g.exprDone = true;
			g.exprAt = t;
		}
		const float        h = a->data.angle.z;
		const RE::NiPoint3 fwd{ std::sin(h), std::cos(h), 0 };
		// physics runs on game time: speed the game back up while the bared part bounces, then slow down again for the face
		const bool  bouncing = g_settings.cutinJiggle > 0 && t >= tm.in && t < tm.partHold;
		const float wantMult = bouncing ? std::clamp(g_settings.cutinBounceSpeed, 0.02f, 1.0f) : std::clamp(g_settings.cutinSlowMo, 0.02f, 1.0f);
		if (std::abs(wantMult - g.curMult) > 1e-3f) {
			if (auto tmr = RE::BSTimer::GetSingleton()) {
				tmr->SetGlobalTimeMultiplier(wantMult, true);
			}
			g.curMult = wantMult;
		}
		// physics (CBPC) runs on game time; her own animation is held back to the slow-motion pace, so only the bared
		// part moves at full speed
		g_animScale = bouncing ? std::clamp(g_settings.cutinSlowMo / wantMult, 0.0f, 1.0f) : 1.0f;
		PlanJiggle(t - (tm.in + 0.06f), fwd);
		if (g.exprDone) {
			const float k = std::clamp((t - g.exprAt) / 0.35f, 0.0f, 1.0f);
			g_shyK = k;
			ForceShy(a.get(), k);
		}
	}

	// ---------------------------------------------------------------- hooks
	struct FreeCamUpdate
	{
		static void thunk(RE::FreeCameraState* a_this, RE::BSTSmartPointer<RE::TESCameraState>& a_next)
		{
			func(a_this, a_next);
			if (g.active) {
				Update(a_this);
			}
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};

	struct FreeCamGetRotation
	{
		static void thunk(RE::FreeCameraState* a_this, RE::NiQuaternion& a_out)
		{
			func(a_this, a_out);
			if (g.active && g.have) {
				a_out = g.rot;
			}
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};

	struct FreeCamGetTranslation
	{
		static void thunk(RE::FreeCameraState* a_this, RE::NiPoint3& a_out)
		{
			func(a_this, a_out);
			if (g.active && g.have) {
				a_out = g.pos;
			}
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};

	// The camera update runs before the actors' animation update, which rewrites every bone; so the bounce is applied
	// right after the target's own UpdateAnimation instead (the face too, so the forced expression is not undone).

	// The face shot's small reaction: a startled little dip of the head that eases back, with a fine tremble.
	inline void HeadAction(RE::Actor* a)
	{
		auto head = g.headNode.get();
		auto parent = head ? head->parent : nullptr;
		const float tt = FaceTime();
		if (!parent || !g_settings.cutinFaceAction) {
			return;
		}
		auto& lr = head->local.rotate;
		RE::NiMatrix3 base = lr;
		if (g.headValid && SameM(lr, g.headWritten)) {
			base = g.headBase;
		}
		float yaw = 0.0f, pitch = 0.0f;
		if (tt > 0.0f && tt < 4.0f) {
			auto sm = [](float e0, float e1, float x) { x = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f); return x * x * (3 - 2 * x); };
			const float flinch = sm(0.0f, 0.18f, tt);
			const float settle = sm(0.25f, 1.0f, tt);
			const float fade = 1.0f - sm(2.6f, 3.8f, tt);
			// she keeps facing the camera: a small startled dip of the head that eases back, and a fine tremble
			yaw = (0.004f * std::sin(tt * 37.0f) + 0.003f * std::sin(tt * 23.0f)) * fade;
			pitch = (0.05f * flinch * (1.0f - 0.6f * settle) + 0.003f * std::sin(tt * 29.0f + 1.0f)) * fade;
		}
		const float        h = a->data.angle.z;
		const RE::NiPoint3 up{ 0, 0, 1 }, right{ std::cos(h), -std::sin(h), 0 };
		const auto         pt = parent->world.rotate.Transpose();
		lr = AxisAngle(Norm(pt * up), yaw) * AxisAngle(Norm(pt * right), pitch) * base;
		g.headBase = base;
		g.headWritten = lr;
		g.headValid = true;
		RE::NiUpdateData ud{};
		head->Update(ud);
	}

	inline void PostAnim(RE::Actor* a_this)
	{
		ApplyLocal(a_this);
		if (g.active) {
			HeadAction(a_this);
		}
		if (const float k = g_shyK.load(); k >= 0) {
			ForceShy(a_this, k);
		}
	}

	inline void (*g_postAnimExtra)(RE::Actor*) = nullptr;  // set by main.cpp (keeps the under-body shown under transmogs)

	template <int Tag>
	struct UpdateAnimHook
	{
		static void thunk(RE::Actor* a_this, float a_delta)
		{
			const bool target = a_this && a_this == g_animActor.load(std::memory_order_relaxed);
			func(a_this, target ? a_delta * g_animScale.load(std::memory_order_relaxed) : a_delta);
			if (target) {
				PostAnim(a_this);
			}
			if (g_postAnimExtra && a_this) {
				g_postAnimExtra(a_this);
			}
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};

	inline void InstallHooks()
	{
		REL::Relocation<std::uintptr_t> vChar{ RE::VTABLE_Character[0] };
		UpdateAnimHook<0>::func = vChar.write_vfunc(0x7D, UpdateAnimHook<0>::thunk);
		REL::Relocation<std::uintptr_t> vPlayer{ RE::VTABLE_PlayerCharacter[0] };
		UpdateAnimHook<1>::func = vPlayer.write_vfunc(0x7D, UpdateAnimHook<1>::thunk);
		if (REL::Module::IsVR()) {
			Log("VR: no camera cut-in (a moment of slow motion instead)");
			return;
		}
		REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_FreeCameraState[0] };
		const bool                      vr = REL::Module::IsVR();
		FreeCamUpdate::func = vtbl.write_vfunc(vr ? 0x4 : 0x3, FreeCamUpdate::thunk);
		FreeCamGetRotation::func = vtbl.write_vfunc(vr ? 0x5 : 0x4, FreeCamGetRotation::thunk);
		FreeCamGetTranslation::func = vtbl.write_vfunc(vr ? 0x6 : 0x5, FreeCamGetTranslation::thunk);
		Log("cut-in camera hooks installed");
	}
}
