#include "PCH.h"

#include "Detour.h"
#include "HiggsAPI.h"
#include "Win.h"

#include <intrin.h>

// HolsterThrowables 2
// Molotovs, caltrop pouches and a single-use crossbow sentry, in five metal tiers, drawn from VRIK holsters
// into the off (left) hand and thrown with HIGGS. The crossbow stays equipped the whole time.
//
//  * Holsters: you put each item in a VRIK holster yourself (unlock holsters, equip it from the inventory,
//    holster it). The first time VRIK draws it, this plugin learns where that holster is on your body.
//    From then on, gripping that spot with an empty off hand gives you one, crossbow out or not
//    (VRIK itself refuses to draw a left-hand item while a crossbow is out).
//  * Nothing is equipped: one item is taken from the inventory and HIGGS holds it in the off hand.
//    Let go of grip to throw. Letting go of it back at its holster puts it away.
//  * Tiers (Iron, Steel, Dwarven, Orichalcum, Ebony) are crafted at a forge from ingots only; each tier hits
//    harder and lasts longer (multipliers in the INI).
//  * Molotov: burst plus burning pool. Caltrops: scattered caltrops that wound and slow. Sentry: unfolds
//    where it lands and shoots hostile actors until its bolts or time run out.
//  * All damage is cast by the player on the victims, so aggro, kills and crime work as usual.

namespace
{
    constexpr auto kVersion = "2.2.0";
    constexpr auto kPluginName = "holsterthrowables.esp";
    const std::filesystem::path kIniPath{ "Data/SKSE/Plugins/HolsterThrowables.ini" };

    constexpr std::uint64_t kGripBit = 1ull << 2;      // k_EButton_Grip
    constexpr std::uint64_t kTriggerBit = 1ull << 33;  // k_EButton_SteamVR_Trigger
    constexpr float         kHavokToGame = 69.9912f;
    constexpr float         kPi = 3.14159265f;
    constexpr int           kTiers = 5;
    constexpr int           kKinds = 3;
    const char*             kTierNames[kTiers] = { "Iron", "Steel", "Dwarven", "Orichalcum", "Ebony" };
    const char*             kKindNames[kKinds] = { "Molotov", "Caltrop", "Sentry" };

    // object IDs inside HolsterThrowables.esp (see tools/make_esp.py)
    constexpr std::uint32_t kWeaponIds[kKinds][kTiers] = {
        { 0x800, 0x840, 0x841, 0x842, 0x843 },  // molotov
        { 0x801, 0x844, 0x845, 0x846, 0x847 },  // caltrop pouch
        { 0x802, 0x848, 0x849, 0x84A, 0x84B },  // folded sentry
    };
    constexpr std::uint32_t kBoltSpellIds[kTiers] = { 0x823, 0x850, 0x851, 0x852, 0x853 };
    constexpr std::uint32_t kPoolIds[kTiers] = { 0x826, 0x854, 0x855, 0x856, 0x857 };
    constexpr std::uint32_t kFlameIds[kTiers] = { 0x827, 0x858, 0x859, 0x85A, 0x85B };
    enum LocalID : std::uint32_t
    {
        kCaltropActi = 0x806,
        kSentryActi = 0x807,
        kSpellBurst = 0x820,
        kSpellBurn = 0x821,
        kSpellCaltrop = 0x822,
        kExplosion = 0x825,
        kArtRagFire = 0x828,
        kMcmQuest = 0x880,
    };

    HiggsPluginAPI::IHiggsInterface001* g_higgs = nullptr;
    using Clock = std::chrono::steady_clock;

    // ---------------------------------------------------------------- OpenVR / SKSEVR types
    struct VRControllerAxis
    {
        float x, y;
    };
    struct VRControllerState
    {
        std::uint32_t    unPacketNum;
        std::uint64_t    ulButtonPressed;  // +0x08
        std::uint64_t    ulButtonTouched;  // +0x10
        VRControllerAxis rAxis[5];         // +0x18
    };
    static_assert(offsetof(VRControllerState, ulButtonPressed) == 0x8);

    using ControllerStateCallback = bool (*)(std::uint32_t, const VRControllerState*, std::uint32_t, VRControllerState*);

    struct SKSEVRInterface
    {
        std::uint32_t interfaceVersion;
        void*         unk08;
        void*         unk10;
        void (*RegisterForControllerState)(SKSE::PluginHandle, std::int32_t, ControllerStateCallback);  // +0x18
        void (*RegisterForPoses)(SKSE::PluginHandle, std::int32_t, void*);                               // +0x20
    };
    static_assert(offsetof(SKSEVRInterface, RegisterForControllerState) == 0x18);
    constexpr std::uint32_t  kInterface_VR = 16;
    constexpr std::uintptr_t kBSOpenVROffset = 0x2FEB9B0;  // BSOpenVR*; +0x208 = vr::IVRSystem*

    // ---------------------------------------------------------------- settings
    struct Settings
    {
        bool  enabled = true;
        bool  logging = true;
        bool  leftHandedMode = false;
        bool  starterKit = true;
        bool  allowHiggsOffhandGrab = true;
        bool  hurtPlayer = false;
        bool  hurtAllies = false;
        // holsters
        bool         holsterGrip = true;
        bool         learnHolster = true;
        float        holsterRadius = 15.0f;
        bool         sheathOnRelease = true;
        bool         haptics = true;
        float        hapticStrength = 0.08f;
        bool         spotKnown[kKinds]{};
        RE::NiPoint3 spot[kKinds]{};  // (right, forward, up) from the pelvis
        int          spotTier[kKinds]{};  // 1-5: tier you holstered there; 0: best you carry
        int          spotSlot[kKinds]{};  // 0: learned spot, 1-14: that VRIK holster slot, 15: no holster
        // tiers
        float power[kTiers] = { 1.0f, 1.4f, 1.9f, 2.5f, 3.2f };
        float size[kTiers] = { 1.0f, 1.1f, 1.2f, 1.3f, 1.45f };
        float lasts[kTiers] = { 1.0f, 1.2f, 1.4f, 1.6f, 1.8f };
        float fireRate[kTiers] = { 1.0f, 1.1f, 1.2f, 1.35f, 1.5f };
        // molotov
        float molotovBreakSpeed = 380.0f;
        float molotovBurst = 30.0f;
        float molotovBurn = 8.0f;
        float molotovRadius = 170.0f;
        float molotovDuration = 10.0f;
        bool  molotovLit = true;
        // caltrops
        int   caltropCount = 14;
        float caltropRadius = 110.0f;
        float caltropDamage = 10.0f;
        float caltropSlow = 50.0f;
        float caltropDuration = 90.0f;
        // sentry
        float sentryDamage = 18.0f;
        float sentryDamagePerLevel = 0.6f;
        float sentryInterval = 1.4f;
        int   sentryBolts = 25;
        float sentryDuration = 60.0f;
        float sentryRange = 2000.0f;
        // Ordinator's Lockpicking (bear trap) perks
        bool  ordinator = true;
        float teeth[3] = { 1.0f, 0.5f, 0.2f };  // molotov burst, caltrop step, sentry bolt: share of a bear trap's teeth damage
        int   dragonsTeeth = -1;                 // -1: the effect of the bear trap you placed last; 0 none, 1-6 fixed
        int   dragonsTeethDefault = 1;           // until you place one: Poison
    } g_settings;

    const char* kTeethNames[7] = { "none", "poison", "drainmagicka", "drainstamina", "slow", "banish", "turnundead" };
    int         TeethFromText(const std::string& a_text, int a_fallback)
    {
        const auto t = [&] {
            std::string x;
            for (char c : a_text)
                if (!std::isspace(static_cast<unsigned char>(c))) x += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return x;
        }();
        if (t == "last" || t == "lastbeartrap") return -1;
        for (int i = 0; i < 7; ++i)
            if (t == kTeethNames[i] || t == std::to_string(i)) return i;
        return a_fallback;
    }

    const char* kSpotKeys[kKinds] = { "molotovholster", "caltropholster", "sentryholster" };
    const char* kSpotTierKeys[kKinds] = { "molotovholstertier", "caltropholstertier", "sentryholstertier" };
    const char* kSpotSlotKeys[kKinds] = { "molotovslot", "caltropslot", "sentryslot" };
    constexpr int kSlotOff = 15;
    const char*   kSlotNames[16] = { "Learned spot", "Left Hip", "Right Hip", "Left Thigh", "Right Thigh", "Left Calf", "Right Calf", "Left Upper Arm",
          "Right Upper Arm", "Left Forearm", "Right Forearm", "Left Shoulder", "Right Shoulder", "Stomach", "Chest", "No holster" };

    std::string Trim(std::string s)
    {
        auto ws = [](unsigned char c) { return std::isspace(c); };
        s.erase(s.begin(), std::find_if_not(s.begin(), s.end(), ws));
        s.erase(std::find_if_not(s.rbegin(), s.rend(), ws).base(), s.end());
        return s;
    }

    std::string Lower(std::string s)
    {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return s;
    }

    std::vector<float> Floats(const std::string& a_text)
    {
        std::vector<float> out;
        std::stringstream  ss(a_text);
        std::string        part;
        while (std::getline(ss, part, ',')) {
            part = Trim(part);
            char*       end = nullptr;
            const float f = std::strtof(part.c_str(), &end);
            if (part.empty() || end == part.c_str() || !std::isfinite(f)) return {};
            out.push_back(f);
        }
        return out;
    }

    void LoadSettings()
    {
        Settings s;
        std::map<std::string, std::string> ini;
        std::ifstream in(kIniPath);
        if (!in) logger::warn("Could not read {}, using defaults", kIniPath.string());
        std::string line;
        while (in && std::getline(in, line)) {
            if (auto c = line.find_first_of(";#"); c != std::string::npos) line.erase(c);
            auto eq = line.find('=');
            if (eq == std::string::npos) continue;
            ini[Lower(Trim(line.substr(0, eq)))] = Trim(line.substr(eq + 1));
        }
        auto B = [&](const char* k, bool& v) {
            if (auto it = ini.find(k); it != ini.end() && !it->second.empty()) v = it->second == "1" || Lower(it->second) == "true";
        };
        auto F = [&](const char* k, float& v, float lo, float hi) {
            if (auto it = ini.find(k); it != ini.end()) {
                char*       end = nullptr;
                const float f = std::strtof(it->second.c_str(), &end);
                if (end != it->second.c_str() && std::isfinite(f)) v = std::clamp(f, lo, hi);
            }
        };
        auto I = [&](const char* k, int& v, int lo, int hi) {
            float f = static_cast<float>(v);
            F(k, f, static_cast<float>(lo), static_cast<float>(hi));
            v = static_cast<int>(f);
        };
        auto T = [&](const char* k, float (&v)[kTiers], float lo, float hi) {
            if (auto it = ini.find(k); it != ini.end()) {
                auto list = Floats(it->second);
                if (list.size() == kTiers) {
                    for (int i = 0; i < kTiers; ++i) v[i] = std::clamp(list[i], lo, hi);
                } else if (!it->second.empty()) {
                    logger::warn("{} needs five numbers (one per tier); using the defaults", k);
                }
            }
        };
        B("enabled", s.enabled);
        B("logging", s.logging);
        B("lefthandedmode", s.leftHandedMode);
        B("starterkit", s.starterKit);
        B("allowhiggsoffhandgrab", s.allowHiggsOffhandGrab);
        B("hurtplayer", s.hurtPlayer);
        B("hurtallies", s.hurtAllies);
        B("holstergrip", s.holsterGrip);
        B("learnholsterfromvrik", s.learnHolster);
        F("holsterradius", s.holsterRadius, 5, 60);
        B("sheathonrelease", s.sheathOnRelease);
        B("haptics", s.haptics);
        F("hapticstrength", s.hapticStrength, 0, 1);
        for (int k = 0; k < kKinds; ++k) {
            if (auto it = ini.find(kSpotKeys[k]); it != ini.end()) {
                auto v = Floats(it->second);
                if (v.size() == 3) {
                    s.spot[k] = { v[0], v[1], v[2] };
                    s.spotKnown[k] = true;
                }
            }
            I(kSpotTierKeys[k], s.spotTier[k], 0, kTiers);
            I(kSpotSlotKeys[k], s.spotSlot[k], 0, kSlotOff);
        }
        T("power", s.power, 0.1f, 20);
        T("size", s.size, 0.3f, 4);
        T("lastslonger", s.lasts, 0.2f, 10);
        T("firerate", s.fireRate, 0.2f, 10);
        F("molotovbreakspeed", s.molotovBreakSpeed, 50, 3000);
        F("molotovburstdamage", s.molotovBurst, 0, 5000);
        F("molotovburndamage", s.molotovBurn, 0, 5000);
        F("molotovradius", s.molotovRadius, 40, 600);
        F("molotovduration", s.molotovDuration, 1, 60);
        B("molotovlit", s.molotovLit);
        I("caltropcount", s.caltropCount, 1, 40);
        F("caltropradius", s.caltropRadius, 30, 400);
        F("caltropdamage", s.caltropDamage, 0, 5000);
        F("caltropslow", s.caltropSlow, 0, 95);
        F("caltropduration", s.caltropDuration, 5, 600);
        F("sentrydamage", s.sentryDamage, 0, 5000);
        F("sentrydamageperlevel", s.sentryDamagePerLevel, 0, 100);
        F("sentryinterval", s.sentryInterval, 0.3f, 20);
        I("sentrybolts", s.sentryBolts, 1, 500);
        F("sentryduration", s.sentryDuration, 5, 600);
        F("sentryrange", s.sentryRange, 200, 5000);
        B("ordinatorperks", s.ordinator);
        F("teethmolotov", s.teeth[0], 0, 10);
        F("teethcaltrops", s.teeth[1], 0, 10);
        F("teethsentry", s.teeth[2], 0, 10);
        if (auto it = ini.find("dragonsteeth"); it != ini.end() && !it->second.empty()) s.dragonsTeeth = TeethFromText(it->second, -1);
        if (auto it = ini.find("dragonsteethdefault"); it != ini.end() && !it->second.empty()) s.dragonsTeethDefault = std::max(0, TeethFromText(it->second, 1));
        g_settings = s;
        for (int k = 0; k < kKinds; ++k) {
            if (s.spotSlot[k] > 0)
                logger::info("{} holster: VRIK slot {} ({})", kKindNames[k], s.spotSlot[k], kSlotNames[s.spotSlot[k]]);
            else if (s.spotKnown[k])
                logger::info("{} holster: right {:.1f}, forward {:.1f}, up {:.1f}, tier {}", kKindNames[k], s.spot[k].x, s.spot[k].y, s.spot[k].z,
                    s.spotTier[k] ? kTierNames[s.spotTier[k] - 1] : "best you carry");
            else
                logger::info("{} holster: not learned yet (draw it once from its VRIK holster with the crossbow put away)", kKindNames[k]);
        }
    }

    // Rewrites key=value lines in the INI, keeping comments. Keys are lower case.
    void SetIniValues(const std::vector<std::pair<std::string, std::string>>& a_values)
    {
        std::ifstream in(kIniPath);
        if (!in) return;
        std::stringstream     buf;
        std::string           line;
        std::set<std::string> written;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            auto eq = line.find('=');
            if (eq != std::string::npos) {
                const auto rawKey = Trim(line.substr(0, eq));
                const auto key = Lower(rawKey);
                for (auto& [k, v] : a_values) {
                    if (k == key) {
                        written.insert(k);
                        std::string comment;
                        if (auto c = line.find(';', eq); c != std::string::npos) comment = "    " + line.substr(c);
                        line = rawKey + "=" + v + comment;
                        break;
                    }
                }
            }
            buf << line << '\n';
        }
        in.close();
        for (auto& [k, v] : a_values) {
            if (!written.contains(k)) buf << k << "=" << v << '\n';
        }
        std::ofstream out(kIniPath, std::ios::trunc);
        out << buf.str();
    }

    // ---------------------------------------------------------------- forms
    struct Forms
    {
        RE::TESObjectWEAP* items[kKinds][kTiers]{};
        RE::SpellItem*     bolt[kTiers]{};
        RE::BGSHazard*     pool[kTiers]{};
        RE::BGSHazard*     flame[kTiers]{};
        RE::TESObjectACTI* caltrop = nullptr;
        RE::TESObjectACTI* turret = nullptr;
        RE::SpellItem*     burst = nullptr;
        RE::SpellItem*     burn = nullptr;
        RE::SpellItem*     caltropHit = nullptr;
        RE::BGSExplosion*  explosion = nullptr;
        RE::BGSArtObject*  ragFire = nullptr;
        bool               ok = false;
    } g_forms;

    template <class T>
    T* FindIn(std::string_view a_file, std::uint32_t a_local, bool a_quiet = false)
    {
        // CommonLib's LookupForm ignores light plugins in VR, so build the ID here; failing that, search by file name.
        auto dh = RE::TESDataHandler::GetSingleton();
        if (auto file = dh->LookupModByName(a_file); file && file->compileIndex != 0xFF) {
            const RE::FormID id = file->compileIndex == 0xFE ?
                                      0xFE000000u | (static_cast<RE::FormID>(file->smallFileCompileIndex) << 12) | a_local :
                                      (static_cast<RE::FormID>(file->compileIndex) << 24) | a_local;
            if (auto form = RE::TESForm::LookupByID<T>(id)) return form;
        }
        if (a_local <= 0xFFF) {
            const auto want = Lower(std::string(a_file));
            for (auto form : dh->GetFormArray<T>()) {
                if (!form || (form->GetFormID() & 0xFFF) != a_local) continue;
                auto file = form->GetFile(0);
                if (file && Lower(std::string(file->GetFilename())) == want) return form;
            }
        }
        if (!a_quiet) logger::error("Form {:06X} not found in {}", a_local, a_file);
        return nullptr;
    }

    template <class T>
    T* FindOurs(std::uint32_t a_local)
    {
        return FindIn<T>("HolsterThrowables.esp"sv, a_local);
    }

    void SetMagnitude(RE::SpellItem* a_spell, std::size_t a_index, float a_magnitude)
    {
        if (a_spell && a_index < a_spell->effects.size() && a_spell->effects[static_cast<std::uint32_t>(a_index)])
            a_spell->effects[static_cast<std::uint32_t>(a_index)]->effectItem.magnitude = a_magnitude;
    }

    bool CanBeHurt(RE::Actor* a_actor);
    void LoadVrikSlots();
    void UpdateMark(RE::PlayerCharacter* a_player);

    // Ordinator - Perks of Skyrim: the Lockpicking tree's bear trap perks (all optional). The throwables cast
    // Ordinator's own trap spells on their victims, the way a bear trap's teeth do, so Ordinator's perks and their
    // conditions (Bear Traps scaling by Lockpicking, Lockjaw, Bushwhack) apply as they do to a trap.
    struct OrdinatorForms
    {
        bool                ok = false;  // Ordinator found
        RE::BGSPerk*        bearTraps = nullptr;
        RE::BGSPerk*        bigGameHunter = nullptr;
        RE::BGSPerk*        revenge = nullptr;
        RE::BGSPerk*        dragonsTeeth = nullptr;
        RE::SpellItem*      trapProc = nullptr;  // ORD_Loc_BearTraps_Spell_Proc: teeth damage, Lockjaw stagger and armor drain
        RE::EffectSetting*  teethEffect = nullptr;
        RE::SpellItem*      teeth[7]{};          // Dragon's Teeth spells, 1 poison ... 6 turn undead
        RE::TESObjectACTI*  traps[7]{};          // the placed trap: plain, poison, drain magicka, drain stamina, slow, banish, turn undead
    } g_ord;
    int g_lastTrapTeeth = -1;  // Dragon's Teeth effect of the bear trap you placed last (saved)

    void LoadOrdinator()
    {
        OrdinatorForms o;
        constexpr auto kOrd = "Ordinator - Perks of Skyrim.esp"sv;
        auto           dh = RE::TESDataHandler::GetSingleton();
        if (!g_settings.ordinator || !dh->LookupModByName(kOrd)) {
            logger::info("Ordinator not loaded (or OrdinatorPerks=0): no Lockpicking perk effects");
            g_ord = o;
            return;
        }
        o.bearTraps = FindIn<RE::BGSPerk>(kOrd, 0x0306CB);
        o.bigGameHunter = FindIn<RE::BGSPerk>(kOrd, 0x0311D1);
        o.revenge = FindIn<RE::BGSPerk>(kOrd, 0x0311D5);
        o.dragonsTeeth = FindIn<RE::BGSPerk>(kOrd, 0x0311CF);
        o.trapProc = FindIn<RE::SpellItem>(kOrd, 0x030C3C);
        o.teethEffect = FindIn<RE::EffectSetting>(kOrd, 0x030C43);
        constexpr std::uint32_t kTeeth[7] = { 0, 0x0311BF, 0x0311B6, 0x0311B9, 0x0311BC, 0x0311C7, 0x0311C3 };
        for (int i = 1; i < 7; ++i) o.teeth[i] = FindIn<RE::SpellItem>(kOrd, kTeeth[i]);
        constexpr std::uint32_t kTraps[7] = { 0x0306CA, 0x0311CC, 0x0311C9, 0x0311CB, 0x0311CD, 0x0311C6, 0x0311CE };
        for (int i = 0; i < 7; ++i) o.traps[i] = FindIn<RE::TESObjectACTI>(kOrd, kTraps[i], true);
        o.ok = o.bearTraps && o.trapProc;
        g_ord = o;
        logger::info("Ordinator found: its Lockpicking trap perks apply to the throwables ({})", o.ok ? "ok" : "trap spell missing, off");
    }

    bool Has(RE::BGSPerk* a_perk)
    {
        auto player = RE::PlayerCharacter::GetSingleton();
        return a_perk && player && player->HasPerk(a_perk);
    }
    bool BigGameHunter() { return g_ord.ok && Has(g_ord.bigGameHunter); }
    bool TheRevenge() { return g_ord.ok && Has(g_ord.revenge); }

    int TeethChoice()
    {
        if (g_settings.dragonsTeeth >= 0) return g_settings.dragonsTeeth;
        return g_lastTrapTeeth >= 0 ? g_lastTrapTeeth : g_settings.dragonsTeethDefault;
    }

    // What a bear trap's teeth do to a victim, for a throwable hit. a_kind: 0 molotov burst, 1 caltrop step, 2 sentry bolt.
    void TrapHit(RE::Actor* a_victim, int a_kind)
    {
        auto player = RE::PlayerCharacter::GetSingleton();
        if (!g_ord.ok || !a_victim || !player || a_victim->IsDead() || a_victim->IsPlayerRef() || !Has(g_ord.bearTraps)) return;
        auto caster = player->GetMagicCaster(RE::MagicSystem::CastingSource::kInstant);
        if (!caster) return;
        // the teeth do 200 x Lockpicking/100 for a whole trap (Ordinator's perk entry): our share of that
        RE::Effect* teeth = nullptr;
        for (auto e : g_ord.trapProc->effects)
            if (e && e->baseEffect == g_ord.teethEffect) teeth = e;
        const float old = teeth ? teeth->effectItem.magnitude : 0.0f;
        if (teeth) teeth->effectItem.magnitude = old * g_settings.teeth[a_kind];
        caster->CastSpellImmediate(g_ord.trapProc, false, a_victim, 1.0f, false, 0.0f, player);
        if (teeth) teeth->effectItem.magnitude = old;
        // Dragon's Teeth: Ordinator's trap casts the chosen spell on the spot (a small area); here the victim's spot, blamed on you
        const int choice = TeethChoice();
        if (choice > 0 && choice < 7 && g_ord.teeth[choice] && Has(g_ord.dragonsTeeth)) {
            if (auto vc = a_victim->GetMagicCaster(RE::MagicSystem::CastingSource::kInstant))
                vc->CastSpellImmediate(g_ord.teeth[choice], false, a_victim, 1.0f, false, 0.0f, player);
        }
    }

    // A bear trap you place shows up as one of Ordinator's seven trap activators: remember its Dragon's Teeth effect.
    struct TrapWatcher : RE::BSTEventSink<RE::TESObjectLoadedEvent>
    {
        RE::BSEventNotifyControl ProcessEvent(const RE::TESObjectLoadedEvent* a_event, RE::BSTEventSource<RE::TESObjectLoadedEvent>*) override
        {
            if (!a_event || !a_event->loaded || !g_ord.ok || (a_event->formID >> 24) != 0xFF) return RE::BSEventNotifyControl::kContinue;
            auto ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_event->formID);
            auto base = ref ? ref->GetBaseObject() : nullptr;
            for (int i = 0; i < 7 && base; ++i) {
                if (base != g_ord.traps[i]) continue;
                if (g_lastTrapTeeth != i && g_settings.logging) logger::info("Bear trap placed: throwables now add Dragon's Teeth: {}", kTeethNames[i]);
                g_lastTrapTeeth = i;
                break;
            }
            return RE::BSEventNotifyControl::kContinue;
        }
    } g_trapWatcher;

    // Sentry bolts: the trap effects go on whoever a bolt actually hits.
    struct BoltWatcher : RE::BSTEventSink<RE::TESHitEvent>
    {
        RE::BSEventNotifyControl ProcessEvent(const RE::TESHitEvent* a_event, RE::BSTEventSource<RE::TESHitEvent>*) override
        {
            if (!a_event || !a_event->target || !a_event->cause || !g_ord.ok || !a_event->cause->IsPlayerRef()) return RE::BSEventNotifyControl::kContinue;
            for (int t = 0; t < kTiers; ++t) {
                if (g_forms.bolt[t] && a_event->source == g_forms.bolt[t]->GetFormID()) {
                    if (auto victim = a_event->target->As<RE::Actor>(); victim && CanBeHurt(victim)) TrapHit(victim, 2);
                    break;
                }
            }
            return RE::BSEventNotifyControl::kContinue;
        }
    } g_boltWatcher;

    void ApplyHazardTimes()
    {
        for (int t = 0; t < kTiers; ++t) {
            if (g_forms.pool[t]) g_forms.pool[t]->data.lifetime = g_settings.molotovDuration * g_settings.lasts[t];
            if (g_forms.flame[t]) g_forms.flame[t]->data.lifetime = g_settings.molotovDuration * g_settings.lasts[t];
        }
    }

    void LoadForms()
    {
        Forms f;
        bool  ok = true;
        for (int k = 0; k < kKinds; ++k)
            for (int t = 0; t < kTiers; ++t) ok &= (f.items[k][t] = FindOurs<RE::TESObjectWEAP>(kWeaponIds[k][t])) != nullptr;
        for (int t = 0; t < kTiers; ++t) {
            ok &= (f.bolt[t] = FindOurs<RE::SpellItem>(kBoltSpellIds[t])) != nullptr;
            ok &= (f.pool[t] = FindOurs<RE::BGSHazard>(kPoolIds[t])) != nullptr;
            ok &= (f.flame[t] = FindOurs<RE::BGSHazard>(kFlameIds[t])) != nullptr;
        }
        f.caltrop = FindOurs<RE::TESObjectACTI>(kCaltropActi);
        f.turret = FindOurs<RE::TESObjectACTI>(kSentryActi);
        f.burst = FindOurs<RE::SpellItem>(kSpellBurst);
        f.burn = FindOurs<RE::SpellItem>(kSpellBurn);
        f.caltropHit = FindOurs<RE::SpellItem>(kSpellCaltrop);
        f.explosion = FindOurs<RE::BGSExplosion>(kExplosion);
        f.ragFire = FindOurs<RE::BGSArtObject>(kArtRagFire);
        f.ok = ok && f.caltrop && f.turret && f.burst && f.burn && f.caltropHit && f.explosion;
        g_forms = f;
        if (!f.ok) {
            logger::critical("HolsterThrowables.esp is missing, old or not enabled: the mod is off");
            return;
        }
        ApplyHazardTimes();
        logger::info("Forms loaded from HolsterThrowables.esp");
        LoadOrdinator();
        LoadVrikSlots();
        if (auto holder = RE::ScriptEventSourceHolder::GetSingleton()) {
            holder->AddEventSink<RE::TESObjectLoadedEvent>(&g_trapWatcher);
            holder->AddEventSink<RE::TESHitEvent>(&g_boltWatcher);
        }
    }

    enum class Kind
    {
        kNone,
        kMolotov,
        kCaltrops,
        kSentry
    };
    int Idx(Kind a_kind) { return static_cast<int>(a_kind) - 1; }

    struct ItemInfo
    {
        Kind kind = Kind::kNone;
        int  tier = 0;  // 0-4
    };

    ItemInfo InfoOf(const RE::TESForm* a_form)
    {
        if (!a_form || !g_forms.ok) return {};
        for (int k = 0; k < kKinds; ++k)
            for (int t = 0; t < kTiers; ++t)
                if (a_form == g_forms.items[k][t]) return { static_cast<Kind>(k + 1), t };
        return {};
    }
    ItemInfo InfoOf(const RE::TESObjectREFR* a_ref) { return a_ref ? InfoOf(static_cast<const RE::TESForm*>(a_ref->GetBaseObject())) : ItemInfo{}; }
    Kind     KindOf(const RE::TESObjectREFR* a_ref) { return InfoOf(a_ref).kind; }

    // ---------------------------------------------------------------- helpers
    std::mt19937 g_rng{ std::random_device{}() };
    float        Rand(float a, float b) { return std::uniform_real_distribution<float>(a, b)(g_rng); }
    bool         OffIsLeft() { return !g_settings.leftHandedMode; }

    void Notify(const char* a_text)
    {
        static Clock::time_point last{};
        const auto               now = Clock::now();
        if (now - last < 1s) return;
        last = now;
        RE::DebugNotification(a_text);
    }

    void PlaySound(RE::FormID a_descriptor, const RE::NiPoint3& a_pos)
    {
        auto sndr = RE::TESForm::LookupByID<RE::BGSSoundDescriptorForm>(a_descriptor);
        auto audio = RE::BSAudioManager::GetSingleton();
        if (!sndr || !audio) return;
        RE::BSSoundHandle h;
        audio->BuildSoundDataFromDescriptor(h, sndr->soundDescriptor);
        if (!h.IsValid()) return;
        h.SetPosition(a_pos);
        h.Play();
    }

    // The engine's own controller rumble (BSOpenVR vfunc 0x0E, as HIGGS uses): TriggerHapticPulse(right?, strength)
    void Rumble(float a_strength)
    {
        if (!g_settings.haptics || a_strength <= 0.0f) return;
        auto bsvr = *reinterpret_cast<void**>(REL::Module::get().base() + kBSOpenVROffset);
        if (!bsvr) return;
        using Pulse_t = void (*)(void*, bool, float);
        auto vtbl = *reinterpret_cast<Pulse_t**>(bsvr);
        vtbl[0x0E](bsvr, !OffIsLeft(), std::min(1.0f, a_strength));
    }

    // Closest hit against world geometry between two points. Returns the hit fraction (1 = nothing hit).
    float CastRay(const RE::NiPoint3& a_from, const RE::NiPoint3& a_to)
    {
        auto tes = RE::TES::GetSingleton();
        auto player = RE::PlayerCharacter::GetSingleton();
        if (!tes || !player || !player->GetParentCell() || !player->GetParentCell()->GetbhkWorld()) return 1.0f;
        constexpr float scale = 1.0f / kHavokToGame;
        RE::bhkPickData pick;
        pick.rayInput.from = RE::hkVector4(a_from.x * scale, a_from.y * scale, a_from.z * scale, 0.0f);
        pick.rayInput.to = RE::hkVector4(a_to.x * scale, a_to.y * scale, a_to.z * scale, 0.0f);
        pick.rayInput.enableShapeCollectionFilter = false;
        pick.rayInput.filterInfo = static_cast<std::uint32_t>(RE::COL_LAYER::kLOS);
        tes->Pick(pick);
        return pick.rayOutput.HasHit() ? pick.rayOutput.hitFraction : 1.0f;
    }

    bool SnapToGround(RE::NiPoint3& a_pos, float a_up, float a_down)
    {
        const RE::NiPoint3 from{ a_pos.x, a_pos.y, a_pos.z + a_up };
        const RE::NiPoint3 to{ a_pos.x, a_pos.y, a_pos.z - a_down };
        const float        f = CastRay(from, to);
        if (f >= 1.0f) return false;
        a_pos.z = from.z + (to.z - from.z) * f;
        return true;
    }

    RE::TESObjectREFR* Place(RE::TESBoundObject* a_base, const RE::NiPoint3& a_pos, float a_heading, RE::TESObjectCELL* a_cell)
    {
        auto player = RE::PlayerCharacter::GetSingleton();
        auto dh = RE::TESDataHandler::GetSingleton();
        if (!a_base || !player || !dh) return nullptr;
        auto cell = a_cell ? a_cell : player->GetParentCell();
        if (!cell) return nullptr;
        auto handle = dh->CreateReferenceAtLocation(a_base, a_pos, RE::NiPoint3{ 0.0f, 0.0f, a_heading }, cell, player->GetWorldspace(), nullptr, nullptr,
            RE::ObjectRefHandle(), false, true);
        return handle.get().get();
    }

    void Remove(RE::TESObjectREFR* a_ref)
    {
        if (!a_ref) return;
        a_ref->Disable();
        a_ref->SetDelete(true);
    }

    RE::hkpRigidBody* RigidBody(RE::NiAVObject* a_obj)
    {
        if (!a_obj) return nullptr;
        if (auto col = a_obj->collisionObject ? a_obj->collisionObject->AsBhkNiCollisionObject() : nullptr; col && col->body) {
            if (auto rb = col->body->AsBhkRigidBody(); rb && rb->referencedObject) return static_cast<RE::hkpRigidBody*>(rb->referencedObject.get());
        }
        if (auto node = a_obj->AsNode()) {
            for (auto& child : node->GetChildren()) {
                if (auto rb = RigidBody(child.get())) return rb;
            }
        }
        return nullptr;
    }

    std::optional<RE::NiPoint3> Velocity(RE::TESObjectREFR* a_ref)
    {
        auto rb = RigidBody(a_ref ? a_ref->Get3D() : nullptr);
        if (!rb) return std::nullopt;
        alignas(16) float v[4];
        _mm_store_ps(v, rb->motion.linearVelocity.quad);
        return RE::NiPoint3{ v[0] * kHavokToGame, v[1] * kHavokToGame, v[2] * kHavokToGame };
    }

    RE::NiPoint3 BodyCentre(RE::Actor* a_actor)
    {
        auto pos = a_actor->GetPosition();
        if (auto root = a_actor->Get3D()) {
            const auto& c = root->worldBound.center;
            if (c.GetDistance(pos) < 400.0f && c.z > pos.z + 10.0f) return c;
        }
        pos.z += 65.0f;
        return pos;
    }

    std::vector<RE::NiPointer<RE::Actor>> Actors(bool a_withPlayer)
    {
        std::vector<RE::NiPointer<RE::Actor>> out;
        if (auto lists = RE::ProcessLists::GetSingleton()) {
            for (auto& h : lists->highActorHandles) {
                if (auto a = h.get(); a && a->Is3DLoaded() && !a->IsDead() && !a->IsDisabled()) out.push_back(a);
            }
        }
        if (a_withPlayer) out.emplace_back(RE::PlayerCharacter::GetSingleton());
        return out;
    }

    bool CanBeHurt(RE::Actor* a_actor)
    {
        if (a_actor->IsPlayerRef()) return g_settings.hurtPlayer;
        if (a_actor->IsChild() || a_actor->IsGhost()) return false;
        if (!g_settings.hurtAllies && (a_actor->IsPlayerTeammate() || a_actor->IsCommandedActor())) return false;
        return true;
    }

    // Cast by the player on the victim: resistances, aggro, crime and kill credit all work normally.
    void Hit(RE::SpellItem* a_spell, RE::Actor* a_victim)
    {
        auto player = RE::PlayerCharacter::GetSingleton();
        if (auto caster = player->GetMagicCaster(RE::MagicSystem::CastingSource::kInstant))
            caster->CastSpellImmediate(a_spell, false, a_victim, 1.0f, false, 0.0f, nullptr);
    }

    // ---------------------------------------------------------------- body frame (as LeftHandedTorch)
    RE::NiPoint3 OffhandPos(RE::PlayerCharacter* p)
    {
        if (auto vr = p->GetVRNodeData(); vr && vr->SecondaryMagicOffsetNode) return vr->SecondaryMagicOffsetNode->world.translate;
        auto pos = p->GetPosition();
        pos.z += 90.0f;
        return pos;
    }

    struct Frame
    {
        RE::NiPoint3 origin, fwd, right;
    };

    // Origin at the pelvis, axes from the thighs: follows your body, not your head.
    Frame BodyFrame(RE::PlayerCharacter* a_player)
    {
        static const RE::BSFixedString kPelvis{ "NPC Pelvis [Pelv]" };
        static const RE::BSFixedString kLThigh{ "NPC L Thigh [LThg]" };
        static const RE::BSFixedString kRThigh{ "NPC R Thigh [RThg]" };
        Frame f;
        auto  body = a_player->Get3D(false);
        auto  pelvis = body ? body->GetObjectByName(kPelvis) : nullptr;
        auto  lth = body ? body->GetObjectByName(kLThigh) : nullptr;
        auto  rth = body ? body->GetObjectByName(kRThigh) : nullptr;
        if (pelvis) {
            f.origin = pelvis->world.translate;
        } else {
            f.origin = a_player->GetPosition();
            f.origin.z += 65.0f;
        }
        RE::NiPoint3 r{ 0.0f, 0.0f, 0.0f };
        if (lth && rth) {
            r = rth->world.translate - lth->world.translate;
            r.z = 0.0f;
        }
        float len = std::sqrt(r.x * r.x + r.y * r.y);
        if (len < 0.5f) {
            const float yaw = a_player->GetAngleZ();
            r = { std::cos(yaw), -std::sin(yaw), 0.0f };
            len = 1.0f;
        }
        f.right = r / len;
        f.fwd = { -f.right.y, f.right.x, 0.0f };
        return f;
    }

    RE::NiPoint3 ToLocal(const Frame& a_f, const RE::NiPoint3& a_world)
    {
        auto d = a_world - a_f.origin;
        return { d.x * a_f.right.x + d.y * a_f.right.y, d.x * a_f.fwd.x + d.y * a_f.fwd.y, d.z };  // (right, fwd, up)
    }

    RE::NiPoint3 HandLocal(RE::PlayerCharacter* a_player) { return ToLocal(BodyFrame(a_player), OffhandPos(a_player)); }

    RE::NiPoint3 FromLocal(const Frame& a_f, const RE::NiPoint3& a_local)
    {
        return a_f.origin + a_f.right * a_local.x + a_f.fwd * a_local.y + RE::NiPoint3{ 0.0f, 0.0f, a_local.z };
    }

    // VRIK's holster slots: an offset in the frame of one skeleton bone each (checked against VRIK's default
    // layout on the female skeleton: hips on the belt, thighs outside the leg, stomach in front, ...).
    struct VrikSlots
    {
        bool         loaded = false;
        RE::NiPoint3 pos[15]{};
        int          hand[15]{};  // 0 both, 1 left only, 2 right only
    } g_vrik;
    const char* kSlotBones[15] = { "", "NPC Pelvis [Pelv]", "NPC Pelvis [Pelv]", "NPC L Thigh [LThg]", "NPC R Thigh [RThg]", "NPC L Calf [LClf]",
        "NPC R Calf [RClf]", "NPC L UpperArm [LUar]", "NPC R UpperArm [RUar]", "NPC L Forearm [LLar]", "NPC R Forearm [RLar]", "NPC Spine2 [Spn2]",
        "NPC Spine2 [Spn2]", "NPC Spine [Spn0]", "NPC Spine2 [Spn2]" };
    // VRIK's built-in defaults, for slots its INI leaves out
    constexpr float kVrikDefault[15][3] = { {}, { -11.846f, 4.234f, 12.461f }, { 11.898f, 3.921f, 13.231f }, { 7.488f, -0.356f, 0.036f },
        { -7.318f, -1.696f, 1.271f }, { 5.948f, 0.045f, -1.611f }, { -6.440f, -0.397f, -1.483f }, { 3.482f, 0.959f, 23.070f }, { -3.107f, -0.318f, 22.337f },
        { 2.623f, -0.429f, 14.537f }, { -2.151f, -0.717f, 14.593f }, { -13.393f, -7.607f, 13.485f }, { 14.145f, -9.030f, 11.487f },
        { -1.648f, 14.295f, 5.579f }, { -3.727f, 9.196f, 16.927f } };

    void LoadVrikSlots()
    {
        VrikSlots v;
        for (int i = 1; i < 15; ++i) v.pos[i] = { kVrikDefault[i][0], kVrikDefault[i][1], kVrikDefault[i][2] };
        std::ifstream in("Data/SKSE/Plugins/vrikslots.ini");
        std::string   line;
        int           read = 0;
        while (in && std::getline(in, line)) {
            if (auto c = line.find('#'); c != std::string::npos) line.erase(c);
            auto eq = line.find('=');
            if (eq == std::string::npos) continue;
            auto key = Lower(Trim(line.substr(0, eq)));
            const float f = std::strtof(Trim(line.substr(eq + 1)).c_str(), nullptr);
            for (int i = 1; i < 15; ++i) {
                const auto n = std::to_string(i);
                if (key == "posx" + n) v.pos[i].x = f, ++read;
                else if (key == "posy" + n) v.pos[i].y = f, ++read;
                else if (key == "posz" + n) v.pos[i].z = f, ++read;
                else if (key == "handslot" + n) v.hand[i] = static_cast<int>(f);
            }
        }
        v.loaded = true;
        g_vrik = v;
        logger::info("VRIK holster slots: {} positions read from vrikslots.ini{}", read / 3, read ? "" : " (using VRIK's defaults)");
    }

    std::optional<RE::NiPoint3> SlotWorld(RE::PlayerCharacter* a_player, int a_slot)
    {
        if (a_slot < 1 || a_slot > 14) return std::nullopt;
        if (!g_vrik.loaded) LoadVrikSlots();
        static std::array<RE::BSFixedString, 15> names = [] {
            std::array<RE::BSFixedString, 15> n;
            for (int i = 1; i < 15; ++i) n[i] = kSlotBones[i];
            return n;
        }();
        auto body = a_player->Get3D(false);
        auto bone = body ? body->GetObjectByName(names[a_slot]) : nullptr;
        if (!bone) return std::nullopt;
        return bone->world * g_vrik.pos[a_slot];
    }

    // Where item k's holster is now, or nothing (no holster / not learned yet).
    std::optional<RE::NiPoint3> SpotWorld(RE::PlayerCharacter* a_player, const Frame& a_frame, int a_kind)
    {
        const int slot = g_settings.spotSlot[a_kind];
        if (slot == kSlotOff) return std::nullopt;
        if (slot > 0) return SlotWorld(a_player, slot);
        if (!g_settings.spotKnown[a_kind]) return std::nullopt;
        return FromLocal(a_frame, g_settings.spot[a_kind]);
    }

    // Nearest holster within reach of the off hand, or -1.
    int SpotAt(RE::PlayerCharacter* a_player, float a_radius, float* a_dist = nullptr)
    {
        const auto frame = BodyFrame(a_player);
        const auto hand = OffhandPos(a_player);
        int        best = -1;
        float      bestDist = a_radius;
        for (int k = 0; k < kKinds; ++k) {
            auto at = SpotWorld(a_player, frame, k);
            if (!at) continue;
            const float d = hand.GetDistance(*at);
            if (d <= bestDist) {
                best = k;
                bestDist = d;
            }
        }
        if (a_dist) *a_dist = bestDist;
        return best;
    }

    // ---------------------------------------------------------------- ICR (read only; same checks as LeftHandedTorch)
    // Used so a grip at Immersive Crossbow Reload's quiver (grabbing a bolt) never draws a throwable.
    struct ICR
    {
        bool ok = false;
        bool (*canGrabBoltFromQuiver)(RE::NiPoint3*, bool) = nullptr;
    } g_icr;

    std::uintptr_t VerifyRipRef(std::uintptr_t a_base, std::uintptr_t a_insnRva, std::initializer_list<std::uint8_t> a_prefix, std::uintptr_t a_expectTargetRva)
    {
        auto        p = reinterpret_cast<const std::uint8_t*>(a_base + a_insnRva);
        std::size_t i = 0;
        for (auto b : a_prefix) {
            if (p[i++] != b) return 0;
        }
        std::int32_t disp;
        std::memcpy(&disp, p + i, 4);
        auto target = a_base + a_insnRva + i + 4 + disp;
        return target == a_base + a_expectTargetRva ? target : 0;
    }

    struct ICRBuild
    {
        const char*    name;
        std::uint32_t  imageSize;
        std::uintptr_t canGrabCall, canGrabFn;  // call canGrabBoltFromQuiver
    };
    constexpr ICRBuild kICRBuilds[] = {
        { "1.0.5 (Nexus)", 0x74000, 0x109C7, 0x149D0 },
        { "1.0.6", 0xA5000, 0x11B75, 0x15FF0 },
    };

    void HookUpICR()
    {
        const auto base = win::ModuleBase(L"ImmersiveCrossbowReloadVR.dll");
        if (!base) {
            logger::info("Immersive Crossbow Reload is not loaded");
            return;
        }
        const auto size = win::ModuleImageSize(base);
        static constexpr std::uint8_t kCanGrabPrologue[] = { 0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x08, 0x48, 0x89, 0x68, 0x10, 0x48, 0x89, 0x70, 0x18, 0x57 };
        for (const auto& v : kICRBuilds) {
            if (v.imageSize != size) continue;
            const bool callOk = VerifyRipRef(base, v.canGrabCall, { 0xE8 }, v.canGrabFn) != 0;
            const bool prologueOk = std::memcmp(reinterpret_cast<const void*>(base + v.canGrabFn), kCanGrabPrologue, sizeof(kCanGrabPrologue)) == 0;
            if (!callOk || !prologueOk) break;
            g_icr.canGrabBoltFromQuiver = reinterpret_cast<bool (*)(RE::NiPoint3*, bool)>(base + v.canGrabFn);
            g_icr.ok = true;
            logger::info("ICR {} found: a grip at its quiver never draws a throwable", v.name);
            return;
        }
        logger::warn("Unknown ICR build (image size {:#x}): holsters near the quiver may also draw when you grab a bolt", size);
    }

    bool OffhandAtQuiver(RE::PlayerCharacter* a_player)
    {
        if (!g_icr.ok) return false;
        auto pos = OffhandPos(a_player);
        return g_icr.canGrabBoltFromQuiver(&pos, false);
    }

    // ---------------------------------------------------------------- input (controller thread)
    std::atomic<std::uint64_t> g_offPressed{ 0 };
    std::atomic<std::uint64_t> g_offEdges{ 0 };     // rising
    std::atomic<std::uint64_t> g_offFalling{ 0 };   // falling
    std::atomic<std::uint64_t> g_mainPressed{ 0 };

    std::uint32_t DeviceIndex(bool a_left)
    {
        auto bsvr = *reinterpret_cast<std::uintptr_t*>(REL::Module::get().base() + kBSOpenVROffset);
        if (!bsvr) return 0xFFFFFFFF;
        auto sys = *reinterpret_cast<void**>(bsvr + 0x208);
        if (!sys) return 0xFFFFFFFF;
        using GetIndexForRole = std::uint32_t (*)(void*, std::int32_t);
        auto vtbl = *reinterpret_cast<GetIndexForRole**>(sys);
        return vtbl[0x90 / 8](sys, a_left ? 1 : 2);  // TrackedControllerRole_LeftHand = 1, RightHand = 2
    }

    bool OnControllerState(std::uint32_t a_index, const VRControllerState* a_in, std::uint32_t, VRControllerState*)
    {
        if (!a_in || !g_settings.enabled) return true;
        if (a_index == DeviceIndex(OffIsLeft())) {
            const auto pressed = a_in->ulButtonPressed;
            const auto prev = g_offPressed.exchange(pressed);
            g_offEdges.fetch_or(pressed & ~prev);
            g_offFalling.fetch_or(prev & ~pressed);
        } else if (a_index == DeviceIndex(!OffIsLeft())) {
            g_mainPressed = a_in->ulButtonPressed;
        }
        return true;
    }

    bool OffHeldDown() { return (g_offPressed.load() & (kGripBit | kTriggerBit)) != 0; }

    // ---------------------------------------------------------------- effects in the world
    float Power(int t) { return g_settings.power[t]; }
    float Size(int t) { return g_settings.size[t]; }
    float Lasts(int t) { return g_settings.lasts[t]; }

    struct FireZone
    {
        RE::NiPoint3 pos;
        float        left = 0.0f;
        float        tick = 0.0f;
        float        radius = 0.0f;
        int          tier = 0;
    };
    struct CaltropField
    {
        RE::NiPoint3                 pos;
        float                        left = 0.0f;
        float                        tick = 0.0f;
        std::vector<RE::FormID>      refs;
        std::map<RE::FormID, float>  cooldown;  // victim -> seconds until it can be hurt again
        float                        radius = 0.0f;
        int                          tier = 0;
    };
    struct Sentry
    {
        RE::FormID         ref = 0;
        RE::NiPoint3       pos;
        float              left = 0.0f;
        std::int32_t       bolts = 0;
        float              yaw = 0.0f;    // heading, radians clockwise from north
        float              pitch = 0.0f;  // radians, up is positive
        float              baseYaw = 0.0f;
        float              age = 0.0f;
        float              reload = 0.0f;
        float              scan = 0.0f;
        RE::ActorHandle    target;
        int                tier = 0;
    };

    std::vector<FireZone>     g_fires;
    std::vector<CaltropField> g_fields;
    std::vector<Sentry>       g_sentries;
    std::vector<RE::FormID>   g_orphans;  // our placed refs that must go but were not loaded at the time
    bool                      g_kitGiven = false;

    RE::TESObjectREFR* OurRef(RE::FormID a_id)
    {
        auto ref = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_id);
        if (!ref || ref->IsDeleted()) return nullptr;
        auto base = ref->GetBaseObject();
        return base && (base == g_forms.caltrop || base == g_forms.turret) ? ref : nullptr;
    }

    void RemoveById(RE::FormID a_id)
    {
        if (auto ref = OurRef(a_id)) Remove(ref);
        else if (a_id) g_orphans.push_back(a_id);
    }

    void Shatter(const RE::NiPoint3& a_pos, RE::TESObjectCELL* a_cell, int a_tier)
    {
        const float radius = g_settings.molotovRadius * Size(a_tier) * (BigGameHunter() ? 1.2f : 1.0f);
        auto ground = a_pos;
        const bool onGround = SnapToGround(ground, 25.0f, 220.0f);

        Place(g_forms.explosion, a_pos, 0.0f, a_cell);
        PlaySound(0x0008BBC6, a_pos);  // TRPOilLampBreak
        PlaySound(0x0004251D, a_pos);  // TRPOilIgniteHighSD
        if (onGround) {
            Place(g_forms.pool[a_tier], ground, Rand(0, 2 * kPi), a_cell);
            constexpr int kFlames = 5;
            const float   start = Rand(0, 2 * kPi);
            for (int i = 0; i < kFlames; ++i) {
                const float  a = start + i * 2 * kPi / kFlames + Rand(-0.3f, 0.3f);
                const float  r = radius * Rand(0.4f, 0.75f);
                RE::NiPoint3 p{ ground.x + r * std::cos(a), ground.y + r * std::sin(a), ground.z };
                // Not through a wall, and only where there is floor at about the same height.
                const RE::NiPoint3 eye{ ground.x, ground.y, ground.z + 20.0f };
                if (CastRay(eye, { p.x, p.y, p.z + 20.0f }) < 1.0f) continue;
                if (SnapToGround(p, 40.0f, 90.0f)) Place(g_forms.flame[a_tier], p, 0.0f, a_cell);
            }
            g_fires.push_back({ ground, g_settings.molotovDuration * Lasts(a_tier), 0.5f, radius, a_tier });
        }
        int hit = 0;
        SetMagnitude(g_forms.burst, 0, g_settings.molotovBurst * Power(a_tier));
        SetMagnitude(g_forms.burn, 0, g_settings.molotovBurn * Power(a_tier));
        for (auto& a : Actors(true)) {
            if (!CanBeHurt(a.get()) || BodyCentre(a.get()).GetDistance(a_pos) > radius + 40.0f) continue;
            Hit(g_forms.burst, a.get());
            Hit(g_forms.burn, a.get());
            TrapHit(a.get(), 0);
            ++hit;
        }
        if (g_settings.logging) logger::info("{} Molotov shattered ({}), {} actor(s) in the burst", kTierNames[a_tier], onGround ? "burning pool" : "no ground under it", hit);
    }

    void Scatter(const RE::NiPoint3& a_pos, RE::TESObjectCELL* a_cell, int a_tier)
    {
        CaltropField field;
        field.tier = a_tier;
        field.radius = g_settings.caltropRadius * Size(a_tier) * (BigGameHunter() ? 1.2f : 1.0f);
        field.pos = a_pos;
        if (!SnapToGround(field.pos, 25.0f, 400.0f)) {
            if (g_settings.logging) logger::info("Caltrops: no ground found under the pouch");
        }
        field.left = g_settings.caltropDuration * Lasts(a_tier);
        const RE::NiPoint3 eye{ field.pos.x, field.pos.y, field.pos.z + 20.0f };
        const int count = static_cast<int>(std::lround(g_settings.caltropCount * Size(a_tier) * (TheRevenge() ? 1.5f : 1.0f)));
        for (int i = 0; i < count; ++i) {
            const float  a = Rand(0, 2 * kPi);
            const float  r = field.radius * std::sqrt(Rand(0.0f, 1.0f)) * 0.9f;
            RE::NiPoint3 p{ field.pos.x + r * std::cos(a), field.pos.y + r * std::sin(a), field.pos.z };
            if (CastRay(eye, { p.x, p.y, p.z + 20.0f }) < 1.0f || !SnapToGround(p, 40.0f, 90.0f)) continue;
            if (auto ref = Place(g_forms.caltrop, p, Rand(0, 2 * kPi), a_cell)) field.refs.push_back(ref->GetFormID());
        }
        PlaySound(0x00096448, field.pos);  // PHYBodyMetalSmallH
        if (g_settings.logging) logger::info("{} caltrops: {} on the ground", kTierNames[a_tier], field.refs.size());
        g_fields.push_back(std::move(field));
    }

    void Deploy(const RE::NiPoint3& a_pos, RE::TESObjectCELL* a_cell, int a_tier)
    {
        Sentry s;
        s.tier = a_tier;
        s.pos = a_pos;
        SnapToGround(s.pos, 30.0f, 250.0f);
        auto ref = Place(g_forms.turret, s.pos, 0.0f, a_cell);
        if (!ref) {
            logger::warn("Could not place the sentry");
            return;
        }
        const auto pp = RE::PlayerCharacter::GetSingleton()->GetPosition();
        s.ref = ref->GetFormID();
        s.left = g_settings.sentryDuration * Lasts(a_tier);
        s.bolts = static_cast<std::int32_t>(std::lround(g_settings.sentryBolts * Lasts(a_tier) * (TheRevenge() ? 1.5f : 1.0f)));
        s.yaw = s.baseYaw = std::atan2(s.pos.x - pp.x, s.pos.y - pp.y);  // faces away from you
        s.reload = 0.8f;
        g_sentries.push_back(s);
        PlaySound(0x0001828A, s.pos);  // TRPBearTrapReset
        if (g_settings.logging) logger::info("{} sentry deployed: {} bolts, {:.0f} s", kTierNames[a_tier], s.bolts, s.left);
    }

    void UpdateFires(float a_dt)
    {
        for (auto& f : g_fires) {
            f.left -= a_dt;
            f.tick -= a_dt;
            if (f.tick > 0.0f) continue;
            f.tick = 1.0f;
            SetMagnitude(g_forms.burn, 0, g_settings.molotovBurn * Power(f.tier));
            for (auto& a : Actors(true)) {
                const auto p = a->GetPosition();
                if (std::hypot(p.x - f.pos.x, p.y - f.pos.y) > f.radius || std::abs(p.z - f.pos.z) > 100.0f || !CanBeHurt(a.get())) continue;
                Hit(g_forms.burn, a.get());
            }
        }
        std::erase_if(g_fires, [](const FireZone& f) { return f.left <= 0.0f; });
    }

    void UpdateFields(float a_dt)
    {
        for (auto& f : g_fields) {
            f.left -= a_dt;
            for (auto it = f.cooldown.begin(); it != f.cooldown.end();) {
                it->second -= a_dt;
                it = it->second <= 0.0f ? f.cooldown.erase(it) : std::next(it);
            }
            f.tick -= a_dt;
            if (f.tick <= 0.0f && f.left > 0.0f) {
                f.tick = 0.2f;
                SetMagnitude(g_forms.caltropHit, 0, g_settings.caltropDamage * Power(f.tier));
                SetMagnitude(g_forms.caltropHit, 1, std::min(90.0f, g_settings.caltropSlow * (1.0f + 0.25f * (Power(f.tier) - 1.0f))));
                const float rearm = BigGameHunter() ? 1.0f : 2.0f;
                for (auto& a : Actors(true)) {
                    const auto p = a->GetPosition();
                    if (std::hypot(p.x - f.pos.x, p.y - f.pos.y) > f.radius || std::abs(p.z - f.pos.z) > 60.0f) continue;
                    if (f.cooldown.contains(a->GetFormID()) || !CanBeHurt(a.get()) || a->AsActorState()->IsFlying()) continue;
                    Hit(g_forms.caltropHit, a.get());
                    TrapHit(a.get(), 1);
                    f.cooldown[a->GetFormID()] = rearm;
                    if (g_settings.logging) logger::info("Caltrops: {} stepped on them", a->GetName());
                }
            }
            if (f.left <= 0.0f) {
                for (auto id : f.refs) RemoveById(id);
                f.refs.clear();
            }
        }
        std::erase_if(g_fields, [](const CaltropField& f) { return f.left <= 0.0f; });
    }

    float WrapAngle(float a)
    {
        while (a > kPi) a -= 2 * kPi;
        while (a < -kPi) a += 2 * kPi;
        return a;
    }
    float Approach(float a_from, float a_delta, float a_max) { return a_from + std::clamp(a_delta, -a_max, a_max); }

    RE::NiMatrix3 Matrix(float a, float b, float c, float d, float e, float f, float g, float h, float i)
    {
        RE::NiMatrix3 m;
        m.entry[0][0] = a, m.entry[0][1] = b, m.entry[0][2] = c;
        m.entry[1][0] = d, m.entry[1][1] = e, m.entry[1][2] = f;
        m.entry[2][0] = g, m.entry[2][1] = h, m.entry[2][2] = i;
        return m;
    }

    RE::NiPointer<RE::Actor> PickTarget(const Sentry& s, const RE::NiPoint3& a_muzzle)
    {
        auto                     player = RE::PlayerCharacter::GetSingleton();
        RE::NiPointer<RE::Actor> best;
        float                    bestDist = g_settings.sentryRange;
        for (auto& a : Actors(false)) {
            if (a->IsPlayerTeammate() || a->IsChild() || a->IsGhost() || !a->IsHostileToActor(player)) continue;
            const auto  c = BodyCentre(a.get());
            const float d = c.GetDistance(a_muzzle);
            if (d >= bestDist || d < 20.0f) continue;
            // The ray may stop on the target itself, so "nearly there" counts as a clear shot.
            if (CastRay(a_muzzle, c) * d < d - 70.0f) continue;
            best = a;
            bestDist = d;
        }
        (void)s;
        return best;
    }

    void UpdateSentries(float a_dt)
    {
        auto player = RE::PlayerCharacter::GetSingleton();
        static const RE::BSFixedString kYaw("HT_Yaw"), kPitch("HT_Pitch"), kBolt("HT_Bolt"), kMuzzle("HT_Muzzle");
        for (auto& s : g_sentries) {
            const float interval = g_settings.sentryInterval / g_settings.fireRate[s.tier];
            s.left -= a_dt;
            s.age += a_dt;
            s.reload -= a_dt;
            s.scan -= a_dt;
            auto ref = OurRef(s.ref);
            auto root = ref ? ref->Get3D() : nullptr;
            auto yawNode = root ? root->GetObjectByName(kYaw) : nullptr;
            auto pitchNode = root ? root->GetObjectByName(kPitch) : nullptr;
            auto muzzleNode = root ? root->GetObjectByName(kMuzzle) : nullptr;
            if (!yawNode || !pitchNode || !muzzleNode) continue;  // not loaded (yet, or any more)

            const RE::NiPoint3 pivot{ s.pos.x, s.pos.y, s.pos.z + 46.0f };
            if (s.scan <= 0.0f) {
                s.scan = 0.35f;
                auto t = PickTarget(s, pivot);
                if (t && s.target.get() != t && g_settings.logging) logger::info("Sentry targets {}", t->GetName());
                s.target = t ? t->GetHandle() : RE::ActorHandle{};
            }

            float wantYaw = s.baseYaw + 0.7f * std::sin(s.age * 0.8f), wantPitch = 0.0f;
            auto  target = s.target.get();
            if (target && (target->IsDead() || !target->Is3DLoaded())) target = nullptr;
            if (target) {
                auto         aim = BodyCentre(target.get());
                RE::NiPoint3 vel{};
                target->GetLinearVelocity(vel);
                const float time = aim.GetDistance(pivot) / 4000.0f;  // bolt speed, see make_esp.py
                if (vel.Length() < 800.0f) aim += vel * time;
                const auto d = aim - pivot;
                wantYaw = std::atan2(d.x, d.y);
                wantPitch = std::atan2(d.z, std::hypot(d.x, d.y));
            }
            wantPitch = std::clamp(wantPitch, -0.9f, 0.9f);
            const float speed = (target ? 3.6f : 1.0f) * (BigGameHunter() ? 1.5f : 1.0f);
            s.yaw = WrapAngle(Approach(s.yaw, WrapAngle(wantYaw - s.yaw), speed * a_dt));
            s.pitch = Approach(s.pitch, wantPitch - s.pitch, speed * a_dt);

            const float cy = std::cos(s.yaw), sy = std::sin(s.yaw), cp = std::cos(s.pitch), sp = std::sin(s.pitch);
            yawNode->local.rotate = Matrix(cy, sy, 0, -sy, cy, 0, 0, 0, 1);
            pitchNode->local.rotate = Matrix(1, 0, 0, 0, cp, -sp, 0, sp, cp);
            RE::NiUpdateData ctx{};
            yawNode->Update(ctx);
            if (auto boltNode = root->GetObjectByName(kBolt)) boltNode->SetAppCulled(s.reload > interval * 0.5f);

            if (target && s.reload <= 0.0f && s.bolts > 0 && std::abs(WrapAngle(wantYaw - s.yaw)) < 0.05f && std::abs(wantPitch - s.pitch) < 0.05f) {
                s.reload = interval;
                --s.bolts;
                SetMagnitude(g_forms.bolt[s.tier], 0, (g_settings.sentryDamage + g_settings.sentryDamagePerLevel * player->GetLevel()) * Power(s.tier));
                RE::ProjectileHandle          result;
                RE::Projectile::ProjectileRot rot{ -s.pitch, s.yaw };
                RE::Projectile::LaunchSpell(&result, player, g_forms.bolt[s.tier], muzzleNode->world.translate, rot);
                PlaySound(0x02008E34, s.pos);  // WPNCrossbowFire (Dawnguard)
                if (s.bolts == 0) s.left = std::min(s.left, 1.5f);
            }
        }
        for (auto& s : g_sentries) {
            if (s.left > 0.0f) continue;
            PlaySound(0x00018289, s.pos);  // TRPBearTrapFire
            RemoveById(s.ref);
            if (g_settings.logging) logger::info("Sentry spent ({} bolts left)", s.bolts);
            Notify(s.bolts == 0 ? "Your sentry is out of bolts" : "Your sentry broke");
        }
        std::erase_if(g_sentries, [](const Sentry& s) { return s.left <= 0.0f; });
    }

    void UpdateOrphans(float a_dt)
    {
        static float wait = 0.0f;
        if (g_orphans.empty() || (wait -= a_dt) > 0.0f) return;
        wait = 3.0f;
        std::erase_if(g_orphans, [](RE::FormID id) {
            auto ref = OurRef(id);
            if (ref) Remove(ref);
            return ref != nullptr;
        });
        if (g_orphans.size() > 400) g_orphans.erase(g_orphans.begin(), g_orphans.begin() + 100);
    }

    // ---------------------------------------------------------------- released items

    // ---------------------------------------------------------------- released items
    struct Thrown
    {
        RE::ObjectRefHandle ref;
        Kind                kind = Kind::kNone;
        int                 tier = 0;
        RE::NiPoint3        lastVel;
        float               age = 0.0f;
        float               still = 0.0f;
        int                 frames = 0;
        float               peak = 0.0f;
    };
    std::vector<Thrown>              g_thrown;
    std::mutex                       g_droppedLock;
    std::vector<RE::ObjectRefHandle> g_dropped;  // from HIGGS's callback, consumed in Tick

    void OnDropped(bool, RE::TESObjectREFR* a_ref)
    {
        if (KindOf(a_ref) == Kind::kNone) return;
        std::scoped_lock l(g_droppedLock);
        g_dropped.push_back(a_ref->GetHandle());
    }

    // An actor right next to the object (for setups where thrown clutter passes through bodies).
    bool TouchesActor(const RE::NiPoint3& a_pos)
    {
        for (auto& a : Actors(false)) {
            const auto p = a->GetPosition();
            const auto c = BodyCentre(a.get());
            const float top = c.z + (c.z - p.z) + 10.0f;
            if (std::hypot(p.x - a_pos.x, p.y - a_pos.y) < 32.0f && a_pos.z > p.z - 5.0f && a_pos.z < top) return true;
        }
        return false;
    }

    void UpdateThrown(float a_dt)
    {
        {
            std::scoped_lock l(g_droppedLock);
            for (auto& h : g_dropped) {
                auto ref = h.get();
                if (!ref) continue;
                std::erase_if(g_thrown, [&](const Thrown& t) { return t.ref == h; });
                Thrown t;
                t.ref = h;
                const auto info = InfoOf(ref.get());
                t.kind = info.kind;
                t.tier = info.tier;
                g_thrown.push_back(t);
            }
            g_dropped.clear();
        }

        for (auto& t : g_thrown) {
            auto ref = t.ref.get();
            // gone, stashed, or caught again
            if (!ref || ref->IsDisabled() || ref->IsDeleted() || g_higgs->GetGrabbedObject(true) == ref.get() || g_higgs->GetGrabbedObject(false) == ref.get()) {
                t.kind = Kind::kNone;
                continue;
            }
            t.age += a_dt;
            const auto v = Velocity(ref.get());
            if (!v || !ref->Is3DLoaded()) {
                if (t.age > 5.0f) t.kind = Kind::kNone;
                continue;
            }
            const auto  pos = ref->Get3D()->world.translate;
            const float speed = v->Length();
            const float before = t.lastVel.Length();
            t.peak = std::max(t.peak, speed);
            const float jolt = t.frames >= 2 ? (*v - t.lastVel).Length() : 0.0f;
            t.lastVel = *v;
            ++t.frames;
            t.still = speed < 12.0f ? t.still + a_dt : 0.0f;

            bool go = false;
            switch (t.kind) {
            case Kind::kMolotov:
                go = (before >= g_settings.molotovBreakSpeed && jolt > g_settings.molotovBreakSpeed * 0.45f) ||
                     (t.frames > 3 && speed >= g_settings.molotovBreakSpeed && TouchesActor(pos));
                break;
            case Kind::kCaltrops:
                go = (before >= 180.0f && jolt > 90.0f) || (t.frames > 3 && speed >= 250.0f && TouchesActor(pos)) || t.still > 0.4f;
                break;
            case Kind::kSentry:
                go = t.still > 0.25f || t.age > 5.0f;
                break;
            default:
                break;
            }
            if (go) {
                auto cell = ref->GetParentCell();
                if (g_settings.logging) logger::info("Impact: speed {:.0f}, jolt {:.0f}, top speed {:.0f}, {:.2f} s after release", before, jolt, t.peak, t.age);
                const auto kind = t.kind;
                const auto tier = t.tier;
                t.kind = Kind::kNone;
                Remove(ref.get());
                if (kind == Kind::kMolotov) Shatter(pos, cell, tier);
                else if (kind == Kind::kCaltrops) Scatter(pos, cell, tier);
                else Deploy(pos, cell, tier);
            } else if (t.kind == Kind::kMolotov && (t.still > 1.0f || t.age > 15.0f)) {
                if (g_settings.logging) logger::info("Molotov landed without breaking (top speed {:.0f}, needs {:.0f})", t.peak, g_settings.molotovBreakSpeed);
                t.kind = Kind::kNone;  // still a bottle on the floor: pick it up and throw it properly
            }
        }
        std::erase_if(g_thrown, [](const Thrown& t) { return t.kind == Kind::kNone; });
    }


    // ---------------------------------------------------------------- drawing into the off hand
    struct DrawRequest
    {
        int  kind = -1;  // 0-2
        int  tier = -1;  // 0-4, or -1 = best you carry
        bool fromVrik = false;
    };
    std::mutex               g_requestLock;
    std::optional<DrawRequest> g_request;  // set by the equip hook (any thread), used in Tick

    enum class Phase
    {
        kIdle,
        kWaiting,   // request in, waiting until HIGGS can take something in the off hand
        kGrabbing,  // spawned, asking HIGGS to hold it
        kHeld
    };
    struct Draw
    {
        Phase               phase = Phase::kIdle;
        DrawRequest         req;
        RE::ObjectRefHandle ref;
        Clock::time_point   since{}, lastAsk{}, heldAt{};
        int                 regrabs = 0;
    } g_draw;

    Clock::time_point g_lastSpotDrawAt{};
    int               g_lastSpotDrawKind = -1;
    Clock::time_point g_lastGripPressAt{};
    RE::NiPoint3      g_lastGripLocal{};
    int               g_forcedRelease = 0;  // >0: we disabled the off hand to make HIGGS throw
    std::atomic<std::int64_t> g_stashedAt{ 0 };

    std::int64_t NowTicks() { return Clock::now().time_since_epoch().count(); }
    bool         StashedRecently()
    {
        const auto t = g_stashedAt.load();
        return t != 0 && Clock::duration(NowTicks() - t) < 2s;
    }

    void OnStashed(bool, RE::TESForm* a_form)
    {
        if (InfoOf(a_form).kind != Kind::kNone) g_stashedAt = NowTicks();  // VRIK may try to equip what goes in the backpack
    }

    void PutBack(RE::TESObjectREFR* a_ref)
    {
        g_stashedAt = NowTicks();
        RE::PlayerCharacter::GetSingleton()->PickUpObject(a_ref, 1, false, false);
    }

    // The tier to draw: the one asked for if you have it, else the best one you carry.
    RE::TESObjectWEAP* Pick(RE::PlayerCharacter* a_player, int a_kind, int a_tier)
    {
        if (a_tier >= 0 && a_player->GetItemCount(g_forms.items[a_kind][a_tier]) > 0) return g_forms.items[a_kind][a_tier];
        for (int t = kTiers - 1; t >= 0; --t)
            if (a_player->GetItemCount(g_forms.items[a_kind][t]) > 0) return g_forms.items[a_kind][t];
        return nullptr;
    }

    void Request(const DrawRequest& a_req)
    {
        std::scoped_lock l(g_requestLock);
        g_request = a_req;
    }

    void LearnSpot(int a_kind, int a_tier)
    {
        const auto local = g_lastGripLocal;
        const bool moved = !g_settings.spotKnown[a_kind] || (local - g_settings.spot[a_kind]).Length() > 3.0f;
        const bool retier = g_settings.spotTier[a_kind] != a_tier + 1;
        g_settings.spot[a_kind] = local;
        g_settings.spotKnown[a_kind] = true;
        g_settings.spotTier[a_kind] = a_tier + 1;
        if (!moved && !retier) return;
        SetIniValues({ { kSpotKeys[a_kind], std::format("{:.1f}, {:.1f}, {:.1f}", local.x, local.y, local.z) },
            { kSpotTierKeys[a_kind], std::to_string(a_tier + 1) } });
        logger::info("{} holster learned from VRIK's draw: right {:.1f}, forward {:.1f}, up {:.1f} (from your pelvis), tier {}", kKindNames[a_kind], local.x, local.y,
            local.z, kTierNames[a_tier]);
        if (moved) Notify("Holster Throwables: holster spot learned");
    }

    void ForceRelease()
    {
        const bool off = OffIsLeft();
        if (g_higgs->IsDisabled(off)) return;
        g_higgs->DisableHand(off);  // HIGGS lets go with the hand's velocity: a normal throw
        g_forcedRelease = 1;
    }

    // Spawn one at the off hand and give it to HIGGS.
    bool Spawn(RE::PlayerCharacter* a_player)
    {
        const bool off = OffIsLeft();
        auto       item = Pick(a_player, g_draw.req.kind, g_draw.req.tier);
        if (!item) {
            Notify(std::format("No {}s left", kKindNames[g_draw.req.kind]).c_str());
            if (g_settings.logging) logger::info("Draw {}: none left", kKindNames[g_draw.req.kind]);
            return false;
        }
        auto at = OffhandPos(a_player);
        auto handle = a_player->RemoveItem(item, 1, RE::ITEM_REMOVE_REASON::kDropping, nullptr, nullptr, &at, nullptr);
        auto ref = handle.get();
        if (!ref) {
            logger::warn("Could not take {} out of the inventory", item->GetName());
            return false;
        }
        g_higgs->GrabObject(ref.get(), off);
        g_draw.ref = handle;
        g_draw.lastAsk = Clock::now();
        if (g_settings.logging) logger::info("Draw {} ({}) into the off hand", item->GetName(), g_draw.req.fromVrik ? "VRIK holster draw" : "grip at its holster");
        return true;
    }

    void UpdateDraw(RE::PlayerCharacter* a_player, RE::TESObjectREFR* a_held, std::uint64_t a_edges)
    {
        const bool off = OffIsLeft();
        const auto now = Clock::now();

        // a new request (VRIK's equip, or a grip at a learned holster)
        std::optional<DrawRequest> req;
        {
            std::scoped_lock l(g_requestLock);
            req.swap(g_request);
        }
        if (req) {
            if (req->fromVrik && g_settings.learnHolster && now - g_lastGripPressAt < 1500ms) LearnSpot(req->kind, req->tier);
            if (req->fromVrik && ((g_lastSpotDrawKind == req->kind && now - g_lastSpotDrawAt < 2s) || g_draw.phase != Phase::kIdle)) {
                if (g_settings.logging) logger::info("VRIK's draw of a {} ignored: already drawing one", kKindNames[req->kind]);
            } else if (a_held || g_draw.phase != Phase::kIdle) {
                if (g_settings.logging) logger::info("Draw {}: your off hand is already holding something", kKindNames[req->kind]);
            } else {
                g_draw = {};
                g_draw.phase = Phase::kWaiting;
                g_draw.req = *req;
                g_draw.since = now;
            }
        }

        switch (g_draw.phase) {
        case Phase::kIdle:
            break;
        case Phase::kWaiting:
            // VRIK can switch HIGGS's off hand off for a moment during its draw: wait for it.
            if (!OffHeldDown() && now - g_draw.since > 150ms) {
                if (g_settings.logging) logger::info("Draw cancelled: grip let go before the hand was free");
                g_draw.phase = Phase::kIdle;
            } else if (a_held) {
                g_draw.phase = Phase::kIdle;
            } else if (!g_forcedRelease && g_higgs->CanGrabObject(off)) {
                g_draw.phase = Spawn(a_player) ? Phase::kGrabbing : Phase::kIdle;
                g_draw.since = now;
            } else if (now - g_draw.since > 3s) {
                logger::info("Draw {}: HIGGS's off hand stayed unavailable for 3 s (disabled {}), nothing drawn", kKindNames[g_draw.req.kind], g_higgs->IsDisabled(off));
                Notify("That hand isn't free");
                g_draw.phase = Phase::kIdle;
            }
            break;
        case Phase::kGrabbing:
            {
                auto ref = g_draw.ref.get();
                if (!ref || ref->IsDisabled()) {
                    g_draw.phase = Phase::kIdle;
                } else if (a_held == ref.get()) {
                    g_draw.phase = Phase::kHeld;
                    g_draw.heldAt = now;
                    if (!OffHeldDown()) {
                        // let go while it was appearing: back into the inventory rather than onto the floor
                        if (g_settings.logging) logger::info("Grip already let go as HIGGS took it: putting it back");
                        PutBack(ref.get());
                        g_draw.phase = Phase::kIdle;
                    }
                } else if (!OffHeldDown()) {
                    if (g_settings.logging) logger::info("Grip let go before HIGGS took it: putting it back");
                    PutBack(ref.get());
                    g_draw.phase = Phase::kIdle;
                } else if (now - g_draw.since > 4s) {
                    logger::info("HIGGS did not take the item; returning it to the inventory");
                    PutBack(ref.get());
                    g_draw.phase = Phase::kIdle;
                } else if (!a_held && !g_higgs->IsDisabled(off) && now - g_draw.lastAsk > 400ms && ref->Get3D()) {
                    g_higgs->GrabObject(ref.get(), off);  // keep asking while VRIK finishes its draw
                    g_draw.lastAsk = now;
                }
            }
            break;
        case Phase::kHeld:
            {
                auto ref = g_draw.ref.get();
                if (!ref) {
                    g_draw.phase = Phase::kIdle;
                } else if (a_held != ref.get()) {
                    // Let go by something other than you (VRIK finishing its draw): pick it back up, a few times at most.
                    if (OffHeldDown() && !g_forcedRelease && now - g_draw.heldAt < 3s && g_draw.regrabs < 3 && !ref->IsDisabled() && !ref->IsDeleted() &&
                        !(a_edges & kGripBit)) {
                        ++g_draw.regrabs;
                        logger::info("Drawn item was let go with grip still down; grabbing it again ({}/3)", g_draw.regrabs);
                        g_higgs->GrabObject(ref.get(), off);
                        g_draw.lastAsk = now;
                        g_draw.since = now;
                        g_draw.phase = Phase::kGrabbing;
                    } else {
                        g_draw.phase = Phase::kIdle;
                    }
                }
            }
            break;
        }
    }

    // Grip at a learned holster with an empty off hand: draw from it (VRIK can't while a crossbow is out).
    void UpdateSpotGrip(RE::PlayerCharacter* a_player, RE::TESObjectREFR* a_held, std::uint64_t a_edges)
    {
        if (!(a_edges & kGripBit)) return;
        g_lastGripPressAt = Clock::now();
        g_lastGripLocal = HandLocal(a_player);
        if (!g_settings.holsterGrip || a_held || g_forcedRelease || g_draw.phase != Phase::kIdle || g_higgs->IsDisabled(OffIsLeft())) return;
        float dist = 0.0f;
        const int kind = SpotAt(a_player, g_settings.holsterRadius, &dist);
        if (kind < 0) return;
        if (OffhandAtQuiver(a_player)) {
            if (g_settings.logging) logger::info("Grip at the {} holster but also at the ICR quiver: left to ICR", kKindNames[kind]);
            return;
        }
        if (g_settings.logging) logger::info("Grip at your {} holster ({:.1f} away)", kKindNames[kind], dist);
        g_lastSpotDrawAt = Clock::now();
        g_lastSpotDrawKind = kind;
        Request({ kind, g_settings.spotTier[kind] - 1, false });
    }

    // While holding one of ours: throw on your real grip release (VRIK can hide that release from HIGGS after
    // a holster draw), or put it back if you let go at its holster.
    struct Sheath
    {
        RE::ObjectRefHandle ref;
        bool                armed = false;
        bool                inZone = false;
    } g_sheath;
    bool g_hoverZone = false;

    void UpdateHeld(RE::PlayerCharacter* a_player, RE::TESObjectREFR* a_held, std::uint64_t a_falling)
    {
        const bool off = OffIsLeft();
        if (g_forcedRelease > 0 && ++g_forcedRelease > 3 && (!OffHeldDown() || g_forcedRelease > 600)) {
            g_higgs->EnableHand(off);
            g_forcedRelease = 0;
        }

        const auto info = InfoOf(a_held);

        // hovering an empty hand over a learned holster: a light tick so you can find it
        if (!a_held && g_settings.holsterGrip) {
            const bool over = SpotAt(a_player, g_settings.holsterRadius) >= 0;
            if (over && !g_hoverZone) Rumble(g_settings.hapticStrength * 2.0f);
            g_hoverZone = over;
        } else {
            g_hoverZone = false;
        }

        // the one we held last frame was let go
        auto last = g_sheath.ref.get();
        if (last && last.get() != a_held) {
            if (g_settings.sheathOnRelease && g_sheath.armed && g_sheath.inZone && !last->IsDisabled() && !last->IsDeleted() && last->GetParentCell() &&
                g_draw.phase != Phase::kGrabbing) {
                PutBack(last.get());
                Rumble(g_settings.hapticStrength * 5.0f);
                if (g_settings.logging) logger::info("{} put back in its holster", last->GetName());
            }
            g_sheath = {};
        }
        if (info.kind == Kind::kNone) {
            g_sheath = {};
            return;
        }

        // your grip and trigger are both up but HIGGS still holds it: make it let go (with the throw)
        if (!OffHeldDown() && (a_falling & (kGripBit | kTriggerBit)) && !g_forcedRelease) {
            if (g_settings.logging) logger::info("Released {} (forced: HIGGS had not seen the release)", a_held->GetName());
            ForceRelease();
        }

        const int   k = Idx(info.kind);
        const auto  at = SpotWorld(a_player, BodyFrame(a_player), k);
        const float dist = at ? OffhandPos(a_player).GetDistance(*at) : 1e9f;
        if (!g_sheath.ref || g_sheath.ref.get().get() != a_held) {
            g_sheath.ref = a_held->GetHandle();
            g_sheath.armed = dist > g_settings.holsterRadius;  // drawn at the holster: leave it once first
            g_sheath.inZone = false;
        }
        if (!g_sheath.armed && dist > g_settings.holsterRadius * 1.3f) g_sheath.armed = true;
        const bool inZone = g_sheath.armed && dist <= g_settings.holsterRadius && g_settings.sheathOnRelease;
        if (inZone) Rumble(g_sheath.inZone ? g_settings.hapticStrength : g_settings.hapticStrength * 3.0f);
        g_sheath.inZone = inZone;
    }

    void UpdateRag(float a_dt, RE::TESObjectREFR* a_held)
    {
        static RE::FormID              litRef = 0;
        static float                   litLeft = 0.0f;
        static const RE::BSFixedString kFlame("HT_Flame");
        litLeft -= a_dt;
        if (!g_settings.molotovLit || !g_forms.ragFire || KindOf(a_held) != Kind::kMolotov || !a_held->Is3DLoaded()) return;
        if (litRef == a_held->GetFormID() && litLeft > 0.0f) return;
        if (auto node = a_held->Get3D()->GetObjectByName(kFlame)) {
            a_held->ApplyArtObject(g_forms.ragFire, 30.0f, nullptr, false, false, node);
            if (litRef != a_held->GetFormID()) PlaySound(0x00042526, node->world.translate);  // TRPOilIgniteLowSD
            litRef = a_held->GetFormID();
            litLeft = 29.5f;
        }
    }

    // ---------------------------------------------------------------- per frame (main thread, after HIGGS and VRIK)
    void Tick()
    {
        static Clock::time_point last{};
        const auto               now = Clock::now();
        const float              dt = std::clamp(std::chrono::duration<float>(now - last).count(), 0.0f, 0.1f);
        last = now;

        const auto edges = g_offEdges.exchange(0);
        const auto falling = g_offFalling.exchange(0);
        if (!g_settings.enabled || !g_higgs || !g_forms.ok) return;
        auto player = RE::PlayerCharacter::GetSingleton();
        if (!player || !player->Is3DLoaded() || !player->GetParentCell()) return;
        if (auto ui = RE::UI::GetSingleton(); ui && ui->GameIsPaused()) return;
        UpdateMark(player);

        // HIGGS re-reads its INI on load; the off hand needs this to hold things next to a crossbow.
        if (g_settings.allowHiggsOffhandGrab) {
            double allow = 1.0;
            if (g_higgs->GetSettingDouble("AllowGrabWithTwoHandedOffhand", allow) && allow == 0.0) {
                g_higgs->SetSettingDouble("AllowGrabWithTwoHandedOffhand", 1.0);
                logger::info("Switched HIGGS AllowGrabWithTwoHandedOffhand on");
            }
        }

        if (!g_kitGiven && g_settings.starterKit) {
            g_kitGiven = true;
            player->AddObjectToContainer(g_forms.items[0][0], nullptr, 5, nullptr);
            player->AddObjectToContainer(g_forms.items[1][0], nullptr, 5, nullptr);
            player->AddObjectToContainer(g_forms.items[2][0], nullptr, 3, nullptr);
            RE::DebugNotification("Holster Throwables: starter kit added");
            logger::info("Starter kit added");
        }

        auto held = g_higgs->GetGrabbedObject(OffIsLeft());
        UpdateSpotGrip(player, held, edges);
        UpdateDraw(player, held, edges);
        held = g_higgs->GetGrabbedObject(OffIsLeft());
        UpdateHeld(player, held, falling);
        UpdateRag(dt, held);
        UpdateThrown(dt);
        UpdateFires(dt);
        UpdateFields(dt);
        UpdateSentries(dt);
        UpdateOrphans(dt);
    }

    // ---------------------------------------------------------------- equip interception
    using EquipFn = void (*)(RE::ActorEquipManager*, RE::Actor*, RE::TESBoundObject*, RE::ExtraDataList*, std::uint32_t, const RE::BGSEquipSlot*, bool, bool, bool, bool);
    EquipFn g_origEquip = nullptr;

    bool ItemMenuOpen()
    {
        auto ui = RE::UI::GetSingleton();
        return ui && (ui->IsMenuOpen(RE::InventoryMenu::MENU_NAME) || ui->IsMenuOpen(RE::FavoritesMenu::MENU_NAME) || ui->IsMenuOpen("ContainerMenu") ||
                         ui->IsMenuOpen("BarterMenu") || ui->IsMenuOpen("GiftMenu"));
    }

    void HookedEquip(RE::ActorEquipManager* a_mgr, RE::Actor* a_actor, RE::TESBoundObject* a_obj, RE::ExtraDataList* a_xList, std::uint32_t a_count,
        const RE::BGSEquipSlot* a_slot, bool a_queue, bool a_force, bool a_sounds, bool a_now)
    {
        if (const auto info = InfoOf(a_obj); info.kind != Kind::kNone && g_settings.enabled && g_higgs && a_actor && a_actor->IsPlayerRef()) {
            // The item menus are the one place that really equips it, so it can be put in a VRIK holster.
            if (!ItemMenuOpen()) {
                if (StashedRecently()) {
                    if (g_settings.logging) logger::info("Ignored an equip right after {} was stashed", a_obj->GetName());
                } else {
                    if (g_settings.logging) logger::info("{} equip from {}: not equipped, drawn into the off hand", a_obj->GetName(), win::ModuleNameOf(_ReturnAddress()));
                    Request({ Idx(info.kind), info.tier, true });
                }
                return;  // never equipped: the crossbow stays where it is
            }
        }
        g_origEquip(a_mgr, a_actor, a_obj, a_xList, a_count, a_slot, a_queue, a_force, a_sounds, a_now);
    }

    bool InstallHooks()
    {
        SKSE::AllocTrampoline(64);
        REL::Relocation<std::uintptr_t> equip{ RE::Offset::ActorEquipManager::EquipObject };
        std::string                     why;
        g_origEquip = reinterpret_cast<EquipFn>(detour::Install(equip.address(), reinterpret_cast<std::uintptr_t>(&HookedEquip), why));
        logger::info("EquipObject: {} ({})", g_origEquip ? "hooked" : "NOT hooked", why);
        return g_origEquip != nullptr;
    }

    // ---------------------------------------------------------------- save data (what is still in the world)
    constexpr std::uint32_t kSaveId = 'HTVR';
    constexpr std::uint32_t kRecord = 'WRLD';
    constexpr std::uint32_t kRecordVersion = 3;

    void ResetState()
    {
        g_fires.clear();
        g_fields.clear();
        g_sentries.clear();
        g_orphans.clear();
        g_thrown.clear();
        {
            std::scoped_lock l(g_droppedLock);
            g_dropped.clear();
        }
        {
            std::scoped_lock l(g_requestLock);
            g_request.reset();
        }
        g_draw = {};
        g_sheath = {};
        g_kitGiven = false;
        g_lastTrapTeeth = -1;
        if (g_forcedRelease && g_higgs) g_higgs->EnableHand(OffIsLeft());
        g_forcedRelease = 0;
    }

    void OnSave(SKSE::SerializationInterface* a_intfc)
    {
        if (!a_intfc->OpenRecord(kRecord, kRecordVersion)) return;
        const auto W = [&](const auto& v) { a_intfc->WriteRecordData(&v, sizeof(v)); };
        W(static_cast<std::uint32_t>(g_kitGiven));
        W(static_cast<std::uint32_t>(g_sentries.size()));
        for (auto& s : g_sentries) {
            W(s.ref), W(s.pos.x), W(s.pos.y), W(s.pos.z), W(s.left), W(s.bolts), W(s.baseYaw), W(s.tier);
        }
        W(static_cast<std::uint32_t>(g_fields.size()));
        for (auto& f : g_fields) {
            W(f.pos.x), W(f.pos.y), W(f.pos.z), W(f.left), W(f.radius), W(f.tier);
            W(static_cast<std::uint32_t>(f.refs.size()));
            for (auto id : f.refs) W(id);
        }
        W(static_cast<std::uint32_t>(g_orphans.size()));
        for (auto id : g_orphans) W(id);
        W(static_cast<std::int32_t>(g_lastTrapTeeth));
    }

    void OnLoad(SKSE::SerializationInterface* a_intfc)
    {
        std::uint32_t type, version, length;
        while (a_intfc->GetNextRecordInfo(type, version, length)) {
            if (type != kRecord || version < 1 || version > kRecordVersion) continue;
            bool       good = true;
            const auto R = [&](auto& v) { good = good && a_intfc->ReadRecordData(&v, sizeof(v)) == sizeof(v); };
            const auto N = [&]() {
                std::uint32_t n = 0;
                R(n);
                return good && n < 10000 ? n : 0u;
            };
            std::uint32_t kit = 0;
            R(kit);
            g_kitGiven = kit != 0;
            for (auto n = N(); n && good; --n) {
                Sentry s;
                R(s.ref), R(s.pos.x), R(s.pos.y), R(s.pos.z), R(s.left), R(s.bolts), R(s.baseYaw);
                if (version >= 2) R(s.tier);
                s.tier = std::clamp(s.tier, 0, kTiers - 1);
                s.yaw = s.baseYaw;
                if (good) g_sentries.push_back(s);
            }
            for (auto n = N(); n && good; --n) {
                CaltropField f;
                R(f.pos.x), R(f.pos.y), R(f.pos.z), R(f.left);
                if (version >= 2) R(f.radius), R(f.tier);
                f.tier = std::clamp(f.tier, 0, kTiers - 1);
                if (f.radius <= 0.0f) f.radius = g_settings.caltropRadius;
                for (auto m = N(); m && good; --m) {
                    RE::FormID id = 0;
                    R(id);
                    f.refs.push_back(id);
                }
                if (good) g_fields.push_back(std::move(f));
            }
            for (auto n = N(); n && good; --n) {
                RE::FormID id = 0;
                R(id);
                g_orphans.push_back(id);
            }
            if (version >= 3) {
                std::int32_t teeth = -1;
                R(teeth);
                if (good) g_lastTrapTeeth = std::clamp(teeth, -1, 6);
            }
            logger::info("Save data: {} sentry(s), {} caltrop field(s)", g_sentries.size(), g_fields.size());
        }
    }

    // ---------------------------------------------------------------- MCM (script HolsterThrowables_Native)
    // Every MCM option is a setting by INI key. Bools are 0/1; menus are an index.
    struct Option
    {
        const char* key;
        char        type;  // 'b' bool, 'f' float, 'i' int
        void*       ptr;
        float       lo, hi;
        int         offset = 0;  // menu index = value + offset (Dragon's Teeth: -1 is "last bear trap")
    };
    std::vector<Option> g_options;
    Settings            g_defaults;
    std::mutex          g_iniLock;

    void BuildOptions()
    {
        auto& s = g_settings;
        g_options = {
            { "holstergrip", 'b', &s.holsterGrip, 0, 1 },
            { "learnholsterfromvrik", 'b', &s.learnHolster, 0, 1 },
            { "holsterradius", 'f', &s.holsterRadius, 5, 60 },
            { "sheathonrelease", 'b', &s.sheathOnRelease, 0, 1 },
            { "haptics", 'b', &s.haptics, 0, 1 },
            { "hapticstrength", 'f', &s.hapticStrength, 0, 1 },
            { "lefthandedmode", 'b', &s.leftHandedMode, 0, 1 },
            { "hurtplayer", 'b', &s.hurtPlayer, 0, 1 },
            { "hurtallies", 'b', &s.hurtAllies, 0, 1 },
            { "logging", 'b', &s.logging, 0, 1 },
            { "molotovbreakspeed", 'f', &s.molotovBreakSpeed, 50, 3000 },
            { "molotovburstdamage", 'f', &s.molotovBurst, 0, 5000 },
            { "molotovburndamage", 'f', &s.molotovBurn, 0, 5000 },
            { "molotovradius", 'f', &s.molotovRadius, 40, 600 },
            { "molotovduration", 'f', &s.molotovDuration, 1, 60 },
            { "molotovlit", 'b', &s.molotovLit, 0, 1 },
            { "caltropcount", 'i', &s.caltropCount, 1, 40 },
            { "caltropradius", 'f', &s.caltropRadius, 30, 400 },
            { "caltropdamage", 'f', &s.caltropDamage, 0, 5000 },
            { "caltropslow", 'f', &s.caltropSlow, 0, 95 },
            { "caltropduration", 'f', &s.caltropDuration, 5, 600 },
            { "sentrydamage", 'f', &s.sentryDamage, 0, 5000 },
            { "sentrydamageperlevel", 'f', &s.sentryDamagePerLevel, 0, 100 },
            { "sentryinterval", 'f', &s.sentryInterval, 0.3f, 20 },
            { "sentrybolts", 'i', &s.sentryBolts, 1, 500 },
            { "sentryduration", 'f', &s.sentryDuration, 5, 600 },
            { "sentryrange", 'f', &s.sentryRange, 200, 5000 },
            { "ordinatorperks", 'b', &s.ordinator, 0, 1 },
            { "teethmolotov", 'f', &s.teeth[0], 0, 10 },
            { "teethcaltrops", 'f', &s.teeth[1], 0, 10 },
            { "teethsentry", 'f', &s.teeth[2], 0, 10 },
            { "dragonsteeth", 'i', &s.dragonsTeeth, -1, 6, 1 },
            { "dragonsteethdefault", 'i', &s.dragonsTeethDefault, 0, 6 },
        };
        for (int k = 0; k < kKinds; ++k) {
            g_options.push_back({ kSpotSlotKeys[k], 'i', &s.spotSlot[k], 0, static_cast<float>(kSlotOff) });
            g_options.push_back({ kSpotTierKeys[k], 'i', &s.spotTier[k], 0, static_cast<float>(kTiers) });
        }
    }

    const Option* FindOption(const std::string& a_key)
    {
        for (auto& o : g_options)
            if (a_key == o.key) return &o;
        return nullptr;
    }

    // the same field in another Settings (the defaults)
    template <class T>
    T& Twin(const Option& a_o, Settings& a_other)
    {
        const auto off = static_cast<const std::byte*>(a_o.ptr) - reinterpret_cast<const std::byte*>(&g_settings);
        return *reinterpret_cast<T*>(reinterpret_cast<std::byte*>(&a_other) + off);
    }

    float ReadOption(const Option& a_o, Settings* a_from = nullptr)
    {
        float v = 0.0f;
        switch (a_o.type) {
        case 'b': v = (a_from ? Twin<bool>(a_o, *a_from) : *static_cast<bool*>(a_o.ptr)) ? 1.0f : 0.0f; break;
        case 'i': v = static_cast<float>(a_from ? Twin<int>(a_o, *a_from) : *static_cast<int*>(a_o.ptr)); break;
        default: v = a_from ? Twin<float>(a_o, *a_from) : *static_cast<float*>(a_o.ptr); break;
        }
        return v + static_cast<float>(a_o.offset);
    }

    std::string OptionText(const Option& a_o)
    {
        switch (a_o.type) {
        case 'b': return *static_cast<bool*>(a_o.ptr) ? "1" : "0";
        case 'i':
            if (a_o.ptr == &g_settings.dragonsTeeth || a_o.ptr == &g_settings.dragonsTeethDefault) {
                const int v = *static_cast<int*>(a_o.ptr);
                return v < 0 ? "last" : kTeethNames[v];
            }
            return std::to_string(*static_cast<int*>(a_o.ptr));
        default: return std::format("{:g}", *static_cast<float*>(a_o.ptr));
        }
    }

    void WriteOption(const Option& a_o, float a_menuValue)
    {
        const float v = std::clamp(a_menuValue - static_cast<float>(a_o.offset), a_o.lo, a_o.hi);
        switch (a_o.type) {
        case 'b': *static_cast<bool*>(a_o.ptr) = v != 0.0f; break;
        case 'i': *static_cast<int*>(a_o.ptr) = static_cast<int>(std::lround(v)); break;
        default: *static_cast<float*>(a_o.ptr) = v; break;
        }
    }

    void Applied(const Option& a_o)
    {
        const std::string key = a_o.key;
        if (key == "molotovduration") ApplyHazardTimes();
        if (key == "ordinatorperks") LoadOrdinator();
        for (int k = 0; k < kKinds; ++k) {
            if (key == kSpotSlotKeys[k]) {
                const int slot = g_settings.spotSlot[k];
                logger::info("MCM: {} holster -> {}", kKindNames[k], kSlotNames[slot]);
                if (slot > 0 && slot < kSlotOff && g_vrik.hand[slot] == 2)
                    RE::DebugNotification("Holster Throwables: VRIK only lets the right hand use that holster; the left grip still works here");
            }
        }
    }

    float PGetValue(RE::StaticFunctionTag*, RE::BSFixedString a_key)
    {
        auto o = FindOption(Lower(a_key.c_str()));
        return o ? ReadOption(*o) : 0.0f;
    }

    float PGetDefault(RE::StaticFunctionTag*, RE::BSFixedString a_key)
    {
        auto o = FindOption(Lower(a_key.c_str()));
        return o ? ReadOption(*o, &g_defaults) : 0.0f;
    }

    void PSetValue(RE::StaticFunctionTag*, RE::BSFixedString a_key, float a_value)
    {
        auto o = FindOption(Lower(a_key.c_str()));
        if (!o) return;
        WriteOption(*o, a_value);
        {
            std::scoped_lock l(g_iniLock);
            SetIniValues({ { o->key, OptionText(*o) } });
        }
        SKSE::GetTaskInterface()->AddTask([o]() { Applied(*o); });
    }

    void PResetAll(RE::StaticFunctionTag*)
    {
        std::vector<std::pair<std::string, std::string>> values;
        for (auto& o : g_options) {
            WriteOption(o, ReadOption(o, &g_defaults));
            values.emplace_back(o.key, OptionText(o));
        }
        {
            std::scoped_lock l(g_iniLock);
            SetIniValues(values);
        }
        SKSE::GetTaskInterface()->AddTask([] {
            ApplyHazardTimes();
            LoadOrdinator();
        });
        logger::info("MCM: every setting reset to its default (learned holster spots kept)");
    }

    // "Mark here": a few seconds after the menu closes, the off hand's spot becomes that item's holster.
    std::atomic<int>  g_markKind{ -1 };
    std::atomic<int>  g_markSeconds{ 5 };
    std::atomic<bool> g_markStarted{ false };
    Clock::time_point g_markAt{};
    int               g_markBeats = 0;

    void PMarkSpot(RE::StaticFunctionTag*, std::int32_t a_kind, std::int32_t a_seconds)
    {
        if (a_kind < 0 || a_kind >= kKinds) return;
        g_markSeconds = std::clamp(a_seconds, 1, 15);
        g_markStarted = false;
        g_markKind = a_kind;
        logger::info("MCM: marking the {} holster in {} s", kKindNames[a_kind], a_seconds);
    }

    void UpdateMark(RE::PlayerCharacter* a_player)
    {
        const int kind = g_markKind;
        if (kind < 0) return;
        const auto now = Clock::now();
        if (!g_markStarted) {  // the count starts once the menu is closed
            g_markStarted = true;
            g_markAt = now + std::chrono::seconds(g_markSeconds.load());
            g_markBeats = 0;
        }
        const auto left = std::chrono::duration<float>(g_markAt - now).count();
        if (left > 0.0f) {
            // a tick every second so you know it's coming
            const int beat = static_cast<int>(std::ceil(left));
            if (beat != g_markBeats) {
                g_markBeats = beat;
                Rumble(g_settings.hapticStrength * 2.0f);
            }
            return;
        }
        g_markKind = -1;
        const auto local = HandLocal(a_player);
        g_settings.spot[kind] = local;
        g_settings.spotKnown[kind] = true;
        g_settings.spotSlot[kind] = 0;
        {
            std::scoped_lock l(g_iniLock);
            SetIniValues({ { kSpotKeys[kind], std::format("{:.1f}, {:.1f}, {:.1f}", local.x, local.y, local.z) }, { kSpotSlotKeys[kind], "0" } });
        }
        Rumble(g_settings.hapticStrength * 6.0f);
        RE::DebugNotification(std::format("Holster Throwables: {} holster marked", kKindNames[kind]).c_str());
        logger::info("MCM: {} holster marked at right {:.1f}, forward {:.1f}, up {:.1f}", kKindNames[kind], local.x, local.y, local.z);
    }

    RE::BSFixedString PStatus(RE::StaticFunctionTag*)
    {
        std::string t = g_ord.ok ? "Ordinator found." : "Ordinator not found (or switched off).";
        if (g_ord.ok) {
            t += Has(g_ord.bearTraps) ? " You have Bear Traps." : " You don't have Bear Traps yet.";
            const int c = TeethChoice();
            if (Has(g_ord.dragonsTeeth)) t += std::format(" Dragon's Teeth adds: {}.", kTeethNames[c]);
        }
        return t.c_str();
    }

    RE::BSFixedString PSlotInfo(RE::StaticFunctionTag*, std::int32_t a_slot)
    {
        if (a_slot < 1 || a_slot > 14) return "";
        if (!g_vrik.loaded) LoadVrikSlots();
        static const char* hands[3] = { "either hand", "left hand only", "right hand only" };
        return std::format("VRIK slot {}: {} in VRIK. Your left grip draws from it here either way.", a_slot, hands[std::clamp(g_vrik.hand[a_slot], 0, 2)]).c_str();
    }

    RE::BSScript::IVirtualMachine* g_vm = nullptr;

    bool RegisterNatives(RE::BSScript::IVirtualMachine* a_vm)
    {
        g_vm = a_vm;
        constexpr auto cls = "HolsterThrowables_Native"sv;
        a_vm->RegisterFunction("GetValue"sv, cls, PGetValue);
        a_vm->RegisterFunction("GetDefault"sv, cls, PGetDefault);
        a_vm->RegisterFunction("SetValue"sv, cls, PSetValue);
        a_vm->RegisterFunction("ResetAll"sv, cls, PResetAll);
        a_vm->RegisterFunction("MarkSpot"sv, cls, PMarkSpot);
        a_vm->RegisterFunction("Status"sv, cls, PStatus);
        a_vm->RegisterFunction("SlotInfo"sv, cls, PSlotInfo);
        return true;
    }

    // SkyUI registers a menu from a player alias's OnPlayerLoadGame; the MCM quest has none, so call its
    // OnGameReload after each load instead.
    void ReloadMCM()
    {
        auto quest = FindOurs<RE::TESQuest>(kMcmQuest);
        if (!quest || !g_vm) {
            logger::warn("MCM: quest or Papyrus VM missing");
            return;
        }
        auto policy = g_vm->GetObjectHandlePolicy();
        auto handle = policy ? policy->GetHandleForObject(RE::TESQuest::FORMTYPE, quest) : 0;
        if (!handle) {
            logger::warn("MCM: no script handle for the quest");
            return;
        }
        RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> cb;
        auto args = RE::MakeFunctionArguments();
        const bool ok = g_vm->DispatchMethodCall(handle, "HolsterThrowables_MCM"sv, "OnGameReload"sv, args, cb);
        logger::info("MCM reload dispatched: {}", ok);
    }

    // ---------------------------------------------------------------- plugin plumbing
    SKSEVRInterface*   g_vr = nullptr;
    SKSE::PluginHandle g_handle = 0;

    void SetupLog()
    {
        auto dir = logger::log_directory();
        if (!dir) return;
        auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>((*dir / "HolsterThrowables.log").string(), true);
        auto log = std::make_shared<spdlog::logger>("global", std::move(sink));
        log->set_level(spdlog::level::info);
        log->flush_on(spdlog::level::info);
        log->set_pattern("[%H:%M:%S.%e] [%l] %v");
        spdlog::set_default_logger(std::move(log));
    }

    void OnMessage(SKSE::MessagingInterface::Message* a_msg)
    {
        switch (a_msg->type) {
        case SKSE::MessagingInterface::kPostPostLoad:
            g_higgs = HiggsPluginAPI::GetHiggsInterface001();
            if (!g_higgs) {
                logger::critical("HIGGS interface not found. This mod needs HIGGS.");
                return;
            }
            logger::info("Connected to HIGGS build {}", g_higgs->GetBuildNumber());
            g_higgs->AddDroppedCallback(OnDropped);
            g_higgs->AddStashedCallback(OnStashed);
            g_higgs->AddPostVrikPostHiggsCallback(Tick);
            g_vr->RegisterForControllerState(g_handle, 0, OnControllerState);
            HookUpICR();
            break;
        case SKSE::MessagingInterface::kDataLoaded:
            if (g_settings.enabled) LoadForms();
            break;
        case SKSE::MessagingInterface::kPostLoadGame:
            g_markKind = -1;
            ReloadMCM();
            break;
        case SKSE::MessagingInterface::kNewGame:
            g_markKind = -1;
            break;
        default:
            break;
        }
    }
}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
    SKSE::Init(a_skse);
    SetupLog();
    logger::info("HolsterThrowables {} loading", kVersion);

    if (!REL::Module::IsVR()) {
        logger::critical("This plugin is for Skyrim VR only");
        return false;
    }
    g_handle = a_skse->GetPluginHandle();
    g_vr = static_cast<SKSEVRInterface*>(a_skse->QueryInterface(kInterface_VR));
    if (!g_vr || !g_vr->RegisterForControllerState) {
        logger::critical("Could not get the SKSE VR interface. SKSEVR 2.0.12 or newer is required.");
        return false;
    }

    LoadSettings();
    BuildOptions();
    SKSE::GetPapyrusInterface()->Register(RegisterNatives);
    if (g_settings.enabled && !InstallHooks()) {
        logger::critical("Holster draws can't be intercepted, so the mod is off");
        g_settings.enabled = false;
    }
    if (!SKSE::GetMessagingInterface()->RegisterListener(OnMessage)) {
        logger::critical("Could not register SKSE messaging listener");
        return false;
    }
    auto save = SKSE::GetSerializationInterface();
    save->SetUniqueID(kSaveId);
    save->SetSaveCallback(OnSave);
    save->SetLoadCallback(OnLoad);
    save->SetRevertCallback([](SKSE::SerializationInterface*) { ResetState(); });
    return true;
}
