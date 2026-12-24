// SPDX-License-Identifier: GPL-3.0-or-later
// Wet and Sweat, game plugin: what other mods may read (see Api.h).
#include "Api.h"
#include "WetState.h"

#include <deque>
#include <shared_mutex>

namespace wetapi
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		struct Entry
		{
			Values            v;
			Clock::time_point squirted{}, splashed{};
			bool              hasSquirted = false, hasSplashed = false;
		};
		std::shared_mutex                      g_lock;   // the main thread writes; anyone reads
		std::unordered_map<RE::FormID, Entry> g_map;

		float Ago(bool a_has, Clock::time_point a_t)
		{
			if (!a_has) {
				return -1.0f;
			}
			const float s = std::chrono::duration<float>(Clock::now() - a_t).count();
			return s < 3600.0f ? s : -1.0f;
		}

		void Send(const char* a_event, const char* a_str, float a_num, RE::TESForm* a_sender)
		{
			auto source = SKSE::GetModCallbackEventSource();
			if (!source) {
				return;
			}
			SKSE::ModCallbackEvent ev{ a_event, a_str, a_num, a_sender };
			source->SendEvent(&ev);
		}

		bool Read(RE::Actor* a_actor, Entry& a_out)
		{
			if (!a_actor) {
				return false;
			}
			std::shared_lock l(g_lock);
			const auto it = g_map.find(a_actor->GetFormID());
			if (it == g_map.end()) {
				return false;
			}
			a_out = it->second;
			return true;
		}

		// Papyrus (WetAndSweat.psc); an actor not tracked reads 0
		std::int32_t PapApiVersion(RE::StaticFunctionTag*) { return 3; }   // (2: 12-19, the commands; 3: 12-20, Squirt / Cum on her female partners too)
		float PapSeeThrough(RE::StaticFunctionTag*, RE::Actor* a_actor, std::int32_t a_part)
		{
			Entry e;
			if (!Read(a_actor, e)) {
				return 0.0f;
			}
			return a_part == 1 ? e.v.seeTop : (a_part == 2 ? e.v.seeBottom : std::max(e.v.seeTop, e.v.seeBottom));
		}
		float PapWetness(RE::StaticFunctionTag*, RE::Actor* a_actor)
		{
			Entry e;
			return Read(a_actor, e) ? e.v.skin : 0.0f;
		}
		float PapClothWetness(RE::StaticFunctionTag*, RE::Actor* a_actor)
		{
			Entry e;
			return Read(a_actor, e) ? e.v.cloth : 0.0f;
		}
		float PapSweat(RE::StaticFunctionTag*, RE::Actor* a_actor)
		{
			Entry e;
			return Read(a_actor, e) ? e.v.sweat : 0.0f;
		}
		float PapHeat(RE::StaticFunctionTag*, RE::Actor* a_actor)
		{
			Entry e;
			return Read(a_actor, e) ? e.v.heat : 0.0f;
		}
	}

	// ---- (12-19) what other mods may make happen (see Api.h)
	namespace
	{
		struct Queued
		{
			Command           c;
			Clock::time_point at;
		};
		struct Lasting
		{
			float             sweat = 0.0f;
			Clock::time_point sweatUntil{};
			bool              suspended = false;
			Clock::time_point suspendUntil{};   // (max: until resumed)
			bool              seeBlocked = false;
		};
		std::mutex                              g_cmdLock;
		std::deque<Queued>                      g_cmds;
		std::unordered_map<RE::FormID, Lasting> g_last;
		std::atomic<bool>                       g_explicit{ false };
		constexpr float                         kKeepSeconds = 10.0f;   // a command for someone not tracked waits this long

		void ResetCommandsImpl()
		{
			std::scoped_lock l(g_cmdLock);
			g_cmds.clear();
			g_last.clear();
		}

		const char* Name(Cmd a_t)
		{
			switch (a_t) {
			case Cmd::Soak: return "soak";
			case Cmd::Dry: return "dry";
			case Cmd::Sweat: return "sweat";
			case Cmd::SweatBurst: return "sweat burst";
			case Cmd::Heat: return "heat";
			case Cmd::Squirt: return "squirt";
			case Cmd::Slick: return "slick";
			case Cmd::Cum: return "cum";
			case Cmd::Suspend: return "suspend";
			case Cmd::BlockSee: return "block see-through";
			}
			return "?";
		}
	}

	void ResetCommands() { ResetCommandsImpl(); }
	void SetExplicit(bool a_installed) { g_explicit.store(a_installed); }

	std::uint32_t ZonesOf(std::string_view a_part, bool* a_ok)
	{
		using namespace wet;
		auto bit = [](int z) { return 1u << z; };
		static const std::pair<const char*, std::uint32_t> kNames[]{
			{ "all", 0 }, { "", 0 }, { "body", 0 },
			{ "head", bit(Hair) | bit(Face) | bit(Neck) }, { "hair", bit(Hair) }, { "face", bit(Face) }, { "neck", bit(Neck) },
			{ "chest", bit(ChestL) | bit(ChestR) | bit(UnderBreast) }, { "breasts", bit(ChestL) | bit(ChestR) | bit(UnderBreast) },
			{ "chestl", bit(ChestL) }, { "chestr", bit(ChestR) }, { "underbreast", bit(UnderBreast) }, { "belly", bit(Belly) },
			{ "top", bit(ChestL) | bit(ChestR) | bit(UnderBreast) | bit(Belly) },
			{ "back", bit(BackUpper) | bit(BackLower) }, { "backupper", bit(BackUpper) }, { "backlower", bit(BackLower) },
			{ "armpits", bit(ArmpitL) | bit(ArmpitR) }, { "armpitl", bit(ArmpitL) }, { "armpitr", bit(ArmpitR) },
			{ "torso", bit(ChestL) | bit(ChestR) | bit(UnderBreast) | bit(Belly) | bit(BackUpper) | bit(BackLower) | bit(ArmpitL) | bit(ArmpitR) },
			{ "hips", bit(Hips) }, { "butt", bit(Butt) }, { "crotch", bit(Crotch) }, { "bottom", bit(Hips) | bit(Butt) | bit(Crotch) },
			{ "arms", bit(UpperArmL) | bit(UpperArmR) | bit(ForearmL) | bit(ForearmR) | bit(HandL) | bit(HandR) },
			{ "upperarml", bit(UpperArmL) }, { "upperarmr", bit(UpperArmR) }, { "forearml", bit(ForearmL) }, { "forearmr", bit(ForearmR) },
			{ "hands", bit(HandL) | bit(HandR) }, { "handl", bit(HandL) }, { "handr", bit(HandR) },
			{ "legs", bit(ThighL) | bit(ThighR) | bit(CalfL) | bit(CalfR) | bit(FootL) | bit(FootR) },
			{ "thighs", bit(ThighL) | bit(ThighR) }, { "thighl", bit(ThighL) }, { "thighr", bit(ThighR) },
			{ "calves", bit(CalfL) | bit(CalfR) }, { "calfl", bit(CalfL) }, { "calfr", bit(CalfR) },
			{ "feet", bit(FootL) | bit(FootR) }, { "footl", bit(FootL) }, { "footr", bit(FootR) },
		};
		std::uint32_t mask = 0;
		bool          ok = true, all = false;
		std::size_t   i = 0;
		while (i <= a_part.size()) {
			std::size_t j = a_part.find_first_of(",;| ", i);
			if (j == std::string_view::npos) {
				j = a_part.size();
			}
			std::string w;
			for (char ch : a_part.substr(i, j - i)) {
				if (ch != '_' && ch != '-') {
					w += static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
				}
			}
			if (!w.empty()) {
				bool found = false;
				for (const auto& [n, m] : kNames) {
					if (w == n) {
						found = true;
						if (m == 0) {
							all = true;
						}
						mask |= m;
						break;
					}
				}
				ok = ok && found;
			}
			i = j + 1;
		}
		if (a_ok) {
			*a_ok = ok;
		}
		return all ? 0u : mask;
	}

	bool Queue(const Command& a_c, std::string* a_why)
	{
		auto refuse = [&](const char* a_text) {
			if (a_why) {
				*a_why = a_text;
			}
			return false;
		};
		if (a_c.actor == 0) {
			return refuse("no actor");
		}
		if ((a_c.type == Cmd::Squirt || a_c.type == Cmd::Cum)) {
			if (!g_explicit.load()) {
				return refuse("needs the explicit add-on");
			}
			// (12-20, API 3) the player, and her female partners while "partnerClimax" is on (main.cpp: anyone else, the log says so)
		}
		if (!std::isfinite(a_c.amount) || !std::isfinite(a_c.seconds)) {
			return refuse("not a number");
		}
		std::scoped_lock l(g_cmdLock);
		const auto now = Clock::now();
		auto&      last = g_last[a_c.actor];
		switch (a_c.type) {
		case Cmd::Sweat:
			last.sweat = std::clamp(a_c.amount, 0.0f, 1.0f);
			last.sweatUntil = now + std::chrono::milliseconds(static_cast<long long>(std::clamp(a_c.seconds, 0.0f, 86400.0f) * 1000.0f));
			return true;
		case Cmd::Suspend:
			last.suspended = a_c.seconds != 0.0f;
			last.suspendUntil = a_c.seconds < 0.0f ? Clock::time_point::max() :
			                                         now + std::chrono::milliseconds(static_cast<long long>(std::min(a_c.seconds, 86400.0f) * 1000.0f));
			return true;
		case Cmd::BlockSee:
			last.seeBlocked = a_c.amount > 0.5f;
			return true;
		default:
			break;
		}
		if (g_cmds.size() >= 256) {
			return refuse("too many waiting");
		}
		g_cmds.push_back({ a_c, now });
		return true;
	}

	std::vector<Command> Take(RE::FormID a_actor)
	{
		std::vector<Command> out;
		std::scoped_lock     l(g_cmdLock);
		const auto           now = Clock::now();
		for (auto it = g_cmds.begin(); it != g_cmds.end();) {
			if (it->c.actor == a_actor) {
				out.push_back(it->c);
				it = g_cmds.erase(it);
			} else if (std::chrono::duration<float>(now - it->at).count() > kKeepSeconds) {
				it = g_cmds.erase(it);   // (someone it does not track)
			} else {
				++it;
			}
		}
		return out;
	}

	float Effort(RE::FormID a_actor)
	{
		std::scoped_lock l(g_cmdLock);
		const auto       it = g_last.find(a_actor);
		if (it == g_last.end() || it->second.sweat <= 0.0f) {
			return 0.0f;
		}
		if (Clock::now() >= it->second.sweatUntil) {
			it->second.sweat = 0.0f;
			return 0.0f;
		}
		return it->second.sweat;
	}

	bool Suspended(RE::FormID a_actor)
	{
		std::scoped_lock l(g_cmdLock);
		const auto       it = g_last.find(a_actor);
		if (it == g_last.end() || !it->second.suspended) {
			return false;
		}
		if (it->second.suspendUntil != Clock::time_point::max() && Clock::now() >= it->second.suspendUntil) {
			it->second.suspended = false;
			return false;
		}
		return true;
	}

	bool SeeBlocked(RE::FormID a_actor)
	{
		if (Suspended(a_actor)) {
			return true;
		}
		std::scoped_lock l(g_cmdLock);
		const auto       it = g_last.find(a_actor);
		return it != g_last.end() && it->second.seeBlocked;
	}

	const char* CommandName(Cmd a_t) { return Name(a_t); }

	namespace
	{
		// ---- the mod events: akActor.SendModEvent("SoakedThrough_Soak", "chest", 0.5) and so on (the sender is the actor)
		struct InEvents final : RE::BSTEventSink<SKSE::ModCallbackEvent>
		{
			RE::BSEventNotifyControl ProcessEvent(const SKSE::ModCallbackEvent* a_event, RE::BSTEventSource<SKSE::ModCallbackEvent>*) override
			{
				if (!a_event || !a_event->eventName.c_str()) {
					return RE::BSEventNotifyControl::kContinue;
				}
				const std::string_view name = a_event->eventName.c_str();
				constexpr std::string_view kPre = "SoakedThrough_";
				if (name.size() <= kPre.size() || name.substr(0, kPre.size()) != kPre) {
					return RE::BSEventNotifyControl::kContinue;
				}
				const std::string_view what = name.substr(kPre.size());
				const auto*            actor = a_event->sender ? a_event->sender->As<RE::Actor>() : nullptr;
				const std::string      str = a_event->strArg.c_str() ? a_event->strArg.c_str() : "";
				const float            num = a_event->numArg;
				Command                c;
				c.actor = actor ? actor->GetFormID() : 0;
				c.amount = num;
				// strArg: "part" or "part;option" (option: skin / cloth for Soak, seconds for Sweat, outside / inside / mouth for Cum,
				// and Cum's giver as a hex form id after a second ';')
				std::string part = str, opt, opt2;
				if (const auto k = str.find(';'); k != std::string::npos) {
					part = str.substr(0, k);
					opt = str.substr(k + 1);
					if (const auto k2 = opt.find(';'); k2 != std::string::npos) {
						opt2 = opt.substr(k2 + 1);
						opt = opt.substr(0, k2);
					}
				}
				auto lower = [](std::string a_s) {
					for (auto& ch : a_s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
					return a_s;
				};
				if (what == "Soak") {
					c.type = Cmd::Soak;
					c.zones = ZonesOf(part);
					const auto o = lower(opt);
					c.where = o == "skin" ? 1 : (o == "cloth" ? 2 : 0);
				} else if (what == "Dry") {
					c.type = Cmd::Dry;
					c.zones = ZonesOf(part);
					if (c.amount <= 0.0f) c.amount = 1.0f;
				} else if (what == "Sweat") {
					c.type = Cmd::Sweat;
					c.seconds = str.empty() ? 30.0f : static_cast<float>(std::atof(str.c_str()));
				} else if (what == "SweatBurst") {
					c.type = Cmd::SweatBurst;
					if (c.amount <= 0.0f) c.amount = 1.0f;
				} else if (what == "Heat") {
					c.type = Cmd::Heat;
				} else if (what == "Squirt") {
					c.type = Cmd::Squirt;
					if (c.amount <= 0.0f) c.amount = 0.8f;
				} else if (what == "Slick") {
					c.type = Cmd::Slick;
					if (c.amount <= 0.0f) c.amount = 0.5f;
				} else if (what == "Cum") {
					c.type = Cmd::Cum;
					const auto o = lower(part);
					c.where = o == "inside" ? 1 : (o == "mouth" ? 2 : 0);
					if (!opt.empty()) c.from = static_cast<RE::FormID>(std::strtoul(opt.c_str(), nullptr, 16));
				} else if (what == "Suspend") {
					c.type = Cmd::Suspend;
					c.seconds = num;
				} else if (what == "Resume") {
					c.type = Cmd::Suspend;
					c.seconds = 0.0f;
				} else if (what == "BlockSeeThrough") {
					c.type = Cmd::BlockSee;
				} else {
					return RE::BSEventNotifyControl::kContinue;
				}
				std::string why;
				if (!Queue(c, &why)) {
					SKSE::log::info("mod event {} refused: {}", name, why);
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};
		InEvents g_inEvents;

		// ---- Papyrus (WetAndSweat.psc): true when taken (it acts at the actor's next step, if Soaked Through tracks it)
		bool PapQueue(Command a_c, RE::Actor* a_actor)
		{
			if (!a_actor) {
				return false;
			}
			a_c.actor = a_actor->GetFormID();
			return Queue(a_c);
		}
		bool PapSoak(RE::StaticFunctionTag*, RE::Actor* a_actor, float a_amount, RE::BSFixedString a_part, std::int32_t a_where)
		{
			bool ok = true;
			Command c{ Cmd::Soak };
			c.amount = a_amount;
			c.zones = ZonesOf(a_part.c_str() ? a_part.c_str() : "", &ok);
			c.where = a_where;
			return ok && PapQueue(c, a_actor);
		}
		bool PapDry(RE::StaticFunctionTag*, RE::Actor* a_actor, float a_amount, RE::BSFixedString a_part)
		{
			bool ok = true;
			Command c{ Cmd::Dry };
			c.amount = a_amount;
			c.zones = ZonesOf(a_part.c_str() ? a_part.c_str() : "", &ok);
			return ok && PapQueue(c, a_actor);
		}
		bool PapAddSweat(RE::StaticFunctionTag*, RE::Actor* a_actor, float a_strength, float a_seconds)
		{
			Command c{ Cmd::Sweat };
			c.amount = a_strength;
			c.seconds = a_seconds;
			return PapQueue(c, a_actor);
		}
		bool PapSweatBurst(RE::StaticFunctionTag*, RE::Actor* a_actor, float a_amount)
		{
			Command c{ Cmd::SweatBurst };
			c.amount = a_amount;
			return PapQueue(c, a_actor);
		}
		bool PapHeat2(RE::StaticFunctionTag*, RE::Actor* a_actor, float a_amount)
		{
			Command c{ Cmd::Heat };
			c.amount = a_amount;
			return PapQueue(c, a_actor);
		}
		bool PapSquirt(RE::StaticFunctionTag*, RE::Actor* a_actor, float a_arousal)
		{
			Command c{ Cmd::Squirt };
			c.amount = a_arousal;
			return PapQueue(c, a_actor);
		}
		bool PapSlick(RE::StaticFunctionTag*, RE::Actor* a_actor, float a_amount)
		{
			Command c{ Cmd::Slick };
			c.amount = a_amount;
			return PapQueue(c, a_actor);
		}
		bool PapCum(RE::StaticFunctionTag*, RE::Actor* a_target, RE::Actor* a_from, float a_ml, std::int32_t a_where)
		{
			Command c{ Cmd::Cum };
			c.amount = a_ml;
			c.where = a_where;
			c.from = a_from ? a_from->GetFormID() : 0;
			return PapQueue(c, a_target);
		}
		bool PapSuspend(RE::StaticFunctionTag*, RE::Actor* a_actor, float a_seconds)
		{
			Command c{ Cmd::Suspend };
			c.seconds = a_seconds;
			return PapQueue(c, a_actor);
		}
		bool PapResume(RE::StaticFunctionTag*, RE::Actor* a_actor)
		{
			Command c{ Cmd::Suspend };
			c.seconds = 0.0f;
			return PapQueue(c, a_actor);
		}
		bool PapBlockSee(RE::StaticFunctionTag*, RE::Actor* a_actor, bool a_block)
		{
			Command c{ Cmd::BlockSee };
			c.amount = a_block ? 1.0f : 0.0f;
			return PapQueue(c, a_actor);
		}
	}

	void InstallEvents()
	{
		if (auto source = SKSE::GetModCallbackEventSource()) {
			source->AddEventSink(&g_inEvents);
		}
	}

	void Publish(RE::FormID a_actor, const Values& a_v)
	{
		std::unique_lock l(g_lock);
		g_map[a_actor].v = a_v;
	}

	void Reset()
	{
		{
			std::unique_lock l(g_lock);
			g_map.clear();
		}
		ResetCommands();   // (12-19) and what other mods asked for in the last game
	}

	void Forget(RE::FormID a_actor)
	{
		std::unique_lock l(g_lock);
		g_map.erase(a_actor);
	}

	void Squirted(RE::Actor* a_her, float a_amount)
	{
		if (!a_her) {
			return;
		}
		{
			std::unique_lock l(g_lock);
			auto& e = g_map[a_her->GetFormID()];
			e.squirted = Clock::now();
			e.hasSquirted = true;
		}
		Send("WetSweat_Squirt", "", a_amount, a_her);
	}

	void SplashedOn(RE::Actor* a_who, RE::Actor* a_her, float a_water)
	{
		if (!a_who) {
			return;
		}
		{
			std::unique_lock l(g_lock);
			auto& e = g_map[a_who->GetFormID()];
			e.splashed = Clock::now();
			e.hasSplashed = true;
		}
		const auto her = a_her ? std::format("{:08X}", a_her->GetFormID()) : std::string();
		Send("WetSweat_SplashedOn", her.c_str(), a_water, a_who);
	}

	void SeeThrough(RE::Actor* a_actor, bool a_on, float a_amount)
	{
		Send("WetSweat_SeeThrough", a_on ? "on" : "off", a_amount, a_actor);
	}

	bool RegisterPapyrus(RE::BSScript::IVirtualMachine* a_vm)
	{
		if (!a_vm) {
			return false;
		}
		a_vm->RegisterFunction("GetApiVersion", "WetAndSweat", PapApiVersion, true);
		a_vm->RegisterFunction("GetSeeThrough", "WetAndSweat", PapSeeThrough, true);
		a_vm->RegisterFunction("GetWetness", "WetAndSweat", PapWetness, true);
		a_vm->RegisterFunction("GetClothWetness", "WetAndSweat", PapClothWetness, true);
		a_vm->RegisterFunction("GetSweat", "WetAndSweat", PapSweat, true);
		a_vm->RegisterFunction("GetHeat", "WetAndSweat", PapHeat, true);
		// (12-19) what other mods may make happen
		a_vm->RegisterFunction("Soak", "WetAndSweat", PapSoak);
		a_vm->RegisterFunction("Dry", "WetAndSweat", PapDry);
		a_vm->RegisterFunction("AddSweat", "WetAndSweat", PapAddSweat);
		a_vm->RegisterFunction("SweatBurst", "WetAndSweat", PapSweatBurst);
		a_vm->RegisterFunction("AddHeat", "WetAndSweat", PapHeat2);
		a_vm->RegisterFunction("Squirt", "WetAndSweat", PapSquirt);
		a_vm->RegisterFunction("AddSlick", "WetAndSweat", PapSlick);
		a_vm->RegisterFunction("Cum", "WetAndSweat", PapCum);
		a_vm->RegisterFunction("Suspend", "WetAndSweat", PapSuspend);
		a_vm->RegisterFunction("Resume", "WetAndSweat", PapResume);
		a_vm->RegisterFunction("BlockSeeThrough", "WetAndSweat", PapBlockSee);
		return true;
	}
}

extern "C" __declspec(dllexport) bool WetSweat_GetState(void* a_actor, WetSweatState* a_out)
{
	if (!a_actor || !a_out || a_out->size < offsetof(WetSweatState, splashedAgo) + sizeof(float)) {
		return false;
	}
	// (the actor must still be a live form: a stale pointer from the caller is its own business, as with SLA_GetArousal)
	const auto actor = static_cast<RE::Actor*>(a_actor);
	wetapi::Values v;
	float          squirtAgo = -1.0f, splashedAgo = -1.0f;
	{
		std::shared_lock l(wetapi::g_lock);
		const auto it = wetapi::g_map.find(actor->GetFormID());
		if (it == wetapi::g_map.end()) {
			return false;
		}
		v = it->second.v;
		squirtAgo = wetapi::Ago(it->second.hasSquirted, it->second.squirted);
		splashedAgo = wetapi::Ago(it->second.hasSplashed, it->second.splashed);
	}
	a_out->version = 1;
	a_out->seeTop = v.seeTop;
	a_out->seeBottom = v.seeBottom;
	a_out->skin = v.skin;
	a_out->cloth = v.cloth;
	a_out->sweat = v.sweat;
	a_out->heat = v.heat;
	a_out->squirtAgo = squirtAgo;
	a_out->splashedAgo = splashedAgo;
	return true;
}

// (12-19) the commands for SKSE plugins (WetAndSweatAPI.h: WetAndSweat::Command and its helpers). 1 taken, 0 refused.
extern "C" __declspec(dllexport) std::int32_t WetSweat_Command(void* a_actor, const WetSweatCommand* a_cmd)
{
	if (!a_actor || !a_cmd || a_cmd->size < offsetof(WetSweatCommand, part) + sizeof(a_cmd->part)) {
		return 0;
	}
	const auto       actor = static_cast<RE::Actor*>(a_actor);
	wetapi::Command  c;
	c.type = static_cast<wetapi::Cmd>(a_cmd->type);
	if (a_cmd->type < 1 || a_cmd->type > 10) {
		return 0;
	}
	c.actor = actor->GetFormID();
	c.amount = a_cmd->amount;
	c.seconds = a_cmd->seconds;
	c.where = a_cmd->where;
	c.zones = a_cmd->zones;
	c.from = a_cmd->from ? static_cast<RE::Actor*>(a_cmd->from)->GetFormID() : 0;
	if (a_cmd->part && *a_cmd->part) {
		bool ok = true;
		c.zones = wetapi::ZonesOf(a_cmd->part, &ok);
		if (!ok) {
			return 0;
		}
	}
	return wetapi::Queue(c) ? 1 : 0;
}
