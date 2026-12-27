#include "PCH.h"

#include "Detour.h"
#include "HiggsAPI.h"
#include "Win.h"

#include <cstdio>
#include <intrin.h>

// LeftHandedTorch
// Hold a lit torch in your off hand without equipping it, so the crossbow (or anything else) in
// your main hand is left completely alone.
//
//  * Off-hand Grip + off-hand thumbstick click: one torch leaves your inventory and HIGGS grabs it
//    into your off hand. It is a real torch object in the world, so its light goes with it.
//  * Grip + thumbstick click again while holding it: the torch goes back into your inventory.
//  * It stays in your hand while you hold Grip (or Trigger) - plain HIGGS behaviour.
//  * Let go and it drops to the ground, still lit (or goes back to your inventory: PutAwayOnRelease).
//  * Any off-hand trigger press drops it straight away.
//  * Fire Ignites Arrows: torches are added to that mod's fire list at load, so a torch held in
//    the off hand while a bolt/arrow is drawn ignites it (nothing in that mod's files changes).
//
//  * Held torches light the ground properly: the torch's own light is dimmed and a dynamic light,
//    made by the same engine routine as an equipped torch's, sits on its flame while you hold it
//    (world lights don't update which ground they light as they move: a straight black edge).
//  * A torch drawn from a VRIK holster stays in your hand without holding grip, until the next grip
//    release, trigger press or grip + thumbstick.
//  * The holster's spot is learned from VRIK's draw; with the crossbow out (VRIK refuses to draw then),
//    gripping an empty left hand at that spot gives you the torch.
//  * Torch equips from outside the item menus (VRIK holster) become a held torch instead; an equip
//    right after a torch was stashed (VRIK/HIGGS backpack) is blocked.
//
// Nothing is ever equipped next to the crossbow, so it keeps working as in vanilla.

namespace
{
    constexpr auto kVersion = "6.9.0";
    const std::filesystem::path kIniPath{ "Data/SKSE/Plugins/LeftHandedTorch.ini" };

    constexpr std::uint64_t kGripBit = 1ull << 2;      // k_EButton_Grip
    constexpr std::uint64_t kStickBit = 1ull << 32;    // k_EButton_Axis0 (thumbstick / trackpad click)
    constexpr std::uint64_t kTriggerBit = 1ull << 33;  // k_EButton_SteamVR_Trigger
    constexpr RE::FormID    kTorch01 = 0x0001D4EC;

    HiggsPluginAPI::IHiggsInterface001* g_higgs = nullptr;

    // ---------------------------------------------------------------- OpenVR / SKSEVR types
    struct VRControllerAxis
    {
        float x, y;
    };
    struct VRControllerState
    {
        std::uint32_t    unPacketNum;
        std::uint64_t    ulButtonPressed;   // +0x08
        std::uint64_t    ulButtonTouched;   // +0x10
        VRControllerAxis rAxis[5];          // +0x18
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
    constexpr std::uint32_t kInterface_VR = 16;

    constexpr std::uintptr_t kBSOpenVROffset = 0x2FEB9B0;  // BSOpenVR*; +0x208 = vr::IVRSystem*

    // ---------------------------------------------------------------- settings
    struct Settings
    {
        bool enabled = true;
        bool logging = false;
        bool leftHandedMode = false;
        bool requireCrossbow = false;
        bool blockStickClick = true;
        bool dropOnTrigger = false;
        bool putAwayOnRelease = false;
        bool allowHiggsOffhandGrab = true;
        bool notifyNoTorch = true;
        bool fireIgnitesArrows = true;
        bool allCarriedLights = false;
        bool heldLightFix = true;
        bool refreshDroppedLight = true;  // INI KeepLightOnDropped (old name RefreshDroppedLight)
        bool placeTorch = true;

        bool interceptOtherEquips = true;
        bool igniteNearBolt = true;
        float igniteRadius = 20.0f;
        RE::NiPoint3 boltSpot{};       // where a loaded bolt sits, in the crossbow's own frame (learned)
        bool  boltSpotKnown = false;
        bool  keepTorchWhileReloading = true;
        bool  holsterGrip = true;
        bool  learnHolster = true;
        float holsterRadius = 15.0f;
        bool  holsterKnown = false;
        bool  sheathOnRelease = true;
        bool  sheathHaptics = true;
        float sheathHapticStrength = 0.08f;
        RE::NiPoint3 holster{};  // (right, forward, up) from the pelvis, learned from a VRIK draw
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
            else if (key == "lefthandedmode") s.leftHandedMode = ToBool(val);
            else if (key == "requirecrossbow") s.requireCrossbow = ToBool(val);
            else if (key == "blockstickclick") s.blockStickClick = ToBool(val);
            else if (key == "droptorchontrigger") s.dropOnTrigger = ToBool(val);
            else if (key == "putawayonrelease") s.putAwayOnRelease = ToBool(val);
            else if (key == "allowhiggsoffhandgrab") s.allowHiggsOffhandGrab = ToBool(val);
            else if (key == "notifynotorch") s.notifyNoTorch = ToBool(val);
            else if (key == "fireignitesarrows") s.fireIgnitesArrows = ToBool(val);
            else if (key == "allcarriedlights") s.allCarriedLights = ToBool(val);
            else if (key == "heldlightfix") s.heldLightFix = ToBool(val);
            else if (key == "refreshdroppedlight" || key == "keeplightondropped") s.refreshDroppedLight = ToBool(val);
            else if (key == "placetorch") s.placeTorch = ToBool(val);

            else if (key == "interceptvriktorchequips") s.interceptOtherEquips = ToBool(val);
            else if (key == "ignitenearbolt") s.igniteNearBolt = ToBool(val);
            else if (key == "holstergrip") s.holsterGrip = ToBool(val);
            else if (key == "learnholsterfromvrik") s.learnHolster = ToBool(val);
            else if (key == "holsterradius") {
                try {
                    s.holsterRadius = std::clamp(std::stof(val), 5.0f, 60.0f);
                } catch (...) {}
            } else if (key == "torchholster") {
                float r, f, u;
                if (std::sscanf(val.c_str(), "%f , %f , %f", &r, &f, &u) == 3) {
                    s.holster = { r, f, u };
                    s.holsterKnown = true;
                }
            }
            else if (key == "sheathonrelease") s.sheathOnRelease = ToBool(val);
            else if (key == "sheathhaptics") s.sheathHaptics = ToBool(val);
            else if (key == "sheathhapticstrength") {
                try {
                    s.sheathHapticStrength = std::clamp(std::stof(val), 0.0f, 1.0f);
                } catch (...) {}
            }
            else if (key == "boltspot") {
                float x, y, z;
                if (std::sscanf(val.c_str(), "%f , %f , %f", &x, &y, &z) == 3) {
                    s.boltSpot = { x, y, z };
                    s.boltSpotKnown = true;
                }
            }
            else if (key == "keeptorchwhilereloading") s.keepTorchWhileReloading = ToBool(val);
            else if (key == "igniteradius") {
                try {
                    s.igniteRadius = std::clamp(std::stof(val), 5.0f, 150.0f);
                } catch (...) {}
            }
        }
        g_settings = s;
    }

    // Rewrites the given keys (lowercase -> new value) in the INI, keeping everything else.
    void SetIniValues(const std::vector<std::pair<std::string, std::string>>& a_values)
    {
        std::ifstream in(kIniPath);
        if (!in) return;
        std::stringstream buf;
        std::string line;
        while (std::getline(in, line)) {
            auto eq = line.find('=');
            if (eq != std::string::npos) {
                const auto rawKey = Trim(line.substr(0, eq));
                const auto key = Lower(rawKey);
                for (auto& [k, v] : a_values) {
                    if (k == key) {
                        // keep any trailing comment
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
        std::ofstream out(kIniPath, std::ios::trunc);
        out << buf.str();
    }


    // ---------------------------------------------------------------- helpers
    bool OffIsLeft() { return !g_settings.leftHandedMode; }

    bool IsTorch(RE::TESForm* a_form)
    {
        auto l = a_form ? a_form->As<RE::TESObjectLIGH>() : nullptr;
        return l && l->CanBeCarried();
    }

    bool IsTorchRef(RE::TESObjectREFR* a_ref) { return a_ref && IsTorch(a_ref->GetBaseObject()); }

    bool CrossbowInMainHand(RE::PlayerCharacter* p)
    {
        auto w = p->GetEquippedObject(false);
        auto weap = w ? w->As<RE::TESObjectWEAP>() : nullptr;
        return weap && weap->IsCrossbow();
    }

    RE::TESBoundObject* FindTorch(RE::PlayerCharacter* p)
    {
        RE::TESBoundObject* any = nullptr;
        for (auto& [obj, data] : p->GetInventory([](RE::TESBoundObject& o) { return o.Is(RE::FormType::Light); })) {
            if (!obj || data.first <= 0 || !IsTorch(obj)) continue;
            if (obj->GetFormID() == kTorch01) return obj;
            if (!any) any = obj;
        }
        return any;
    }

    RE::NiPoint3 OffhandPos(RE::PlayerCharacter* p)
    {
        if (auto vr = p->GetVRNodeData(); vr && vr->SecondaryMagicOffsetNode) return vr->SecondaryMagicOffsetNode->world.translate;
        auto pos = p->GetPosition();
        pos.z += 90.0f;
        return pos;
    }

    // Body frame: origin at the VRIK pelvis, axes from the thighs (follows your body, not your head).
    struct Frame
    {
        RE::NiPoint3 origin, fwd, right;
    };

    Frame BodyFrame(RE::PlayerCharacter* a_player)
    {
        static const RE::BSFixedString kPelvis{ "NPC Pelvis [Pelv]" };
        static const RE::BSFixedString kLThigh{ "NPC L Thigh [LThg]" };
        static const RE::BSFixedString kRThigh{ "NPC R Thigh [RThg]" };

        Frame f;
        auto body = a_player->Get3D(false);
        auto pelvis = body ? body->GetObjectByName(kPelvis) : nullptr;
        auto lth = body ? body->GetObjectByName(kLThigh) : nullptr;
        auto rth = body ? body->GetObjectByName(kRThigh) : nullptr;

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


    void Notify(const char* a_text)
    {
        static std::chrono::steady_clock::time_point last{};
        auto now = std::chrono::steady_clock::now();
        if (now - last < 1s) return;
        last = now;
        RE::DebugNotification(a_text);
    }

    // ---------------------------------------------------------------- input (controller thread)
    std::atomic<std::uint64_t> g_pressed{ 0 };
    std::atomic<std::uint64_t> g_edges{ 0 };
    std::atomic<bool>          g_summon{ false };
    bool                       g_maskStick = false;  // controller thread only

    std::uint32_t OffhandDeviceIndex()
    {
        auto bsvr = *reinterpret_cast<std::uintptr_t*>(REL::Module::get().base() + kBSOpenVROffset);
        if (!bsvr) return 0xFFFFFFFF;
        auto sys = *reinterpret_cast<void**>(bsvr + 0x208);
        if (!sys) return 0xFFFFFFFF;
        using GetIndexForRole = std::uint32_t (*)(void*, std::int32_t);
        auto vtbl = *reinterpret_cast<GetIndexForRole**>(sys);
        return vtbl[0x90 / 8](sys, OffIsLeft() ? 1 : 2);  // TrackedControllerRole_LeftHand = 1, RightHand = 2
    }

    bool OnControllerState(std::uint32_t a_index, const VRControllerState* a_in, std::uint32_t, VRControllerState* a_out)
    {
        if (!a_in || !g_settings.enabled || a_index != OffhandDeviceIndex()) return true;
        const auto pressed = a_in->ulButtonPressed;
        const auto prev = g_pressed.exchange(pressed);
        const auto rising = pressed & ~prev;
        g_edges.fetch_or(rising);

        // Grip + stick click, in either order.
        const bool combo = (pressed & kGripBit) && (pressed & kStickBit);
        if (combo && (rising & (kGripBit | kStickBit))) {
            g_summon = true;
            g_maskStick = g_settings.blockStickClick;
        }
        // Hide that stick click from the game (no sneak/sprint toggle) until the stick is released.
        if (g_maskStick) {
            if (pressed & kStickBit) {
                if (a_out) a_out->ulButtonPressed &= ~kStickBit;
            } else {
                g_maskStick = false;
            }
        }
        return true;
    }

    // ---------------------------------------------------------------- ICR 1.0.5 internals (read only; same checks as CrossbowBoltSelectVR)
    struct ICR
    {
        bool          ok = false;
        std::uint8_t* boltInserted = nullptr;
        std::uint8_t* secondaryBoltButtonHold = nullptr;
        std::uint8_t* grabbedBoltInHand = nullptr;
        bool (*canGrabBoltFromQuiver)(RE::NiPoint3*, bool) = nullptr;
        std::int32_t* preventHiggsFlag = nullptr;   // ICR's PreventHIGGSGrabWhileUsed setting
        std::uint8_t* preventHiggsActive = nullptr; // ICR has the off hand switched off right now
    } g_icr;

    std::uintptr_t VerifyRipRef(std::uintptr_t a_base, std::uintptr_t a_insnRva, std::initializer_list<std::uint8_t> a_prefix, std::uintptr_t a_expectTargetRva, std::size_t a_trailing = 0)
    {
        auto p = reinterpret_cast<const std::uint8_t*>(a_base + a_insnRva);
        std::size_t i = 0;
        for (auto b : a_prefix) {
            if (p[i++] != b) return 0;
        }
        std::int32_t disp;
        std::memcpy(&disp, p + i, 4);
        auto target = a_base + a_insnRva + i + 4 + a_trailing + disp;
        return target == a_base + a_expectTargetRva ? target : 0;
    }

    // Known Immersive Crossbow Reload VR builds. Each address is checked against the code that uses it
    // before anything is read, so an unknown or changed build is refused rather than misread.
    struct ICRBuild
    {
        const char*   name;
        std::uint32_t imageSize;
        std::uintptr_t insertedInsn, insertedTgt;  // movzx eax, byte [rip] - bolt inserted
        std::uintptr_t holdInsn, holdTgt;          // movzx eax, byte [rip] - secondary bolt button held
        std::uintptr_t inHandInsn, inHandTgt;      // movzx ecx, byte [rip] - bolt grabbed in hand
        std::uintptr_t canGrabCall, canGrabFn;     // call canGrabBoltFromQuiver
        std::uintptr_t preventFlagInsn, preventFlagTgt;    // cmp dword [rip], 0 - PreventHIGGSGrabWhileUsed
        std::uintptr_t preventStateInsn, preventStateTgt;  // cmp bl, byte [rip] - off hand currently switched off by ICR
    };
    constexpr ICRBuild kICRBuilds[] = {
        { "1.0.5 (Nexus)", 0x74000, 0x10940, 0x67CC7, 0x10989, 0x67B33, 0x10B08, 0x67CC3, 0x109C7, 0x149D0, 0x12DF6, 0x64CA0, 0x12E13, 0x67B85 },
        { "1.0.6", 0xA5000, 0x11AD0, 0x9351F, 0x11B37, 0x9338B, 0x11CB6, 0x9351B, 0x11B75, 0x15FF0, 0x145B1, 0x8ECD0, 0x145CE, 0x933DD },
    };

    bool HookUpICR()
    {
        const auto base = win::ModuleBase(L"ImmersiveCrossbowReloadVR.dll");
        if (!base) {
            logger::warn("ImmersiveCrossbowReloadVR.dll is not loaded: holding the torch to a loaded bolt won't light it.");
            return false;
        }
        const auto size = win::ModuleImageSize(base);
        logger::info("Found ICR at {:#x} (timestamp {:#x}, image size {:#x})", base, win::ModuleTimestamp(base), size);
        static constexpr std::uint8_t kCanGrabPrologue[] = { 0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x08, 0x48, 0x89, 0x68, 0x10, 0x48, 0x89, 0x70, 0x18, 0x57 };
        for (const auto& v : kICRBuilds) {
            if (v.imageSize != size) continue;
            auto inserted = VerifyRipRef(base, v.insertedInsn, { 0x0F, 0xB6, 0x05 }, v.insertedTgt);
            auto hold = VerifyRipRef(base, v.holdInsn, { 0x0F, 0xB6, 0x05 }, v.holdTgt);
            auto inHand = VerifyRipRef(base, v.inHandInsn, { 0x0F, 0xB6, 0x0D }, v.inHandTgt);
            auto callCanGrab = VerifyRipRef(base, v.canGrabCall, { 0xE8 }, v.canGrabFn);
            const bool prologueOk = std::memcmp(reinterpret_cast<const void*>(base + v.canGrabFn), kCanGrabPrologue, sizeof(kCanGrabPrologue)) == 0;
            if (!inserted || !hold || !inHand || !callCanGrab || !prologueOk) {
                logger::warn("ICR {} code doesn't match (inserted {} hold {} inHand {} canGrab {} prologue {}): holding the torch to a loaded bolt won't light it.",
                    v.name, inserted != 0, hold != 0, inHand != 0, callCanGrab != 0, prologueOk);
                return false;
            }
            g_icr.boltInserted = reinterpret_cast<std::uint8_t*>(inserted);
            g_icr.secondaryBoltButtonHold = reinterpret_cast<std::uint8_t*>(hold);
            g_icr.grabbedBoltInHand = reinterpret_cast<std::uint8_t*>(inHand);
            g_icr.canGrabBoltFromQuiver = reinterpret_cast<bool (*)(RE::NiPoint3*, bool)>(base + v.canGrabFn);
            g_icr.ok = true;
            // Optional: ICR switches HIGGS's off hand off while you grab a bolt or the lever, which makes
            // HIGGS drop whatever that hand holds (the torch). Only touched while a torch is held.
            auto flag = VerifyRipRef(base, v.preventFlagInsn, { 0x83, 0x3D }, v.preventFlagTgt, 1);
            auto state = VerifyRipRef(base, v.preventStateInsn, { 0x3A, 0x1D }, v.preventStateTgt);
            if (flag && state) {
                g_icr.preventHiggsFlag = reinterpret_cast<std::int32_t*>(flag);
                g_icr.preventHiggsActive = reinterpret_cast<std::uint8_t*>(state);
            } else {
                logger::warn("ICR {}: its off-hand switch-off code doesn't match, so grabbing a bolt will still drop a held torch (set PreventHIGGSGrabWhileUsed = 0 in ICR's INI)", v.name);
            }
            logger::info("ICR {} verified{}", v.name, g_icr.preventHiggsFlag ? std::format(" (PreventHIGGSGrabWhileUsed = {})", *g_icr.preventHiggsFlag) : "");
            return true;
        }
        logger::warn("Unknown ICR build (image size {:#x}; supported: 1.0.5 Nexus 0x74000, 1.0.6 0xA5000): holding the torch to a loaded bolt won't light it.", size);
        return false;
    }

    bool OffhandAtQuiver(RE::PlayerCharacter* a_player)
    {
        if (!g_icr.ok) return false;
        auto pos = OffhandPos(a_player);
        return g_icr.canGrabBoltFromQuiver(&pos, false);
    }


    // ---------------------------------------------------------------- per-frame logic (main thread, after HIGGS)
    using Clock = std::chrono::steady_clock;

    enum class Phase
    {
        Idle,
        Grabbing,
        Holding
    };

    Phase               g_phase = Phase::Idle;
    RE::ObjectRefHandle g_ref;  // the torch we spawned
    Clock::time_point   g_phaseStart{};
    bool                g_weDisabled = false;
    int                 g_disabledFrames = 0;
    bool                g_droppedByTrigger = false;
    bool                g_putAway = false;  // grip+stick pressed again: return it to the inventory
    bool                g_warnedCantGrab = false;

    // A torch equip that came from outside the item menus (VRIK holster) asks for a held torch instead.
    std::atomic<bool>         g_holsterSummon{ false };
    bool                      g_holsterHold = false;  // current torch came from a holster draw
    bool                      g_holsterPending = false;
    Clock::time_point         g_holsterPendingSince{};
    Clock::time_point         g_holsterGrabbedAt{};
    Clock::time_point         g_lastGrabCall{};
    bool                      g_gripSinceGrab = false;  // grip pressed again since the holster torch was grabbed
    int                       g_holsterRegrabs = 0;
    Clock::time_point         g_lastGripPressAt{};
    RE::NiPoint3              g_lastGripLocal{};  // left hand at the last grip press, relative to the body
    void*                     g_loggedHeld = nullptr;
    // Last time a torch went into the inventory (HIGGS/VRIK backpack stash or our put-away).
    std::atomic<std::int64_t> g_torchStashedAt{ 0 };

    std::int64_t NowTicks() { return Clock::now().time_since_epoch().count(); }
    bool         StashedRecently()
    {
        const auto t = g_torchStashedAt.load();
        return t != 0 && Clock::duration(NowTicks() - t) < 2s;
    }

    // ---------------------------------------------------------------- held-torch light
    // A world torch's light works out which ground it lights when it is created and doesn't redo it
    // as the torch moves, leaving a straight black edge. While a torch is held, its own light is
    // dimmed and a second light is made with the engine's own TESObjectLIGH::GenDynamic - the routine
    // that lights an equipped torch - owned by the player and attached to the torch's flame node.
    // On release that light is removed from the scene and the torch's own light comes back; a dropped
    // torch then gets its light re-created once it has settled.
    //
    // VR addresses (alandtse/skyrim_vr_address_library, verified entries):
    //   17208  TESObjectLIGH::GenDynamic         VR 0x1402308a0
    //   99697  ShadowSceneNode::RemoveLight      VR 0x1412f7440
    //   513211 gShadowSceneNodeArray             VR 0x143423080
    // Called by offset (this mod is VR-only) so an older Address Library can't break it.
    using GenDynamicFn = RE::NiLight* (*)(RE::TESObjectLIGH*, RE::TESObjectREFR*, RE::NiNode*, char, char, char);
    using RemoveLightFn = void (*)(RE::ShadowSceneNode*, RE::NiLight*);
    constexpr std::uintptr_t kGenDynamicVR = 0x2308a0;
    constexpr std::uintptr_t kRemoveLightVR = 0x12f7440;
    constexpr std::uintptr_t kShadowSceneNodesVR = 0x3423080;

    RE::ShadowSceneNode* MainShadowSceneNode()
    {
        return *reinterpret_cast<RE::ShadowSceneNode**>(REL::Module::get().base() + kShadowSceneNodesVR);
    }

    // One record per torch that carries our light. The light stays on a torch after you let go of it,
    // so a dropped torch keeps lighting the ground correctly wherever it lands, and picking it up again
    // keeps the same light. It goes away when the torch does (picked up, stashed, unloaded).
    struct LitTorch
    {
        RE::ObjectRefHandle                                     ref;
        RE::NiAVObject*                                         root = nullptr;  // the 3D our light hangs on
        RE::NiPointer<RE::NiLight>                              light;
        std::vector<std::pair<RE::NiPointer<RE::NiLight>, float>> dimmed;  // the torch's own lights + their fade
        Clock::time_point                                       lastHeld{};
    };
    std::vector<LitTorch> g_lit;
    constexpr std::size_t kMaxLitTorches = 4;  // older dropped torches go back to their own light
    bool                  g_loggedLight = false;
    RE::ObjectRefHandle   g_lastHeldTorch;

    void ForEachLight(RE::NiAVObject* a_obj, const std::function<void(RE::NiLight*)>& a_fn)
    {
        if (!a_obj) return;
        for (auto rtti = a_obj->GetRTTI(); rtti; rtti = rtti->GetBaseRTTI()) {
            if (rtti->GetName() && std::string_view(rtti->GetName()) == "NiLight") {
                a_fn(static_cast<RE::NiLight*>(a_obj));
                break;
            }
        }
        if (auto node = a_obj->AsNode()) {
            for (auto& child : node->GetChildren()) ForEachLight(child.get(), a_fn);
        }
    }

    void RemoveOurLight(RE::NiLight* a_light)
    {
        if (!a_light) return;
        static REL::Relocation<RemoveLightFn> removeLight{ REL::Offset(kRemoveLightVR) };
        if (auto ssn = MainShadowSceneNode()) removeLight(ssn, a_light);
        a_light->GetLightRuntimeData().fade = 0.0f;  // in case anything still renders it
    }

    // a_restoreOwn: give the torch its own light back (only while its 3D is still the one we dimmed)
    void ReleaseRecord(LitTorch& a_rec, bool a_restoreOwn)
    {
        RemoveOurLight(a_rec.light.get());
        if (a_restoreOwn) {
            for (auto& [l, fade] : a_rec.dimmed) {
                if (l) l->GetLightRuntimeData().fade = fade;
            }
        }
        a_rec.light.reset();
        a_rec.dimmed.clear();
    }

    void ClearLitTorches(bool a_sceneAlive)
    {
        if (a_sceneAlive) {
            for (auto& rec : g_lit) ReleaseRecord(rec, true);
        }
        g_lit.clear();
        g_lastHeldTorch = {};
    }

    std::optional<LitTorch> LightTorch(RE::PlayerCharacter* a_player, RE::TESObjectREFR* a_torch)
    {
        auto root = a_torch->Get3D();
        auto form = a_torch->GetBaseObject() ? a_torch->GetBaseObject()->As<RE::TESObjectLIGH>() : nullptr;
        if (!root || !form) return std::nullopt;
        static const RE::BSFixedString kAttach{ "AttachLight" };
        RE::NiNode* node = nullptr;
        if (auto attach = root->GetObjectByName(kAttach)) node = attach->AsNode();
        const bool atFlame = node != nullptr;
        if (!node) node = root->AsNode();
        if (!node) return std::nullopt;

        LitTorch rec;
        rec.ref = a_torch->GetHandle();
        rec.root = root;
        // note the torch's own lights before ours is added under the same node
        ForEachLight(root, [&](RE::NiLight* l) { rec.dimmed.emplace_back(RE::NiPointer<RE::NiLight>(l), l->GetLightRuntimeData().fade); });

        static REL::Relocation<GenDynamicFn> genDynamic{ REL::Offset(kGenDynamicVR) };
        auto light = genDynamic(form, a_player, node, 1, 1, 0);  // force dynamic, use the light's radius
        if (!light) {
            if (!g_loggedLight) logger::warn("Could not create the held-torch light");
            g_loggedLight = true;
            return std::nullopt;
        }
        rec.light.reset(light);
        // a torch with no light of its own (or dimmed to nothing) still needs a sane fade to come back to
        for (auto& [l, fade] : rec.dimmed) {
            if (fade <= 0.0f) fade = form->fade > 0.0f ? form->fade : 1.0f;
        }
        if (!g_loggedLight) {
            logger::info("Torch light created on the torch's {} (radius {}, fade {:.2f}; its own lights: {})", atFlame ? "flame node" : "root", form->data.radius, form->fade, rec.dimmed.size());
            g_loggedLight = true;
        }
        return rec;
    }

    LitTorch* FindLit(RE::TESObjectREFR* a_ref)
    {
        for (auto& rec : g_lit) {
            if (rec.ref.get().get() == a_ref) return &rec;
        }
        return nullptr;
    }

    RE::NiLight* HeldTorchLight(RE::TESObjectREFR* a_torch)
    {
        auto rec = a_torch ? FindLit(a_torch) : nullptr;
        return rec ? rec->light.get() : nullptr;
    }

    void UpdateHeldLight(RE::PlayerCharacter* a_player, RE::TESObjectREFR* a_held, Clock::time_point a_now)
    {
        if (!g_settings.heldLightFix) return;
        RE::TESObjectREFR* torch = IsTorchRef(a_held) ? a_held : nullptr;

        // drop records whose torch is gone or whose 3D was rebuilt (that 3D took our light with it)
        for (auto it = g_lit.begin(); it != g_lit.end();) {
            auto ref = it->ref.get();
            const bool gone = !ref || ref->IsDeleted() || ref->IsDisabled() || !ref->Is3DLoaded() || ref->Get3D() != it->root;
            if (gone) {
                ReleaseRecord(*it, false);
                it = g_lit.erase(it);
            } else {
                ++it;
            }
        }

        if (torch) {
            auto rec = FindLit(torch);
            // its 3D (and so its flame node) can arrive a few frames after the grab
            if (!rec && torch->Get3D()) {
                if (auto made = LightTorch(a_player, torch)) {
                    g_lit.push_back(std::move(*made));
                    rec = &g_lit.back();
                }
            }
            if (rec) rec->lastHeld = a_now;
        }

        // the torch you just let go of keeps our light (unless switched off)
        auto last = g_lastHeldTorch.get();
        if (last && last.get() != torch) {
            if (auto rec = FindLit(last.get()); rec && !g_settings.refreshDroppedLight) {
                ReleaseRecord(*rec, true);
                std::erase_if(g_lit, [](const LitTorch& r) { return !r.light; });
            }
            if (g_settings.logging) logger::info("Torch let go: {}", g_settings.refreshDroppedLight ? "it keeps its moving light" : "its own light is back");
        }
        g_lastHeldTorch = torch ? torch->GetHandle() : RE::ObjectRefHandle{};

        // too many lit torches lying around: the oldest goes back to its own light
        while (g_lit.size() > kMaxLitTorches) {
            auto oldest = std::min_element(g_lit.begin(), g_lit.end(), [](const LitTorch& a, const LitTorch& b) { return a.lastHeld < b.lastHeld; });
            ReleaseRecord(*oldest, true);
            g_lit.erase(oldest);
        }

        // keep each lit torch's own light off while ours is on it (the engine can fade it back in)
        for (auto& rec : g_lit) {
            for (auto& [l, fade] : rec.dimmed) {
                if (l && l.get() != rec.light.get()) l->GetLightRuntimeData().fade = 0.0f;
            }
        }
    }

    // ---------------------------------------------------------------- light a loaded bolt with the torch
    // Does what Fire Ignites Arrows does when it finds a fire (its burn spell + its fire poison on the
    // equipped weapon), but triggered by the held torch's flame near your loaded crossbow instead of a
    // drawn bow pointing at a fire. Its 10 s burn-out still applies.
    struct FIA
    {
        RE::SpellItem*   burnSpell = nullptr;  // _MS_BurnArrowSpell (BAS)
        RE::AlchemyItem* poison = nullptr;     // ArrowPoison
    } g_fia;
    Clock::time_point g_igniteReadyAt{};
    bool              g_prevBoltLoaded = false;

    RE::NiPoint3 TorchFlamePos(RE::TESObjectREFR* a_torch)
    {
        if (auto light = HeldTorchLight(a_torch)) return light->world.translate;
        static const RE::BSFixedString kAttach{ "AttachLight" };
        auto root = a_torch->Get3D();
        if (auto n = root ? root->GetObjectByName(kAttach) : nullptr) return n->world.translate;
        return root ? root->world.translate : a_torch->GetPosition();
    }

    RE::NiAVObject* CrossbowNode(RE::PlayerCharacter* a_player)
    {
        static const RE::BSFixedString kWeapon{ "WEAPON" };
        for (bool firstPerson : { true, false }) {
            auto root = a_player->Get3D(firstPerson);
            if (auto n = root ? root->GetObjectByName(kWeapon) : nullptr) return n;
        }
        return nullptr;
    }

    // Where the loaded bolt is: learned from where your hand was when ICR took the bolt in (stored in
    // the crossbow's own frame, so it moves with the crossbow). Before that, the crossbow's grip point.
    RE::NiPoint3 BoltWorldPos(RE::NiAVObject* a_bow)
    {
        return g_settings.boltSpotKnown ? a_bow->world * g_settings.boltSpot : a_bow->world.translate;
    }

    void LearnBoltSpot(RE::PlayerCharacter* a_player)
    {
        auto bow = CrossbowNode(a_player);
        if (!bow) return;
        const auto hand = OffhandPos(a_player);
        if (hand.GetDistance(bow->world.translate) > 60.0f) return;  // loaded some other way (dropped bolt...)
        auto local = bow->world.Invert() * hand;
        if (g_settings.boltSpotKnown) local = g_settings.boltSpot * 0.7f + local * 0.3f;  // settle over a few reloads
        const bool changed = !g_settings.boltSpotKnown || local.GetDistance(g_settings.boltSpot) > 1.5f;
        g_settings.boltSpot = local;
        g_settings.boltSpotKnown = true;
        if (changed) {
            SetIniValues({ { "boltspot", std::format("{:.1f}, {:.1f}, {:.1f}", local.x, local.y, local.z) } });
            logger::info("Bolt spot learned from your reload: {:.1f}, {:.1f}, {:.1f} (crossbow frame)", local.x, local.y, local.z);
        }
    }

    Clock::time_point g_lastIgniteLog{};

    void IgniteLoadedBolt(RE::PlayerCharacter* a_player)
    {
        a_player->AddSpell(g_fia.burnSpell);
        auto weap = a_player->GetEquippedObject(false);
        auto changes = a_player->GetInventoryChanges();
        bool poisoned = false;
        if (weap && changes && changes->entryList && g_fia.poison) {
            for (auto entry : *changes->entryList) {
                if (entry && entry->object == weap) {
                    entry->PoisonObject(g_fia.poison, 1);
                    poisoned = true;
                    break;
                }
            }
        }
        logger::info("Torch lit the loaded bolt (fire poison {})", poisoned ? "applied" : "NOT applied");
    }

    void UpdateIgnite(RE::PlayerCharacter* a_player, RE::TESObjectREFR* a_torch, Clock::time_point a_now)
    {
        if (!g_settings.igniteNearBolt || !g_fia.burnSpell || !g_icr.ok) return;
        const bool loaded = *g_icr.boltInserted != 0;
        if (!loaded && g_prevBoltLoaded) g_igniteReadyAt = {};  // fired or unloaded: the next bolt can be lit
        if (loaded && !g_prevBoltLoaded && CrossbowInMainHand(a_player)) LearnBoltSpot(a_player);
        g_prevBoltLoaded = loaded;
        if (!a_torch || !loaded || a_now < g_igniteReadyAt || !CrossbowInMainHand(a_player)) return;

        auto bow = CrossbowNode(a_player);
        if (!bow) return;
        const float dist = TorchFlamePos(a_torch).GetDistance(BoltWorldPos(bow));
        if (dist > g_settings.igniteRadius) {
            if (g_settings.logging && dist < g_settings.igniteRadius + 30.0f && a_now - g_lastIgniteLog > 1500ms) {
                g_lastIgniteLog = a_now;
                logger::info("Torch near the loaded bolt: flame {:.1f} from the {} (IgniteRadius {:.1f})", dist, g_settings.boltSpotKnown ? "learned bolt spot" : "crossbow grip", g_settings.igniteRadius);
            }
            return;
        }

        IgniteLoadedBolt(a_player);
        g_igniteReadyAt = a_now + 11s;  // Fire Ignites Arrows burns the bolt out after 10 s
    }

    void FindFireIgnitesArrowsForms()
    {
        auto dh = RE::TESDataHandler::GetSingleton();
        if (!dh) return;
        auto fromFIA = [](RE::TESForm* f) {
            auto file = f ? f->GetFile(0) : nullptr;
            return file && Lower(std::string(file->GetFilename())) == "arrowsignite.esp";
        };
        for (auto sp : dh->GetFormArray<RE::SpellItem>()) {
            if (fromFIA(sp) && (sp->GetFormID() & 0xFFF) == 0x00E) g_fia.burnSpell = sp;  // _MS_BurnArrowSpell
        }
        for (auto alch : dh->GetFormArray<RE::AlchemyItem>()) {
            if (fromFIA(alch)) {
                g_fia.poison = alch;
                break;
            }
        }
        if (g_fia.burnSpell)
            logger::info("Fire Ignites Arrows: burn spell {:08X}, fire poison {}; hold the torch to a loaded bolt to light it",
                g_fia.burnSpell->GetFormID(), g_fia.poison ? std::format("{:08X} ({})", g_fia.poison->GetFormID(), g_fia.poison->GetName()) : "not found");
    }

    void DisableOffhand()
    {
        const bool off = OffIsLeft();
        if (g_higgs->IsDisabled(off)) return;  // someone else did; HIGGS lets go on its own
        g_higgs->DisableHand(off);
        g_weDisabled = true;
        g_disabledFrames = 0;
    }

    RE::ObjectRefHandle g_lastPutBack;

    RE::ObjectRefHandle g_sheathTorch;      // torch in the off hand last frame
    bool                g_sheathArmed = false;  // the hand has been away from the holster since grabbing it
    bool                g_sheathInZone = false;

    void ResetState()
    {
        if (g_weDisabled && g_higgs) g_higgs->EnableHand(OffIsLeft());
        g_weDisabled = false;
        g_phase = Phase::Idle;
        g_ref = {};
        g_summon = false;
        g_holsterSummon = false;
        g_edges = 0;
        g_droppedByTrigger = false;
        g_putAway = false;
        ClearLitTorches(false);  // the old 3D (and its lights) went away with the load
        g_sheathTorch = {};
        g_sheathInZone = false;
        g_lastPutBack = {};
        g_holsterHold = false;
        g_holsterPending = false;
    }

    // Put a torch into the world at the off hand without "dropping" it: a fresh reference is placed
    // there and one torch is removed from the inventory with no reference attached. A drop would set
    // off SM Drop Lit Torches, which deletes any single dropped torch and places its own copy, so the
    // torch HIGGS was told to grab vanished and its replacement fell to the ground.
    //   13625 TESDataHandler::CreateReferenceAtLocation  VR 0x14017cc30
    constexpr std::uintptr_t kCreateRefVR = 0x17cc30;

    RE::ObjectRefHandle TakeTorchOut(RE::PlayerCharacter* a_player, RE::TESBoundObject* a_torch)
    {
        auto at = OffhandPos(a_player);
        auto dh = RE::TESDataHandler::GetSingleton();
        if (g_settings.placeTorch && dh) {
            using CreateRef_t = decltype(&RE::TESDataHandler::CreateReferenceAtLocation);
            static REL::Relocation<CreateRef_t> createRef{ REL::Offset(kCreateRefVR) };
            const RE::NiPoint3 rot{ 0.0f, 0.0f, a_player->data.angle.z };
            auto handle = createRef(dh, a_torch, at, rot, a_player->GetParentCell(), a_player->GetWorldspace(), nullptr, nullptr, RE::ObjectRefHandle(), false, true);
            if (handle.get()) {
                a_player->RemoveItem(a_torch, 1, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
                return handle;
            }
            logger::warn("Could not place a torch at your hand; dropping one from the inventory instead");
        }
        return a_player->RemoveItem(a_torch, 1, RE::ITEM_REMOVE_REASON::kDropping, nullptr, nullptr, &at, nullptr);
    }

    void Summon(RE::PlayerCharacter* player, RE::TESObjectREFR* held)
    {
        const bool off = OffIsLeft();
        if (held) {
            if (g_settings.logging) logger::info("Torch request: off hand already holds something");
            return;
        }
        if (g_settings.requireCrossbow && !CrossbowInMainHand(player)) return;
        if (!g_higgs->CanGrabObject(off)) {
            if (!g_warnedCantGrab) {
                logger::warn("HIGGS says the off hand can't grab right now");
                g_warnedCantGrab = true;
            }
            if (g_settings.logging)
                logger::info("Torch request: HIGGS can't grab with the off hand right now (hand disabled {}, ready state {}, holding {})",
                    g_higgs->IsDisabled(off), g_higgs->IsHandInGrabbableState(off), g_higgs->IsHoldingObject(off));
            return;
        }
        auto torch = FindTorch(player);
        if (!torch) {
            if (g_settings.notifyNoTorch) Notify("No torches");
            return;
        }
        auto handle = TakeTorchOut(player, torch);
        auto ref = handle.get();
        if (!ref) {
            logger::warn("Could not take {} out of the inventory", torch->GetName());
            return;
        }
        g_higgs->GrabObject(ref.get(), off);
        g_ref = handle;
        g_phase = Phase::Grabbing;
        g_phaseStart = Clock::now();
        if (g_settings.logging) logger::info("Torch request: {} into the off hand", torch->GetName());
    }

    void PutBack(RE::PlayerCharacter* player, RE::TESObjectREFR* ref)
    {
        g_torchStashedAt = NowTicks();  // VRIK may try to equip it as it lands in the inventory
        g_lastPutBack = ref->GetHandle();
        player->PickUpObject(ref, 1, false, false);
    }

    // ---------------------------------------------------------------- sheathing at the holster
    // The engine's own controller rumble (BSOpenVR vfunc 0x0E, as HIGGS uses): TriggerHapticPulse(right?, strength)
    void Rumble(float a_strength)
    {
        if (a_strength <= 0.0f) return;
        auto bsvr = *reinterpret_cast<void**>(REL::Module::get().base() + kBSOpenVROffset);
        if (!bsvr) return;
        using Pulse_t = void (*)(void*, bool, float);
        auto vtbl = *reinterpret_cast<Pulse_t**>(bsvr);
        vtbl[0x0E](bsvr, !OffIsLeft(), a_strength);
    }

    // Bring a held torch back to the learned holster spot: a soft buzz while it is there, and letting go
    // of it there puts it away (back into the inventory) instead of dropping it.
    // While a torch is held, ICR's PreventHIGGSGrabWhileUsed is switched off so grabbing a bolt or the
    // lever no longer switches HIGGS's off hand off (which dropped the torch). ICR's own value comes back
    // as soon as the torch is gone. Only changed while ICR isn't in the middle of a switch-off.
    std::int32_t g_icrPreventSaved = -1;

    void UpdateIcrHandLock(bool a_holdingTorch)
    {
        if (!g_icr.preventHiggsFlag || !g_icr.preventHiggsActive) return;
        if (g_icrPreventSaved < 0) g_icrPreventSaved = *g_icr.preventHiggsFlag;
        const std::int32_t want = (a_holdingTorch && g_settings.keepTorchWhileReloading) ? 0 : g_icrPreventSaved;
        if (*g_icr.preventHiggsFlag == want || *g_icr.preventHiggsActive != 0) return;
        *g_icr.preventHiggsFlag = want;
        if (g_settings.logging) logger::info("ICR PreventHIGGSGrabWhileUsed {} ({})", want, a_holdingTorch ? "torch in hand: grabbing a bolt keeps it" : "back to ICR's setting");
    }

    void UpdateSheath(RE::PlayerCharacter* a_player, RE::TESObjectREFR* a_heldTorch)
    {
        const bool active = g_settings.sheathOnRelease && g_settings.holsterKnown;
        auto last = g_sheathTorch.get();

        // let go of last frame's torch
        if (last && last.get() != a_heldTorch) {
            const bool regrabbing = g_phase == Phase::Grabbing && g_ref.get() == last;
            if (active && g_sheathInZone && g_sheathArmed && !regrabbing && g_lastPutBack.get() != last && !last->IsDisabled() && !last->IsDeleted() && last->GetParentCell()) {
                PutBack(a_player, last.get());
                if (g_settings.sheathHaptics) Rumble(std::min(1.0f, g_settings.sheathHapticStrength * 5.0f));
                logger::info("Torch sheathed at your holster (back in the inventory)");
            }
            last = nullptr;
            g_sheathTorch = {};
            g_sheathInZone = false;
        }
        if (!a_heldTorch || !active) {
            g_sheathInZone = false;
            if (!a_heldTorch) g_sheathTorch = {};
            return;
        }

        const float dist = (ToLocal(BodyFrame(a_player), OffhandPos(a_player)) - g_settings.holster).Length();
        if (!last) {
            // a new torch in hand: drawn from the holster, the hand starts inside the zone, so it has to
            // leave it once before a release there counts as sheathing
            g_sheathTorch = a_heldTorch->GetHandle();
            g_sheathArmed = dist > g_settings.holsterRadius;
            g_sheathInZone = false;
        }
        if (!g_sheathArmed && dist > g_settings.holsterRadius * 1.3f) g_sheathArmed = true;

        const bool inZone = g_sheathArmed && dist <= g_settings.holsterRadius;
        if (inZone && g_settings.sheathHaptics) {
            // a firmer tick on the way in, then a soft buzz while it hovers there
            Rumble(g_sheathInZone ? g_settings.sheathHapticStrength : std::min(1.0f, g_settings.sheathHapticStrength * 3.0f));
        }
        if (inZone != g_sheathInZone && g_settings.logging) logger::info("Held torch {} your holster ({:.1f} away)", inZone ? "over" : "away from", dist);
        g_sheathInZone = inZone;
    }

    void Tick()
    {
        if (!g_settings.enabled || !g_higgs) return;
        auto player = RE::PlayerCharacter::GetSingleton();
        if (!player || !player->Is3DLoaded()) return;
        if (auto ui = RE::UI::GetSingleton(); ui && ui->GameIsPaused()) return;

        const bool off = OffIsLeft();
        const auto pressed = g_pressed.load();
        const auto edges = g_edges.exchange(0);
        const bool summon = g_summon.exchange(false);
        const bool holsterSummon = g_holsterSummon.exchange(false);
        const auto now = Clock::now();

        // HIGGS re-reads its INI on load, which can switch this off again; it is needed to hold
        // anything in the off hand while a crossbow / two-hander is drawn.
        if (g_settings.allowHiggsOffhandGrab) {
            double allow = 1.0;
            if (g_higgs->GetSettingDouble("AllowGrabWithTwoHandedOffhand", allow) && allow == 0.0) {
                g_higgs->SetSettingDouble("AllowGrabWithTwoHandedOffhand", 1.0);
                logger::info("Switched HIGGS AllowGrabWithTwoHandedOffhand on");
            }
        }

        // Give the hand back to HIGGS after a forced drop, once the buttons are up.
        if (g_weDisabled) {
            ++g_disabledFrames;
            if (g_disabledFrames >= 3 && (!(pressed & (kTriggerBit | kGripBit)) || g_disabledFrames > 600)) {
                g_higgs->EnableHand(off);
                g_weDisabled = false;
            }
        }

        auto held = g_higgs->GetGrabbedObject(off);

        switch (g_phase) {
        case Phase::Idle:
            if (edges & kGripBit) {
                g_lastGripPressAt = now;
                g_lastGripLocal = ToLocal(BodyFrame(player), OffhandPos(player));
            }
            // Learn where the torch holster is from VRIK's own draw: where the left hand was when grip
            // was pressed just before it (VRIK equips as the hand leaves the holster, not at the press).
            if (holsterSummon && g_settings.learnHolster && now - g_lastGripPressAt < 1500ms) {
                const auto local = g_lastGripLocal;
                const bool changed = !g_settings.holsterKnown || (local - g_settings.holster).Length() > 3.0f;
                g_settings.holster = local;
                g_settings.holsterKnown = true;
                if (changed) {
                    SetIniValues({ { "torchholster", std::format("{:.1f}, {:.1f}, {:.1f}", local.x, local.y, local.z) } });
                    logger::info("Torch holster learned from VRIK's draw: right {:.1f}, forward {:.1f}, up {:.1f} (from your pelvis)", local.x, local.y, local.z);
                }
            }
            // VRIK won't draw a left-hand item with the crossbow out: grip at the learned holster spot does it instead.
            if ((edges & kGripBit) && g_settings.holsterGrip && g_settings.holsterKnown && !held && !g_weDisabled && !summon && !holsterSummon &&
                !g_holsterPending && CrossbowInMainHand(player)) {
                const auto local = ToLocal(BodyFrame(player), OffhandPos(player));
                const float dist = (local - g_settings.holster).Length();
                logger::info("Left grip with the crossbow out: hand at right {:.1f}, forward {:.1f}, up {:.1f}; {:.1f} from the torch holster (radius {:.1f}){}",
                    local.x, local.y, local.z, dist, g_settings.holsterRadius, OffhandAtQuiver(player) ? ", at the ICR quiver" : "");
                if (dist <= g_settings.holsterRadius && !OffhandAtQuiver(player)) {
                    logger::info("Grip at your torch holster with the crossbow out: torch into your hand");
                    g_holsterHold = false;
                    Summon(player, held);
                    break;
                }
            }
            if (summon && !g_weDisabled) {
                g_holsterPending = false;
                g_holsterHold = false;
                Summon(player, held);
                break;
            }
            if (holsterSummon) {
                g_holsterPending = true;
                g_holsterPendingSince = now;
            }
            // A holster draw: VRIK can have HIGGS's off hand switched off for a moment during the draw,
            // so wait (up to 3 s) until HIGGS can actually take the torch.
            if (g_holsterPending) {
                if (held) {
                    g_holsterPending = false;
                    logger::info("Holster draw: your off hand is already holding something");
                } else if (!g_weDisabled && g_higgs->CanGrabObject(off)) {
                    g_holsterPending = false;
                    Summon(player, held);
                    g_holsterHold = g_phase == Phase::Grabbing;
                    g_holsterGrabbedAt = now;
                    g_lastGrabCall = now;
                    g_gripSinceGrab = false;
                    g_holsterRegrabs = 0;
                    if (g_holsterHold) logger::info("Holster draw: torch handed to HIGGS");
                } else if (now - g_holsterPendingSince > 3s) {
                    g_holsterPending = false;
                    logger::info("Holster draw: HIGGS's off hand stayed unavailable for 3 s (disabled: {}), no torch", g_higgs->IsDisabled(off));
                }
            }
            break;

        case Phase::Grabbing:
            {
                auto ref = g_ref.get();
                if (g_holsterHold && held != g_loggedHeld) {
                    g_loggedHeld = held;
                    logger::info("Holster grab: off hand now holds {} (grip {}, hand disabled {})", held == ref.get() && held ? "the torch" : (held ? "something else" : "nothing"),
                        (pressed & kGripBit) ? "down" : "up", g_higgs->IsDisabled(off));
                }
                if (!ref) {
                    logger::info("Torch went away before HIGGS held it ({} ms after it was taken out; another mod removed or replaced it)",
                        std::chrono::duration_cast<std::chrono::milliseconds>(now - g_phaseStart).count());
                    g_phase = Phase::Idle;
                } else if (held == ref.get()) {
                    g_phase = Phase::Holding;
                    g_droppedByTrigger = false;
                    if (g_settings.logging) logger::info("HIGGS is holding the torch");
                    // Grip already let go while it was spawning: HIGGS would keep holding it with no button.
                    // A holster draw is a quick press, so that torch stays until the next release/trigger/combo.
                    if (!g_holsterHold && !(pressed & (kGripBit | kTriggerBit))) DisableOffhand();
                    if (g_holsterHold) logger::info("Holster torch in hand (grip {}): it stays until you press and release grip, or grip + thumbstick", (pressed & kGripBit) ? "down" : "up");
                } else if (g_holsterHold && now - g_phaseStart <= 4s) {
                    // keep asking HIGGS while VRIK finishes its draw
                    if (!g_higgs->IsDisabled(off) && !held && now - g_lastGrabCall > 400ms && ref->Get3D()) {
                        g_higgs->GrabObject(ref.get(), off);
                        g_lastGrabCall = now;
                    }
                } else if (now - g_phaseStart > 1200ms) {
                    logger::info("HIGGS did not take the torch{}; returning it to the inventory", g_holsterHold ? " (holster draw)" : "");
                    PutBack(player, ref.get());
                    g_phase = Phase::Idle;
                    g_ref = {};
                }
            }
            break;

        case Phase::Holding:
            {
                auto ref = g_ref.get();
                if (!ref) {
                    g_phase = Phase::Idle;
                    break;
                }
                if (held == ref.get()) {
                    if (edges & kGripBit) g_gripSinceGrab = true;
                    if (summon && !g_weDisabled) {
                        g_putAway = true;
                        DisableOffhand();
                        if (g_settings.logging) logger::info("Grip+stick again: putting the torch away");
                        break;
                    }
                    if (g_settings.dropOnTrigger && (edges & kTriggerBit) && !g_weDisabled) {
                        g_droppedByTrigger = true;
                        DisableOffhand();
                        if (g_settings.logging) logger::info("Trigger pressed: dropping the torch");
                    }
                    break;
                }
                // A holster torch that HIGGS let go of without you pressing grip again (VRIK switching
                // the hand off mid-draw): pick it straight back up, a few times at most.
                if (g_holsterHold && !g_gripSinceGrab && !g_putAway && !g_droppedByTrigger && now - g_holsterGrabbedAt < 3s &&
                    g_holsterRegrabs < 3 && !ref->IsDisabled() && !ref->IsDeleted()) {
                    ++g_holsterRegrabs;
                    logger::info("Holster torch was let go by something else (off hand disabled: {}); grabbing it again ({}/3)", g_higgs->IsDisabled(off), g_holsterRegrabs);
                    g_higgs->GrabObject(ref.get(), off);
                    g_lastGrabCall = now;
                    g_phase = Phase::Grabbing;
                    g_phaseStart = now;
                    break;
                }
                if (g_holsterHold) logger::info("Holster torch released (grip {}, grip pressed again since grab {}, hand disabled {})", (pressed & kGripBit) ? "down" : "up", g_gripSinceGrab, g_higgs->IsDisabled(off));
                // Let go (grip released, trigger drop, stashed by HIGGS...).
                if ((g_putAway || (g_settings.putAwayOnRelease && !g_droppedByTrigger)) && !ref->IsDisabled() && !ref->IsDeleted()) {
                    PutBack(player, ref.get());
                    if (g_settings.logging) logger::info("Released: torch back in the inventory");
                } else if (g_settings.logging) {
                    logger::info("{}", g_sheathInZone && g_sheathArmed ? "Released over your holster" : "Released: torch left on the ground");
                }
                g_phase = Phase::Idle;
                g_ref = {};
                g_putAway = false;
                g_holsterHold = false;
            }
            break;
        }

        // Applies to any torch in the off hand, including one picked up off the floor with HIGGS.
        auto heldNow = g_higgs->GetGrabbedObject(off);
        UpdateHeldLight(player, heldNow, now);
        UpdateSheath(player, IsTorchRef(heldNow) ? heldNow : nullptr);
        UpdateIcrHandLock(IsTorchRef(heldNow));
        UpdateIgnite(player, IsTorchRef(heldNow) ? heldNow : nullptr, now);
    }

    // ---------------------------------------------------------------- HIGGS stash + equip interception
    void OnStashed(bool, RE::TESForm* a_form)
    {
        if (IsTorch(a_form)) {
            g_torchStashedAt = NowTicks();
            if (g_settings.logging) logger::info("Torch stashed into the inventory");
        }
    }

    using EquipFn = void (*)(RE::ActorEquipManager*, RE::Actor*, RE::TESBoundObject*, RE::ExtraDataList*, std::uint32_t, const RE::BGSEquipSlot*, bool, bool, bool, bool);
    EquipFn g_origEquip = nullptr;

    std::uintptr_t Rva(void* a_addr)
    {
        auto a = reinterpret_cast<std::uintptr_t>(a_addr);
        auto base = REL::Module::get().base();
        return a >= base ? a - base : a;
    }

    std::atomic<std::int64_t> g_allowedEquipAt{ 0 };  // a torch equip we let through (menus)

    bool ItemMenuOpen()
    {
        auto ui = RE::UI::GetSingleton();
        return ui && (ui->IsMenuOpen(RE::InventoryMenu::MENU_NAME) || ui->IsMenuOpen(RE::FavoritesMenu::MENU_NAME) || ui->IsMenuOpen("ContainerMenu") ||
                         ui->IsMenuOpen("BarterMenu") || ui->IsMenuOpen("GiftMenu"));
    }

    void HookedEquip(RE::ActorEquipManager* a_mgr, RE::Actor* a_actor, RE::TESBoundObject* a_obj, RE::ExtraDataList* a_xList, std::uint32_t a_count,
        const RE::BGSEquipSlot* a_slot, bool a_queue, bool a_force, bool a_sounds, bool a_now)
    {
        if (g_settings.enabled && a_actor && a_actor == RE::PlayerCharacter::GetSingleton() && IsTorch(a_obj)) {
            void*      ret = _ReturnAddress();
            const auto from = win::ModuleNameOf(ret);
            const bool menu = ItemMenuOpen();
            if (g_settings.interceptOtherEquips && g_higgs && !menu) {
                if (StashedRecently()) {
                    logger::info("Torch equip from {} (+{:#x}): blocked, a torch was just stashed (backpack)", from, Rva(ret));
                } else {
                    g_holsterSummon = true;
                    logger::info("Torch equip from {} (+{:#x}): not equipped, held torch instead", from, Rva(ret));
                }
                return;  // never equipped: a held torch keeps the crossbow untouched
            }
            g_allowedEquipAt = NowTicks();
            logger::info("Torch equip from {} (+{:#x}){}: let through", from, Rva(ret), menu ? " in an item menu" : "");
        }
        g_origEquip(a_mgr, a_actor, a_obj, a_xList, a_count, a_slot, a_queue, a_force, a_sounds, a_now);
    }

    // Fallback for equips that don't go through EquipObject: a torch that really got equipped outside
    // the item menus is unequipped again and handed over as a held torch.
    class EquipSink : public RE::BSTEventSink<RE::TESEquipEvent>
    {
    public:
        static EquipSink* Get()
        {
            static EquipSink s;
            return &s;
        }

        RE::BSEventNotifyControl ProcessEvent(const RE::TESEquipEvent* a_event, RE::BSTEventSource<RE::TESEquipEvent>*) override
        {
            if (!a_event || !a_event->equipped || !a_event->actor || !a_event->actor->IsPlayerRef()) return RE::BSEventNotifyControl::kContinue;
            auto form = RE::TESForm::LookupByID(a_event->baseObject);
            if (!IsTorch(form) || !g_settings.enabled || !g_settings.interceptOtherEquips || !g_higgs) return RE::BSEventNotifyControl::kContinue;
            const auto allowed = g_allowedEquipAt.load();
            if (allowed != 0 && Clock::duration(NowTicks() - allowed) < 2s) return RE::BSEventNotifyControl::kContinue;  // a menu equip we let through
            if (ItemMenuOpen()) return RE::BSEventNotifyControl::kContinue;

            const bool stashed = StashedRecently();
            auto torch = form->As<RE::TESBoundObject>();
            SKSE::GetTaskInterface()->AddTask([torch, stashed]() {
                auto p = RE::PlayerCharacter::GetSingleton();
                if (!p) return;
                RE::ActorEquipManager::GetSingleton()->UnequipObject(p, torch, nullptr, 1, nullptr, false, true, false, true);
                if (!stashed) g_holsterSummon = true;
                logger::info("A torch got equipped without going through EquipObject: unequipped it{}{}", stashed ? " (after a stash)" : ", held torch instead",
                    CrossbowInMainHand(p) ? "" : "; the crossbow had already been knocked out");
            });
            return RE::BSEventNotifyControl::kContinue;
        }
    };

    void InstallHooks()
    {
        SKSE::AllocTrampoline(64);
        REL::Relocation<std::uintptr_t> equip{ RE::Offset::ActorEquipManager::EquipObject };
        std::string why;
        g_origEquip = reinterpret_cast<EquipFn>(detour::Install(equip.address(), reinterpret_cast<std::uintptr_t>(&HookedEquip), why));
        logger::info("EquipObject at +{:#x}: {} ({})", Rva(reinterpret_cast<void*>(equip.address())), g_origEquip ? "hooked" : "NOT hooked", why);
    }


    // ---------------------------------------------------------------- Fire Ignites Arrows
    // That mod polls, while a bow/crossbow is drawn, for references of the forms in its FLST
    // (_MSC_FL_Fires, ArrowsIgnite.esp) near the player. A held torch is a world reference, so
    // adding the torch forms to that list makes it a fire source. Runtime only; no files change.
    void PatchFireIgnitesArrows()
    {
        auto dh = RE::TESDataHandler::GetSingleton();
        if (!dh) return;

        RE::BGSListForm* fires = nullptr;
        for (auto list : dh->GetFormArray<RE::BGSListForm>()) {
            auto file = list ? list->GetFile(0) : nullptr;
            if (file && Lower(std::string(file->GetFilename())) == "arrowsignite.esp") {
                fires = list;
                break;
            }
        }
        if (!fires) {
            logger::info("Fire Ignites Arrows (ArrowsIgnite.esp) not found; torches won't ignite arrows");
            return;
        }

        int added = 0;
        for (auto light : dh->GetFormArray<RE::TESObjectLIGH>()) {
            if (!light || !light->CanBeCarried()) continue;
            if (!g_settings.allCarriedLights && Lower(std::string(light->GetName())).find("torch") == std::string::npos) continue;
            if (std::find(fires->forms.begin(), fires->forms.end(), light) != fires->forms.end()) continue;
            fires->forms.push_back(light);
            ++added;
            if (g_settings.logging) logger::info("  fire source: {} ({:08X})", light->GetName(), light->GetFormID());
        }
        logger::info("Fire Ignites Arrows: added {} torch form(s) to its fire list ({:08X}, now {} entries)", added, fires->GetFormID(), fires->forms.size());
    }

    // ---------------------------------------------------------------- plugin plumbing
    SKSEVRInterface*   g_vr = nullptr;
    SKSE::PluginHandle g_handle = 0;

    void SetupLog()
    {
        auto dir = logger::log_directory();
        if (!dir) return;
        auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>((*dir / "LeftHandedTorch.log").string(), true);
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
                g_higgs = HiggsPluginAPI::GetHiggsInterface001();
                if (!g_higgs) {
                    logger::critical("HIGGS interface not found. This mod needs HIGGS.");
                    return;
                }
                logger::info("Connected to HIGGS build {}", g_higgs->GetBuildNumber());
                g_higgs->AddPostVrikPostHiggsCallback(Tick);
                if (g_settings.igniteNearBolt) HookUpICR();
                g_higgs->AddStashedCallback(OnStashed);
                g_vr->RegisterForControllerState(g_handle, 0, OnControllerState);
                logger::info("Ready: off-hand Grip + thumbstick click takes out a torch");
            }
            break;
        case SKSE::MessagingInterface::kDataLoaded:
            if (g_settings.enabled && g_settings.fireIgnitesArrows) PatchFireIgnitesArrows();
            if (g_settings.enabled && g_settings.igniteNearBolt) FindFireIgnitesArrowsForms();
            if (g_settings.enabled && g_settings.interceptOtherEquips) {
                if (auto src = RE::ScriptEventSourceHolder::GetSingleton()) src->AddEventSink(EquipSink::Get());
            }
            break;
        case SKSE::MessagingInterface::kPreLoadGame:
        case SKSE::MessagingInterface::kNewGame:
            ResetState();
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
    logger::info("LeftHandedTorch {} loading", kVersion);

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
    if (g_settings.enabled && g_settings.interceptOtherEquips) InstallHooks();
    if (!SKSE::GetMessagingInterface()->RegisterListener(OnMessage)) {
        logger::critical("Could not register SKSE messaging listener");
        return false;
    }
    return true;
}
