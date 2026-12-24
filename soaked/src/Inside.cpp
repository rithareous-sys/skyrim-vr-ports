// SPDX-License-Identifier: GPL-3.0-or-later
// Wet and Sweat, game plugin: the white liquid inside her, for Pseudo X-Ray (see Inside.h). The art object's handling is Haze's.
#include "Inside.h"

#include "FluidGame.h"

#include <cstdio>
#include <optional>

namespace wetinside
{
	namespace
	{
		constexpr const char* kModel = "WetAndSweat\\Womb.nif";
		constexpr const char* kNodeName = "WetSweat_Inside";

		RE::BGSArtObject*                g_art = nullptr;
		std::atomic<RE::NiNode*>         g_node{ nullptr };     // the animation thread moves it
		kk::Held<RE::NiNode>        g_keep;                // main thread: keeps it alive while g_node points at it
		std::atomic<RE::NiAVObject*>     g_model{ nullptr };    // the art object's 3D (its parts are found in it)
		kk::Held<RE::NiAVObject>    g_modelKeep;
		// (12-19 review) bumped whenever g_model changes: a new art object can come back at the freed old one's address, and the parts
		// found in the old one (raw pointers) must not be written then
		std::atomic<std::uint32_t> g_modelGen{ 0 };
		std::atomic<std::uint32_t> g_resetGen{ 0 };   // (12-19 review) bumped by Reset: the animation thread drops its shot and lump
		std::chrono::steady_clock::time_point g_applied{};
		bool                             g_live = false;
		std::atomic<float>               g_ml{ 0.0f }, g_mouthMl{ 0.0f }, g_len{ 1.6f };   // g_ml: what seeps out of her canal (Seep)
		std::atomic<float>               g_wombMl{ 0.0f };      // what stays in her womb (adds up over climaxes, empties slowly)
		std::atomic<int>                 g_jetOn{ -1 };         // a climax's spurts are going on now: in her vagina 0, her mouth 1 (-1 none)

		// a climax: its spurts, one after another (main thread hands it over; the animation thread plays it)
		struct Shot
		{
			int                           where = 0;   // 0 her vagina, 1 her mouth
			kk::Held<RE::NiAVObject> a, b;        // his Gen01, Gen06 (none: a test)
			float                         ml = 0.0f, arousal = -1.0f;
			int                           pulses = 4;
			float                         t = 0.0f;    // seconds since it began
			float                         given = 0.0f;   // of ml, into her womb so far
			unsigned                      seed = 1;
		};
		std::mutex          g_shotLock;
		std::optional<Shot> g_shotNew;     // (main thread -> animation thread)
		std::optional<Shot> g_shot;        // animation thread only
		std::string         g_lastShot = "none";   // (g_shotLock)
		constexpr float     kWombStay = 0.6f;      // share of each climax that stays in her womb (the rest only seeps out: Seep)
		constexpr float     kWombMax = 150.0f;
		constexpr float     kWombTau = 1800.0f;    // seconds: her womb empties this slowly (a share 1/e of it in half an hour)

		void AddWomb(float a_ml)
		{
			float cur = g_wombMl.load();
			while (!g_wombMl.compare_exchange_weak(cur, std::clamp(cur + a_ml, 0.0f, kWombMax))) {
			}
		}
		std::atomic<bool>                g_womb{ false }, g_mouth{ false };
		std::atomic<bool>                g_placed{ false };
		std::atomic<float>               g_canalLen{ 0.0f };
		std::atomic<int>                 g_probe{ 0 };          // the control file xrayProbe (a check, test 57)
		std::atomic<int>                 g_poolLook{ 0 };       // the control file poolLook (test 63): which of the pool's looks shows
		std::atomic<float>               g_tilt{ 10.0f };       // the control file wombTilt (test 67; test 71: the bend's mean - its neck 0, its fundus 2 x this - toward her spine; 10 the user's base, 12-04)
		// (test 72, the user's A-F, 12-05 "the pool overflowing into her canal, worked out in detail")
		constexpr float                  kOverflow = 1.0f / 240.0f;   // share of her womb per second over its neck, the level a neck's width over its rim
		constexpr float                  kGush = 0.12f;               // .. and as he leaves her (E), at first (falling to 0 over kGushSec)
		constexpr float                  kGushSec = 3.0f;
		std::atomic<float>               g_spill{ 0.6f };      // (animation thread) the level over the neck's rim, in the neck's widths (0: under it)
		std::atomic<long long>           g_spillAt{ 0 };       // .. when (ms; not placed for a second: 0.6 taken)
		std::atomic<float>               g_flow{ 0.0f };       // (main thread) ml per second over the neck now (smoothed; not the lumps)
		std::atomic<float>               g_gush{ 0.0f };       // (main thread) the gush as he left: 1 .. 0
		std::atomic<bool>                g_plug{ false };      // (main thread) he is in her
		std::atomic<int>                 g_bolusSeq{ 0 };      // (main thread) a lump pushed out of her womb (D): a new number
		std::atomic<float>               g_bolusMl{ 0.0f }, g_bolusStr{ 1.0f };
		std::atomic<int>                 g_bolusCount{ 0 };    // (a check) lumps shown
		std::atomic<float>               g_frontNow{ 0.0f };   // (a check) the streak's front (0 the neck .. 1 the entrance)
		float                            g_toCanal = 0.0f;     // (main thread) overflowed, not yet taken (TakeOverflow)
		std::atomic<int>                 g_who{ 0 };           // (12-20) whose: wetfluid's actor slot (SetWho)
		// (test 73) the partner's penis in her (main thread sets, animation thread reads), the control file wombPoke, the push now
		std::mutex                       g_penLock;
		kk::Held<RE::NiAVObject>    g_pen1, g_pen6;
		std::atomic<float>               g_poke{ 0.0f };
		std::atomic<float>               g_pushNow{ 0.0f };
		std::atomic<float>               g_tipDeep{ -1.0f };   // his tip's deepest point in her canal since the last log line (1 = the canal's deep end; -1 none)
		std::atomic<float>               g_tipNear{ 1e9f };    // (test 75) how near his shaft came to her canal's middle line since the last log line (in her canal's radii)
		std::atomic<float>               g_tipNearT{ 0.0f };   // ... and how deep along it that was (0 the entrance, 1 the deep end)
		std::atomic<float>               g_shaftLen{ 0.0f };   // ... his Gen01 -> Gen06 (world units), and her canal's length along its line
		std::atomic<float>               g_canalArc{ 0.0f };
		std::atomic<bool>                g_sceneNow{ false };
		long long NowMs()
		{
			return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
		}
		std::atomic<float>               g_sink{ 0.30f };       // the control file wombSink (test 69; 0.30 the user's pick, 12-04): how far (in the womb's lengths) it sits back into her canal along its own line, so X-Ray's two windows overlap
		std::atomic<int>                 g_ringCount{ 0 };      // (a check) the wall's ring bones found (test 71)
		std::atomic<int>                 g_stage{ 0 };          // the control file xrayStage: 1 = put on only, never moved (a check)
		std::atomic<bool>                g_inAnim{ true };      // the control file xrayAnim: 1 (the default, test 54) = moved in the animation update (as the haze)
		std::uint64_t                    g_places = 0;
		std::string                      g_why = "not started";

		// the model's parts, found once per model
		struct Parts
		{
			RE::NiAVObject*                 model = nullptr;
			std::uint32_t                   gen = 0;   // g_modelGen when found
			RE::NiAVObject*                 wall = nullptr;
			RE::NiAVObject*                 frame = nullptr;   // the wall's bone (WetWombFrame)
			// the liquid's bones (WetCreamBone..): its shapes are skinned to them
			std::array<RE::NiAVObject*, 7>  pool{};     // PB (the bottom), P0..P5 (P5 the rim of the surface)
			// (test 63: the pool's other looks to compare in one run, each on bones of its own: WetCreamBonePB_1, P0_1 .. ; the
			// control file poolLook picks the one shown, the others stay tiny)
			std::array<std::array<RE::NiAVObject*, 7>, 3> poolAlt{};
			// S0 .. S11 (test 72): S0, S1 the lip - from the pool's surface over the neck's rim (B) -, S2 where the canal meets the
			// neck, on along the canal's lower wall to its front S11 (C)
			std::array<RE::NiAVObject*, 12> streak{};
			std::array<RE::NiAVObject*, 5>  bolus{};    // L0 (its back) .. L4: a lump running down the canal (D)
			std::array<RE::NiAVObject*, 7>  sleeve{};   // (test 73) WetSleeveBone0 (the entrance) .. 6 (the neck): the canal's cut-away
			std::array<RE::NiAVObject*, 6>  jet{};      // J0 (its back) .. J5 (its head): a spurt
			std::array<RE::NiAVObject*, 3>  mouth{};
			// (test 71) the wall's rings past the neck, each on a bone of its own: WetWombRing_<x>_<radius> (thousandths), by x
			struct WallRing
			{
				RE::NiAVObject* bone;
				float           x, r;
			};
			std::vector<WallRing> rings;
		};
		// The body's own vagina (the user, 12-04: X-Ray's copy of it and the plugin's own canal went two ways): its shape is read
		// once on the render thread (the vertex buffers hold its bind shape, which never changes) and posed with her bones every
		// frame; the womb is put at its deep end, and what seeps out runs along it. The plugin's own canal tube is gone.
		std::mutex                                     g_canalLock;
		kk::Held<RE::BSGeometry>                  g_canalWant;           // (g_canalLock) the shape to read
		std::vector<wetfluid::BoneRef>            g_canalBones;          // (g_canalLock) its bones, taken when it was chosen (12-19 review)
		RE::BSGeometry*                                g_canalRead = nullptr;  // (g_canalLock) the shape g_canalMesh was read from
		std::shared_ptr<const wetfluid::SkinnedMesh>   g_canalMesh;           // (g_canalLock)
		std::string                                    g_canalName, g_canalWhy = "not looked for yet";   // (g_canalLock)
		std::chrono::steady_clock::time_point          g_canalTried{};        // (render thread)
		std::string                                    g_canalNow = "-";      // (g_canalLock) a check: the canal as found this frame

		constexpr int kCanalPts = 7;   // the canal's middle line: 0 the entrance .. 6 its deep end
		struct Canal
		{
			std::array<RE::NiPoint3, kCanalPts> pts{};
			std::array<float, kCanalPts>        rad{};   // how far its wall is from the middle line (world units)
			bool                                body = false;   // from the body's mesh (false: straight on from the entrance's bones)
		};

		float DotP(const RE::NiPoint3& a, const RE::NiPoint3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

		// her canal's middle line, from her vagina's shape as her bones have it now: of its vertices behind the entrance (along
		// the entrance's bones), the farthest few are its deep end; the middles of the vertices at a few distances from the
		// entrance (shells round it, cut through the tube) give the line, which bends as the tube does
		Canal FollowCanal(const RE::NiPoint3& a_e, const RE::NiPoint3& a_x0, float a_len)
		{
			Canal c;
			std::shared_ptr<const wetfluid::SkinnedMesh> m;
			{
				std::scoped_lock l(g_canalLock);
				m = g_canalMesh;
			}
			auto straight = [&]() {
				for (int k = 0; k < kCanalPts; ++k) {
					c.pts[k] = a_e + a_x0 * (a_len * static_cast<float>(k) / (kCanalPts - 1));
					c.rad[k] = 0.15f * a_len;
				}
				c.body = false;
				return c;
			};
			if (!m || m->pos.empty()) {
				return straight();
			}
			static std::vector<RE::NiPoint3> pv;
			static std::vector<float>        rv;
			pv.clear();
			rv.clear();
			const std::size_t n = m->pos.size();
			for (std::size_t i = 0; i < n; ++i) {
				const RE::NiPoint3 p = wetfluid::PosedVertex(*m, i);
				const RE::NiPoint3 q = p - a_e;
				const float s = DotP(q, a_x0);
				if (s > 0.4f && s > 0.3f * q.Length()) {   // behind the entrance, within 72 deg of its line (the lips and the outer parts are in front of it or off to the side)
					pv.push_back(p);
					rv.push_back(q.Length());
				}
			}
			if (pv.size() < 40) {
				std::scoped_lock l(g_canalLock);
				g_canalNow = std::format("only {} vertices behind the entrance: straight on", pv.size());
				return straight();
			}
			std::vector<float> sorted = rv;
			const std::size_t  q97 = sorted.size() * 97 / 100;
			std::nth_element(sorted.begin(), sorted.begin() + q97, sorted.end());
			const float rmax = sorted[q97];
			if (rmax < 2.0f || rmax > 60.0f) {
				std::scoped_lock l(g_canalLock);
				g_canalNow = std::format("its depth {:.1f} units is off: straight on", rmax);
				return straight();
			}
			c.pts[0] = a_e;
			const float band = rmax / 12.0f;
			for (int k = 1; k < kCanalPts; ++k) {
				const float  want = rmax * static_cast<float>(k) / (kCanalPts - 1);
				auto         in = [&](std::size_t i) { return k == kCanalPts - 1 ? rv[i] >= rmax - band : std::fabs(rv[i] - want) < band; };
				RE::NiPoint3 sum{};
				int          cnt = 0;
				for (std::size_t i = 0; i < pv.size(); ++i) {
					if (in(i)) {
						sum += pv[i];
						++cnt;
					}
				}
				c.pts[k] = cnt ? sum * (1.0f / static_cast<float>(cnt)) : c.pts[k - 1] + a_x0 * (rmax / (kCanalPts - 1));
				float r = 0.0f;
				for (std::size_t i = 0; cnt && i < pv.size(); ++i) {
					if (in(i)) {
						r += (pv[i] - c.pts[k]).Length();
					}
				}
				c.rad[k] = cnt ? r / static_cast<float>(cnt) : c.rad[k - 1];
			}
			c.rad[0] = c.rad[1];
			c.body = true;
			{
				const RE::NiPoint3 dd = c.pts[kCanalPts - 1] - a_e;
				const float        l = dd.Length();
				const float        bend = l > 1e-4f ? std::acos(std::clamp(DotP(dd * (1.0f / l), a_x0), -1.0f, 1.0f)) * 57.2958f : 0.0f;
				std::scoped_lock   lk(g_canalLock);
				g_canalNow = std::format("{} of {} vertices behind the entrance, deep end {:.1f} units in, {:.0f} deg off the entrance's line",
					pv.size(), n, l, bend);
			}
			return c;
		}

		// her vagina's shape on her (the largest skinned shape with 'Vagina' in its name, as Pseudo X-Ray's window group Vagina):
		// looked for every couple of seconds; the render thread reads it when it changed (Serve)
		void LookForCanal(RE::NiAVObject* a_root)
		{
			RE::BSGeometry* best = nullptr;
			std::uint32_t   most = 0;
			RE::BSVisit::TraverseScenegraphGeometries(a_root, [&](RE::BSGeometry* g) {
				std::string n = g->name.c_str() ? g->name.c_str() : "";
				std::transform(n.begin(), n.end(), n.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
				if (n.find("vagina") == std::string::npos || n.find("wetwomb") != std::string::npos) {
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				auto skin = g->GetGeometryRuntimeData().skinInstance.get();
				auto part = skin ? skin->skinPartition.get() : nullptr;
				if (part && part->vertexCount > most && !g->AsDynamicTriShape()) {
					most = part->vertexCount;
					best = g;
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
			std::scoped_lock l(g_canalLock);
			if (!best) {
				g_canalWant.reset();
				g_canalBones.clear();
				g_canalMesh.reset();
				g_canalRead = nullptr;
				g_canalWhy = "no shape with 'Vagina' in its name on her";
				return;
			}
			if (best != g_canalWant.get()) {
				g_canalWant.reset(best);
				g_canalBones.clear();
				auto skin = best->GetGeometryRuntimeData().skinInstance.get();
				auto data = skin ? skin->skinData.get() : nullptr;
				if (data && skin->bones) {
					const std::uint32_t nb = data->GetBoneCount();
					g_canalBones.resize(nb);
					for (std::uint32_t i = 0; i < nb; ++i) {
						g_canalBones[i].node.reset(skin->bones[i]);
						g_canalBones[i].skinToBone = data->GetBoneDataSkinToBone(i);
					}
				}
				g_canalName = best->name.c_str() ? best->name.c_str() : "";
				g_canalWhy = "to be read";
			}
		}

		std::mutex  g_skinLock;
		std::string g_skin;   // a check: the wall's skin as the game left it (read by Status on another thread)
		Parts g_parts;   // animation thread only

		template <class F>
		void ForEachInside(RE::FormID a_actor, F&& a_fn)
		{
			auto pl = RE::ProcessLists::GetSingleton();
			if (!pl || !g_art) {
				return;
			}
			pl->ForEachModelEffect([&](RE::ModelReferenceEffect* e) {
				if (e && e->artObject == g_art && !e->finished) {
					auto ref = e->target.get();
					if (ref && ref->GetFormID() == a_actor) {
						a_fn(e);
					}
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
		}

		RE::NiNode* Node(RE::Actor* a)
		{
			auto root = a->Get3D(false) ? a->Get3D(false)->AsNode() : nullptr;
			if (!root) {
				return nullptr;
			}
			if (auto n = g_node.load(); n && n->parent == root) {
				return n;
			}
			RE::NiNode* found = nullptr;
			for (auto& c : root->GetChildren()) {
				if (c && c->name == kNodeName) {
					found = c->AsNode();
					break;
				}
			}
			if (!found) {
				found = RE::NiNode::Create(0);
				found->name = kNodeName;
				root->AttachChild(found, true);
			}
			g_node.store(found);
			g_keep.reset(found);
			return found;
		}

		RE::NiPoint3 Unit(const RE::NiPoint3& v)
		{
			const float l = v.Length();
			return l > 1e-5f ? v * (1.0f / l) : RE::NiPoint3{ 1.0f, 0.0f, 0.0f };
		}

		RE::NiPoint3 Cross(const RE::NiPoint3& a, const RE::NiPoint3& b)
		{
			return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
		}

		void Show(RE::NiAVObject* a_obj, bool a_show, const RE::NiPoint3& a_at = {}, float a_scale = 1.0f)
		{
			if (!a_obj) {
				return;
			}
			a_obj->SetAppCulled(!a_show || a_scale <= 1e-4f);
			if (a_show && a_scale > 1e-4f) {
				a_obj->local.translate = a_at;
				a_obj->local.scale = a_scale;
			}
		}

		// A clump: its bone is moved and sized (test 55: Pseudo X-Ray's copy of an unskinned shape kept the transform the shape had
		// when the copy was made and never followed; a skinned copy follows its bones). Hidden = shrunk to almost nothing in the
		// middle of the sac, not culled (a copy may not follow the original's cull flag either, and culling on and off could make
		// X-Ray make its copies again and again).
		void Clump(RE::NiAVObject* a_bone, bool a_show, const RE::NiPoint3& a_at = {}, float a_scale = 1.0f)
		{
			if (!a_bone) {
				return;
			}
			const bool on = a_show && a_scale > 1e-4f;
			a_bone->local.translate = on ? a_at : RE::NiPoint3{ 1.62f, 0.0f, 0.0f };
			a_bone->local.scale = on ? a_scale : 0.001f;
		}

		// a bone of the liquid with a turn too (the rings of the pool, the streak and the spurt lie round their bone's z)
		void Ring(RE::NiAVObject* a_bone, bool a_show, const RE::NiPoint3& a_at, float a_scale, const RE::NiMatrix3& a_rot)
		{
			if (!a_bone) {
				return;
			}
			Clump(a_bone, a_show, a_at, a_scale);
			if (a_show && a_scale > 1e-4f) {
				a_bone->local.rotate = a_rot;
			}
		}

		// a turn whose z is a_z (unit): its columns x, y, z
		RE::NiMatrix3 TurnZ(const RE::NiPoint3& a_z)
		{
			RE::NiPoint3 x = std::abs(a_z.x) < 0.9f ? RE::NiPoint3{ 1.0f, 0.0f, 0.0f } : RE::NiPoint3{ 0.0f, 1.0f, 0.0f };
			x = x - a_z * (x.x * a_z.x + x.y * a_z.y + x.z * a_z.z);
			const float l = x.Length();
			x = l > 1e-5f ? x * (1.0f / l) : RE::NiPoint3{ 0.0f, 1.0f, 0.0f };
			const RE::NiPoint3 y{ a_z.y * x.z - a_z.z * x.y, a_z.z * x.x - a_z.x * x.z, a_z.x * x.y - a_z.y * x.x };
			RE::NiMatrix3 m;
			m.entry[0][0] = x.x; m.entry[0][1] = y.x; m.entry[0][2] = a_z.x;
			m.entry[1][0] = x.y; m.entry[1][1] = y.y; m.entry[1][2] = a_z.y;
			m.entry[2][0] = x.z; m.entry[2][1] = y.z; m.entry[2][2] = a_z.z;
			return m;
		}

		float Dot(const RE::NiPoint3& a, const RE::NiPoint3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

		// a spherical cap of a ball of radius 1 filled to the share a_f of its volume: its height (0 .. 2)
		float CapHeight(float a_f)
		{
			float lo = 0.0f, hi = 2.0f;
			for (int i = 0; i < 24; ++i) {
				const float u = 0.5f * (lo + hi);
				(u * u * (3.0f - u) / 4.0f < a_f ? lo : hi) = u;
			}
			return 0.5f * (lo + hi);
		}

		// the world transforms below a node we moved, after the animation update (instead of NiAVObject::Update: no controllers,
		// no bounds; the haze does the same)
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

		RE::NiMatrix3 Identity()
		{
			RE::NiMatrix3 m;
			for (int r = 0; r < 3; ++r) {
				for (int c = 0; c < 3; ++c) {
					m.entry[r][c] = r == c ? 1.0f : 0.0f;
				}
			}
			return m;
		}

		// (test 71, the user's C) The womb's bend, in the model's frame: straight up to x kX0 (its neck, along her canal), then
		// bending toward b (a unit across x) at an even rate a (radians per unit of x) up to kX1 (the fundus), straight on past it.
		constexpr float kSacMidX = 1.6f;     // the sac's middle (on the bent line): where the spurts land, where the pool's sway is felt
		constexpr float kSacInner = 0.85f;   // the sac's inside, of the wall's ring radius
		constexpr float kStreakFlat = 0.45f; // the streak's thickness over its width (make_womb.py STREAK_FLAT)
		struct Bend
		{
			static constexpr float kX0 = 1.0f, kX1 = 1.95f;
			RE::NiPoint3           b{ 0.0f, 0.0f, 1.0f };
			float                  a = 0.0f;

			float Angle(float a_x) const { return a * std::clamp(a_x - kX0, 0.0f, kX1 - kX0); }
			// the bent line's point at x
			RE::NiPoint3 At(float a_x) const
			{
				if (a_x <= kX0 || std::abs(a) < 1e-5f) {
					return RE::NiPoint3{ a_x, 0.0f, 0.0f };
				}
				const float u = std::min(a_x - kX0, kX1 - kX0);
				const float t = a * u;
				RE::NiPoint3 p = RE::NiPoint3{ kX0 + std::sin(t) / a, 0.0f, 0.0f } + b * ((1.0f - std::cos(t)) / a);
				if (a_x > kX1) {
					p += (RE::NiPoint3{ std::cos(t), 0.0f, 0.0f } + b * std::sin(t)) * (a_x - kX1);
				}
				return p;
			}
			// the turn there: x to (cos, b sin), round x x b
			RE::NiMatrix3 Rot(float a_x) const
			{
				const float t = Angle(a_x), c = std::cos(t), s = std::sin(t), k = 1.0f - c;
				RE::NiMatrix3 m;
				m.entry[0][0] = c;         m.entry[0][1] = -s * b.y;          m.entry[0][2] = -s * b.z;
				m.entry[1][0] = s * b.y;   m.entry[1][1] = 1.0f - k * b.y * b.y; m.entry[1][2] = -k * b.y * b.z;
				m.entry[2][0] = s * b.z;   m.entry[2][1] = -k * b.y * b.z;    m.entry[2][2] = 1.0f - k * b.z * b.z;
				return m;
			}
		};

		float Smooth(float e0, float e1, float x)
		{
			x = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
			return x * x * (3 - 2 * x);
		}

		void FindParts(RE::NiAVObject* a_model)
		{
			g_parts = Parts{};
			g_parts.model = a_model;
			if (!a_model) {
				return;
			}
			// the liquid's bones (WetCreamBonePB, P0..P5, S0..S5, J0..J5, M0..M2)
			auto bone = [&](char a_kind, int a_i) -> RE::NiAVObject* {
				return a_model->GetObjectByName(RE::BSFixedString(std::format("WetCreamBone{}{}", a_kind, a_i)));
			};
			g_parts.frame = a_model->GetObjectByName(RE::BSFixedString("WetWombFrame"));
			g_parts.pool[0] = a_model->GetObjectByName(RE::BSFixedString("WetCreamBonePB"));
			for (int v = 0; v < 3; ++v) {
				g_parts.poolAlt[v][0] = a_model->GetObjectByName(RE::BSFixedString(std::format("WetCreamBonePB_{}", v + 1)));
			}
			for (int i = 0; i < 6; ++i) {
				g_parts.pool[1 + i] = bone('P', i);
				for (int v = 0; v < 3; ++v) {
					g_parts.poolAlt[v][1 + i] = a_model->GetObjectByName(RE::BSFixedString(std::format("WetCreamBoneP{}_{}", i, v + 1)));
				}
				g_parts.jet[i] = bone('J', i);
			}
			for (int i = 0; i < 12; ++i) {
				g_parts.streak[i] = bone('S', i);
			}
			for (int i = 0; i < 5; ++i) {
				g_parts.bolus[i] = bone('L', i);
			}
			for (int i = 0; i < 7; ++i) {
				g_parts.sleeve[i] = a_model->GetObjectByName(RE::BSFixedString(std::format("WetSleeveBone{}", i)));
			}
			for (int i = 0; i < 3; ++i) {
				g_parts.mouth[i] = bone('M', i);
			}
			if (auto node = a_model->AsNode()) {
				for (auto& c : node->GetChildren()) {
					int x = 0, r = 0;
					if (c && std::sscanf(c->name.c_str(), "WetWombRing_%d_%d", &x, &r) == 2) {
						g_parts.rings.push_back({ c.get(), x / 1000.0f, r / 1000.0f });
					}
				}
				std::sort(g_parts.rings.begin(), g_parts.rings.end(), [](const auto& a, const auto& b) { return a.x < b.x; });
				g_ringCount.store(static_cast<int>(g_parts.rings.size()));
			}
			RE::BSVisit::TraverseScenegraphGeometries(a_model, [&](RE::BSGeometry* g) {
				const std::string_view n = g->name.c_str();
				if (n == "WetWombWall") {
					g_parts.wall = g;
					// (a check: the wall is skinned to the model's own node WetWombFrame, which the plugin moves; whether the game kept
					// that bone when it put the art object on her)
					auto skin = g->GetGeometryRuntimeData().skinInstance.get();
					auto part = skin ? skin->skinPartition.get() : nullptr;
					auto bone = skin && skin->bones ? skin->bones[0] : nullptr;   // (the wall has one bone)
					std::scoped_lock l(g_skinLock);
					g_skin = !skin ? "no skin" :
					               std::format("skin: bone '{}' {}, {} vertices", bone ? bone->name.c_str() : "none",
									   !bone ? "" : bone->parent == a_model ? "(its own)" : "(another node)", part ? part->vertexCount : 0);
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
		}
	}

	void Place(RE::Actor* a);

	namespace
	{
		// (test 79, 12-06) The model is read before it is used: a Womb.nif whose shapes share a shader property, or are not
		// skinned, froze the game once Pseudo X-Ray had copied them (tests 49-51; again in tests 77 and 79, when the test bundle
		// still held the old file of test 49). Each shape must have a shader property of its own and a skin. Empty = good.
		std::string CheckModel()
		{
			std::ifstream f(std::string("Data\\meshes\\") + kModel, std::ios::binary);
			if (!f) {
				return {};   // (not a loose file: in an archive, as a release may have it; not checked)
			}
			std::vector<char> b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
			std::size_t       i = 0;
			auto need = [&](std::size_t n) { return i + n <= b.size(); };
			auto u8 = [&]() -> std::uint32_t { return need(1) ? static_cast<unsigned char>(b[i++]) : 0u; };
			auto u16 = [&]() -> std::uint32_t { std::uint16_t v = 0; if (need(2)) { std::memcpy(&v, &b[i], 2); } i += 2; return v; };
			auto u32 = [&]() -> std::uint32_t { std::uint32_t v = 0; if (need(4)) { std::memcpy(&v, &b[i], 4); } i += 4; return v; };
			while (i < b.size() && b[i] != '\n') {
				++i;
			}
			++i;
			u32();   // version
			u8();    // endian
			u32();   // user version
			const std::uint32_t blocks = u32();
			u32();   // user version 2
			for (int s = 0; s < 3; ++s) {   // author, process script, export script
				i += u8();
			}
			const std::uint32_t nTypes = u16();
			std::vector<std::string> types;
			for (std::uint32_t t = 0; t < nTypes && need(4); ++t) {
				const std::uint32_t l = u32();
				if (!need(l)) {
					return "Womb.nif: could not be read";
				}
				types.emplace_back(&b[i], l);
				i += l;
			}
			int shapes = 0, props = 0, skins = 0;
			for (std::uint32_t k = 0; k < blocks; ++k) {
				if (!need(2)) {
					return "Womb.nif: could not be read";
				}
				const std::uint32_t t = u16();
				const std::string_view n = t < types.size() ? std::string_view(types[t]) : std::string_view();
				shapes += n == "BSTriShape" || n == "BSDynamicTriShape";
				props += n == "BSLightingShaderProperty" || n == "BSEffectShaderProperty";
				skins += n == "NiSkinInstance" || n == "BSDismemberSkinInstance";
			}
			if (shapes == 0 || props < shapes || skins < shapes) {
				return std::format("Womb.nif is an old one ({} shapes, {} shader properties, {} skins): each shape needs its own shader "
								   "property and a skin, or the game freezes once Pseudo X-Ray has copied them. Install the mod's "
								   "Womb.nif again",
					shapes, props, skins);
			}
			return {};
		}
	}

	void Install()
	{
		// Only with Pseudo X-Ray (the user, 2026-12-03: "without X-Ray everything else works as usual"): without it nothing is put on
		// her, and every other part of the plugin is left as it is. (kDataLoaded: SKSE has loaded every plugin's DLL by then.)
		if (!GetModuleHandleW(L"PseudoXRay.dll")) {
			g_why = "off: Pseudo X-Ray is not installed";
			return;
		}
		if (auto bad = CheckModel(); !bad.empty()) {
			g_why = "off: " + bad;
			SKSE::log::error("inside: {}", bad);
			return;
		}
		SKSE::log::info("inside: Womb.nif checked (each shape has its own shader property and a skin, or it is not a loose file)");
		auto factory = RE::IFormFactory::GetConcreteFormFactoryByType<RE::BGSArtObject>();
		g_art = factory ? factory->Create() : nullptr;
		if (!g_art) {
			g_why = "could not make the art object";
			return;
		}
		g_art->SetModel(kModel);
		g_art->data.artType = RE::BGSArtObject::ArtType::kMagicHitEffect;
		g_why = "ready";
	}

	void SetLength(float a_scale)
	{
		g_len.store(std::clamp(a_scale, 0.5f, 4.0f));
	}

	void Update(RE::Actor* a_player, float a_ml, float a_mouthMl, bool a_inserted, bool a_on, bool a_keep, bool a_inScene)
	{
		if (!a_player || !g_art) {
			return;
		}
		// her womb empties slowly
		{
			static auto last = std::chrono::steady_clock::now();
			const auto  now = std::chrono::steady_clock::now();
			const float dt = std::clamp(std::chrono::duration<float>(now - last).count(), 0.0f, 1.0f);
			last = now;
			if (const float w = g_wombMl.load(); w > 0.0f) {
				AddWomb(-w * dt / kWombTau - (w < 0.05f ? w : 0.0f));
			}
			// (test 72, the user's A, D, E) it overflows over her womb's neck into her canal: as far as the pool's level stands over
			// the neck's rim (Place finds it: standing it does, lying on her back hardly). While he is in her only a thread gets past
			// him; as he leaves, what was held back comes in a gush. With each of the seep's waves (she clenches) a lump is pushed out.
			// What comes over goes to the seep (TakeOverflow), so it comes out of her opening after it.
			static bool  wasIn = false;
			static int   waveSeen = -1;
			static float gushLeft = 0.0f, flowS = 0.0f;
			if (wasIn && !a_inserted && g_wombMl.load() > 0.05f) {
				gushLeft = kGushSec;
			}
			wasIn = a_inserted;
			const float w = g_wombMl.load();
			const float spill = NowMs() - g_spillAt.load() < 1000 ? g_spill.load() : 0.6f;
			float       rate = kOverflow * std::min(spill, 1.5f) * (a_inserted ? 0.08f : 1.0f);
			if (gushLeft > 0.0f) {
				rate += kGush * std::max(spill, 0.25f) * (gushLeft / kGushSec);
				gushLeft = std::max(0.0f, gushLeft - dt);
			}
			const float steady = std::min(w, w * rate * dt);
			float       out = steady;
			float       str = 1.0f;
			const int   seq = wetfluid::ClimaxWave(str, g_who.load());
			if (waveSeen < 0) {
				waveSeen = seq;
			}
			if (seq != waveSeen) {
				waveSeen = seq;
				if (!a_inserted && w > 0.2f && spill > 0.05f) {
					const float lump = std::min(w - out, w * 0.05f * str * std::min(spill + 0.3f, 1.0f));
					if (lump > 0.02f) {
						out += lump;
						g_bolusMl.store(lump);
						g_bolusStr.store(str);
						g_bolusSeq.fetch_add(1);
					}
				}
			}
			if (out > 0.0f) {
				AddWomb(-out);
				g_toCanal += out;
			}
			if (dt > 0.0f) {
				flowS += (steady / dt - flowS) * std::min(1.0f, dt / 0.6f);
			}
			g_flow.store(g_wombMl.load() > 0.05f ? flowS : 0.0f);
			g_gush.store(gushLeft / kGushSec);
			g_plug.store(a_inserted);
		}
		int jet = g_jetOn.load();
		if (jet < 0) {
			std::scoped_lock l(g_shotLock);
			jet = g_shotNew ? g_shotNew->where : -1;
		}
		// (test 73, the user 12-05: the cross-section in a scene; outside one only while she holds some)
		const bool womb = a_on && (a_inScene || ((a_ml + g_wombMl.load()) > 0.02f && (a_keep || a_inserted)) || jet == 0);
		g_sceneNow.store(a_inScene);
		const bool mouth = a_on && (a_mouthMl > 0.02f || jet == 1);
		g_ml.store(a_ml);
		g_mouthMl.store(a_mouthMl);
		g_womb.store(womb);
		g_mouth.store(mouth);
		const bool want = womb || mouth;
		auto       root = a_player->Get3D(false);
		const bool nodeOk = g_node.load() && g_node.load()->parent == root;
		bool       match = false;
		// Once put on, the art object stays on while the setting is on (test 49: the game froze, twice right after it was put on and
		// moved at once; putting it on and off again and again is avoided): when nothing is to be shown, its node is hidden.
		// Its 3D is touched only once the game has attached it and a second has passed (the model loads on another thread).
		const bool keepOn = a_on;
		ForEachInside(a_player->GetFormID(), [&](RE::ModelReferenceEffect* e) {
			if (keepOn && nodeOk && !match) {
				match = true;
				e->lifetime = e->age + 3.0f;  // alive while the setting is on
				auto       obj = e->artObject3D.get();
				const bool ready = obj && obj->parent && e->age >= 1.0f;
				if (!ready) {
					obj = nullptr;
				}
				if (obj != g_model.load()) {
					g_modelGen.fetch_add(1);
					g_modelKeep.reset(obj);
					g_model.store(obj);
				}
			} else {
				e->finished = true;  // the setting is off, a duplicate, or left on an old 3D
			}
		});
		g_live = match;
		if (!match) {
			if (g_model.exchange(nullptr)) {
				g_modelGen.fetch_add(1);
			}
			g_modelKeep.reset();
		}
		if (match && !g_inAnim.load() && g_stage.load() == 0) {
			Place(a_player);   // (main thread: the animation update ran into the game's own handling of the art object, test 49)
		}
		if (match || !want) {
			return;
		}
		const auto now = std::chrono::steady_clock::now();
		if (now - g_applied < std::chrono::seconds(1)) {
			return;  // just applied: give it a moment to show up in the list
		}
		if (auto node = Node(a_player)) {
			a_player->ApplyArtObject(g_art, 3.0f, nullptr, false, false, node);
			g_applied = now;
		}
	}

	void Place(RE::Actor* a)
	{
		auto root = a ? a->Get3D(false) : nullptr;
		auto hn = g_node.load(std::memory_order_relaxed);
		const auto gen = g_modelGen.load();   // (read before the model: a change in between only finds the parts once more)
		auto model = g_model.load();
		if (!root || !hn || hn->parent != root || !model) {
			g_placed.store(false);
			return;
		}
		if (model != g_parts.model || gen != g_parts.gen) {
			FindParts(model);
			g_parts.gen = gen;
		}
		const bool any = g_womb.load() || g_mouth.load();
		hn->SetAppCulled(!any);
		if (!any) {
			g_placed.store(true);
			++g_places;
			return;
		}
		// her vagina's frame: the entrance's ring (03) to the deeper one (01)
		static const char* kSides[4]{ "VaginaDF0", "VaginaDR0", "VaginaDB0", "VaginaDL0" };
		static auto& n3 = *new std::array<RE::BSFixedString, 4>();   // (left alive at exit, as Breath's names)
		static auto& n1 = *new std::array<RE::BSFixedString, 4>();
		static bool                            named = false;
		if (!named) {
			for (int s = 0; s < 4; ++s) {
				n3[s] = std::string(kSides[s]) + "3";
				n1[s] = std::string(kSides[s]) + "1";
			}
			named = true;
		}
		RE::NiPoint3 e{}, d{};
		int          found = 0;
		for (int s = 0; s < 4; ++s) {
			auto b3 = root->GetObjectByName(n3[s]);
			auto b1 = root->GetObjectByName(n1[s]);
			if (b3 && b1) {
				e += b3->world.translate;
				d += b1->world.translate;
				++found;
			}
		}
		if (found == 0) {
			g_placed.store(false);
			return;
		}
		e = e * (1.0f / found);
		d = d * (1.0f / found);
		const RE::NiPoint3 x0 = Unit(d - e);
		const float        len = std::max((d - e).Length() * g_len.load(), 2.0f);   // (the womb's size, as before)
		g_canalLen.store(len);
		{
			static int every = 0;
			if (every-- <= 0) {
				every = 120;
				LookForCanal(root);
			}
		}
		// the canal as her body has it; the model's x runs along its last part, and x 1 (the womb's neck) is its deep end
		const Canal canal = FollowCanal(e, x0, len);
		RE::NiPoint3 x = canal.body ? Unit(canal.pts[kCanalPts - 1] - canal.pts[kCanalPts - 3]) : x0;
		if (DotP(x, x0) < 0.0f) {
			x = x0;
		}
		RE::NiPoint3 up{ 0.0f, 0.0f, 1.0f };
		auto pel = root->GetObjectByName("NPC Pelvis [Pelv]");
		if (pel) {
			up = RE::NiPoint3{ pel->world.rotate.entry[0][2], pel->world.rotate.entry[1][2], pel->world.rotate.entry[2][2] };
		}
		// (test 67..70 leant the whole womb up off the canal's line by wombTilt. Test 71, the user's C: it bends instead - its neck
		// along her canal, the bend growing toward the fundus, which is 2 x wombTilt up (wombTilt the mean, 10 deg). "Up" is toward
		// her spine (pelvis -> Spine0; the pelvis' own z if that is missing), less its part along the canal.)
		RE::NiPoint3 toHead = up;
		if (auto sp = root->GetObjectByName("NPC Spine [Spn0]"); sp && pel) {
			const RE::NiPoint3 v = sp->world.translate - pel->world.translate;
			if (v.Length() > 1e-3f) {
				toHead = Unit(v);
			}
		}
		// the model's origin: x 1 (the womb's neck) at the canal's deep end, less wombSink (test 69: with the womb leant up, skin
		// showed between X-Ray's window round her vagina and the one round the womb - a thin neck vanishes in the windows' soft
		// edges, test 68 - so the womb, its shape kept, sits back into her canal until the two windows overlap)
		e = canal.pts[kCanalPts - 1] - x * (len * (1.0f + g_sink.load()));
		RE::NiPoint3 y = Cross(up, x);
		if (y.Length() < 1e-3f) {
			y = Cross(RE::NiPoint3{ 0.0f, 1.0f, 0.0f }, x);
		}
		y = Unit(y);
		const RE::NiPoint3 z = Cross(x, y);
		RE::NiMatrix3      rw;
		rw.entry[0][0] = x.x; rw.entry[0][1] = y.x; rw.entry[0][2] = z.x;
		rw.entry[1][0] = x.y; rw.entry[1][1] = y.y; rw.entry[1][2] = z.y;
		rw.entry[2][0] = x.z; rw.entry[2][1] = y.z; rw.entry[2][2] = z.z;
		const float        ps = root->world.scale > 1e-4f ? root->world.scale : 1.0f;
		const RE::NiMatrix3 prt = root->world.rotate.Transpose();
		hn->local.rotate = prt * rw;
		hn->local.translate = (prt * (e - root->world.translate)) / ps;
		hn->local.scale = len / ps;
		const RE::NiMatrix3 rt = rw.Transpose();
		// the bend (in the model's frame): toward her head, across the canal
		Bend bend;
		{
			RE::NiPoint3 b = rt * toHead;
			b.x = 0.0f;
			bend.b = b.Length() > 1e-3f ? Unit(b) : RE::NiPoint3{ 0.0f, 0.0f, 1.0f };
			bend.a = 2.0f * g_tilt.load() * 0.017453293f / (Bend::kX1 - Bend::kX0);
		}

		// The wall is a cut-away, one half round the canal (on +z of its bone): its bone is turned round the canal so that the open
		// side (-z) faces the camera (test 57: a whole wall hid the liquid behind its near side). The wall is round the canal, so
		// turning it does not change its shape, only which half is left out.
		// (test 71: the rings past the neck on bones of their own, each turned by the bend where it is and moved onto the bent line)
		// (test 73, the user 12-05 "in some camera states - first person - the womb turns wrong": with the camera near the canal's
		// line (her own eyes look down along it) the side toward the camera is hardly defined and the cut swung about. Now the
		// open side goes toward her front as the camera nears that line, and it turns smoothly, never jumps.)
		// (test 73, the user 12-05 "physics on the womb, reacting to the penis": his tip pushes it back as it reaches the neck - a
		// soft heavy body on a spring: it gives way at once, squashes a little, swings back after him and wobbles in its bend; the
		// pool sloshes from its moves, as the pool follows the sac's acceleration.)
		static auto physT = std::chrono::steady_clock::now();
		const auto  physNow = std::chrono::steady_clock::now();
		const float dtP = std::clamp(std::chrono::duration<float>(physNow - physT).count(), 1.0f / 240.0f, 0.05f);
		physT = physNow;
		static float push = 0.0f, pushV = 0.0f, wob = 0.0f, wobV = 0.0f, pokePh = 0.0f, lastTarget = 0.0f;
		{
			float        target = 0.0f;
			RE::NiPoint3 pa{}, pb{};
			bool         have = false;
			{
				std::scoped_lock l(g_penLock);
				if (g_pen1 && g_pen6) {
					pa = g_pen1->world.translate;
					pb = g_pen6->world.translate;
					have = true;
				}
			}
			if (have) {
				// (test 74, 12-05, real OStim scenes standing and lying: his tip was never within 0.35 of the model's straight axis,
				// so "deepest" stayed -1 and nothing pushed the womb. The model's x runs along the last part of her canal only, and
				// her canal bends; one point 1.8 x Gen01->Gen06 out could also lie past her. Now: points along his shaft (Gen01 ->
				// past Gen06) against her canal's own bent middle line - the nearest point of the line, how far off it in her canal's
				// radii, and how deep along it. In her when within 1.8 radii and past the entrance; the deepest such point counts.)
				std::array<float, kCanalPts> arc{};
				for (int k = 1; k < kCanalPts; ++k) {
					arc[k] = arc[k - 1] + (canal.pts[k] - canal.pts[k - 1]).Length();
				}
				const float total = std::max(arc[kCanalPts - 1], 1e-3f);
				g_canalArc.store(total);
				g_shaftLen.store((pb - pa).Length());
				float deep = -1.0f, nearR = 1e9f, nearT = 0.0f;
				for (const float f : { 0.4f, 0.7f, 1.0f, 1.25f, 1.5f, 1.8f }) {
					const RE::NiPoint3 p = pa + (pb - pa) * f;
					float bestR = 1e9f, bestT = 0.0f;
					for (int k = 0; k + 1 < kCanalPts; ++k) {
						const RE::NiPoint3 ab = canal.pts[k + 1] - canal.pts[k];
						const float        l2 = DotP(ab, ab);
						float              u = l2 > 1e-6f ? DotP(p - canal.pts[k], ab) / l2 : 0.0f;
						u = std::clamp(u, k == 0 ? -0.5f : 0.0f, k + 2 == kCanalPts ? 1.5f : 1.0f);   // (a little before the entrance, past the deep end)
						const float rad = std::max(canal.rad[k] + (canal.rad[k + 1] - canal.rad[k]) * std::clamp(u, 0.0f, 1.0f), 0.5f);
						const float r = (p - (canal.pts[k] + ab * u)).Length() / rad;
						if (r < bestR) {
							bestR = r;
							bestT = (arc[k] + u * std::sqrt(l2)) / total;
						}
					}
					if (bestR < nearR) {
						nearR = bestR;
						nearT = bestT;
					}
					if (bestR < 1.8f && bestT > 0.0f) {
						deep = std::max(deep, bestT);
					}
				}
				if (nearR < g_tipNear.load()) {
					g_tipNear.store(nearR);
					g_tipNearT.store(nearT);
				}
				if (deep > 0.0f) {
					g_tipDeep.store(std::max(g_tipDeep.load(), deep));
					// (the user 12-05, own test: "the womb's physics may not be working": most thrusts stop short of the womb's neck, so
					// the deep part of each thrust pushes it - from 0.75 of her canal on)
					target = std::clamp((deep - 0.75f) * 1.3f, 0.0f, 0.35f);
				}
			} else if (const float poke = g_poke.load(); poke > 0.0f) {
				pokePh += dtP * 6.2831853f * 1.1f;   // (a made-up thrust, 1.1 a second, for tests)
				if (pokePh > 6.2831853f) {
					pokePh -= 6.2831853f;
				}
				target = std::min(poke, 0.35f) * std::max(0.0f, std::sin(pokePh));
			}
			const float before = pushV;
			pushV += (160.0f * (target - push) - 9.0f * pushV) * dtP;
			push += pushV * dtP;
			if (push < target) {   // (it cannot go through his tip)
				push = target;
				pushV = std::max(pushV, (target - lastTarget) / dtP);
			}
			lastTarget = target;
			push = std::clamp(push, -0.08f, 0.45f);
			// its bend wobbles after each push
			wobV += (-120.0f * wob - 6.0f * wobV) * dtP + 0.5f * (pushV - before) * 0.05f;
			wob += wobV * dtP;
			wob = std::clamp(wob, -0.6f, 0.6f);
			g_pushNow.store(push);
		}
		bend.a *= std::max(0.0f, 1.0f + 1.2f * std::max(push, 0.0f) + wob);
		const float squash = std::clamp(1.0f - 0.6f * std::max(push, 0.0f), 0.7f, 1.05f);   // shorter along her canal, wider
		const float widen = 1.0f / std::sqrt(squash);
		auto sacX = [&](float a_x) { return a_x <= Bend::kX0 ? a_x : Bend::kX0 + (a_x - Bend::kX0) * squash; };
		auto shiftAt = [&](float a_x) { return push * (0.5f + 0.5f * Smooth(1.0f, 1.15f, a_x)); };   // (the neck half as much)
		auto sacAt = [&](float a_x) { return bend.At(sacX(a_x)) + RE::NiPoint3{ shiftAt(a_x), 0.0f, 0.0f }; };

		static RE::NiMatrix3 roll = Identity();
		{
			static float rollT = 0.0f;
			static bool  rollInit = false;
			float        want = rollT;
			bool         have = false;
			if (auto c = RE::Main::WorldRootCamera()) {
				const RE::NiPoint3 v = rt * (c->world.translate - e);   // the camera in the model's frame (rotation only)
				const float        l = std::sqrt(v.y * v.y + v.z * v.z);
				const float        tCam = std::atan2(v.y, -v.z);   // (a turn by t round x carries the bone's -z to (0, sin t, -cos t))
				// her front, across the canal: from her vagina's back bones to its front ones, so it is her body's front in any pose
				// (the user 12-05 after test 73, in the own test: still wrong in first person and lying down - the way she faced
				// (her heading) is not her front when she lies on her back or is on all fours); her heading only if the bones are missing
				RE::NiPoint3 frontW{};
				for (int s = 0; s < 4; s += 2) {
					auto fb = root->GetObjectByName(s == 0 ? n3[0] : n1[0]);
					auto bb = root->GetObjectByName(s == 0 ? n3[2] : n1[2]);
					if (fb && bb) {
						frontW += fb->world.translate - bb->world.translate;
					}
				}
				if (frontW.Length() < 1e-3f) {
					const float h = a->data.angle.z;
					frontW = RE::NiPoint3{ std::sin(h), std::cos(h), 0.0f };
				}
				RE::NiPoint3       f = rt * frontW;
				const float        fl = std::sqrt(f.y * f.y + f.z * f.z);
				const float        tFront = fl > 1e-3f ? std::atan2(f.y, -f.z) : tCam;
				// how well the camera's side is defined: its distance off the canal's line over its distance
				const float        off = l / std::max(v.Length(), 1e-3f);
				const float        wCam = l > 1e-3f ? Smooth(0.20f, 0.45f, off) : 0.0f;
				float              dT = tCam - tFront;
				while (dT > 3.14159265f) dT -= 6.2831853f;
				while (dT < -3.14159265f) dT += 6.2831853f;
				want = tFront + dT * wCam;
				have = true;
			}
			if (have) {
				if (!rollInit) {
					rollT = want;
					rollInit = true;
				}
				float d = want - rollT;
				while (d > 3.14159265f) d -= 6.2831853f;
				while (d < -3.14159265f) d += 6.2831853f;
				rollT += d * std::min(1.0f, dtP * 6.0f);
			}
			const float st = std::sin(rollT), ct = std::cos(rollT);
			roll.entry[0][0] = 1.0f; roll.entry[0][1] = 0.0f; roll.entry[0][2] = 0.0f;
			roll.entry[1][0] = 0.0f; roll.entry[1][1] = ct;   roll.entry[1][2] = -st;
			roll.entry[2][0] = 0.0f; roll.entry[2][1] = st;   roll.entry[2][2] = ct;
			const float shrink = g_probe.load() >= 2 ? 0.001f : 1.0f;   // (a check: 2 = the wall shrunk to nothing)
			if (g_parts.frame) {
				g_parts.frame->local.rotate = roll;
				g_parts.frame->local.translate = RE::NiPoint3{ push * 0.5f, 0.0f, 0.0f };
				g_parts.frame->local.scale = shrink;
			}
			for (const auto& wr : g_parts.rings) {
				const RE::NiMatrix3 b = bend.Rot(sacX(wr.x));
				const float         s = (wr.x > Bend::kX0 ? widen : 1.0f) * shrink;
				wr.bone->local.rotate = b * roll;
				wr.bone->local.translate = sacAt(wr.x) - (b * RE::NiPoint3{ wr.x, 0.0f, 0.0f }) * s;
				wr.bone->local.scale = s;
			}
			// (test 73, the user 12-05 "the cross-section in a scene, and always while there is semen in her womb"): the canal's
			// own cut-away sleeve along her vagina's middle line, from its entrance to the neck (WetWombSleeve, in the WetWomb
			// window group: it opens X-Ray's window along her canal while it is shown; X-Ray's own vagina window is trimmed shut by
			// the patched PseudoXRay.ini). Each ring on a bone of its own: its x along the canal, turned with the same cut.
			if (g_parts.sleeve[0]) {
				std::array<RE::NiPoint3, kCanalPts> q;
				std::array<float, kCanalPts>        qr;
				for (int k = 0; k < kCanalPts; ++k) {
					q[k] = (rt * (canal.pts[k] - e)) * (1.0f / len);   // 0 the entrance .. 6 the deep end
					qr[k] = canal.rad[k] / len;
				}
				// where the canal reaches the neck (x 0.9, a little into it): the sleeve's end
				float uEnd = static_cast<float>(kCanalPts - 1);
				for (int k = 1; k < kCanalPts; ++k) {
					if (q[k].x >= 0.9f + push * 0.5f) {
						const float dx = q[k].x - q[k - 1].x;
						uEnd = static_cast<float>(k - 1) + (dx > 1e-4f ? std::clamp((0.9f + push * 0.5f - q[k - 1].x) / dx, 0.0f, 1.0f) : 1.0f);
						break;
					}
				}
				auto at = [&](float a_u, RE::NiPoint3& o_p, RE::NiPoint3& o_t, float& o_r) {
					const float u = std::clamp(a_u, 0.0f, static_cast<float>(kCanalPts - 1));
					const int   i = std::min(static_cast<int>(u), kCanalPts - 2);
					const float t = u - static_cast<float>(i);
					o_p = q[i] + (q[i + 1] - q[i]) * t;
					o_t = Unit(q[i + 1] - q[i]);
					o_r = qr[i] + (qr[i + 1] - qr[i]) * t;
				};
				const RE::NiPoint3 ry{ 0.0f, roll.entry[1][1], roll.entry[2][1] };   // the cut's own y (rolled)
				const int          n = static_cast<int>(g_parts.sleeve.size());
				for (int k = 0; k < n; ++k) {
					auto* bone = g_parts.sleeve[k];
					if (!bone) {
						continue;
					}
					const float  xb = static_cast<float>(k) / static_cast<float>(n - 1);   // (its ring's x in the mesh)
					RE::NiPoint3 p, t;
					float        r;
					at(uEnd * xb, p, t, r);
					RE::NiPoint3 y = ry - t * DotP(ry, t);
					y = y.Length() > 1e-3f ? Unit(y) : Unit(Cross(t, RE::NiPoint3{ 0.0f, 0.0f, 1.0f }));
					const RE::NiPoint3 z = Cross(t, y);
					RE::NiMatrix3      m;
					m.entry[0][0] = t.x; m.entry[0][1] = y.x; m.entry[0][2] = z.x;
					m.entry[1][0] = t.y; m.entry[1][1] = y.y; m.entry[1][2] = z.y;
					m.entry[2][0] = t.z; m.entry[2][1] = y.z; m.entry[2][2] = z.z;
					const float s = std::max(r * 1.15f, 0.03f) * shrink;   // (a little wider than her canal: the streak lies inside)
					bone->local.rotate = m;
					bone->local.scale = s;
					bone->local.translate = p - (m * RE::NiPoint3{ xb, 0.0f, 0.0f }) * s;
				}
			}
		}

		// the frame's time step (the pool sways, the spurts play)
		static auto lastT = std::chrono::steady_clock::now();
		const auto  nowT = std::chrono::steady_clock::now();
		const float dt = std::clamp(std::chrono::duration<float>(nowT - lastT).count(), 1.0f / 240.0f, 0.05f);
		lastT = nowT;
		const bool          womb = g_womb.load();
		const float         ml = g_ml.load();
		Show(g_parts.wall, womb);
		static thread_local std::mt19937 rng{ 0x5eedu };
		std::uniform_real_distribution<float> u01(0.0f, 1.0f);

		// The pool in her womb (the user, 12-04: "the white clumps do not look like a liquid"): the part of the sac under the
		// liquid's level, a bowl with a flat surface. The surface lies across gravity as she moves, and sways after her moves (and
		// as a spurt lands in it): its up is a spring that follows the up her body's moves make (gravity less the sac's
		// acceleration).
		// (test 71, the user's A: up to test 70 the sac was taken as one ball deep in it, kept off the neck - standing, the pool
		// sat high in the sac like a cup on a stem. Now the sac's inside is its own shape, bent as the wall is: a ball on each of
		// the wall's rings (their x and radius from the bones' names), and the liquid fills it from its lowest point - standing,
		// down into the neck. Each ring of the pool is a slice of that across gravity, an ellipse: its bone's turn carries the
		// ellipse's two widths.)
		static RE::NiPoint3 level{ 0.0f, 0.0f, 1.0f }, levelV{}, p1{}, p2{};
		static int          hist = 0;
		{
			const RE::NiPoint3 sacW = e + rw * (sacAt(kSacMidX) * len);
			RE::NiPoint3       acc{};
			if (hist >= 2 && (sacW - p1).Length() < 40.0f) {
				acc = (sacW - p1 * 2.0f + p2) * (1.0f / (dt * dt));
				acc = acc * 0.6f;   // (a thick liquid: it takes up less of her moves)
				if (const float al = acc.Length(); al > 1500.0f) {
					acc = acc * (1500.0f / al);
				}
			} else if (hist >= 2) {
				hist = 0;   // a jump (a load, a move to another place): no sway from it
			}
			p2 = p1;
			p1 = sacW;
			hist = std::min(hist + 1, 2);
			const RE::NiPoint3 target = Unit(RE::NiPoint3{ 0.0f, 0.0f, 686.0f } + acc);   // (gravity in game units per second squared)
			// (the user, 12-04: "it sways too much, make it a little thicker": a softer spring, damped near the critical, so the
			// surface leans over slowly and settles with hardly any swing back; test 59 had 45 / 2.6, a watery wobble)
			levelV += ((target - level) * 26.0f - levelV * 7.0f) * dt;
			level = Unit(level + levelV * dt);
		}
		const RE::NiPoint3 down = Unit(rt * (level * -1.0f));
		const RE::NiPoint3 U = down * -1.0f;
		// the sac's inside: a ball on each ring from the neck's inner end on
		struct Ball
		{
			RE::NiPoint3 c;
			float        r, h;   // h: its middle's height along U
		};
		std::array<Ball, 32> balls{};
		int                  nBall = 0;
		for (const auto& wr : g_parts.rings) {
			if (wr.x >= 1.03f && nBall < static_cast<int>(balls.size())) {
				const RE::NiPoint3 c = sacAt(wr.x);
				balls[nBall++] = { c, wr.r * kSacInner * widen, Dot(c, U) };
			}
		}
		if (nBall == 0) {   // (no ring bones: test 70's ball)
			const RE::NiPoint3 c{ 1.66f, 0.0f, 0.0f };
			balls[nBall++] = { c, 0.34f, Dot(c, U) };
		}
		// the slices' long way: the sac's line, across gravity
		RE::NiPoint3 m;
		{
			const RE::NiPoint3 ax = balls[nBall - 1].c - balls[0].c;
			m = ax - U * Dot(ax, U);
			if (m.Length() < 0.05f * std::max(ax.Length(), 1e-3f)) {
				const RE::NiMatrix3 t = TurnZ(U);
				m = RE::NiPoint3{ t.entry[0][0], t.entry[1][0], t.entry[2][0] };
			}
			m = Unit(m);
		}
		const RE::NiPoint3 nrm = Cross(U, m);
		struct Slice
		{
			RE::NiPoint3 c;
			float        a = 0.0f, b = 0.0f;   // its widths along m and nrm (half)
			bool         any = false;
		};
		auto slice = [&](float a_z) {
			Slice s;
			float lo = 1e9f, hi = -1e9f, bw = 0.0f, nSum = 0.0f, wSum = 0.0f;
			for (int i = 0; i < nBall; ++i) {
				const float d = a_z - balls[i].h;
				if (std::abs(d) >= balls[i].r) {
					continue;
				}
				const float        rho = std::sqrt(balls[i].r * balls[i].r - d * d);
				const RE::NiPoint3 p = balls[i].c + U * d;
				lo = std::min(lo, Dot(p, m) - rho);
				hi = std::max(hi, Dot(p, m) + rho);
				bw = std::max(bw, rho);
				nSum += Dot(p, nrm) * rho;
				wSum += rho;
				s.any = true;
			}
			if (s.any) {
				s.a = 0.5f * (hi - lo);
				s.b = bw;
				s.c = U * a_z + m * (0.5f * (lo + hi)) + nrm * (nSum / wSum);
			}
			return s;
		};
		// (test 72) the neck: where her canal leaves the womb (straight there: the bend begins at x 1), its inside's radius
		const RE::NiPoint3 neckC{ 1.02f + push * 0.5f, 0.0f, 0.0f };
		const float        neckR = (g_parts.rings.empty() ? 0.11f : g_parts.rings.front().r) * kSacInner;
		float              zLevelNow = 0.0f;
		bool               poolNow = false;
		{
			const float w = g_wombMl.load();
			const float f = g_probe.load() > 0 ? 0.6f : std::min(0.85f, 1.0f - std::exp(-w / 40.0f));   // share of the sac filled
			const bool  on = womb && (w > 0.05f || g_probe.load() > 0);
			float       zMin = 1e9f, zMax = -1e9f;
			int         low = 0;
			for (int i = 0; i < nBall; ++i) {
				if (balls[i].h - balls[i].r < zMin) {
					zMin = balls[i].h - balls[i].r;
					low = i;
				}
				zMax = std::max(zMax, balls[i].h + balls[i].r);
			}
			// the level: the height under which the share f of the sac's inside lies (its slices' areas added up)
			constexpr int        kN = 32;
			std::array<float, kN> area{};
			float                 total = 0.0f;
			const float           dz = (zMax - zMin) / kN;
			for (int j = 0; j < kN; ++j) {
				const Slice s = slice(zMin + dz * (static_cast<float>(j) + 0.5f));
				area[j] = s.any ? s.a * s.b : 0.0f;
				total += area[j];
			}
			float zLevel = zMin, acc = 0.0f;
			for (int j = 0; j < kN; ++j) {
				if (acc + area[j] >= f * total || j == kN - 1) {
					zLevel = zMin + dz * (static_cast<float>(j) + std::clamp(area[j] > 1e-9f ? (f * total - acc) / area[j] : 0.0f, 0.0f, 1.0f));
					break;
				}
				acc += area[j];
			}
			// (test 72, A) how far the level stands over the neck's lowest rim, in the neck's widths: her womb overflows by it
			{
				const float across = std::sqrt(std::max(0.0f, 1.0f - U.x * U.x));   // (the neck runs along x)
				const float rimLow = Dot(neckC, U) - neckR * across;
				g_spill.store(on ? std::clamp((zLevel - rimLow) / (2.0f * neckR), 0.0f, 1.5f) : 0.0f);
				g_spillAt.store(NowMs());
				zLevelNow = zLevel;
				poolNow = on;
			}
			const RE::NiPoint3 bottom = balls[low].c - U * balls[low].r;
			RE::NiMatrix3      turn0;   // the bottom's bone: m, nrm, U
			turn0.entry[0][0] = m.x; turn0.entry[0][1] = nrm.x; turn0.entry[0][2] = U.x;
			turn0.entry[1][0] = m.y; turn0.entry[1][1] = nrm.y; turn0.entry[1][2] = U.y;
			turn0.entry[2][0] = m.z; turn0.entry[2][1] = nrm.z; turn0.entry[2][2] = U.z;
			std::array<RE::NiPoint3, 6>  at{};
			std::array<RE::NiMatrix3, 6> turn{};
			RE::NiPoint3                 prev = bottom;
			for (int k = 0; k < 6; ++k) {
				const Slice s = slice(zMin + (zLevel - zMin) * static_cast<float>(k + 1) / 6.0f);
				const float a = s.any ? s.a : 1e-3f, b = s.any ? s.b : 1e-3f;
				at[k] = s.any ? s.c : prev;
				prev = at[k];
				turn[k] = turn0;
				for (int r = 0; r < 3; ++r) {
					turn[k].entry[r][0] *= a;
					turn[k].entry[r][1] *= b;
				}
			}
			const int look = g_poolLook.load();
			for (int v = 0; v < 4; ++v) {
				auto& bones = v == 0 ? g_parts.pool : g_parts.poolAlt[v - 1];
				const bool shown = on && (v == look || (v == 0 && (look < 0 || look > 3 || !g_parts.poolAlt[look - 1][0])));
				Ring(bones[0], shown, bottom, 1.0f, turn0);
				for (int k = 0; k < 6; ++k) {
					Ring(bones[1 + k], shown, at[k], 1.0f, turn[k]);
				}
			}
		}

		// The canal: what is in it (Seep) runs along its lower wall from the neck toward the entrance, thinning (not clumps).
		// (test 71, the user's B: a smooth line through her canal's middle points (Catmull-Rom; test 70 joined them with straight
		// pieces and the streak kinked at each), from where the canal meets the womb's neck; each ring an ellipse flat against
		// the wall (make_womb.py STREAK_FLAT): a ribbon lying on the wall, not a rope across the canal.)
		// (test 72, the user's A-F, 12-05 "the pool overflowing into her canal, worked out in detail"):
		//   B  a lip: from the pool's surface over the neck's rim into the canal (S0, S1), as thick as what comes over now;
		//   C  the streak's front creeps down the canal (slower as it thins), a rounder head on it while it goes on (S10, S11);
		//   D  with each of the seep's waves a lump (L0..L4) is pushed over the neck and runs down the canal, carrying the front;
		//   E  while he is in her the lip and the streak are thin threads; as he leaves, the gush: thick, the front runs;
		//   F  ripples run along it toward the entrance, faster the more comes over.
		{
			const float flow = g_flow.load();
			const float flowN = std::clamp(flow / 0.03f, 0.0f, 1.0f);
			const float gush = g_gush.load();
			const bool  plug = g_plug.load();
			const bool  on = womb && (ml > 0.05f || flow > 0.002f);
			// her canal's middle points from its deep end (0) toward the entrance (6), in the model's frame
			std::array<RE::NiPoint3, kCanalPts> q;
			std::array<float, kCanalPts>        qr;
			for (int k = 0; k < kCanalPts; ++k) {
				q[k] = (rt * (canal.pts[kCanalPts - 1 - k] - e)) * (1.0f / len);
				qr[k] = canal.rad[kCanalPts - 1 - k] / len;
			}
			auto along = [&](float a_s, RE::NiPoint3& o_p, RE::NiPoint3& o_tan, float& o_rad) {   // a_s: 0 the deep end .. 1 the entrance
				const float f = std::clamp(a_s, 0.0f, 1.0f) * (kCanalPts - 1);
				const int   i = std::min(static_cast<int>(f), kCanalPts - 2);
				const float t = f - static_cast<float>(i);
				const int   i0 = std::max(i - 1, 0), i3 = std::min(i + 2, kCanalPts - 1);
				const float t2 = t * t, t3 = t2 * t;
				const RE::NiPoint3 &P0 = q[i0], &P1 = q[i], &P2 = q[i + 1], &P3 = q[i3];
				o_p = (P1 * 2.0f + (P2 - P0) * t + (P0 * 2.0f - P1 * 5.0f + P2 * 4.0f - P3) * t2 + (P1 * 3.0f - P0 - P2 * 3.0f + P3) * t3) * 0.5f;
				const RE::NiPoint3 d = ((P2 - P0) + (P0 * 2.0f - P1 * 5.0f + P2 * 4.0f - P3) * (2.0f * t) + (P1 * 3.0f - P0 - P2 * 3.0f + P3) * (3.0f * t2)) * 0.5f;
				o_tan = d.Length() > 1e-5f ? Unit(d) : Unit(P2 - P1);
				const float R0 = qr[i0], R1 = qr[i], R2 = qr[i + 1], R3 = qr[i3];
				o_rad = std::max(0.5f * (2.0f * R1 + (R2 - R0) * t + (2.0f * R0 - 5.0f * R1 + 4.0f * R2 - R3) * t2 + (3.0f * R1 - R0 - 3.0f * R2 + R3) * t3), 0.0f);
			};
			// where the canal meets the womb's neck (its inner end, x 1.04): the streak starts there
			float s0 = 0.0f;
			for (int j = 0; j <= 48; ++j) {
				RE::NiPoint3 p, tn;
				float        rr;
				along(static_cast<float>(j) / 48.0f, p, tn, rr);
				if (p.x <= 1.04f) {
					s0 = static_cast<float>(j) / 48.0f;
					break;
				}
			}
			// the side gravity has it, across the canal at a point; a ring's turn: z along tan, x away from the wall (-side)
			auto sideAt = [&](const RE::NiPoint3& a_tan) {
				RE::NiPoint3 side = down - a_tan * DotP(down, a_tan);
				return side.Length() > 0.15f ? Unit(side) : Unit(Cross(a_tan, RE::NiPoint3{ 0.0f, 1.0f, 0.0f }));
			};
			auto turnOf = [&](const RE::NiPoint3& a_tan, const RE::NiPoint3& a_side) {
				const RE::NiPoint3 xr = a_side * -1.0f;
				const RE::NiPoint3 yr = Cross(a_tan, xr);
				RE::NiMatrix3      turn;
				turn.entry[0][0] = xr.x; turn.entry[0][1] = yr.x; turn.entry[0][2] = a_tan.x;
				turn.entry[1][0] = xr.y; turn.entry[1][1] = yr.y; turn.entry[1][2] = a_tan.y;
				turn.entry[2][0] = xr.z; turn.entry[2][1] = yr.z; turn.entry[2][2] = a_tan.z;
				return turn;
			};
			// a point on the canal's lower wall at a_s (a ring of radius a_r lying on it)
			auto onWall = [&](float a_s, float a_r, float a_flat, RE::NiPoint3& o_at, RE::NiPoint3& o_tan, RE::NiPoint3& o_side) {
				RE::NiPoint3 c;
				float        wall;
				along(a_s, c, o_tan, wall);
				o_side = sideAt(o_tan);
				o_at = c + o_side * std::max(std::min(wall, 0.2f) - a_r * a_flat, 0.0f);
			};

			// C: the front (0 the neck .. 1 the entrance): it creeps on toward where what is in the canal reaches, and draws back
			// slowly as the canal drains (the film left on the wall thins)
			static float front = 0.0f, phase = 0.0f;
			const float  reachT = on ? 0.95f * (1.0f - std::exp(-(ml + 60.0f * flow + 2.0f * gush) / 2.5f)) : 0.0f;
			float        adv = 0.0f;   // 1 while the front goes on, 0 at rest
			if (front < reachT) {
				const float v = 0.05f + 0.30f * flowN + 0.6f * gush;   // (canal lengths per second)
				front = std::min(reachT, front + v * dt);
				adv = Smooth(0.0f, 0.06f, reachT - front);
			} else {
				front = std::max(reachT, front - 0.03f * dt);
			}
			// D: a lump pushed over the neck with a wave of hers, down the canal
			struct Lump
			{
				bool  on = false;
				float s = 0.0f, ml = 0.0f, str = 1.0f;
			};
			static Lump lump;
			static int  lumpSeen = -1;
			{
				static std::uint32_t resetSeen = 0;
				if (const auto rg = g_resetGen.load(); rg != resetSeen) {   // a load or a new game: what was flowing in the old one stops
					resetSeen = rg;
					lump = Lump{};
					g_shot.reset();
				}
			}
			{
				const int seq = g_bolusSeq.load();
				if (lumpSeen < 0) {
					lumpSeen = seq;
				}
				if (seq != lumpSeen) {
					lumpSeen = seq;
					if (womb) {
						lump = { true, -0.25f, g_bolusMl.load(), g_bolusStr.load() };
						g_bolusCount.fetch_add(1);
						// the pool's surface heaves as she clenches
						levelV += RE::NiPoint3{ u01(rng) - 0.5f, u01(rng) - 0.5f, 0.0f } * (0.9f * lump.str);
					}
				}
				if (lump.on) {
					lump.s += dt * (0.45f + 0.35f * lump.str) * (lump.s < 0.0f ? 0.5f : 1.0f);
					if (lump.s > 1.08f || !womb) {
						lump.on = false;
					} else {
						front = std::max(front, std::min(lump.s, 0.95f));   // (it carries the front with it)
					}
				}
			}
			g_frontNow.store(front);
			// F: ripples running toward the entrance
			phase += dt * (1.2f + 9.0f * flowN + 6.0f * gush);
			if (phase > 6283.0f) {
				phase -= 6283.1853f;
			}
			const float rmax = (0.03f + 0.045f * (1.0f - std::exp(-ml / 5.0f)) + 0.025f * flowN + 0.02f * gush) * (plug ? 0.55f : 1.0f);
			const float ripA = 0.05f + 0.13f * flowN + 0.08f * gush;

			// S2 .. S11 along the canal: S2 at the neck, S2..S9 over most of the way to the front, S10 just behind it, S11 the front
			std::array<RE::NiPoint3, 12>  sAt{};
			std::array<RE::NiMatrix3, 12> sTurn{};
			std::array<float, 12>         sR{};
			for (int k = 2; k < 12; ++k) {
				const int   j = k - 2;
				const float u = j <= 7 ? front * 0.86f * static_cast<float>(j) / 7.0f : (j == 8 ? front * 0.93f : front);
				const float sAlong = s0 + (1.0f - s0) * u;
				float       r = rmax * (1.0f - 0.35f * u) * (1.0f + 0.06f * std::sin(2.3f * static_cast<float>(j) + 0.7f));
				r *= 1.0f + ripA * std::sin(2.4f * static_cast<float>(j) - phase) * (j < 8 ? 1.0f : 0.5f);
				if (j == 8) {
					r *= 1.08f + 0.2f * adv;
				} else if (j == 9) {
					r *= 1.2f + 0.4f * adv;   // (the head: a gathered drop, rounder while it goes on)
				}
				RE::NiPoint3 tan, side;
				onWall(sAlong, r, kStreakFlat, sAt[k], tan, side);
				sTurn[k] = turnOf(tan, side);
				sR[k] = r;
			}
			// B: the lip, from the pool's surface over the neck's rim (only when the level stands over it and it comes over)
			const float spill = g_spill.load();
			const float lipW = poolNow && spill > 0.02f && (flow > 0.0005f || gush > 0.0f) ?
			                       (0.025f + 0.05f * flowN + 0.04f * gush) * (plug ? 0.35f : 1.0f) * std::min(1.0f, spill * 3.0f) : 0.0f;
			RE::NiPoint3 tan0, side0, c0;
			float        wall0;
			along(s0, c0, tan0, wall0);
			side0 = sideAt(tan0);
			if (lipW > 0.0f) {
				const RE::NiPoint3 rim = c0 + side0 * (neckR * 0.8f) - tan0 * 0.03f;   // the neck's lowest rim
				RE::NiPoint3       top = rim - tan0 * 0.09f;                           // back into the womb, up to the surface
				top += U * std::clamp(zLevelNow - Dot(top, U), 0.0f, 0.08f);
				sAt[0] = top;
				sAt[1] = rim;
				sR[0] = lipW * 1.3f;   // (it spreads off the pool's surface)
				sR[1] = lipW * 0.9f;
				sR[2] = std::max(sR[2], lipW * 0.8f);
				sTurn[0] = turnOf(Unit(rim - top), side0);
				sTurn[1] = turnOf(Unit(sAt[2] - top), side0);
			} else {
				// (folded into S2: no lip; hidden bones would pull the tube to the sac's middle)
				for (int k = 0; k < 2; ++k) {
					sAt[k] = sAt[2] - tan0 * (0.004f * static_cast<float>(2 - k));
					sR[k] = sR[2] * 0.6f;
					sTurn[k] = sTurn[2];
				}
			}
			for (int k = 0; k < 12; ++k) {
				Ring(g_parts.streak[k], on || lipW > 0.0f, sAt[k], sR[k], sTurn[k]);
			}
			// D: the lump's rings (L0 its back .. L4 its head), a short fat piece riding on the streak
			if (lump.on) {
				static const float kShape[5]{ 0.45f, 0.85f, 1.0f, 0.85f, 0.45f };
				const float rb = (0.045f + 0.03f * std::cbrt(std::max(lump.ml, 0.0f))) * (0.8f + 0.2f * lump.str) *
				                 Smooth(-0.30f, -0.05f, lump.s) * (1.0f - Smooth(0.92f, 1.08f, lump.s));
				for (int k = 0; k < 5; ++k) {
					const float  sk = lump.s + 0.045f * static_cast<float>(k - 2);
					const float  r = rb * kShape[k];
					RE::NiPoint3 at, tan, side;
					if (sk >= 0.0f) {
						onWall(s0 + (1.0f - s0) * sk, r, 0.7f, at, tan, side);
					} else {
						// (still in the neck: back along the lip)
						onWall(s0, r, 0.7f, at, tan, side);
						at = at - tan * (-sk * 0.4f);
					}
					Ring(g_parts.bolus[k], true, at, r, turnOf(tan, side));
				}
			} else {
				for (auto* b : g_parts.bolus) {
					Clump(b, false);
				}
			}
		}

		// The spurts of a climax (the user, 12-04): a rope of it shoots from his tip toward her womb (or down her throat), holds a
		// moment, comes away and is gone; then the next, a little weaker, 3 to 7 of them (his arousal). Each fills her womb's
		// pool as it lands, and the pool sways from it.
		{
			{
				std::scoped_lock l(g_shotLock);
				if (g_shotNew) {
					g_shot = std::move(g_shotNew);
					g_shotNew.reset();
				}
			}
			bool shown = false;
			if (g_shot && g_shot->where == 1 && (!root->GetObjectByName("MouthU") || !root->GetObjectByName("MouthD") ||
													 !root->GetObjectByName("NPC Neck [Neck]"))) {
				g_shot.reset();   // (no mouth bones: nothing to show it in)
			}
			if (g_shot) {
				Shot&       sh = *g_shot;
				const float prev = sh.t;
				sh.t += dt;
				float sum = 0.0f;
				for (int k = 0; k < sh.pulses; ++k) {
					sum += std::pow(0.82f, static_cast<float>(k));
				}
				float start = 0.0f, endAll = 0.0f;
				int   cur = -1;
				float curStart = 0.0f;
				for (int k = 0; k < sh.pulses; ++k) {
					if (sh.t >= start) {
						cur = k;
						curStart = start;
					}
					endAll = start + 0.42f;
					start += 0.55f + 0.12f * static_cast<float>(k);
				}
				const float s = cur >= 0 ? sh.t - curStart : -1.0f;
				if (cur >= 0 && s < 0.42f) {
					const float strength = std::pow(0.82f, static_cast<float>(cur));
					const float share = strength / sum;
					// it lands: into her womb (from 0.1 s on, over the rest of the spurt)
					if (sh.where == 0 && s > 0.10f) {
						const float give = std::min(sh.ml * kWombStay * share * std::min(dt, s - 0.10f) / 0.32f, sh.ml * kWombStay - sh.given);
						if (give > 0.0f) {
							AddWomb(give);
							sh.given += give;
						}
						if (prev - curStart <= 0.10f) {
							// a kick to the pool's surface
							const RE::NiPoint3 kick{ u01(rng) - 0.5f, u01(rng) - 0.5f, 0.0f };
							levelV += kick * (1.4f * strength);
						}
					}
					// where it goes from and to (in the model's frame)
					RE::NiPoint3 from, to;
					float        r;
					if (sh.where == 0) {
						// (test 66: from a point in her own canal a little past its middle, or from his tip, kept short of the neck)
						from = (rt * (canal.pts[kCanalPts / 2 + 1] - e)) * (1.0f / len);
						if (sh.a && sh.b) {
							const RE::NiPoint3 pa = sh.a->world.translate, pb = sh.b->world.translate;
							const RE::NiPoint3 tipW = pa + (pb - pa) * 1.8f;   // (the glans goes on past Gen06, as for the spurts outside)
							from = (rt * (tipW - e)) * (1.0f / len);
							from.x = std::min(from.x, 0.95f);
						}
						const unsigned k = sh.seed + static_cast<unsigned>(cur) * 7919u;
						const float    jy = static_cast<float>((k * 2654435761u) % 1000u) / 1000.0f - 0.5f;
						const float    jz = static_cast<float>((k * 2246822519u) % 1000u) / 1000.0f - 0.5f;
						to = sacAt(kSacMidX) + RE::NiPoint3{ 0.0f, 0.14f * jy, 0.14f * jz };
						r = 0.045f * (0.6f + 0.4f * strength);
					} else {
						auto mu = root->GetObjectByName("MouthU");
						auto md = root->GetObjectByName("MouthD");
						auto neck = root->GetObjectByName("NPC Neck [Neck]");
						const RE::NiPoint3 lips = (mu->world.translate + md->world.translate) * 0.5f;
						RE::NiPoint3       fromW = lips;
						if (sh.a && sh.b) {
							const RE::NiPoint3 pa = sh.a->world.translate, pb = sh.b->world.translate;
							fromW = pa + (pb - pa) * 1.8f;
						}
						from = (rt * (fromW - e)) * (1.0f / len);
						to = (rt * (neck->world.translate - e)) * (1.0f / len);
						r = 0.4f * (0.6f + 0.4f * strength) / len;
					}
					// its head shoots out, it holds, then its back comes away after it
					const float head = s < 0.10f ? 1.0f - (1.0f - s / 0.10f) * (1.0f - s / 0.10f) : 1.0f;
					const float back = s < 0.22f ? 0.0f : (s - 0.22f) / 0.20f;
					const RE::NiPoint3 a = from + (to - from) * back;
					const RE::NiPoint3 b = from + (to - from) * head;
					const RE::NiPoint3 dir = Unit(to - from);
					const RE::NiMatrix3 turn = TurnZ(dir);
					const float thin = 1.0f - 0.5f * back;
					for (int k = 0; k < 6; ++k) {
						const float t = static_cast<float>(k) / 5.0f;
						const float wob = 1.0f + 0.15f * std::sin(11.0f * t - 30.0f * s + static_cast<float>(cur));
						const float rk = r * thin * (0.55f + 0.45f * t) * (k == 5 ? 1.25f : 1.0f) * wob;
						Ring(g_parts.jet[k], true, a + (b - a) * t, rk, turn);
					}
					shown = true;
				}
				if (sh.t > endAll) {
					if (sh.where == 0 && sh.given < sh.ml * kWombStay) {
						AddWomb(sh.ml * kWombStay - sh.given);
					}
					g_shot.reset();
				}
			}
			g_jetOn.store(g_shot ? g_shot->where : -1);
			if (!shown) {
				for (auto* j : g_parts.jet) {
					Clump(j, false);
				}
			}
		}


		// the mouth: from between her lips back to the throat (the clumps are placed in the model's frame)
		const bool mouth = g_mouth.load();
		auto       mu = mouth ? root->GetObjectByName("MouthU") : nullptr;
		auto       md = mouth ? root->GetObjectByName("MouthD") : nullptr;
		auto       neck = mouth ? root->GetObjectByName("NPC Neck [Neck]") : nullptr;
		auto       head = mouth ? root->GetObjectByName("NPC Head [Head]") : nullptr;
		if (mu && md && neck) {
			// the model's world: root * hn (the art object's own root sits at hn)
			const RE::NiMatrix3 mrot = rw;
			const RE::NiPoint3  lips = (mu->world.translate + md->world.translate) * 0.5f;
			// (the user 12-05, own test: "it comes through when he comes in her mouth" - the line ran from her lips to the neck
			// bone, which is low in her neck, so the back clumps sat under her jaw and out through the skin of her throat. Now it
			// ends at the back of her mouth: behind the tongue, a little below the head bone (the top of her spine), inside.)
			const RE::NiPoint3  throat = head ? head->world.translate + (neck->world.translate - head->world.translate) * 0.25f :
			                                    lips + (neck->world.translate - lips) * 0.5f;
			const float         fm = Smooth(0.0f, 4.0f, g_mouthMl.load());
			static const float  kAlong[3]{ 0.2f, 0.5f, 0.8f };
			for (int i = 0; i < 3; ++i) {
				const RE::NiPoint3 w = lips + (throat - lips) * kAlong[i];
				const RE::NiPoint3 l = (mrot.Transpose() * (w - e)) * (1.0f / len);
				const float        r = (0.55f + 0.5f * fm) * (i == 0 ? 1.0f : 0.8f) / len;   // game units, over the frame's scale
				Clump(g_parts.mouth[i], fm > 0.02f && static_cast<float>(i) < 1.0f + fm * 3.0f, l, r);
			}
		} else {
			for (auto* m : g_parts.mouth) {
				Clump(m, false);
			}
		}
		// After the animation update (every frame, test 54: "it jerks when she moves" - placed 10 times a second on the main
		// thread it lagged behind her body): the world transforms are carried down here, so it is drawn where her body is this
		// frame. (No NiAVObject::Update: test 49 froze with it - its cause was later found elsewhere, the shared shader
		// property of the clumps, test 51 - but this needs none.)
		if (g_inAnim.load()) {
			PropagateDown(hn);
		}
		g_placed.store(true);
		++g_places;
	}

	void AfterAnim(RE::Actor* a)
	{
		if (g_inAnim.load() && g_stage.load() == 0) {
			Place(a);
		}
	}

	void Climax(int a_where, RE::NiAVObject* a_gen01, RE::NiAVObject* a_gen06, float a_ml, float a_arousal)
	{
		if (!g_art) {
			return;   // (test 72: then all of it went to the seep, WombShare)
		}
		Shot sh;
		sh.where = a_where;
		sh.a.reset(a_gen01);
		sh.b.reset(a_gen06);
		sh.ml = std::max(a_ml, 0.0f);
		sh.arousal = a_arousal;
		const float a01 = a_arousal >= 0.0f ? std::clamp(a_arousal / 100.0f, 0.0f, 1.0f) : 0.5f;
		sh.pulses = std::clamp(3 + static_cast<int>(std::lround(4.0f * a01)), 3, 7);
		sh.seed = static_cast<unsigned>(std::chrono::steady_clock::now().time_since_epoch().count()) | 1u;
		std::scoped_lock l(g_shotLock);
		g_lastShot = std::format("{} {:.1f} ml (his arousal {:.0f}), {} spurts", a_where == 0 ? "in her" : "in her mouth", sh.ml,
			a_arousal, sh.pulses);
		if (!g_live && a_where == 0) {
			AddWomb(sh.ml * kWombStay);   // (nothing to play it in: it is in her all the same)
			return;
		}
		if (g_shotNew && g_shotNew->where == 0) {
			AddWomb(g_shotNew->ml * kWombStay);   // (two at once: the one not yet begun goes in without its spurts)
		}
		g_shotNew = std::move(sh);
	}

	void Reset()
	{
		g_wombMl.store(0.0f);
		g_toCanal = 0.0f;
		g_flow.store(0.0f);
		g_gush.store(0.0f);
		{
			std::scoped_lock pl(g_penLock);
			g_pen1.reset();
			g_pen6.reset();
		}
		{
			std::scoped_lock cl(g_canalLock);   // (12-19 review) the last game's shape and its bones
			g_canalWant.reset();
			g_canalBones.clear();
			g_canalMesh.reset();
			g_canalRead = nullptr;
		}
		std::scoped_lock l(g_shotLock);
		g_shotNew.reset();
		g_lastShot = "none";
		g_resetGen.fetch_add(1);
	}

	float WombMl() { return g_wombMl.load(); }
	void  SetWho(int a_who) { g_who.store(a_who); }
	void  Leave(RE::FormID a_actor)
	{
		if (a_actor) {
			ForEachInside(a_actor, [](RE::ModelReferenceEffect* e) { e->finished = true; });   // (as Update ends a duplicate)
		}
	}

	float WombShare() { return g_art ? kWombStay : 0.0f; }

	void SetPenis(RE::NiAVObject* a_gen01, RE::NiAVObject* a_gen06, float a_poke)
	{
		g_poke.store(std::max(a_poke, 0.0f));
		std::scoped_lock l(g_penLock);
		if (g_pen1.get() != a_gen01) {
			g_pen1.reset(a_gen01);
		}
		if (g_pen6.get() != a_gen06) {
			g_pen6.reset(a_gen06);
		}
	}

	float TakeOverflow()
	{
		const float v = g_toCanal;
		g_toCanal = 0.0f;
		return v;
	}

	void Serve(ID3D11Device* a_dev, ID3D11DeviceContext* a_ctx)
	{
		kk::Held<RE::BSGeometry> want;
		std::vector<wetfluid::BoneRef> bones;
		{
			std::scoped_lock l(g_canalLock);
			if (!g_canalWant || g_canalWant.get() == g_canalRead || g_canalBones.empty()) {
				return;
			}
			want = g_canalWant;
			bones = g_canalBones;
		}
		const auto now = std::chrono::steady_clock::now();
		if (now - g_canalTried < std::chrono::seconds(3)) {
			return;   // (a failed read: tried again a little later)
		}
		g_canalTried = now;
		auto        mesh = std::make_shared<wetfluid::SkinnedMesh>();
		std::string why;
		const bool  ok = wetfluid::ReadSkinned(want.get(), a_dev, a_ctx, *mesh, why, &bones);
		std::scoped_lock l(g_canalLock);
		if (g_canalWant != want) {
			return;
		}
		if (ok) {
			g_canalMesh = std::move(mesh);
			g_canalRead = want.get();
			g_canalWhy = std::format("read ({} vertices, {} bones)", g_canalMesh->pos.size(), g_canalMesh->bones.size());
		} else {
			g_canalWhy = "could not be read: " + why;
		}
	}

	void SetPoolLook(int a_look)
	{
		g_poolLook.store(a_look);
	}

	void SetWombTilt(float a_deg)
	{
		g_tilt.store(std::clamp(a_deg, -60.0f, 60.0f));
	}

	void SetWombSink(float a_part)
	{
		g_sink.store(std::clamp(a_part, -0.5f, 0.6f));
	}

	void SetProbe(int a_probe)
	{
		g_probe.store(a_probe);
	}

	void SetCheck(int a_stage, bool a_inAnim)
	{
		g_stage.store(a_stage);
		g_inAnim.store(a_inAnim);
	}

	namespace
	{
		std::string SkinText()
		{
			std::scoped_lock l(g_skinLock);
			return g_skin.empty() ? "wall not read yet" : g_skin;
		}
	}

	std::string Status()
	{
		if (!g_art) {
			return "inside: " + g_why;
		}
		std::string lastShot;
		{
			std::scoped_lock l(g_shotLock);
			lastShot = g_lastShot;
		}
		std::string canal;
		{
			std::scoped_lock l(g_canalLock);
			canal = std::format("her canal: '{}' {}; {}; womb bend {:.0f} deg (fundus {:.0f}), sink {:.2f}; {} wall rings; overflow {:.3f} ml/s (spill {:.2f}, gush {:.2f}, {}), front {:.2f}, lumps {}; push {:.2f} (poke {:.2f}, his tip {}, deepest {:.2f}, nearest {:.1f} radii at {:.2f}, shaft {:.1f}, canal {:.1f}), scene {}, sleeve {}", g_canalName, g_canalWhy, g_canalNow, g_tilt.load(), 2.0f * g_tilt.load(), g_sink.load(), g_ringCount.load(),
					g_flow.load(), g_spill.load(), g_gush.load(), g_plug.load() ? "he is in" : "open", g_frontNow.load(), g_bolusCount.load(),
					g_pushNow.load(), g_poke.load(), g_pen6 ? "yes" : "no", g_tipDeep.exchange(-1.0f), std::min(g_tipNear.exchange(1e9f), 999.0f), g_tipNearT.load(), g_shaftLen.load(), g_canalArc.load(), g_sceneNow.load() ? "yes" : "no", g_parts.sleeve[6] ? "found" : "missing");
		}
		std::string p5 = "P5 -";
		if (g_parts.pool[6]) {   // (12-19 review: only whether it was found; the part itself belongs to the animation thread)
			p5 = "P5 found";
		}
		return std::format("inside: {} placed x{} (stage {}, {}) (womb {}, mouth {}, womb pool {:.2f} ml, seeping {:.2f} ml, in her mouth {:.2f} ml, "
						   "spurts {}, last climax: {}, canal {:.1f} units, parts {}{}{}{}{}, {}, probe {}, pool look {} (alts {}{}{}), {})",
			g_live ? "on" : "off", g_places, g_stage.load(), g_inAnim.load() ? "animation" : "main thread", g_womb.load() ? "shown" : "no",
			g_mouth.load() ? "shown" : "no", g_wombMl.load(), g_ml.load(), g_mouthMl.load(), g_jetOn.load() < 0 ? "no" : "now", lastShot,
			g_canalLen.load(), g_parts.wall ? "wall " : "", g_parts.pool[6] ? "pool " : "", g_parts.streak[11] ? "streak " : "",
			g_parts.jet[5] ? "jet " : "", g_parts.mouth[0] ? "mouth" : "", p5, g_probe.load(), g_poolLook.load(),
			g_parts.poolAlt[0][6] ? "1" : "-", g_parts.poolAlt[1][6] ? "2" : "-", g_parts.poolAlt[2][6] ? "3" : "-", SkinText()) +
		       " | " + canal;
	}
}
