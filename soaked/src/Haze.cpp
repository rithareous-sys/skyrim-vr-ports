// SPDX-License-Identifier: GPL-3.0-or-later
// Wet and Sweat, game plugin: heat haze (see Haze.h). The handling of the effect is the author's Arousal Heat's (UpdateHaze,
// HazeNode): ApplyArtObject's return value is not the effect on this runtime, so the effect is found in the process lists; it is
// applied with a short lifetime that is extended while it is wanted, so it never outlives the plugin (a save, a crash, a load).
#include "Haze.h"

namespace wethaze
{
	namespace
	{
		constexpr const char* kModel = "WetAndSweat\\Haze.nif";
		constexpr const char* kNodeName = "WetSweat_Haze";
		constexpr float       kBase = -14.0f;    // the plate starts this far below the pelvis (Arousal Heat's fHazeBase)
		constexpr float       kBehind = 3.0f;    // .. and stands this far behind the body as the camera sees it (fHazeBehind)
		constexpr float       kPower = 0.05f;    // refraction at full heat, strength 1 (half the vanilla lava shimmer: the user, 2026-11-28, 「もっと控えめに」)

		RE::BGSArtObject*                g_art = nullptr;
		bool                             g_yield = false;
		std::atomic<RE::NiNode*>         g_node{ nullptr };   // the animation thread moves it
		kk::Held<RE::NiNode>        g_keep;              // main thread: keeps it alive while g_node points at it
		std::chrono::steady_clock::time_point g_applied{};
		bool                             g_live = false;
		float                            g_power = 0.0f;
		std::string                      g_why = "not started";

		float Smooth(float e0, float e1, float x)
		{
			x = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
			return x * x * (3 - 2 * x);
		}

		template <class F>
		void ForEachHaze(RE::FormID a_actor, F&& a_fn)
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
			if (auto hn = g_node.load(); hn && hn->parent == root) {
				return hn;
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
	}

	void Install()
	{
		g_yield = GetModuleHandleW(L"KKArousalHeat.dll") != nullptr || GetModuleHandleW(L"ArousalHeat.dll") != nullptr;
		if (g_yield) {
			g_why = "left to Arousal Heat";
			return;
		}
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

	void Update(RE::Actor* a_player, float a_k, float a_strength, bool a_on)
	{
		if (!a_player || !g_art || g_yield) {
			return;
		}
		const bool want = a_on && a_k > 0.01f && a_strength > 0.001f;
		auto       root = a_player->Get3D(false);
		const bool nodeOk = g_node.load() && g_node.load()->parent == root;
		bool       match = false;
		g_power = kPower * a_strength * (0.35f + 0.65f * Smooth(0.0f, 1.0f, a_k));
		ForEachHaze(a_player->GetFormID(), [&](RE::ModelReferenceEffect* e) {
			if (want && nodeOk && !match) {
				match = true;
				e->lifetime = e->age + 3.0f;  // alive while wanted
				if (auto obj = e->artObject3D.get()) {
					RE::BSVisit::TraverseScenegraphGeometries(obj, [&](RE::BSGeometry* g) {
						auto prop = g->GetGeometryRuntimeData().shaderProperty.get();
						auto lsp = prop ? netimmerse_cast<RE::BSLightingShaderProperty*>(prop) : nullptr;
						if (lsp && lsp->material) {
							static_cast<RE::BSLightingShaderMaterialBase*>(lsp->material)->refractionPower = g_power;
						}
						return RE::BSVisit::BSVisitControl::kContinue;
					});
				}
			} else {
				e->finished = true;  // not wanted, a duplicate, or left on an old 3D
			}
		});
		g_live = match;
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

	void AfterAnim(RE::Actor* a)
	{
		auto root = a ? a->Get3D(false) : nullptr;
		auto hn = g_node.load(std::memory_order_relaxed);
		if (!root || !hn || hn->parent != root) {
			return;
		}
		static const RE::BSFixedString& pelvisName = *new RE::BSFixedString("NPC Pelvis [Pelv]");   // (left alive: no release after the game's string pool at exit)
		auto                           pel = root->GetObjectByName(pelvisName);
		if (!pel) {
			return;
		}
		RE::NiPoint3 w = pel->world.translate + RE::NiPoint3{ 0, 0, kBase } - root->world.translate;
		if (auto cam = RE::PlayerCamera::GetSingleton(); cam && cam->cameraRoot) {
			RE::NiPoint3 away = pel->world.translate - cam->cameraRoot->world.translate;
			away.z = 0.0f;
			const float len = std::sqrt(away.x * away.x + away.y * away.y);
			if (len > 1.0f) {
				w += away * (kBehind / len);
			}
		}
		const float sc = root->world.scale > 1e-4f ? root->world.scale : 1.0f;
		hn->local.translate = (root->world.rotate.Transpose() * w) / sc;
		RE::NiUpdateData ud{};
		hn->Update(ud);
	}

	std::string Status()
	{
		if (!g_art || g_yield) {
			return "haze: " + g_why;
		}
		return std::format("haze: {} (refraction {:.3f})", g_live ? "on" : "off", g_power);
	}
}
