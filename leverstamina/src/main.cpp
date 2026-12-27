#include "PCH.h"

#include "HiggsAPI.h"
#include "Win.h"

// CrossbowLeverStamina
// With Immersive Crossbow Reload VR (ICR), pulling the crossbow's cocking lever costs stamina instead of firing.
//
//  * The lever is ICR's control bone (CockingMechanismCtrl). ICR turns it as you pull, so this plugin reads its
//    rotation each frame: it works with any ICR version and needs no ICR internals.
//  * A pull is timed from the moment the lever leaves its rest position to the moment it is "fully back"
//    (FullPull % of the bone's travel, read per crossbow mesh from ICR's own INI), while your off hand holds
//    ICR's grab-lever button. The cost is charged then, once per pull.
//  * Cost = StaminaPerPull x (1 + extra), where extra rises from 0 at NormalPullTime (or slower) to MaxQuickExtra %
//    at QuickPullTime (or faster), so flicking the lever back costs more than guiding it.
//  * Other crossbow stamina costs are taken out: Blade and Blunt's "crossbow fired" drain (cast on every shot,
//    its cost set by B&B's perks) and the stamina part of its "crossbow drawn" spell lose their stamina effects
//    in memory at load. NPCs keep theirs. Nothing in B&B's files changes.
//  * Settings: MCM (SkyUI), saved to Data/SKSE/Plugins/CrossbowLeverStamina.ini.

namespace
{
    constexpr auto kVersion = "1.0.0";
    const std::filesystem::path kIniPath{ "Data/SKSE/Plugins/CrossbowLeverStamina.ini" };
    const std::filesystem::path kICRIniPath{ "Data/SKSE/Plugins/ImmersiveCrossbowReloadVR.ini" };
    constexpr std::uint32_t     kMcmQuest = 0x800;  // in CrossbowLeverStamina.esp (tools/make_esp.py)
    constexpr float             kPi = 3.14159265f;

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
        float staminaPerPull = 15.0f;   // a normal-speed pull
        float maxQuickExtra = 50.0f;    // % added for the quickest pulls (0-50)
        float normalPullTime = 0.8f;    // seconds: this slow or slower = no extra
        float quickPullTime = 0.25f;    // seconds: this fast or faster = all of the extra
        float fullPull = 90.0f;         // % of the lever's travel that counts as fully back
        bool  requireGrab = true;       // only pulls made while the off hand holds ICR's lever button
        bool  removeOtherCosts = true;  // Blade and Blunt's crossbow stamina costs
        bool  showPulls = true;         // a notification with each pull's time and cost
        bool  leftHandedMode = false;
        bool  logging = false;
    } g_settings;
    Settings g_defaults;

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

    // Every MCM option is a setting by INI key. Bools are 0/1.
    struct Option
    {
        const char* key;
        char        type;  // 'b' bool, 'f' float
        void*       ptr;
        float       lo, hi;
    };
    std::vector<Option> g_options;
    std::mutex          g_iniLock;

    void BuildOptions()
    {
        auto& s = g_settings;
        g_options = {
            { "enabled", 'b', &s.enabled, 0, 1 },
            { "staminaperpull", 'f', &s.staminaPerPull, 0, 200 },
            { "maxquickextra", 'f', &s.maxQuickExtra, 0, 50 },
            { "normalpulltime", 'f', &s.normalPullTime, 0.05f, 5 },
            { "quickpulltime", 'f', &s.quickPullTime, 0.01f, 5 },
            { "fullpull", 'f', &s.fullPull, 50, 100 },
            { "requiregrab", 'b', &s.requireGrab, 0, 1 },
            { "removeothercosts", 'b', &s.removeOtherCosts, 0, 1 },
            { "showpulls", 'b', &s.showPulls, 0, 1 },
            { "lefthandedmode", 'b', &s.leftHandedMode, 0, 1 },
            { "logging", 'b', &s.logging, 0, 1 },
        };
    }

    const Option* FindOption(const std::string& a_key)
    {
        for (auto& o : g_options)
            if (a_key == o.key) return &o;
        return nullptr;
    }

    template <class T>
    T& Twin(const Option& a_o, Settings& a_other)
    {
        const auto off = static_cast<const std::byte*>(a_o.ptr) - reinterpret_cast<const std::byte*>(&g_settings);
        return *reinterpret_cast<T*>(reinterpret_cast<std::byte*>(&a_other) + off);
    }

    float ReadOption(const Option& a_o, Settings* a_from = nullptr)
    {
        if (a_o.type == 'b') return (a_from ? Twin<bool>(a_o, *a_from) : *static_cast<bool*>(a_o.ptr)) ? 1.0f : 0.0f;
        return a_from ? Twin<float>(a_o, *a_from) : *static_cast<float*>(a_o.ptr);
    }

    std::string OptionText(const Option& a_o)
    {
        if (a_o.type == 'b') return *static_cast<bool*>(a_o.ptr) ? "1" : "0";
        return std::format("{:g}", *static_cast<float*>(a_o.ptr));
    }

    void WriteOption(const Option& a_o, float a_value)
    {
        const float v = std::clamp(a_value, a_o.lo, a_o.hi);
        if (a_o.type == 'b')
            *static_cast<bool*>(a_o.ptr) = v != 0.0f;
        else
            *static_cast<float*>(a_o.ptr) = v;
    }

    void LoadSettings()
    {
        std::ifstream in(kIniPath);
        if (!in) logger::warn("Could not read {}, using defaults", kIniPath.string());
        std::string line;
        while (in && std::getline(in, line)) {
            if (auto c = line.find_first_of(";#"); c != std::string::npos) line.erase(c);
            auto eq = line.find('=');
            if (eq == std::string::npos) continue;
            const auto key = Lower(Trim(line.substr(0, eq)));
            const auto val = Trim(line.substr(eq + 1));
            auto o = FindOption(key);
            if (!o) continue;
            if (o->type == 'b') {
                WriteOption(*o, (val == "1" || Lower(val) == "true") ? 1.0f : 0.0f);
            } else {
                char*       end = nullptr;
                const float f = std::strtof(val.c_str(), &end);
                if (end != val.c_str() && std::isfinite(f)) WriteOption(*o, f);
            }
        }
        const auto& s = g_settings;
        logger::info("Settings: enabled {} stamina/pull {:g} quick extra up to {:g}% normal {:g}s quick {:g}s full pull {:g}% requireGrab {} removeOtherCosts {} showPulls {} leftHanded {}",
            s.enabled, s.staminaPerPull, s.maxQuickExtra, s.normalPullTime, s.quickPullTime, s.fullPull, s.requireGrab, s.removeOtherCosts, s.showPulls, s.leftHandedMode);
    }

    // Rewrites key=value lines in the INI, keeping comments; adds missing keys at the end.
    void SetIniValues(const std::vector<std::pair<std::string, std::string>>& a_values)
    {
        std::stringstream     buf;
        std::set<std::string> written;
        if (std::ifstream in(kIniPath); in) {
            std::string line;
            while (std::getline(in, line)) {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (auto eq = line.find('='); eq != std::string::npos) {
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
        } else {
            buf << "[Settings]\n";
        }
        for (auto& [k, v] : a_values)
            if (!written.contains(k)) buf << k << "=" << v << '\n';
        std::ofstream out(kIniPath, std::ios::trunc);
        out << buf.str();
    }

    // ---------------------------------------------------------------- forms
    template <class T>
    T* FindIn(std::string_view a_file, std::uint32_t a_local)
    {
        // CommonLib's LookupForm ignores light plugins in VR, so build the ID here; failing that, search by file name.
        auto dh = RE::TESDataHandler::GetSingleton();
        if (!dh) return nullptr;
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
        return nullptr;
    }

    // ---------------------------------------------------------------- other crossbow stamina costs
    // Blade and Blunt (BladeAndBlunt.esp): its DLL casts 0x873 on the player at every crossbow shot, and keeps 0x875 on
    // the player while a crossbow is drawn. Their effects' magnitudes come from B&B's perks, so the stamina effects are
    // taken out of the spells themselves (and put back if the option is switched off).
    struct Stripped
    {
        RE::SpellItem*            spell = nullptr;
        std::vector<RE::Effect*>  removed;
    };
    std::vector<Stripped> g_stripped;
    std::string           g_otherStatus = "Blade and Blunt not checked yet.";

    bool IsStaminaAV(RE::ActorValue a_av)
    {
        return a_av == RE::ActorValue::kStamina || a_av == RE::ActorValue::kStaminaRate || a_av == RE::ActorValue::kStaminaRateMult;
    }

    void StripOtherCosts()
    {
        struct Target
        {
            const char*   file;
            std::uint32_t id;
            const char*   what;
        };
        static constexpr Target kTargets[] = {
            { "BladeAndBlunt.esp", 0x873, "Blade and Blunt: stamina drain on every crossbow shot" },
            { "BladeAndBlunt.esp", 0x875, "Blade and Blunt: stamina while a crossbow is drawn" },
        };
        int spells = 0, effects = 0;
        bool found = false;
        for (const auto& t : kTargets) {
            auto spell = FindIn<RE::SpellItem>(t.file, t.id);
            if (!spell) continue;
            found = true;
            auto it = std::find_if(g_stripped.begin(), g_stripped.end(), [&](auto& s) { return s.spell == spell; });
            if (it == g_stripped.end()) it = g_stripped.insert(g_stripped.end(), Stripped{ spell, {} });
            int n = 0;
            for (auto e = spell->effects.begin(); e != spell->effects.end();) {
                if (*e && (*e)->baseEffect && IsStaminaAV((*e)->baseEffect->data.primaryAV)) {
                    it->removed.push_back(*e);
                    e = spell->effects.erase(e);
                    ++n;
                } else {
                    ++e;
                }
            }
            if (n) {
                ++spells;
                effects += n;
            }
            logger::info("{} ({:08X}): {} stamina effect(s) taken out, {} left", t.what, spell->GetFormID(), n, spell->effects.size());
        }
        if (!found)
            g_otherStatus = "Blade and Blunt not found: nothing else to take out.";
        else if (effects || std::any_of(g_stripped.begin(), g_stripped.end(), [](auto& s) { return !s.removed.empty(); }))
            g_otherStatus = "Blade and Blunt's crossbow stamina costs are off.";
        else
            g_otherStatus = "Blade and Blunt found, but its crossbow spells had no stamina effects.";
    }

    void RestoreOtherCosts()
    {
        for (auto& s : g_stripped) {
            for (auto e : s.removed) s.spell->effects.push_back(e);
            if (!s.removed.empty()) logger::info("{:08X}: {} stamina effect(s) put back", s.spell->GetFormID(), s.removed.size());
            s.removed.clear();
        }
        g_otherStatus = "Blade and Blunt's crossbow stamina costs are on (as B&B made them).";
    }

    void ApplyOtherCosts()
    {
        if (g_settings.removeOtherCosts)
            StripOtherCosts();
        else
            RestoreOtherCosts();
    }

    // ---------------------------------------------------------------- ICR's lever data (its INI)
    struct LeverSpec
    {
        std::string bone = "CockingMechanismCtrl";
        float       travel = 44.0f;  // degrees between the rest and fully-back rotations
        bool        known = false;    // found in ICR's INI
    };
    std::map<std::string, LeverSpec> g_leverSpecs;  // lower-case mesh path -> spec
    std::uint64_t                    g_grabBit = 1ull << 33;

    std::string NormalizeMesh(std::string a_path)
    {
        a_path = Lower(Trim(a_path));
        std::replace(a_path.begin(), a_path.end(), '/', '\\');
        if (a_path.starts_with("meshes\\")) a_path = a_path.substr(7);
        if (a_path.starts_with("data\\meshes\\")) a_path = a_path.substr(12);
        return a_path;
    }

    void LoadICRIni()
    {
        g_leverSpecs.clear();
        std::ifstream in(kICRIniPath);
        if (!in) {
            logger::warn("Could not read {}: every crossbow's lever is taken to travel 44 degrees", kICRIniPath.string());
            return;
        }
        std::vector<std::string> meshes;
        LeverSpec                cur;
        std::map<std::string, std::string> values;
        auto flush = [&] {
            if (meshes.empty()) return;
            if (auto b = values.find("cockingmechanismcontrolbone"); b != values.end() && !b->second.empty()) cur.bone = b->second;
            if (auto v = values.find(Lower(cur.bone)); v != values.end()) {
                float a = 0, b = 0;
                if (std::sscanf(v->second.c_str(), "%f , %f", &a, &b) == 2 || std::sscanf(v->second.c_str(), "%f,%f", &a, &b) == 2) {
                    cur.travel = std::fabs(b - a);
                    cur.known = cur.travel > 1.0f;
                }
            }
            for (auto& m : meshes) g_leverSpecs[m] = cur;
            logger::info("ICR lever: {} mesh(es), bone {}, travel {:.1f} deg{}", meshes.size(), cur.bone, cur.travel, cur.known ? "" : " (not found, default)");
        };
        std::string line;
        while (std::getline(in, line)) {
            if (auto c = line.find('#'); c != std::string::npos) line.erase(c);
            line = Trim(line);
            if (line.empty()) continue;
            if (line.front() == '[') {
                flush();
                meshes.clear();
                values.clear();
                cur = LeverSpec{};
                const auto close = line.find(']');
                std::stringstream ss(line.substr(1, close == std::string::npos ? std::string::npos : close - 1));
                std::string part;
                while (std::getline(ss, part, ',')) {
                    part = NormalizeMesh(part);
                    if (part.ends_with(".nif")) meshes.push_back(part);
                }
                continue;
            }
            auto eq = line.find('=');
            if (eq == std::string::npos) continue;
            const auto key = Lower(Trim(line.substr(0, eq)));
            const auto val = Trim(line.substr(eq + 1));
            if (meshes.empty()) {
                if (key == "grableverbutton") {
                    const int bit = std::atoi(val.c_str());
                    if (bit >= 0 && bit < 64) g_grabBit = 1ull << bit;
                    logger::info("ICR grab-lever button: {}", bit);
                }
            } else {
                values[key] = val;
            }
        }
        flush();
    }

    const LeverSpec& SpecFor(RE::TESObjectWEAP* a_weapon)
    {
        static const LeverSpec kDefault{};
        if (!a_weapon) return kDefault;
        const char* model = a_weapon->GetModel();
        if (!model) return kDefault;
        auto it = g_leverSpecs.find(NormalizeMesh(model));
        return it == g_leverSpecs.end() ? kDefault : it->second;
    }

    // ---------------------------------------------------------------- input
    std::atomic<std::uint64_t> g_offPressed{ 0 };

    bool OffIsLeft() { return !g_settings.leftHandedMode; }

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
        if (a_in && a_index == DeviceIndex(OffIsLeft())) g_offPressed = a_in->ulButtonPressed;
        return true;
    }

    bool GrabHeld() { return (g_offPressed.load() & g_grabBit) != 0; }

    // ---------------------------------------------------------------- lever tracking
    float AngleDeg(const RE::NiMatrix3& a, const RE::NiMatrix3& b)
    {
        // angle of a * b^T
        float tr = 0.0f;
        for (int i = 0; i < 3; ++i)
            for (int k = 0; k < 3; ++k) tr += a.entry[i][k] * b.entry[i][k];
        const float c = std::clamp((tr - 1.0f) * 0.5f, -1.0f, 1.0f);
        return std::acos(c) * 180.0f / kPi;
    }

    struct Lever
    {
        RE::NiPointer<RE::NiAVObject> node;
        RE::NiMatrix3                 home;         // lever forward (at rest)
        RE::NiMatrix3                 last;
        bool                          haveHome = false;
        bool                          armed = true;   // a pull can be charged (re-armed once back home)
        bool                          grabSeen = false;
        float                         leftHomeAt = 0.0f;  // clock seconds when it last left home
        float                         still = 0.0f;       // seconds without moving
        float                         peak = 0.0f;        // highest progress since leaving home (for the log)
    };
    Lever g_levers[2];  // first-person and third-person copies of the crossbow
    RE::TESObjectWEAP* g_weapon = nullptr;
    int                g_refind = 0;

    struct LastPull
    {
        float seconds = 0.0f;
        float cost = 0.0f;
        bool  any = false;
    } g_last;

    float Now()
    {
        static const auto start = Clock::now();
        return std::chrono::duration<float>(Clock::now() - start).count();
    }

    RE::TESObjectWEAP* EquippedCrossbow(RE::PlayerCharacter* p)
    {
        for (bool left : { false, true }) {
            auto w = p->GetEquippedObject(left);
            auto weap = w ? w->As<RE::TESObjectWEAP>() : nullptr;
            if (weap && weap->IsCrossbow()) return weap;
        }
        return nullptr;
    }

    float PullCost(float a_seconds)
    {
        const auto& s = g_settings;
        float quick = 0.0f;
        const float span = s.normalPullTime - s.quickPullTime;
        if (span <= 0.001f)
            quick = a_seconds <= s.normalPullTime ? 1.0f : 0.0f;
        else
            quick = std::clamp((s.normalPullTime - a_seconds) / span, 0.0f, 1.0f);
        return s.staminaPerPull * (1.0f + quick * std::clamp(s.maxQuickExtra, 0.0f, 50.0f) / 100.0f);
    }

    void ChargePull(RE::PlayerCharacter* p, float a_seconds)
    {
        const float cost = PullCost(a_seconds);
        auto        av = p->AsActorValueOwner();
        const float before = av->GetActorValue(RE::ActorValue::kStamina);
        if (cost > 0.0f) av->RestoreActorValue(RE::ACTOR_VALUE_MODIFIER::kDamage, RE::ActorValue::kStamina, -cost);
        g_last = { a_seconds, cost, true };
        logger::info("Lever pull: {:.2f} s, {:.1f} stamina ({:.0f} -> {:.0f})", a_seconds, cost, before, av->GetActorValue(RE::ActorValue::kStamina));
        if (g_settings.showPulls) RE::DebugNotification(std::format("Lever pull {:.2f} s: {:.0f} stamina", a_seconds, cost).c_str());
    }

    void ResetLevers()
    {
        for (auto& l : g_levers) l = Lever{};
        g_weapon = nullptr;
        g_refind = 0;
    }

    void FindLevers(RE::PlayerCharacter* p, const LeverSpec& a_spec)
    {
        const RE::BSFixedString name(a_spec.bone.c_str());
        for (int i = 0; i < 2; ++i) {
            auto root = p->Get3D(i == 0);
            RE::NiAVObject* found = root ? root->GetObjectByName(name) : nullptr;
            if (found != g_levers[i].node.get()) {
                g_levers[i] = Lever{};
                g_levers[i].node.reset(found);
                if (found && g_settings.logging) logger::info("Lever bone {} found ({} person)", a_spec.bone, i == 0 ? "first" : "third");
            }
        }
    }

    void TrackLever(RE::PlayerCharacter* p, Lever& l, const LeverSpec& a_spec, float a_now, float a_dt, bool& a_charged)
    {
        if (!l.node) return;
        const auto& rot = l.node->local.rotate;
        if (!l.haveHome) {
            l.home = l.last = rot;
            l.haveHome = true;
            l.leftHomeAt = a_now;
            return;
        }
        const float travel = std::max(a_spec.travel, 5.0f);
        const float progress = AngleDeg(rot, l.home) / travel;  // 0 home .. 1 fully back
        const float moved = AngleDeg(rot, l.last);
        l.last = rot;
        l.still = moved < 0.2f ? l.still + a_dt : 0.0f;
        const bool grab = GrabHeld();

        if (progress <= 0.05f) {
            // at rest: a new pull starts from here
            l.leftHomeAt = a_now;
            l.grabSeen = grab;
            l.armed = true;
            l.peak = 0.0f;
            return;
        }
        l.grabSeen |= grab;
        if (progress > l.peak) l.peak = progress;

        const float full = std::clamp(g_settings.fullPull, 50.0f, 100.0f) / 100.0f;
        if (l.armed && progress >= full) {
            l.armed = false;
            const float seconds = a_now - l.leftHomeAt;
            if (g_settings.requireGrab && !l.grabSeen) {
                if (g_settings.logging) logger::info("Lever reached {:.0f}% without the grab button held: not a pull (ICR moving it)", progress * 100.0f);
            } else if (!a_charged) {
                a_charged = true;  // both copies of the crossbow move together: charge once
                ChargePull(p, seconds);
            }
        }

        // Resting far from "home" with the lever not held (ICR left it back, or put it there itself): that is its rest
        // position now. This keeps "home" right when a crossbow is equipped already cocked.
        if (l.still > 0.5f && !grab && progress >= 0.8f) {
            if (g_settings.logging) logger::info("Lever resting {:.0f}% away from home without a grab: taking that as its rest position", progress * 100.0f);
            l.home = rot;
            l.leftHomeAt = a_now;
            l.armed = true;
            l.grabSeen = false;
            l.peak = 0.0f;
        } else if (g_settings.logging && l.still > 0.5f && l.peak > 0.15f && l.peak < full && l.armed) {
            logger::info("Lever stopped at {:.0f}% (full pull is {:.0f}%)", l.peak * 100.0f, full * 100.0f);
            l.peak = 1.0f;  // log once
        }
    }

    void Tick()
    {
        static Clock::time_point last{};
        const auto               now = Clock::now();
        const float              dt = std::clamp(std::chrono::duration<float>(now - last).count(), 0.0f, 0.1f);
        last = now;
        if (!g_settings.enabled) return;
        auto p = RE::PlayerCharacter::GetSingleton();
        if (!p || !p->Is3DLoaded()) return;
        if (auto ui = RE::UI::GetSingleton(); ui && ui->GameIsPaused()) return;

        auto weapon = EquippedCrossbow(p);
        if (!weapon) {
            if (g_weapon) ResetLevers();
            return;
        }
        const auto& spec = SpecFor(weapon);
        if (weapon != g_weapon) {
            ResetLevers();
            g_weapon = weapon;
            if (g_settings.logging) logger::info("Crossbow {} ({}): lever bone {}, travel {:.1f} deg{}", weapon->GetName(), weapon->GetModel() ? weapon->GetModel() : "?", spec.bone,
                spec.travel, spec.known ? "" : " (mesh not in ICR's INI)");
        }
        if (--g_refind <= 0 || (!g_levers[0].node && !g_levers[1].node && g_refind % 10 == 0)) {
            FindLevers(p, spec);
            g_refind = 45;
        }
        bool charged = false;
        const float t = Now();
        for (auto& l : g_levers) TrackLever(p, l, spec, t, dt, charged);
    }

    // ---------------------------------------------------------------- MCM (script CrossbowLeverStamina_Native)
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

    void Applied(const Option& a_o)
    {
        const std::string key = a_o.key;
        if (key == "removeothercosts") ApplyOtherCosts();
        if (key == "lefthandedmode" || key == "enabled") ResetLevers();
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
        logger::info("MCM: {} = {}", o->key, OptionText(*o));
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
            ApplyOtherCosts();
            ResetLevers();
        });
        logger::info("MCM: every setting reset to its default");
    }

    float PCostAt(RE::StaticFunctionTag*, float a_seconds) { return PullCost(a_seconds); }

    RE::BSFixedString PLastPull(RE::StaticFunctionTag*)
    {
        if (!g_last.any) return "No pull yet";
        return std::format("{:.2f} s, {:.0f} stamina", g_last.seconds, g_last.cost).c_str();
    }

    RE::BSFixedString POtherStatus(RE::StaticFunctionTag*) { return g_otherStatus.c_str(); }

    RE::BSFixedString PLeverStatus(RE::StaticFunctionTag*)
    {
        auto p = RE::PlayerCharacter::GetSingleton();
        auto w = p ? EquippedCrossbow(p) : nullptr;
        if (!w) return "No crossbow equipped.";
        const auto& spec = SpecFor(w);
        if (!spec.known) return std::format("{}: not in ICR's list, lever taken to travel {:.0f} degrees.", w->GetName(), spec.travel).c_str();
        return std::format("{}: lever travels {:.0f} degrees (from ICR).", w->GetName(), spec.travel).c_str();
    }

    RE::BSScript::IVirtualMachine* g_vm = nullptr;

    bool RegisterNatives(RE::BSScript::IVirtualMachine* a_vm)
    {
        g_vm = a_vm;
        constexpr auto cls = "CrossbowLeverStamina_Native"sv;
        a_vm->RegisterFunction("GetValue"sv, cls, PGetValue);
        a_vm->RegisterFunction("GetDefault"sv, cls, PGetDefault);
        a_vm->RegisterFunction("SetValue"sv, cls, PSetValue);
        a_vm->RegisterFunction("ResetAll"sv, cls, PResetAll);
        a_vm->RegisterFunction("CostAt"sv, cls, PCostAt);
        a_vm->RegisterFunction("LastPull"sv, cls, PLastPull);
        a_vm->RegisterFunction("OtherStatus"sv, cls, POtherStatus);
        a_vm->RegisterFunction("LeverStatus"sv, cls, PLeverStatus);
        return true;
    }

    // SkyUI registers a menu from a player alias's OnPlayerLoadGame; the MCM quest has none, so call its
    // OnGameReload after each load instead.
    void ReloadMCM()
    {
        auto quest = FindIn<RE::TESQuest>("CrossbowLeverStamina.esp"sv, kMcmQuest);
        if (!quest || !g_vm) {
            logger::warn("MCM: quest or Papyrus VM missing (is CrossbowLeverStamina.esp enabled?)");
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
        const bool ok = g_vm->DispatchMethodCall(handle, "CrossbowLeverStamina_MCM"sv, "OnGameReload"sv, args, cb);
        if (g_settings.logging) logger::info("MCM reload dispatched: {}", ok);
    }

    // ---------------------------------------------------------------- plugin plumbing
    SKSEVRInterface*   g_vr = nullptr;
    SKSE::PluginHandle g_handle = 0;

    void SetupLog()
    {
        auto dir = logger::log_directory();
        if (!dir) return;
        auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>((*dir / "CrossbowLeverStamina.log").string(), true);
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
            g_higgs->AddPostVrikPostHiggsCallback(Tick);
            g_vr->RegisterForControllerState(g_handle, 0, OnControllerState);
            if (!win::ModuleBase(L"ImmersiveCrossbowReloadVR.dll")) logger::warn("Immersive Crossbow Reload VR is not loaded: there is no lever to pull");
            break;
        case SKSE::MessagingInterface::kDataLoaded:
            LoadICRIni();
            if (g_settings.removeOtherCosts) StripOtherCosts();
            else g_otherStatus = "Blade and Blunt's crossbow stamina costs are left on (option off).";
            break;
        case SKSE::MessagingInterface::kPostLoadGame:
            ResetLevers();
            ReloadMCM();
            break;
        case SKSE::MessagingInterface::kNewGame:
            ResetLevers();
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
    logger::info("CrossbowLeverStamina {} loading", kVersion);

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

    BuildOptions();
    LoadSettings();
    SKSE::GetPapyrusInterface()->Register(RegisterNatives);
    if (!SKSE::GetMessagingInterface()->RegisterListener(OnMessage)) {
        logger::critical("Could not register SKSE messaging listener");
        return false;
    }
    return true;
}
