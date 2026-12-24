// Monk Cloth Armor VR
// SPDX-License-Identifier: GPL-3.0-or-later
//
// While the player has Realm of Lorkhan's "Class: Monk" perk, everything they wear counts as cloth:
//   * WornHasKeyword / WornApparelHasKeywordCount (the condition functions every perk, ability and
//     magic effect uses to ask "what is this actor wearing?") report clothing instead of light or
//     heavy armor;
//   * worn pieces add nothing to the armor rating, including the hidden per-piece bonus.
// The armor records themselves are never changed, so NPCs in the same gear are unaffected and
// nothing is written to the save.

#include "Detour.h"

namespace
{
    constexpr auto kMonkPlugin = "Realm of Lorkhan - Custom Alternate Start - Choose your own adventure.esp"sv;
    constexpr RE::FormID kMonkPerk = 0x137B50;

    using Condition_t = bool(RE::TESObjectREFR*, void*, void*, double&);

    enum class Rule : std::uint8_t
    {
        kHide,      // armor-only keyword: never worn
        kClothing,  // ArmorClothing: also true for every light / heavy piece
        kBody,      // clothing slot keywords: also true for the matching armor slot
        kHands,
        kFeet,
        kHead
    };

    RE::BGSPerk* g_perk = nullptr;
    std::unordered_map<const void*, Rule> g_rules;  // filled once at data load, read-only afterwards
    std::atomic_bool g_ready{ false };

    void *g_light = nullptr, *g_heavy = nullptr, *g_cuirass = nullptr, *g_gauntlets = nullptr,
         *g_boots = nullptr, *g_helmet = nullptr;

    Condition_t* g_origWorn = nullptr;
    Condition_t* g_origCount = nullptr;

    // ---- is the player a monk right now? (asked again at most every 250 ms) ----
    std::atomic<std::int64_t> g_nextCheck{ 0 };
    std::atomic_bool g_monk{ false };

    std::int64_t NowMs()
    {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    bool IsMonkPlayer(const RE::TESObjectREFR* a_ref)
    {
        if (!a_ref || !g_ready.load(std::memory_order_acquire)) return false;
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player || a_ref != player) return false;

        const auto now = NowMs();
        auto next = g_nextCheck.load();
        if (now >= next && g_nextCheck.compare_exchange_strong(next, now + 250)) {
            const bool has = player->HasPerk(g_perk);
            if (g_monk.exchange(has) != has) {
                SKSE::log::info("Monk perk is now {}", has ? "ACTIVE: worn armor counts as cloth" : "inactive: worn armor is normal");
                // The game caches the armor rating until the gear or the armor skill changes.
                if (auto* tasks = SKSE::GetTaskInterface()) {
                    tasks->AddTask([] {
                        if (auto* pc = RE::PlayerCharacter::GetSingleton()) pc->OnArmorActorValueChanged();
                    });
                }
            }
        }
        return g_monk.load();
    }

    double Ask(Condition_t* a_fn, RE::TESObjectREFR* a_ref, void* a_keyword)
    {
        double r = 0.0;
        if (a_keyword) a_fn(a_ref, a_keyword, nullptr, r);
        return r;
    }

    // What the player "wears" as far as this keyword goes. a_real is the unmodified answer.
    double AsCloth(Condition_t* a_fn, RE::TESObjectREFR* a_ref, Rule a_rule, double a_real)
    {
        switch (a_rule) {
        case Rule::kHide: return 0.0;
        case Rule::kClothing: return a_real + Ask(a_fn, a_ref, g_light) + Ask(a_fn, a_ref, g_heavy);
        case Rule::kBody: return a_real + Ask(a_fn, a_ref, g_cuirass);
        case Rule::kHands: return a_real + Ask(a_fn, a_ref, g_gauntlets);
        case Rule::kFeet: return a_real + Ask(a_fn, a_ref, g_boots);
        case Rule::kHead: return a_real + Ask(a_fn, a_ref, g_helmet);
        }
        return a_real;
    }

    void LogFirst(std::atomic_bool& a_flag, const char* a_what)
    {
        if (!a_flag.exchange(true)) SKSE::log::info("working: first {} answered as cloth", a_what);
    }

    std::atomic_bool g_saidWorn{ false }, g_saidCount{ false }, g_saidRating{ false };

    bool WornHasKeyword(RE::TESObjectREFR* a_ref, void* a_keyword, void* a_unused, double& a_result)
    {
        const bool ok = g_origWorn(a_ref, a_keyword, a_unused, a_result);
        if (IsMonkPlayer(a_ref)) {
            if (const auto it = g_rules.find(a_keyword); it != g_rules.end()) {
                a_result = AsCloth(g_origWorn, a_ref, it->second, a_result) != 0.0 ? 1.0 : 0.0;
                LogFirst(g_saidWorn, "WornHasKeyword check");
            }
        }
        return ok;
    }

    bool WornApparelHasKeywordCount(RE::TESObjectREFR* a_ref, void* a_keyword, void* a_unused, double& a_result)
    {
        const bool ok = g_origCount(a_ref, a_keyword, a_unused, a_result);
        if (IsMonkPlayer(a_ref)) {
            if (const auto it = g_rules.find(a_keyword); it != g_rules.end()) {
                a_result = AsCloth(g_origCount, a_ref, it->second, a_result);
                LogFirst(g_saidCount, "WornApparelHasKeywordCount check");
            }
        }
        return ok;
    }

    // ---- armor rating: skip the player's worn armor pieces while the game adds them up ----
    template <int N>
    struct RatingHook
    {
        static RE::BSContainer::ForEachResult Visit(RE::ArmorRatingVisitorBase* a_this, RE::InventoryEntryData* a_entry)
        {
            if (a_entry && a_entry->object && a_entry->object->Is(RE::FormType::Armor) && IsMonkPlayer(a_this->actor)) {
                LogFirst(g_saidRating, "worn piece in the armor rating");
                return RE::BSContainer::ForEachResult::kContinue;
            }
            return func(a_this, a_entry);
        }
        static inline REL::Relocation<decltype(Visit)> func;
    };

    // The class name the compiler stored next to a virtual table ("" if it does not look like one).
    std::string_view VtableClass(std::uintptr_t a_vtbl)
    {
        const auto base = REL::Module::get().base();
        const auto col = *reinterpret_cast<const std::uintptr_t*>(a_vtbl - 8);
        if (col <= base || col - base > 0x4000000) return ""sv;
        const auto type = *reinterpret_cast<const std::uint32_t*>(col + 0x0C);
        if (type == 0 || type > 0x4000000) return ""sv;
        return reinterpret_cast<const char*>(base + type + 0x10);
    }

    template <int N>
    void HookRating(REL::VariantID a_id, std::string_view a_class)
    {
        REL::Relocation<std::uintptr_t> vtbl{ a_id };
        const auto found = VtableClass(vtbl.address());
        if (found.find(a_class) == std::string_view::npos) {
            SKSE::log::error("armor rating: expected {} but found '{}'; not hooked", a_class, found);
            return;
        }
        RatingHook<N>::func = vtbl.write_vfunc(1, RatingHook<N>::Visit);
        SKSE::log::info("armor rating: hooked {}", found);
    }

    Condition_t* HookCondition(const char* a_name, Condition_t* a_hook)
    {
        auto* cmd = RE::SCRIPT_FUNCTION::LocateScriptCommand(a_name);
        if (!cmd || !cmd->conditionFunction) {
            SKSE::log::error("{}: condition function not found; not hooked", a_name);
            return nullptr;
        }
        const auto target = reinterpret_cast<std::uintptr_t>(cmd->conditionFunction);
        std::string why;
        if (const auto orig = detour::Install(target, reinterpret_cast<std::uintptr_t>(a_hook), why)) {
            SKSE::log::info("{}: hooked at SkyrimVR.exe+{:#x} ({})", a_name, target - REL::Module::get().base(), why);
            return reinterpret_cast<Condition_t*>(orig);
        }
        // Not patchable at its entry: replace it in the game's command table instead.
        auto* orig = cmd->conditionFunction;
        REL::safe_write(reinterpret_cast<std::uintptr_t>(&cmd->conditionFunction), reinterpret_cast<std::uintptr_t>(a_hook));
        SKSE::log::info("{}: hooked through the command table ({})", a_name, why);
        return orig;
    }

    bool IEquals(std::string_view a, std::string_view b)
    {
        return a.size() == b.size() && _strnicmp(a.data(), b.data(), a.size()) == 0;
    }

    bool IContains(std::string_view a, std::string_view b)
    {
        for (std::size_t i = 0; i + b.size() <= a.size(); ++i)
            if (_strnicmp(a.data() + i, b.data(), b.size()) == 0) return true;
        return false;
    }

    void ReadKeywords(RE::TESDataHandler* a_data)
    {
        struct Named { const char* name; Rule rule; void** slot; };
        const Named named[] = {
            { "ArmorLight", Rule::kHide, &g_light },
            { "ArmorHeavy", Rule::kHide, &g_heavy },
            { "ArmorCuirass", Rule::kHide, &g_cuirass },
            { "ArmorGauntlets", Rule::kHide, &g_gauntlets },
            { "ArmorBoots", Rule::kHide, &g_boots },
            { "ArmorHelmet", Rule::kHide, &g_helmet },
            // the armor overhauls' own "light / heavy chest piece" tags
            { "MAG_LightArmorChest", Rule::kHide, nullptr },
            { "MAG_HeavyArmorChest", Rule::kHide, nullptr },
            { "MAG_ArmorChestLight", Rule::kHide, nullptr },
            { "MAG_ArmorChestHeavy", Rule::kHide, nullptr },
            { "ArmorClothing", Rule::kClothing, nullptr },
            { "ClothingBody", Rule::kBody, nullptr },
            { "ClothingHands", Rule::kHands, nullptr },
            { "ClothingFeet", Rule::kFeet, nullptr },
            { "ClothingHead", Rule::kHead, nullptr },
        };
        std::size_t materials = 0, matched = 0;
        for (auto* kw : a_data->GetFormArray<RE::BGSKeyword>()) {
            if (!kw) continue;
            const std::string_view id{ kw->formEditorID.c_str() ? kw->formEditorID.c_str() : "" };
            if (id.empty()) continue;
            bool done = false;
            for (const auto& n : named) {
                if (IEquals(id, n.name)) {
                    g_rules.emplace(kw, n.rule);
                    if (n.slot && !*n.slot) *n.slot = kw;
                    ++matched;
                    done = true;
                    break;
                }
            }
            // ArmorMaterialSteel, DLC2ArmorMaterialChitinLight, ...: cloth has no armor material.
            if (!done && IContains(id, "ArmorMaterial")) {
                g_rules.emplace(kw, Rule::kHide);
                ++materials;
            }
        }
        SKSE::log::info("keywords: {} armor / clothing, {} armor materials", matched, materials);
        if (!g_light || !g_heavy) SKSE::log::error("ArmorLight / ArmorHeavy keyword missing");
    }

    void OnMessage(SKSE::MessagingInterface::Message* a_msg)
    {
        switch (a_msg->type) {
        case SKSE::MessagingInterface::kDataLoaded:
            {
                auto* data = RE::TESDataHandler::GetSingleton();
                g_perk = data ? data->LookupForm<RE::BGSPerk>(kMonkPerk, kMonkPlugin) : nullptr;
                if (!g_perk) {
                    SKSE::log::error("Class: Monk perk not found (is Realm of Lorkhan enabled?); doing nothing");
                    return;
                }
                SKSE::log::info("perk: {} [{:08X}]", g_perk->GetName(), g_perk->GetFormID());
                ReadKeywords(data);
                g_ready.store(true, std::memory_order_release);
                break;
            }
        case SKSE::MessagingInterface::kPostLoadGame:
        case SKSE::MessagingInterface::kNewGame:
            g_nextCheck = 0;
            break;
        default:
            break;
        }
    }

    void SetupLog()
    {
        auto dir = SKSE::log::log_directory();
        if (!dir) return;
        auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>((*dir / "MonkClothArmorVR.log").string(), true);
        auto log = std::make_shared<spdlog::logger>("global", std::move(sink));
        log->set_level(spdlog::level::info);
        log->flush_on(spdlog::level::info);
        log->set_pattern("[%H:%M:%S.%e] [%l] %v");
        spdlog::set_default_logger(std::move(log));
    }
}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
    SKSE::Init(a_skse, false);
    SetupLog();
    SKSE::log::info("MonkClothArmorVR 1.0.0");
    if (!REL::Module::IsVR()) {
        SKSE::log::error("this build is for Skyrim VR only");
        return false;
    }

    SKSE::AllocTrampoline(256);
    // The hooks do nothing until the perk and the keywords are known (g_ready).
    g_origWorn = HookCondition("WornHasKeyword", WornHasKeyword);
    g_origCount = HookCondition("WornApparelHasKeywordCount", WornApparelHasKeywordCount);
    HookRating<0>(RE::VTABLE___ArmorRatingVisitor[0], "ArmorRatingVisitor@");
    HookRating<1>(RE::VTABLE___ArmorRatingVisitorBase[0], "ArmorRatingVisitorBase@");

    SKSE::GetMessagingInterface()->RegisterListener(OnMessage);
    return true;
}
