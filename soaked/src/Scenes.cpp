// SPDX-License-Identifier: GPL-3.0-or-later
// Wet and Sweat, game plugin: OStim scenes and mod events (see Scenes.h). The OStim part is the author's DripSim sweat mode's
// (RainMode.cpp: SweatOStimScene, PollOStim, Effort), for every tracked actor instead of the player alone.
#include "Scenes.h"

#include <mutex>
#include <unordered_map>

namespace wetscene
{
	namespace
	{
		std::mutex g_lock;  // the events come on Papyrus VM threads and OStim's; the state steps on the main thread
		Config     g_cfg;

		bool  g_inScene = false;  // the player's OStim scene runs
		float g_sceneAge = 0.0f;
		float g_pollAcc = 0.0f;
		int   g_speedMisses = 0;
		std::atomic<float> g_excitement{ 0.0f };  // OActor.GetExcitement(player), 0..100 (a VM thread writes it)
		std::atomic<int>   g_sceneSpeed{ 0 };     // OThread.GetSpeed(0): -1 while the thread starts or once it has ended
		// the speeds of the scene that runs (OMetadata): the index is not a pace by itself. Scenes without an idle speed move at
		// index 0 (test 32: Chain Player's vaginal scenes stayed at 0 and the penis streak never rose)
		std::string       g_sceneId;              // OThread.GetScene(0) (under g_lock)
		std::atomic<int>  g_speedDefault{ -1 };   // OMetadata.GetDefaultSpeed: 1 = index 0 is an idle speed; -1 = not known yet
		std::atomic<int>  g_speedMax{ -1 };       // OMetadata.GetMaxSpeed

		void ForgetSceneSpeeds()
		{
			g_sceneId.clear();
			g_speedDefault.store(-1);
			g_speedMax.store(-1);
		}

		// how fast the scene moves, 0..1: 0 at an idle speed, 0.4 at the slowest moving one, 1 at the fastest
		float SpeedShare()
		{
			const int idx = g_sceneSpeed.load();
			const int def = g_speedDefault.load();
			const int max = g_speedMax.load();
			if (idx < 0) {
				return 0.0f;
			}
			if (def < 0 || max < 0) {
				return 0.5f;  // the speeds are not known yet: it moves (it is a scene)
			}
			const int first = std::min(def, 1);  // the first moving speed
			if (idx < first) {
				return 0.0f;
			}
			const int span = max - first;
			const float share = span > 0 ? std::clamp(static_cast<float>(idx - first) / static_cast<float>(span), 0.0f, 1.0f) : 0.5f;
			return 0.4f + 0.6f * share;
		}

		struct PerActor
		{
			std::unordered_map<std::string, float> sources;  // WetAndSweat_Sweat / DripSim_Sweat
			float                                  burst = 0.0f, water = 0.0f;
			bool                                   climax = false;   // ostim_actor_orgasm, not yet taken (the white liquid)
			std::chrono::steady_clock::time_point  climaxAt{};
		};
		std::unordered_map<RE::FormID, PerActor> g_actors;
		std::uint32_t                            g_orgasmEvents = 0;      // (g_lock) the log
		RE::FormID                               g_orgasmLast = 0;
		bool                                     g_orgasmTaken = false;

		RE::FormID ActorOf(RE::TESForm* a_sender)
		{
			auto a = a_sender ? a_sender->As<RE::Actor>() : nullptr;
			if (a) {
				return a->GetFormID();
			}
			auto player = RE::PlayerCharacter::GetSingleton();
			return player ? player->GetFormID() : 0;
		}

		class VmCallback : public RE::BSScript::IStackCallbackFunctor
		{
		public:
			explicit VmCallback(std::function<void(RE::BSScript::Variable)> a_then) : m_then(std::move(a_then)) {}
			void operator()(RE::BSScript::Variable a_result) override
			{
				if (m_then) {
					m_then(a_result);
				}
			}
			void SetObject(const RE::BSTSmartPointer<RE::BSScript::Object>&) override {}

		private:
			std::function<void(RE::BSScript::Variable)> m_then;
		};

		void CallStatic(const char* a_cls, const char* a_fn, RE::BSScript::IFunctionArguments* a_args, std::function<void(RE::BSScript::Variable)> a_then)
		{
			auto*                                              vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> cb(new VmCallback(std::move(a_then)));
			if (vm) {
				vm->DispatchStaticCall(a_cls, a_fn, a_args, cb);
			}
			delete a_args;
		}

		struct Events final : RE::BSTEventSink<SKSE::ModCallbackEvent>
		{
			RE::BSEventNotifyControl ProcessEvent(const SKSE::ModCallbackEvent* a_event, RE::BSTEventSource<SKSE::ModCallbackEvent>*) override
			{
				if (!a_event || !a_event->eventName.c_str()) {
					return RE::BSEventNotifyControl::kContinue;
				}
				const std::string_view name = a_event->eventName.c_str();
				const float            num = a_event->numArg;
				if (name == "ostim_start" || name == "ostim_end" || name == "ostim_totalend") {
					const bool on = name == "ostim_start";
					std::scoped_lock l(g_lock);
					if (g_cfg.ostim || !on) {
						g_inScene = on;
						g_sceneAge = 0.0f;
						g_pollAcc = 1.0f;  // read the excitement at once
						g_speedMisses = 0;
						g_sceneSpeed.store(0);
						ForgetSceneSpeeds();
						if (!on) {
							g_excitement.store(0.0f);
						}
					}
				} else if (name == "ostim_actor_orgasm") {
					std::scoped_lock l(g_lock);
					++g_orgasmEvents;
					g_orgasmLast = ActorOf(a_event->sender);
					g_orgasmTaken = g_cfg.ostim && a_event->sender;
					if (g_cfg.ostim && a_event->sender) {
						auto& s = g_actors[ActorOf(a_event->sender)];
						s.burst = std::max(s.burst, g_cfg.burst);
						s.climaxAt = std::chrono::steady_clock::now();
						s.climax = true;
					}
				} else if (name == "WetAndSweat_Sweat" || name == "DripSim_Sweat") {
					const std::string source = a_event->strArg.c_str() && *a_event->strArg.c_str() ? a_event->strArg.c_str() : "modevent";
					std::scoped_lock  l(g_lock);
					auto&             s = g_actors[ActorOf(a_event->sender)];
					if (num < 0.0f) {
						s.sources.clear();
					} else if (num == 0.0f) {
						s.sources.erase(source);
					} else {
						s.sources[source] = std::min(num, 1.0f);
					}
				} else if (name == "WetAndSweat_SweatBurst" || name == "DripSim_SweatBurst") {
					std::scoped_lock l(g_lock);
					auto&            s = g_actors[ActorOf(a_event->sender)];
					s.burst = std::max(s.burst, num > 0.0f ? std::min(num, 1.0f) : 1.0f);
				} else if (name == "WetAndSweat_Water" || name == "DripSim_Soak" || name == "DripSim_Wet") {
					std::scoped_lock l(g_lock);
					auto&            s = g_actors[ActorOf(a_event->sender)];
					s.water = std::max(s.water, num > 0.0f ? std::min(num, 1.0f) : 1.0f);
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
		Events g_events;
	}

	void Install()
	{
		if (auto source = SKSE::GetModCallbackEventSource()) {
			source->AddEventSink(&g_events);
		}
	}

	void Configure(const Config& a_c)
	{
		std::scoped_lock l(g_lock);
		g_cfg = a_c;
	}

	void Reset()
	{
		std::scoped_lock l(g_lock);
		g_inScene = false;
		g_actors.clear();
		g_excitement.store(0.0f);
		g_sceneSpeed.store(0);
		ForgetSceneSpeeds();
	}

	void Tick(float a_dt)
	{
		bool poll = false;
		{
			std::scoped_lock l(g_lock);
			if (!g_inScene) {
				return;
			}
			g_sceneAge += a_dt;
			g_pollAcc += a_dt;
			if (g_pollAcc >= 1.0f) {
				g_pollAcc = 0.0f;
				poll = true;
				// the answer of the last poll: -1 = the thread is starting up or has ended. Two in a row after the first 3 s end the
				// scene (a load or a broken scene sends no end event)
				g_speedMisses = g_sceneSpeed.load() == -1 ? g_speedMisses + 1 : 0;
				if (g_speedMisses >= 2 && g_sceneAge >= 3.0f) {
					g_inScene = false;
					g_excitement.store(0.0f);
					return;
				}
			}
		}
		if (poll) {
			auto player = RE::PlayerCharacter::GetSingleton();
			if (!player) {
				return;
			}
			CallStatic("OActor", "GetExcitement", RE::MakeFunctionArguments(static_cast<RE::Actor*>(player)), [](RE::BSScript::Variable v) {
				if (v.IsFloat()) {
					g_excitement.store(v.GetFloat());
				}
			});
			CallStatic("OThread", "GetSpeed", RE::MakeFunctionArguments(std::int32_t{ 0 }), [](RE::BSScript::Variable v) {
				if (v.IsInt()) {
					g_sceneSpeed.store(v.GetSInt());
				}
			});
			// the scene: look its speeds up once each time it changes
			CallStatic("OThread", "GetScene", RE::MakeFunctionArguments(std::int32_t{ 0 }), [](RE::BSScript::Variable v) {
				if (!v.IsString()) {
					return;
				}
				std::string id(v.GetString());
				{
					std::scoped_lock l(g_lock);
					if (id.empty() || id == g_sceneId) {
						return;
					}
					g_sceneId = id;
					g_speedDefault.store(-1);
					g_speedMax.store(-1);
				}
				CallStatic("OMetadata", "GetDefaultSpeed", RE::MakeFunctionArguments(RE::BSFixedString(id)), [](RE::BSScript::Variable d) {
					if (d.IsInt()) {
						g_speedDefault.store(d.GetSInt());
					}
				});
				CallStatic("OMetadata", "GetMaxSpeed", RE::MakeFunctionArguments(RE::BSFixedString(id)), [](RE::BSScript::Variable m) {
					if (m.IsInt()) {
						g_speedMax.store(m.GetSInt());
					}
				});
			});
		}
	}

	float Effort(RE::Actor* a_actor)
	{
		if (!a_actor) {
			return 0.0f;
		}
		std::scoped_lock l(g_lock);
		float            effort = 0.0f;
		if (g_inScene && g_cfg.ostim) {
			// the player's scene: the player, and whoever is right next to the player while it runs (the partners)
			auto player = RE::PlayerCharacter::GetSingleton();
			bool inIt = a_actor == player;
			if (!inIt && player) {
				inIt = a_actor->GetPosition().GetDistance(player->GetPosition()) < 120.0f;
			}
			if (inIt) {
				const float excitement = std::clamp(g_excitement.load() / 100.0f, 0.0f, 1.0f);
				effort = g_cfg.base + g_cfg.excitement * excitement;
			}
		}
		if (auto it = g_actors.find(a_actor->GetFormID()); it != g_actors.end()) {
			for (const auto& [name, level] : it->second.sources) {
				effort = std::max(effort, level);
			}
		}
		return std::clamp(effort, 0.0f, 1.0f);
	}

	namespace
	{
		// OStim Standalone 7.5.2a's action factions (OStim.esp; checked 2026-11-28 in its actions\*.json)
		struct ActFaction
		{
			RE::FormID      id;
			int             what;   // 0 oral receive, 1 oral give, 2 penetration, 3 touched
			RE::TESFaction* form = nullptr;
		};
		ActFaction g_facts[] = {
			{ 0xE91, 2 }, { 0xE90, 2 },               // vaginalsex: target (vulva), actor (penis)
			{ 0xE53, 0 }, { 0xE52, 1 },               // blowjob: target (penis), actor (mouth)
			{ 0xE7A, 0 }, { 0xE79, 1 },               // penilelicking
			{ 0xE7C, 0 }, { 0xE7B, 1 },               // testicularlicking
			{ 0xE7E, 0 }, { 0xE7D, 1 },               // vulvallicking
			{ 0xF47, 0 }, { 0xF46, 1 },               // vulvaleating
			{ 0xE8D, 3 }, { 0xE83, 3 },               // vaginalfingering, vulvalrubbing: target
			{ 0xE65, 3 }, { 0xE64, 3 }, { 0xE8B, 3 }  // grindingpenis (both), tribbing
		};
		bool g_factsTried = false;
		int  g_factsFound = 0;

		void ResolveFactions()
		{
			if (g_factsTried) {
				return;
			}
			auto dh = RE::TESDataHandler::GetSingleton();
			if (!dh) {
				return;
			}
			g_factsTried = true;
			for (auto& f : g_facts) {
				f.form = dh->LookupForm<RE::TESFaction>(f.id, "OStim.esp");
				g_factsFound += f.form ? 1 : 0;
			}
		}
	}

	Acts Actions(RE::Actor* a_actor)
	{
		Acts r;
		if (!a_actor) {
			return r;
		}
		bool inScene;
		{
			std::scoped_lock l(g_lock);
			inScene = g_inScene && g_cfg.ostim;
		}
		if (!inScene) {
			return r;
		}
		ResolveFactions();
		for (const auto& f : g_facts) {
			if (!f.form || !a_actor->IsInFaction(f.form)) {
				continue;
			}
			switch (f.what) {
			case 0: r.oralReceive = 1.0f; break;
			case 1: r.oralGive = 1.0f; break;
			case 2: r.penetration = 1.0f; break;
			default: r.touched = 1.0f; break;
			}
		}
		// the scene's excitement and speed for whoever is in it (OStim's speeds are 0..3 or so: the share of the top one)
		auto player = RE::PlayerCharacter::GetSingleton();
		const bool nearPlayer = a_actor == player || (player && a_actor->GetPosition().GetDistance(player->GetPosition()) < 120.0f);
		r.inScene = nearPlayer;
		if (nearPlayer) {
			r.excitement = g_excitement.load();
			r.speed = SpeedShare();
		}
		return r;
	}

	std::string FactionStatus()
	{
		return g_factsTried ? std::format("{} of {} OStim action factions", g_factsFound, std::size(g_facts)) : "OStim action factions not looked up yet";
	}

	float TakeBurst(RE::FormID a_actor)
	{
		std::scoped_lock l(g_lock);
		auto             it = g_actors.find(a_actor);
		if (it == g_actors.end()) {
			return 0.0f;
		}
		return std::exchange(it->second.burst, 0.0f);
	}

	std::uint32_t OrgasmEvents(RE::FormID* a_last, bool* a_taken)
	{
		std::scoped_lock l(g_lock);
		if (a_last) {
			*a_last = g_orgasmLast;
		}
		if (a_taken) {
			*a_taken = g_orgasmTaken;
		}
		return g_orgasmEvents;
	}

	bool TakeClimax(RE::FormID a_actor)
	{
		std::scoped_lock l(g_lock);
		auto             it = g_actors.find(a_actor);
		if (it == g_actors.end() || !it->second.climax) {
			return false;
		}
		it->second.climax = false;
		return std::chrono::steady_clock::now() - it->second.climaxAt < std::chrono::seconds(4);
	}

	float TakeWater(RE::FormID a_actor)
	{
		std::scoped_lock l(g_lock);
		auto             it = g_actors.find(a_actor);
		if (it == g_actors.end()) {
			return 0.0f;
		}
		return std::exchange(it->second.water, 0.0f);
	}

	std::string Status()
	{
		std::scoped_lock l(g_lock);
		std::size_t      sources = 0;
		for (const auto& [id, s] : g_actors) {
			sources += s.sources.size();
		}
		return std::format("scene {}{}  sources {}", g_inScene ? "on" : "off",
			g_inScene ? std::format(" (excitement {:.0f}, speed {} of {}..{} = {:.2f}, {})", g_excitement.load(), g_sceneSpeed.load(), g_speedDefault.load(),
							g_speedMax.load(), SpeedShare(), g_sceneId.empty() ? "?" : g_sceneId) :
						"",
			sources);
	}
}
