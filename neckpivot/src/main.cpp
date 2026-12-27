#include "PCH.h"

#include "HiggsAPI.h"

// NeckPivotVR
// When you look down in real life your head rolls forward on your neck, so your eyes end up in front
// of your chest. VRIK (0.8.5) places your body from a point fixed in your headset's frame:
//   anchor = eye + headsetRotation * (0, -headInFrontDistance, -headAboveDistance) * 2/3 * scale
// That point turns with your head, so VRIK already pivots a little, but it sits only about
// 7 x 9 units behind/below your eyes. Your real pivot (the base of the neck) is lower, so when you
// look down the headset swings forward further than VRIK's point allows for, and VRIK slides the
// whole body forward with it: your view barely moves forward over your body.
//
// This plugin moves VRIK's point every frame, before VRIK runs, so it sits where it would be if your
// head turned about a deeper pivot (NeckPivotBelow / NeckPivotBehind further down/back). Looking
// straight ahead, the values are exactly yours (nothing changes). The more you tilt, the further your
// view moves forward and down over your body, as in real life.
//
// It does that only through VRIK's own settings headInFrontDistance and headAboveDistance. Before
// any menu where VRIK could save its INI (MCM, calibration, console) your own values are put back,
// so the changing values never end up in vrik.ini.

namespace
{
    constexpr auto kVersion = "1.0.0";
    const std::filesystem::path kIniPath{ "Data/SKSE/Plugins/NeckPivotVR.ini" };

    // ---------------------------------------------------------------- VRIK API (vrikinterface001.h)
    struct IVrikInterface001
    {
        virtual unsigned int getBuildNumber() = 0;
        virtual double getSettingDouble(const char* name) = 0;
        virtual void   setSettingDouble(const char* name, double value) = 0;
        virtual void   getSettingString(const char* name, char* buffer, size_t bufferSize) = 0;
        virtual void   setSettingString(const char* name, const char* value) = 0;
        virtual void   saveSettings() = 0;
        virtual void   restoreSettings() = 0;
        virtual void   addGestureAction(void* callback, const char* mcmMenuName) = 0;
        virtual void   beginGestureProfile() = 0;
        virtual void   setProfileAction(int gestureNumber, void* callback) = 0;
        virtual void   endGestureProfile() = 0;
        virtual float  getFingerPos(bool isLeft, int fingerIndex) = 0;
        virtual void   setFingerRange(bool isLeft, float min0, float max0, float min1, float max1, float min2, float max2, float min3, float max3, float min4, float max4) = 0;
        virtual void   restoreFingers(bool isLeft) = 0;
    };

    struct VrikMessage
    {
        enum : std::uint32_t { kMessage_GetInterface = 0xF2AFAEE6 };
        void* (*getApiFunction)(unsigned int revisionNumber) = nullptr;
    };

    IVrikInterface001*                  g_vrik = nullptr;
    HiggsPluginAPI::IHiggsInterface001* g_higgs = nullptr;

    constexpr auto kFront = "headInFrontDistance";
    constexpr auto kAbove = "headAboveDistance";

    // ---------------------------------------------------------------- settings
    struct Settings
    {
        bool  enabled = true;
        bool  logging = false;
        float pivotBelow = 8.0f;     // how much deeper than VRIK's point your neck pivots (VRIK setting units)
        float pivotBehind = 0.0f;    // how much further back
        float strength = 1.0f;       // multiplies both
        bool  lookingUp = false;     // also pivot when looking up (view moves back)
        float maxAngle = 80.0f;      // tilt beyond this counts as this (degrees)
        float startAngle = 0.0f;     // tilt below this does nothing; the effect eases in above it
        bool  yieldToLockHmd = true; // put your values back while another mod pulls the view to the head
    } g_settings;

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

    bool ToBool(const std::string& v) { return v == "1" || Lower(v) == "true"; }

    void ToNum(const std::string& v, float& out)
    {
        try { out = std::stof(v); } catch (...) {}
    }

    void LoadSettings()
    {
        Settings s;
        std::ifstream in(kIniPath);
        if (!in) logger::warn("Could not read {}, using defaults", kIniPath.string());
        std::string line;
        while (in && std::getline(in, line)) {
            if (auto c = line.find_first_of(";#"); c != std::string::npos) line.erase(c);
            auto eq = line.find('=');
            if (eq == std::string::npos) continue;
            auto key = Lower(Trim(line.substr(0, eq)));
            auto val = Trim(line.substr(eq + 1));
            if (key == "enabled") s.enabled = ToBool(val);
            else if (key == "logging") s.logging = ToBool(val);
            else if (key == "neckpivotbelow") ToNum(val, s.pivotBelow);
            else if (key == "neckpivotbehind") ToNum(val, s.pivotBehind);
            else if (key == "strength") ToNum(val, s.strength);
            else if (key == "lookingup") s.lookingUp = ToBool(val);
            else if (key == "maxangle") ToNum(val, s.maxAngle);
            else if (key == "startangle") ToNum(val, s.startAngle);
            else if (key == "yieldtolockhmd") s.yieldToLockHmd = ToBool(val);
        }
        s.maxAngle = std::clamp(s.maxAngle, 5.0f, 89.0f);
        s.startAngle = std::clamp(s.startAngle, 0.0f, s.maxAngle - 1.0f);
        s.strength = std::clamp(s.strength, 0.0f, 3.0f);
        g_settings = s;
    }

    // ---------------------------------------------------------------- state (main thread)
    bool   g_haveBase = false;  // g_baseFront/Above hold your own VRIK values
    double g_baseFront = 10.0;
    double g_baseAbove = 13.0;
    bool   g_written = false;   // VRIK currently holds our values, not yours
    double g_lastFront = 0.0;
    double g_lastAbove = 0.0;
    bool   g_blocked = false;   // a menu where VRIK might save is open
    std::chrono::steady_clock::time_point g_lastLog{};

    // Put your own values back into VRIK.
    void RestoreBase()
    {
        if (!g_vrik || !g_haveBase || !g_written) return;
        g_vrik->setSettingDouble(kFront, g_baseFront);
        g_vrik->setSettingDouble(kAbove, g_baseAbove);
        g_written = false;
    }

    // Read your values from VRIK (only when ours aren't in there).
    void CaptureBase()
    {
        if (!g_vrik || g_written) return;
        const double f = g_vrik->getSettingDouble(kFront);
        const double a = g_vrik->getSettingDouble(kAbove);
        if (!std::isfinite(f) || !std::isfinite(a)) return;
        if (!g_haveBase || f != g_baseFront || a != g_baseAbove)
            logger::info("Your VRIK values: headInFrontDistance={:.2f} headAboveDistance={:.2f}", f, a);
        g_baseFront = f;
        g_baseAbove = a;
        g_haveBase = true;
    }

    // Menus where VRIK may write its INI, or where nothing should move.
    bool IsBlockingMenu(std::string_view a_name)
    {
        static constexpr std::string_view kMenus[] = {
            "Journal Menu"sv, "MessageBoxMenu"sv, "Console"sv, "Main Menu"sv, "Loading Menu"sv,
            "Mod Manager Menu"sv, "Tutorial Menu"sv, "CustomMenu"sv,
        };
        return std::find(std::begin(kMenus), std::end(kMenus), a_name) != std::end(kMenus);
    }

    bool AnyBlockingMenuOpen()
    {
        auto ui = RE::UI::GetSingleton();
        if (!ui) return false;
        static constexpr std::string_view kMenus[] = {
            "Journal Menu"sv, "MessageBoxMenu"sv, "Console"sv, "Main Menu"sv, "Loading Menu"sv,
            "Mod Manager Menu"sv, "Tutorial Menu"sv, "CustomMenu"sv,
        };
        for (auto m : kMenus) {
            if (ui->IsMenuOpen(m)) return true;
        }
        return false;
    }

    class MenuSink : public RE::BSTEventSink<RE::MenuOpenCloseEvent>
    {
    public:
        static MenuSink* Get()
        {
            static MenuSink s;
            return &s;
        }

        RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent* a_event, RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
        {
            if (!a_event || !IsBlockingMenu(a_event->menuName.c_str())) return RE::BSEventNotifyControl::kContinue;
            if (a_event->opening) {
                g_blocked = true;
                RestoreBase();
            } else {
                // Closing: other blocking menus may still be open; the frame callback re-checks.
                g_blocked = AnyBlockingMenuOpen();
                if (!g_blocked) CaptureBase();  // pick up anything you changed in the MCM
            }
            return RE::BSEventNotifyControl::kContinue;
        }
    };

    RE::NiAVObject* GetHmdNode(RE::PlayerCharacter* a_player)
    {
        // VR_NODE_DATA starts at PlayerCharacter+0x3F0; HmdNode is entry 0x30 (+0x570), the same
        // node VRIK reads ("HmdNode", full headset rotation, unlike UprightHmdNode).
        auto node = *reinterpret_cast<RE::NiNode**>(reinterpret_cast<std::uintptr_t>(a_player) + 0x570);
        if (!node) return nullptr;
        static bool checked = false;
        if (!checked) {
            checked = true;
            logger::info("Headset node name: '{}'", node->name.c_str());
        }
        return node;
    }

    // Runs every frame just before VRIK's update.
    void OnPreVrik()
    {
        const auto& s = g_settings;
        if (!s.enabled || !g_vrik) return;

        if (g_blocked || AnyBlockingMenuOpen()) {
            g_blocked = true;
            RestoreBase();
            return;
        }
        if (!g_haveBase) CaptureBase();
        if (!g_haveBase) return;

        bool yield = g_vrik->getSettingDouble("disableVrik") != 0.0;
        if (s.yieldToLockHmd && g_vrik->getSettingDouble("lockHmdToBody") == 1.0) yield = true;

        auto player = RE::PlayerCharacter::GetSingleton();
        auto hmd = player ? GetHmdNode(player) : nullptr;
        if (yield || !hmd) {
            RestoreBase();
            return;
        }

        // Headset forward axis in the world (local +Y). Pitch > 0 = looking down.
        const auto& m = hmd->world.rotate.entry;
        const float fz = std::clamp(m[2][1], -1.0f, 1.0f);
        float pitch = std::asin(-fz) * 57.29578f;
        if (!std::isfinite(pitch)) pitch = 0.0f;
        if (pitch < 0.0f && !s.lookingUp) pitch = 0.0f;

        // Ease in above StartAngle so nothing jumps there.
        const float sign = pitch < 0.0f ? -1.0f : 1.0f;
        float tilt = std::min(std::abs(pitch), s.maxAngle);
        if (s.startAngle > 0.0f) {
            const float t = std::max(0.0f, tilt - s.startAngle);
            tilt = t;  // effect starts from zero at StartAngle
        }
        const float th = sign * tilt / 57.29578f;
        const double c = std::cos(th), sn = std::sin(th);

        // In VRIK setting units, in the head's own frame (forward along the face, up along the head).
        // VRIK keeps (F0, A0) between eye and its point. Model a real pivot further below/behind:
        const double F0 = g_baseFront, A0 = g_baseAbove;
        const double eb = s.pivotBehind * s.strength, ed = s.pivotBelow * s.strength;
        const double Fr = F0 + eb, Ar = A0 + ed;  // eye relative to the real pivot, looking ahead
        // Tilt the head by th about the real pivot: eye relative to pivot, in the body's frame
        const double fe = Fr * c + Ar * sn;
        const double ue = Ar * c - Fr * sn;
        // VRIK's point sits a fixed (eb, ed) from the real pivot in the body: eye relative to that point
        const double f = fe - eb;
        const double u = ue - ed;
        // VRIK applies its values in the tilted head frame: turn the wanted offset back into it
        double F = f * c - u * sn;
        double A = f * sn + u * c;
        F = std::clamp(F, -40.0, 80.0);
        A = std::clamp(A, -20.0, 80.0);

        if (!g_written || std::abs(F - g_lastFront) > 0.01 || std::abs(A - g_lastAbove) > 0.01) {
            g_vrik->setSettingDouble(kFront, F);
            g_vrik->setSettingDouble(kAbove, A);
            g_lastFront = F;
            g_lastAbove = A;
            g_written = true;
        }

        if (s.logging) {
            const auto now = std::chrono::steady_clock::now();
            if (now - g_lastLog > 500ms) {
                g_lastLog = now;
                logger::info("pitch={:.1f} -> headInFrontDistance={:.2f} headAboveDistance={:.2f} (yours {:.2f} / {:.2f}); eye vs body: forward {:.1f} up {:.1f}",
                    pitch, F, A, F0, A0, f, u);
            }
        }
    }

    // ---------------------------------------------------------------- plugin plumbing
    void SetupLog()
    {
        auto dir = logger::log_directory();
        if (!dir) return;
        auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>((*dir / "NeckPivotVR.log").string(), true);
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
            {
                VrikMessage msg;
                SKSE::GetMessagingInterface()->Dispatch(VrikMessage::kMessage_GetInterface, &msg, sizeof(VrikMessage*), "VRIK");
                if (msg.getApiFunction) g_vrik = static_cast<IVrikInterface001*>(msg.getApiFunction(1));
                if (g_vrik) logger::info("Connected to VRIK build {}", g_vrik->getBuildNumber());
                else logger::critical("VRIK interface not found: this mod does nothing without VRIK");

                g_higgs = HiggsPluginAPI::GetHiggsInterface001();
                if (g_higgs) {
                    logger::info("Connected to HIGGS build {}", g_higgs->GetBuildNumber());
                    g_higgs->AddPreVrikPreHiggsCallback(OnPreVrik);
                } else {
                    logger::critical("HIGGS not found: it is needed to run just before VRIK each frame. Doing nothing.");
                }
            }
            break;
        case SKSE::MessagingInterface::kDataLoaded:
            if (auto ui = RE::UI::GetSingleton()) ui->AddEventSink<RE::MenuOpenCloseEvent>(MenuSink::Get());
            CaptureBase();
            break;
        case SKSE::MessagingInterface::kPreLoadGame:
        case SKSE::MessagingInterface::kNewGame:
            RestoreBase();
            break;
        case SKSE::MessagingInterface::kPostLoadGame:
            RestoreBase();
            CaptureBase();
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
    logger::info("NeckPivotVR {} loading", kVersion);

    if (!REL::Module::IsVR()) {
        logger::critical("This plugin is for Skyrim VR only");
        return false;
    }

    LoadSettings();
    const auto& s = g_settings;
    logger::info("Settings: Enabled={} NeckPivotBelow={} NeckPivotBehind={} Strength={} LookingUp={} StartAngle={} MaxAngle={}",
        s.enabled, s.pivotBelow, s.pivotBehind, s.strength, s.lookingUp, s.startAngle, s.maxAngle);

    if (!SKSE::GetMessagingInterface()->RegisterListener(OnMessage)) {
        logger::critical("Could not register SKSE messaging listener");
        return false;
    }
    return true;
}
