// SPDX-License-Identifier: GPL-3.0-or-later
// Wet and Sweat, game plugin: SkyrimNet decorators and events (see SkyNet.h). Registered the way the author's other mods do it
// (KK Scene Variants, DripSim's sweat mode): SkyrimNet's C++ API PublicRegisterDecorator (API v5 or later) for the decorators,
// its Papyrus SkyrimNetApi.RegisterShortLivedEvent for the events.
#include "SkyNet.h"

#include <mutex>
#include <shared_mutex>
#include <unordered_map>

namespace wetnet
{
	namespace
	{
		using SNRegisterDecorator = bool (*)(const char*, const char*, std::function<std::string(RE::Actor*)>);

		std::shared_mutex                          g_lock;  // SkyrimNet's threads read, the main thread writes
		std::unordered_map<RE::FormID, std::string> g_text;
		std::string                                g_kkds;
		std::atomic<bool>                          g_decorator{ true }, g_events{ true };
		std::atomic<float>                         g_eventSeconds{ 300.0f };
		std::function<void(const std::string&)>    g_log;

		template <class... Args>
		void Log(std::format_string<Args...> a_fmt, Args&&... a_args)
		{
			if (g_log) {
				g_log(std::format(a_fmt, std::forward<Args>(a_args)...));
			}
		}

		class NoCallback : public RE::BSScript::IStackCallbackFunctor
		{
		public:
			void operator()(RE::BSScript::Variable) override {}
			void SetObject(const RE::BSTSmartPointer<RE::BSScript::Object>&) override {}
		};
	}

	void SetLog(std::function<void(const std::string&)> a_log) { g_log = std::move(a_log); }

	bool Loaded() { return GetModuleHandleW(L"SkyrimNet.dll") != nullptr; }

	void Configure(bool a_decorator, bool a_events, float a_eventSeconds)
	{
		g_decorator.store(a_decorator);
		g_events.store(a_events);
		g_eventSeconds.store(a_eventSeconds);
	}

	void Register()
	{
		const auto dll = GetModuleHandleW(L"SkyrimNet.dll");
		if (!dll) {
			return;
		}
		const auto version = reinterpret_cast<int (*)()>(GetProcAddress(dll, "PublicGetVersion"));
		const auto reg = reinterpret_cast<SNRegisterDecorator>(GetProcAddress(dll, "PublicRegisterDecorator"));
		const int  v = version ? version() : 0;
		if (!reg || v < 5) {
			Log("SkyrimNet C++ API v{}: no PublicRegisterDecorator, no decorators", v);
			return;
		}
		const bool body = reg("wetsweat_body",
			"Soaked Through: how wet and sweaty this person is and whether their clothes are wet, e.g. 'soaking wet, clothes soaked through', "
			"'glistening with sweat', 'drenched in sweat, thin clothes gone see-through'; empty when dry",
			[](RE::Actor* a_actor) -> std::string {
				if (!a_actor || !g_decorator.load()) {
					return std::string();
				}
				std::shared_lock l(g_lock);
				auto             it = g_text.find(a_actor->GetFormID());
				return it != g_text.end() ? it->second : std::string();
			});
		// DripSim's word for the player, for prompts written for it (only when DripSim's sweat mode does not answer it itself)
		bool kkds = false;
		if (!GetModuleHandleW(L"DripSimSweat.dll")) {
			kkds = reg("kkds_skin",
				"Soaked Through (as DripSim): the player's skin: 'glistening with sweat', 'drenched in sweat', 'soaking wet', or empty (dry; always empty for anyone but the player)",
				[](RE::Actor* a_actor) -> std::string {
					if (!a_actor || a_actor->GetFormID() != 0x14 || !g_decorator.load()) {
						return std::string();
					}
					std::shared_lock l(g_lock);
					return g_kkds;
				});
		}
		Log("SkyrimNet C++ API v{}: decorator wetsweat_body {}, kkds_skin {}", v, body ? "registered" : "NOT registered",
			kkds ? "registered" : "left to DripSim (or taken)");
	}

	void SetText(RE::FormID a_actor, std::string a_text)
	{
		std::unique_lock l(g_lock);
		if (a_text.empty()) {
			g_text.erase(a_actor);
		} else {
			g_text[a_actor] = std::move(a_text);
		}
	}

	void SetKkdsSkin(std::string a_text)
	{
		std::unique_lock l(g_lock);
		g_kkds = std::move(a_text);
	}

	void Forget(RE::FormID a_actor)
	{
		std::unique_lock l(g_lock);
		g_text.erase(a_actor);
	}

	void Reset()
	{
		std::unique_lock l(g_lock);
		g_text.clear();
		g_kkds.clear();
	}

	void Tell(RE::Actor* a_actor, const char* a_kind, const std::string& a_text)
	{
		if (!a_actor || !g_events.load() || !Loaded()) {
			return;
		}
		auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
		if (!vm) {
			return;
		}
		const auto id = std::format("wetsweat_{}_{:08X}", a_kind, a_actor->GetFormID());
		const auto type = std::format("wetsweat_{}", a_kind);
		const auto ttl = static_cast<std::int32_t>(std::max(1.0f, g_eventSeconds.load()) * 1000.0f);
		auto*      args = RE::MakeFunctionArguments(RE::BSFixedString(id), RE::BSFixedString(type), RE::BSFixedString(a_text), RE::BSFixedString(a_text),
				 std::int32_t{ ttl }, static_cast<RE::Actor*>(a_actor), static_cast<RE::Actor*>(nullptr));
		RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> cb(new NoCallback());
		vm->DispatchStaticCall("SkyrimNetApi", "RegisterShortLivedEvent", args, cb);
		delete args;
		Log("SkyrimNet event {}: {}", type, a_text);
	}
}
