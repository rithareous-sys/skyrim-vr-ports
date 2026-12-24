#include "PCH.h"

#include "HiggsAPI.h"

// PoseMod (formerly GripAnimControlVR)
// Press BOTH GRIPS together (within ComboWindow, 0.25 s) and hold them: the game's own animations take over your character, VRIK Actions style:
// arms and hands, body bending/posture/rotation, and the head (the headset is pulled to the animated
// head). Let go and everything you were controlling comes back exactly as it was.
//
// Press BOTH TRIGGERS together and hold them for a projection like VRIK's selfie mode (works with or without the pose): a copy of your body stands in
// front of you, facing you, like a reflection. Your own body stays where it is and keeps following
// the animation. Only the visible meshes are copied (CreateClone/ProcessClone on each BSGeometry);
// the skeleton is NOT copied (cloning the live BSFlattenedBoneTree shares its bone arrays and
// corrupts the heap when the copy is freed - 1.3 crash). Each copied skinned mesh gets its own bone
// transform array; every frame, right after VRIK and HIGGS have posed your body (HIGGS post-VRIK
// callback), it is filled with your body's bone transforms turned half a turn around a point in front
// of you.
// Let go of a trigger and the projection goes; the pose has its own buttons.
//
// It uses VRIK's documented mod-support settings (VRIK.psc, "MOD SETTINGS"), the same ones
// VRIK Actions changes during control loss. Before changing a setting, its current value is saved;
// on release only those settings are put back, so other mods' VRIK changes are left alone.

namespace
{
    constexpr auto kVersion = "1.10.0";
    const std::filesystem::path kIniPath{ "Data/SKSE/Plugins/PoseMod.ini" };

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

    // ---------------------------------------------------------------- settings
    struct Settings
    {
        bool  enabled = true;
        bool  logging = false;

        // input
        int   gripButtonBit = 2;        // k_EButton_Grip
        int   gripAxis = -1;            // -1 = off; else rAxis index used as an analog grip
        float gripAxisThreshold = 0.8f;
        int   triggerButtonBit = 33;    // k_EButton_SteamVR_Trigger
        int   triggerAxis = 1;          // rAxis[1] = analog trigger
        float triggerThreshold = 0.8f;
        float comboWindow = 0.25f;      // a combo's buttons must all be pressed within this many seconds
        bool  suppressTriggers = true;  // while both grips are held together, the game doesn't see the triggers
        float holdTime = 0.30f;         // the combo held this long before the game takes over
        float releaseTime = 0.10f;      // combo released this long before you get control back
        bool  ignoreWhileHiggsHolding = true;  // not while HIGGS holds something in either hand
        bool  suppressGrips = false;    // hide the grip presses from the game while active

        // what the game takes over
        bool  arms = true;
        bool  hands = true;
        bool  body = true;
        bool  posture = true;
        bool  lockRotation = true;
        bool  head = true;
        bool  lockHmdToBody = true;
        bool  lockHeightToBody = false;  // VRIK: headset height to SHOULDER height. Off: lockHmdToBody holds it at the head
        bool  disableJumping = false;
        int   interactiveHands = 0;
        float rotateHmdToBodySeconds = 0.0f;
        float lockHmdSpeed = 100000.0f;   // effectively instant
        float lockHmdMinThreshold = 0.0f;  // no slack: always pulled all the way to the head
        float lockHmdMaxThreshold = 0.0f;
        bool  hideHead = true;             // hide your own head (face, hair, helmet) while your view is in it
        bool  keepHmdOffsetOnRelease = false;
        bool  useDisableVrik = false;   // instead of the above: VRIK's "disableVrik" (everything off, body still shown)

        // mirror (grip + thumbstick click)
        bool  selfie = true;
        float selfieDistance = 110.0f;  // game units (about 1.5 m) in front of your headset
        float selfieSideOffset = 0.0f;  // + = to your right
        float selfieAngleOffset = 180.0f;  // 180 = body faces you; 0 = body faces away
        bool  selfieFollow = false;     // false = stays put like a mirror; true = keeps the same distance as you move
        bool  selfieShowHead = true;    // keep VRIK from hiding/pushing back your head
        bool  selfieCopyHiddenHead = true;  // copy head meshes (eyes, hair, wigs) even when the game or VRIK hides them on you
        bool  selfieDumpTree = true;    // write every body mesh, and why it was or wasn't copied, to PoseMod.log

        // Poser Hotkeys Plus: moving cancels its pose
        bool          poserCancelOnMove = true;
        bool          poserMoveStickLeft = true;   // the stick you walk with
        float         poserMoveDeadzone = 0.35f;   // how far the stick must be pushed (0-1)
        std::string   poserPlugin = "Poser Hotkeys.esp";
        std::uint32_t poserQuestID = 0x00A479;     // mzinPoserHotKeysMainQuest (PHP_MainQuest)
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

    template <class T>
    void ToNum(const std::string& v, T& out)
    {
        try {
            if constexpr (std::is_same_v<T, int>) out = std::stoi(v);
            else out = std::stof(v);
        } catch (...) {}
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
            else if (key == "gripbuttonbit") ToNum(val, s.gripButtonBit);
            else if (key == "triggerbuttonbit") ToNum(val, s.triggerButtonBit);
            else if (key == "triggeraxis") ToNum(val, s.triggerAxis);
            else if (key == "triggerthreshold") ToNum(val, s.triggerThreshold);
            else if (key == "combowindow") ToNum(val, s.comboWindow);
            else if (key == "suppresstriggers") s.suppressTriggers = ToBool(val);
            else if (key == "gripaxis") ToNum(val, s.gripAxis);
            else if (key == "gripaxisthreshold") ToNum(val, s.gripAxisThreshold);
            else if (key == "holdtime") ToNum(val, s.holdTime);
            else if (key == "releasetime") ToNum(val, s.releaseTime);
            else if (key == "ignorewhilehiggsholding") s.ignoreWhileHiggsHolding = ToBool(val);
            else if (key == "suppressgrips") s.suppressGrips = ToBool(val);
            else if (key == "arms") s.arms = ToBool(val);
            else if (key == "hands") s.hands = ToBool(val);
            else if (key == "body") s.body = ToBool(val);
            else if (key == "posture") s.posture = ToBool(val);
            else if (key == "lockrotation") s.lockRotation = ToBool(val);
            else if (key == "head") s.head = ToBool(val);
            else if (key == "lockhmdtobody") s.lockHmdToBody = ToBool(val);
            else if (key == "lockheighttobody") s.lockHeightToBody = ToBool(val);
            else if (key == "disablejumping") s.disableJumping = ToBool(val);
            else if (key == "interactivehands") ToNum(val, s.interactiveHands);
            else if (key == "rotatehmdtobodyseconds") ToNum(val, s.rotateHmdToBodySeconds);
            else if (key == "lockhmdspeed") ToNum(val, s.lockHmdSpeed);
            else if (key == "lockhmdminthreshold") ToNum(val, s.lockHmdMinThreshold);
            else if (key == "lockhmdmaxthreshold") ToNum(val, s.lockHmdMaxThreshold);
            else if (key == "keephmdoffsetonrelease") s.keepHmdOffsetOnRelease = ToBool(val);
            else if (key == "usedisablevrik") s.useDisableVrik = ToBool(val);
            else if (key == "hidehead") s.hideHead = ToBool(val);
            else if (key == "selfie") s.selfie = ToBool(val);
            else if (key == "cancelposeonmove") s.poserCancelOnMove = ToBool(val);
            else if (key == "movestick") s.poserMoveStickLeft = Lower(val) != "right";
            else if (key == "movedeadzone") ToNum(val, s.poserMoveDeadzone);
            else if (key == "poserplugin") s.poserPlugin = val;
            else if (key == "poserquestformid") {
                try { s.poserQuestID = static_cast<std::uint32_t>(std::stoul(val, nullptr, 0)) & 0x00FFFFFF; } catch (...) {}
            }
            else if (key == "selfiedistance") ToNum(val, s.selfieDistance);
            else if (key == "selfiesideoffset") ToNum(val, s.selfieSideOffset);
            else if (key == "selfieangleoffset") ToNum(val, s.selfieAngleOffset);
            else if (key == "selfiefollow") s.selfieFollow = ToBool(val);
            else if (key == "selfieshowhead") s.selfieShowHead = ToBool(val);
            else if (key == "selfiecopyhiddenhead") s.selfieCopyHiddenHead = ToBool(val);
            else if (key == "selfiedumptree") s.selfieDumpTree = ToBool(val);
        }
        s.gripButtonBit = std::clamp(s.gripButtonBit, 0, 63);
        s.gripAxis = std::clamp(s.gripAxis, -1, 4);
        s.triggerButtonBit = std::clamp(s.triggerButtonBit, 0, 63);
        s.triggerAxis = std::clamp(s.triggerAxis, -1, 4);
        s.comboWindow = std::clamp(s.comboWindow, 0.02f, 5.0f);
        s.poserMoveDeadzone = std::clamp(s.poserMoveDeadzone, 0.05f, 0.95f);
        s.interactiveHands = std::clamp(s.interactiveHands, 0, 6);
        s.holdTime = std::max(0.0f, s.holdTime);
        s.lockHmdMinThreshold = std::max(0.0f, s.lockHmdMinThreshold);
        s.lockHmdMaxThreshold = std::max(s.lockHmdMinThreshold, s.lockHmdMaxThreshold);
        s.lockHmdSpeed = std::max(1.0f, s.lockHmdSpeed);
        s.releaseTime = std::max(0.0f, s.releaseTime);
        g_settings = s;
    }

    // ---------------------------------------------------------------- VRIK takeover (main thread)
    struct Saved
    {
        const char* name;
        double      previous;
    };
    using Clock = std::chrono::steady_clock;

    std::vector<Saved> g_saved;        // takeover layer
    std::vector<Saved> g_selfieSaved;  // selfie layer, on top of the takeover
    bool               g_applied = false;
    bool               g_selfieApplied = false;

    void Set(const char* a_name, double a_value, std::vector<Saved>& a_layer = g_saved)
    {
        const double prev = g_vrik->getSettingDouble(a_name);
        a_layer.push_back({ a_name, prev });
        g_vrik->setSettingDouble(a_name, a_value);
        if (g_settings.logging) logger::info("  {} {} -> {}", a_name, prev, a_value);
    }

    void HideHead(bool a_hide);
    bool HeadHidingWanted()
    {
        const auto& s = g_settings;
        return s.hideHead && s.lockHmdToBody && !s.useDisableVrik;
    }

    void Apply()
    {
        if (g_applied || !g_vrik) return;
        const auto& s = g_settings;
        g_saved.clear();
        logger::info("Pose on: animation takes over");

        if (s.useDisableVrik) {
            Set("disableVrik", 1);
        } else {
            if (s.arms) {
                Set("enableLeftArm", 0);
                Set("enableRightArm", 0);
            }
            if (s.hands || s.arms) {
                Set("enableLeftHand", 0);
                Set("enableRightHand", 0);
                Set("enableInteractiveHands", s.interactiveHands);
            }
            if (s.body) Set("enableBody", 0);
            if (s.posture) Set("enablePosture", 0);
            if (s.lockRotation) Set("lockRotation", 1);
            if (s.disableJumping) Set("enableJumping", 0);
            if (s.head) Set("enableHead", 0);
            if (s.lockHeightToBody) Set("lockHeightToBody", 1);
            if (s.lockHmdToBody) {
                Set("lockHmdSpeed", s.lockHmdSpeed);
                Set("lockHmdMinThreshold", s.lockHmdMinThreshold);
                Set("lockHmdMaxThreshold", s.lockHmdMaxThreshold);
                Set("lockHmdToBody", 1);
            }
            if (s.rotateHmdToBodySeconds > 0.0f) Set("rotateHmdToBodySeconds", s.rotateHmdToBodySeconds);
        }
        g_applied = true;
        if (HeadHidingWanted()) HideHead(true);  // your view now sits inside the animated head
    }

    void RestoreSelfie(bool a_resumeTakeover);

    void RestoreTakeoverLayer()
    {
        if (!g_applied || !g_vrik) return;
        for (auto it = g_saved.rbegin(); it != g_saved.rend(); ++it) {
            double value = it->previous;
            // lockHmdToBody = 2 unlocks the headset but keeps where the animation moved it (VRIK.psc).
            if (g_settings.keepHmdOffsetOnRelease && std::strcmp(it->name, "lockHmdToBody") == 0 && value == 0.0) value = 2.0;
            g_vrik->setSettingDouble(it->name, value);
            if (g_settings.logging) logger::info("  {} -> {}", it->name, value);
        }
        g_saved.clear();
        g_applied = false;
        HideHead(false);
    }

    void Restore()  // the pose only; the projection has its own buttons now
    {
        if (g_applied) logger::info("Pose off: control returned");
        RestoreTakeoverLayer();
    }

    // ---------------------------------------------------------------- selfie (main thread)
    float g_selfieYaw = 0.0f;  // headset facing when selfie started (radians, Skyrim heading: 0 = +Y, clockwise)

    bool HeadsetPose(RE::NiPoint3& a_pos, float& a_yaw)
    {
        auto player = RE::PlayerCharacter::GetSingleton();
        if (!player) return false;
        a_pos = player->GetPosition();
        a_yaw = player->GetAngleZ();
        if (auto vr = player->GetVRNodeData(); vr && vr->UprightHmdNode) {
            const auto& w = vr->UprightHmdNode->world;
            a_pos.x = w.translate.x;
            a_pos.y = w.translate.y;
            const float fx = w.rotate.entry[0][1];  // node's forward (Y) axis in world space
            const float fy = w.rotate.entry[1][1];
            if (fx * fx + fy * fy > 1e-4f) a_yaw = std::atan2(fx, fy);
        }
        return true;
    }

    std::atomic<bool> g_reflectOn{ false };
    RE::NiPoint3      g_reflectCentre{};

    struct CopyPart
    {
        RE::NiPointer<RE::BSGeometry>       src;    // your mesh
        RE::NiPointer<RE::BSGeometry>       copy;   // its copy in front of you
        std::unique_ptr<RE::NiTransform[]>  bones;  // the copy's bone transforms (skinned meshes)
        std::uint32_t                       boneCount = 0;
    };
    std::vector<CopyPart>          g_parts;
    bool                           g_dumped = false;  // tree written to the log this selfie
    RE::NiPointer<RE::NiNode>      g_copyParent;   // what the copies are attached to
    RE::NiPointer<RE::NiAVObject>  g_copySource;   // the body they were copied from
    std::vector<RE::NiPointer<RE::NiAVObject>> g_hiddenFace;  // your own head, hidden while the copy shows it
    // A removed copy is hidden at once and only detached and freed (with its bone array) a few
    // frames later, so no frame the renderer is still drawing loses it (1.3.1).
    struct Retired
    {
        RE::NiPointer<RE::BSGeometry>      copy;
        RE::NiPointer<RE::NiNode>          parent;
        std::unique_ptr<RE::NiTransform[]> bones;
        int                                frames = 0;
    };
    std::vector<Retired> g_retired;
    constexpr int        kRetireFrames = 5;
    Clock::time_point g_lastRebuild{};
    Clock::time_point g_lastCheck{};

    void UpdateReflectCentre()
    {
        RE::NiPoint3 pos;
        float        yaw;
        if (!HeadsetPose(pos, yaw)) return;
        const auto& s = g_settings;
        const float fx = std::sin(g_selfieYaw), fy = std::cos(g_selfieYaw);
        const float rx = fy, ry = -fx;
        // Turning a copy half a turn around a point d/2 in front of you puts it d in front of you.
        g_reflectCentre.x = pos.x + 0.5f * (fx * s.selfieDistance + rx * s.selfieSideOffset);
        g_reflectCentre.y = pos.y + 0.5f * (fy * s.selfieDistance + ry * s.selfieSideOffset);
        g_reflectCentre.z = 0.0f;
    }

    bool IsHiddenFace(RE::NiAVObject* a_obj)
    {
        for (auto& n : g_hiddenFace) {
            if (n.get() == a_obj) return true;
        }
        return false;
    }

    RE::NiAVObject* FindByName(RE::NiAVObject* a_obj, std::string_view a_name, int a_depth);
    bool            IsHeadMesh(RE::BSGeometry* a_geo, const RE::NiAVObject* a_head, const RE::NiAVObject* a_root);

    // Why a mesh is or isn't copied (also used for the PoseMod.log tree dump).
    enum class Pick { kVisible, kFace, kHiddenHead, kHiddenOther };

    Pick Classify(RE::BSGeometry* a_geo, bool a_culled, bool a_inFace, const RE::NiAVObject* a_head, const RE::NiAVObject* a_root)
    {
        if (!a_culled) return Pick::kVisible;
        if (a_inFace) return Pick::kFace;
        if (a_head && IsHeadMesh(a_geo, a_head, a_root)) return Pick::kHiddenHead;
        return Pick::kHiddenOther;
    }

    bool Wanted(Pick a_pick)
    {
        return a_pick == Pick::kVisible || a_pick == Pick::kFace || (a_pick == Pick::kHiddenHead && g_settings.selfieCopyHiddenHead);
    }

    // Every visible mesh of your body, plus head meshes (face parts, eyes, hair, wigs) even when the
    // game or VRIK hides them on you, or a node above them is hidden. Hidden branches are walked too.
    void CollectGeometry(RE::NiAVObject* a_obj, std::vector<RE::BSGeometry*>& a_out, const RE::NiAVObject* a_head,
        const RE::NiAVObject* a_root, int a_depth = 0, bool a_inFace = false, bool a_culled = false)
    {
        if (!a_obj || a_depth > 256) return;
        a_inFace = a_inFace || a_obj->name == "BSFaceGenNiNodeSkinned";
        a_culled = a_culled || (a_obj->GetAppCulled() && !IsHiddenFace(a_obj));
        if (auto geo = a_obj->AsGeometry()) {
            if (Wanted(Classify(geo, a_culled, a_inFace, a_head, a_root))) a_out.push_back(geo);
            return;
        }
        if (auto node = a_obj->AsNode()) {
            for (auto& child : node->GetChildren()) {
                if (child) CollectGeometry(child.get(), a_out, a_head, a_root, a_depth + 1, a_inFace, a_culled);
            }
        }
    }

    void CollectBody(RE::NiAVObject* a_root, std::vector<RE::BSGeometry*>& a_out)
    {
        CollectGeometry(a_root, a_out, FindByName(a_root, "NPC Head [Head]", 0), a_root);
    }

    // One line per mesh (and per hidden node) of your body, with the reason it was or wasn't copied.
    void DumpTree(RE::NiAVObject* a_obj, const RE::NiAVObject* a_head, const RE::NiAVObject* a_root, int a_depth = 0,
        bool a_inFace = false, bool a_culled = false)
    {
        if (!a_obj || a_depth > 64) return;
        const bool selfCulled = a_obj->GetAppCulled() && !IsHiddenFace(a_obj);
        a_inFace = a_inFace || a_obj->name == "BSFaceGenNiNodeSkinned";
        const std::string pad(static_cast<std::size_t>(a_depth) * 2, ' ');
        auto rtti = a_obj->GetRTTI();
        const char* type = rtti ? rtti->GetName() : "?";
        if (auto geo = a_obj->AsGeometry()) {
            const bool culled = a_culled || selfCulled;
            const auto pick = Classify(geo, culled, a_inFace, a_head, a_root);
            static constexpr const char* kWhy[] = { "visible", "face part", "hidden head mesh", "hidden" };
            auto skin = geo->GetGeometryRuntimeData().skinInstance.get();
            logger::info("[tree] {}{} ({}) hidden={} skinned={} -> {} ({})", pad, a_obj->name.c_str(), type,
                selfCulled ? "self" : a_culled ? "parent" : "no", skin && skin->skinData ? skin->skinData->bones : 0u,
                Wanted(pick) ? "COPIED" : "not copied", kWhy[static_cast<int>(pick)]);
            return;
        }
        if (auto node = a_obj->AsNode()) {
            if (selfCulled) logger::info("[tree] {}{} ({}) NODE HIDDEN", pad, a_obj->name.c_str(), type);
            for (auto& child : node->GetChildren()) {
                if (child) DumpTree(child.get(), a_head, a_root, a_depth + 1, a_inFace, a_culled || selfCulled);
            }
        }
    }

    void ProcessRetired()
    {
        for (auto it = g_retired.begin(); it != g_retired.end();) {
            if (++it->frames < kRetireFrames) {
                ++it;
                continue;
            }
            if (it->copy && it->parent && it->copy->parent == it->parent.get())
                it->parent->DetachChild2(it->copy.get());
            it->copy.reset();  // copy (and its skin instance) freed here, before its bone array
            it = g_retired.erase(it);
        }
    }

    void DestroyCopy()
    {
        for (auto& part : g_parts) {
            if (part.copy) {
                part.copy->SetAppCulled(true);
                g_retired.push_back({ part.copy, g_copyParent, std::move(part.bones), 0 });
            }
            part.copy.reset();
            part.src.reset();
        }
        g_parts.clear();
        g_copyParent.reset();
        g_copySource.reset();
    }

    // Where your body's bone i is this frame (the renderer's transform, or the bone node's own).
    const RE::NiTransform* SourceBone(const RE::NiSkinInstance* a_skin, std::uint32_t a_i)
    {
        if (a_skin->boneWorldTransforms && a_skin->boneWorldTransforms[a_i]) return a_skin->boneWorldTransforms[a_i];
        if (a_skin->bones && a_skin->bones[a_i]) return &a_skin->bones[a_i]->world;
        return nullptr;
    }

    std::vector<RE::BSGeometry*> g_copySources;  // every mesh looked at for the copy (copied or skipped)

    bool MakeCopy()
    {
        DestroyCopy();
        auto player = RE::PlayerCharacter::GetSingleton();
        auto root = player ? player->Get3D(false) : nullptr;  // third-person body = the VRIK body
        if (!root || !root->parent) return false;

        std::vector<RE::BSGeometry*> meshes;
        CollectBody(root, meshes);
        g_copySources = meshes;
        if (g_settings.selfieDumpTree && !g_dumped) {
            g_dumped = true;  // once per selfie
            logger::info("[tree] ---- your body ----");
            DumpTree(root, FindByName(root, "NPC Head [Head]", 0), root);
            logger::info("[tree] ---- end ----");
        }
        g_copyParent.reset(root->parent);
        g_copySource.reset(root);

        int skinned = 0, rigid = 0, skipped = 0;
        for (auto src : meshes) {
            RE::NiCloningProcess cloning{};
            cloning.copyType = 1;      // NiObject::COPY_EXACT
            cloning.appendChar = '$';
            cloning.unk68 = { 1.0f, 1.0f, 1.0f };  // clone scale
            auto obj = src->CreateClone(cloning);
            if (!obj || obj == src) {
                ++skipped;
                logger::info("  skipped {} (could not be copied)", src->name.c_str());
                continue;
            }
            src->ProcessClone(cloning);
            auto copy = static_cast<RE::BSGeometry*>(obj);

            CopyPart part;
            part.src.reset(src);
            part.copy.reset(copy);
            copy->collisionObject.reset();
            copy->SetUserData(nullptr);

            auto srcSkin = src->GetGeometryRuntimeData().skinInstance.get();
            auto skin = copy->GetGeometryRuntimeData().skinInstance.get();
            if (srcSkin) {
                // The copy must have its own skin instance, or redirecting its bones would move your body
                // too. Head parts and SMP hair re-rigged onto your skeleton (FSMP / facegen) come back
                // sharing yours: give them a separate one.
                std::string fixes;
                if (!skin || skin == srcSkin) {
                    RE::NiCloningProcess c2{};
                    c2.copyType = 1;
                    c2.appendChar = '$';
                    c2.unk68 = { 1.0f, 1.0f, 1.0f };
                    auto ns = static_cast<RE::NiSkinInstance*>(srcSkin->CreateClone(c2));
                    if (ns && ns != srcSkin) {
                        srcSkin->ProcessClone(c2);
                        copy->GetGeometryRuntimeData().skinInstance.reset(ns);
                        skin = ns;
                        fixes += ", own skin";
                    }
                }
                const RE::NiSkinData* data = skin && skin->skinData ? skin->skinData.get() : srcSkin->skinData.get();
                const std::uint32_t n = data ? data->bones : 0;
                if (skin && skin != srcSkin && n > 0 && !skin->boneWorldTransforms) {
                    // game allocator, so the skin instance can free it like its own
                    skin->boneWorldTransforms = static_cast<const RE::NiTransform**>(RE::malloc(n * sizeof(void*)));
                    if (skin->boneWorldTransforms) {
                        std::memset(skin->boneWorldTransforms, 0, n * sizeof(void*));
                        fixes += ", own bone list";
                    }
                }
                if (!skin || skin == srcSkin || !skin->boneWorldTransforms || n == 0 || (!srcSkin->boneWorldTransforms && !srcSkin->bones)) {
                    ++skipped;
                    logger::info("  skipped {} (skin could not be separated: copy skin {}, transforms {}, bones {}, your transforms {})",
                        src->name.c_str(), !skin ? "missing" : skin == srcSkin ? "shared" : "ok",
                        skin && skin->boneWorldTransforms ? "ok" : "missing", n,
                        srcSkin->boneWorldTransforms ? "ok" : srcSkin->bones ? "bones only" : "missing");
                    continue;  // part (and the copy) released here
                }
                part.boneCount = n;
                part.bones = std::make_unique<RE::NiTransform[]>(n);
                for (std::uint32_t i = 0; i < n; ++i) {
                    if (auto t = SourceBone(srcSkin, i)) part.bones[i] = *t;
                    skin->boneWorldTransforms[i] = &part.bones[i];
                }
                ++skinned;
                logger::info("  copied {} (skinned, {} bones{}{})", src->name.c_str(), n, src->GetAppCulled() ? ", hidden on you" : "", fixes);
            } else {
                ++rigid;
                logger::info("  copied {} (rigid{})", src->name.c_str(), src->GetAppCulled() ? ", hidden on you" : "");
            }
            copy->GetFlags().set(RE::NiAVObject::Flag::kAlwaysDraw);
            copy->SetAppCulled(false);
            g_copyParent->AttachChild(copy, true);
            g_parts.push_back(std::move(part));
        }
        logger::info("Reflection copy: {} skinned + {} rigid meshes ({} skipped)", skinned, rigid, skipped);
        return !g_parts.empty();
    }

    // ---- your own head: hidden while your view is locked inside it (and while the copy shows it)
    RE::NiAVObject* FindByName(RE::NiAVObject* a_obj, std::string_view a_name, int a_depth)
    {
        if (!a_obj || a_depth > 256) return nullptr;
        if (a_obj->name == a_name) return a_obj;
        if (auto node = a_obj->AsNode()) {
            for (auto& child : node->GetChildren()) {
                if (auto hit = child ? FindByName(child.get(), a_name, a_depth + 1) : nullptr) return hit;
            }
        }
        return nullptr;
    }

    bool IsUnder(const RE::NiAVObject* a_obj, const RE::NiAVObject* a_ancestor)
    {
        for (int i = 0; a_obj && i < 512; a_obj = a_obj->parent, ++i) {
            if (a_obj == a_ancestor) return true;
        }
        return false;
    }

    // A mesh belongs to the head if it hangs under the head bone or the face node, or if every bone
    // it is skinned to is the head bone or below it (face parts, hair, helmets, hoods, SMP wigs).
    bool IsHeadMesh(RE::BSGeometry* a_geo, const RE::NiAVObject* a_head, const RE::NiAVObject* a_root)
    {
        for (auto p = a_geo->parent; p && p != a_root; p = p->parent) {
            if (p == a_head || p->name == "BSFaceGenNiNodeSkinned") return true;
        }
        auto skin = a_geo->GetGeometryRuntimeData().skinInstance.get();
        if (!skin || !skin->bones || !skin->skinData || skin->skinData->bones == 0) return false;
        for (std::uint32_t i = 0; i < skin->skinData->bones; ++i) {
            if (!IsUnder(skin->bones[i], a_head)) return false;
        }
        return true;
    }

    void HideHeadMeshes(RE::NiAVObject* a_obj, const RE::NiAVObject* a_head, const RE::NiAVObject* a_root, int a_depth = 0)
    {
        if (!a_obj || a_depth > 256) return;
        if (a_obj->GetAppCulled() && !IsHiddenFace(a_obj)) return;  // already hidden by the game
        if (auto geo = a_obj->AsGeometry()) {
            if (!geo->GetAppCulled() && IsHeadMesh(geo, a_head, a_root)) {
                geo->SetAppCulled(true);
                g_hiddenFace.emplace_back(geo);
            }
            return;
        }
        if (auto node = a_obj->AsNode()) {
            for (auto& child : node->GetChildren()) {
                if (child) HideHeadMeshes(child.get(), a_head, a_root, a_depth + 1);
            }
        }
    }

    RE::NiPointer<RE::NiAVObject> g_headRoot;   // the body the head was hidden on
    Clock::time_point             g_lastHeadScan{};

    void HideHead(bool a_hide)
    {
        if (!a_hide) {
            if (g_selfieApplied && g_settings.selfieShowHead) return;  // the selfie still needs it hidden
            if (g_applied && HeadHidingWanted()) return;              // so does the locked view
            for (auto& n : g_hiddenFace) {
                if (n) n->SetAppCulled(false);
            }
            if (!g_hiddenFace.empty()) logger::info("Head shown again");
            g_hiddenFace.clear();
            g_headRoot.reset();
            return;
        }
        auto player = RE::PlayerCharacter::GetSingleton();
        auto root = player ? player->Get3D(false) : nullptr;
        if (!root) return;
        if (g_headRoot && g_headRoot.get() != root) g_hiddenFace.clear();  // body was rebuilt
        auto head = FindByName(root, "NPC Head [Head]", 0);
        if (!head) {
            logger::warn("Head bone not found; head not hidden");
            return;
        }
        const auto before = g_hiddenFace.size();
        HideHeadMeshes(root, head, root);
        g_headRoot.reset(root);
        g_lastHeadScan = Clock::now();
        if (g_hiddenFace.size() != before) logger::info("Hid {} head meshes", g_hiddenFace.size() - before);
    }

    // Gear changed? (a mesh of the copy left your body, or the set of visible meshes changed)
    bool CopyOutOfDate(RE::NiAVObject* a_root)
    {
        for (auto& part : g_parts) {
            if (!part.src || !part.src->parent) return true;
        }
        std::vector<RE::BSGeometry*> meshes;
        CollectBody(a_root, meshes);
        return meshes != g_copySources;  // skipped meshes count too, or it would rebuild every check
    }

    inline RE::NiTransform Turn(const RE::NiTransform& a_t, const RE::NiMatrix3& a_rot, const RE::NiPoint3& a_centre)
    {
        RE::NiTransform out;
        out.rotate = a_rot * a_t.rotate;
        out.translate = a_rot * (a_t.translate - a_centre) + a_centre;
        out.scale = a_t.scale;
        return out;
    }

    // Runs every frame right after VRIK has posed the body and HIGGS has done its work.
    void OnPostVrikPostHiggs()
    {
        if (!g_retired.empty()) ProcessRetired();
        if (!g_hiddenFace.empty() && Clock::now() - g_lastHeadScan > std::chrono::milliseconds(500)) HideHead(true);
        if (!g_reflectOn) return;
        auto player = RE::PlayerCharacter::GetSingleton();
        auto root = player ? player->Get3D(false) : nullptr;
        if (!root || !root->parent) return;

        const auto now = Clock::now();
        bool rebuild = g_parts.empty() || g_copySource.get() != root || g_copyParent.get() != root->parent;
        if (!rebuild && now - g_lastCheck > std::chrono::milliseconds(500)) {
            g_lastCheck = now;
            rebuild = CopyOutOfDate(root);
        }
        if (rebuild) {
            if (now - g_lastRebuild < std::chrono::milliseconds(500)) {
                if (g_parts.empty() || g_copySource.get() != root) return;
            } else {
                g_lastRebuild = now;
                if (!MakeCopy()) return;
            }
        }
        if (g_settings.selfieFollow) UpdateReflectCentre();

        const double a = g_settings.selfieAngleOffset * 3.14159265358979 / 180.0;
        const float  c = static_cast<float>(std::cos(a)), sn = static_cast<float>(std::sin(a));
        RE::NiMatrix3 rot;
        rot.entry[0][0] = c;    rot.entry[0][1] = -sn;  rot.entry[0][2] = 0.0f;
        rot.entry[1][0] = sn;   rot.entry[1][1] = c;    rot.entry[1][2] = 0.0f;
        rot.entry[2][0] = 0.0f; rot.entry[2][1] = 0.0f; rot.entry[2][2] = 1.0f;

        const auto parentInv = g_copyParent->world.Invert();
        for (auto& part : g_parts) {
            auto src = part.src.get();
            auto copy = part.copy.get();
            if (!src || !copy) continue;
            // Hidden meshes may not get their own world transform updated; build it from the parent.
            const auto srcWorld = src->parent ? src->parent->world * src->local : src->world;
            copy->world = Turn(srcWorld, rot, g_reflectCentre);
            copy->local = parentInv * copy->world;  // same place if the scene graph updates it later
            copy->worldBound.center = rot * (srcWorld.translate - g_reflectCentre) + g_reflectCentre;
            copy->worldBound.radius = src->worldBound.radius;
            if (part.bones) {
                auto srcSkin = src->GetGeometryRuntimeData().skinInstance.get();
                if (!srcSkin) continue;
                for (std::uint32_t i = 0; i < part.boneCount; ++i) {
                    if (auto t = SourceBone(srcSkin, i)) part.bones[i] = Turn(*t, rot, g_reflectCentre);
                }
            }
        }
    }

    void ApplySelfie()
    {
        if (g_selfieApplied || !g_vrik) return;
        if (!g_higgs) {
            logger::warn("Selfie view needs HIGGS (it uses HIGGS's after-VRIK callback)");
            return;
        }
        RE::NiPoint3 pos;
        if (!HeadsetPose(pos, g_selfieYaw)) return;
        logger::info("Mirror on");
        g_selfieSaved.clear();
        if (g_settings.selfieShowHead) {
            // VRIK hides your head by pushing it back; the copy would show that, so let VRIK show the
            // head and hide your own face mesh instead. The copy is made first, so it keeps its face.
            Set("hidePlayerHeadDistance", 1.0, g_selfieSaved);
        }
        UpdateReflectCentre();
        g_lastRebuild = {};
        g_dumped = false;
        MakeCopy();
        if (g_settings.selfieShowHead) HideHead(true);
        g_reflectOn = true;
        g_selfieApplied = true;
    }

    void RestoreSelfie(bool)
    {
        if (!g_selfieApplied || !g_vrik) return;
        logger::info("Mirror off");
        g_reflectOn = false;
        DestroyCopy();
        for (auto it = g_selfieSaved.rbegin(); it != g_selfieSaved.rend(); ++it) {
            g_vrik->setSettingDouble(it->name, it->previous);
            if (g_settings.logging) logger::info("  {} -> {}", it->name, it->previous);
        }
        g_selfieSaved.clear();
        g_selfieApplied = false;
        HideHead(false);
    }

    // ---------------------------------------------------------------- input (controller thread)

    // Each button remembers when it went down, so a combo only counts if its buttons were pressed
    // together (within ComboWindow) - not a grip held for ages and then the other one.
    struct Button
    {
        bool              down = false;
        Clock::time_point since{};
    };
    Button            g_grip[2];  // [0] left, [1] right
    Button            g_trig[2];
    Clock::time_point g_activeSince{};
    std::atomic<bool> g_active{ false };   // takeover requested
    std::atomic<bool> g_selfie{ false };   // selfie requested
    std::atomic<bool> g_blocked{ false };  // HIGGS is holding something (updated on the main thread)
    Clock::time_point g_bothSince{};
    Clock::time_point g_releasedSince{};
    bool              g_bothTiming = false;
    bool              g_releaseTiming = false;
    Clock::time_point g_trigSince{};
    Clock::time_point g_trigReleasedSince{};
    bool              g_trigTiming = false;
    bool              g_trigReleaseTiming = false;
    std::mutex        g_inputLock;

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

    bool GripDown(const VRControllerState* a_state)
    {
        const auto& s = g_settings;
        if (a_state->ulButtonPressed & (1ull << s.gripButtonBit)) return true;
        return s.gripAxis >= 0 && a_state->rAxis[s.gripAxis].x >= s.gripAxisThreshold;
    }

    bool TriggerDown(const VRControllerState* a_state)
    {
        const auto& s = g_settings;
        if (a_state->ulButtonPressed & (1ull << s.triggerButtonBit)) return true;
        return s.triggerAxis >= 0 && a_state->rAxis[s.triggerAxis].x >= s.triggerThreshold;
    }

    void Track(Button& a_b, bool a_down, Clock::time_point a_now)
    {
        if (a_down && !a_b.down) a_b.since = a_now;
        a_b.down = a_down;
    }

    // All held, and pressed within ComboWindow of each other.
    bool Together(std::initializer_list<const Button*> a_buttons)
    {
        Clock::time_point first = Clock::time_point::max(), last = Clock::time_point::min();
        for (auto b : a_buttons) {
            if (!b->down) return false;
            first = std::min(first, b->since);
            last = std::max(last, b->since);
        }
        return last - first <= std::chrono::duration<float>(g_settings.comboWindow);
    }

    void QueueSelfie(bool a_on)
    {
        SKSE::GetTaskInterface()->AddTask([a_on]() {
            if (a_on && g_selfie) ApplySelfie();
            else if (!a_on && !g_selfie) RestoreSelfie(g_active);
        });
    }

    void QueueApply()
    {
        SKSE::GetTaskInterface()->AddTask([]() {
            if (g_active) Apply();
        });
    }

    void QueueRestore()
    {
        SKSE::GetTaskInterface()->AddTask([]() {
            if (!g_active) Restore();
        });
    }

    void UpdateState()
    {
        const auto now = Clock::now();
        // both grips, pressed together: pose.
        const bool both = Together({ &g_grip[0], &g_grip[1] });

        if (!g_active) {
            if (both && !g_blocked) {
                if (!g_bothTiming) {
                    g_bothTiming = true;
                    g_bothSince = now;
                }
                if (now - g_bothSince >= std::chrono::duration<float>(g_settings.holdTime)) {
                    g_active = true;
                    g_activeSince = now;
                    g_bothTiming = false;
                    g_releaseTiming = false;
                    QueueApply();
                }
            } else {
                g_bothTiming = false;
            }
        } else {
            if (!both) {
                if (!g_releaseTiming) {
                    g_releaseTiming = true;
                    g_releasedSince = now;
                }
                if (now - g_releasedSince >= std::chrono::duration<float>(g_settings.releaseTime)) {
                    g_active = false;
                    g_releaseTiming = false;
                    QueueRestore();
                }
            } else {
                g_releaseTiming = false;
            }
        }

        // projection: both triggers pressed together (within ComboWindow) and held. Independent of
        // the pose: use either one, or both at once.
        const auto hold = std::chrono::duration<float>(g_settings.holdTime);
        const auto rel = std::chrono::duration<float>(g_settings.releaseTime);
        const bool triggers = g_settings.selfie && Together({ &g_trig[0], &g_trig[1] });
        if (!g_selfie) {
            if (triggers) {
                if (!g_trigTiming) {
                    g_trigTiming = true;
                    g_trigSince = now;
                }
                if (now - g_trigSince >= hold) {
                    g_selfie = true;
                    g_trigTiming = false;
                    g_trigReleaseTiming = false;
                    QueueSelfie(true);
                }
            } else {
                g_trigTiming = false;
            }
        } else if (!triggers) {
            if (!g_trigReleaseTiming) {
                g_trigReleaseTiming = true;
                g_trigReleasedSince = now;
            }
            if (now - g_trigReleasedSince >= rel) {
                g_selfie = false;
                g_trigReleaseTiming = false;
                QueueSelfie(false);
            }
        } else {
            g_trigReleaseTiming = false;
        }
    }

    // While a grip is held, keep checking whether HIGGS is holding something in either hand.
    std::atomic<bool> g_higgsCheckQueued{ false };
    void QueueHiggsCheck()
    {
        if (!g_higgs || !g_settings.ignoreWhileHiggsHolding || g_higgsCheckQueued.exchange(true)) return;
        SKSE::GetTaskInterface()->AddTask([]() {
            g_blocked = g_higgs->IsHoldingObject(true) || g_higgs->IsHoldingObject(false);
            g_higgsCheckQueued = false;
        });
    }

    // ---------------------------------------------------------------- Poser Hotkeys Plus: move = stop pose
    // Calls the mod's own PoseStop(player) - the same as its stop key or jumping - so it re-enables
    // your controls, re-equips your weapons and resets head tracking itself. Only while its
    // PlayerIsPosing property is true, so walking never touches anything otherwise.
    constexpr auto     kPoserScript = "mzinPoserHotKeysMainQuest";
    RE::TESQuest*      g_poserQuest = nullptr;
    std::atomic<bool>  g_poserQueued{ false };
    Clock::time_point  g_poserLastCheck{};
    Clock::time_point  g_poserLastStop{};

    void FindPoserQuest()
    {
        g_poserQuest = nullptr;
        if (!g_settings.poserCancelOnMove) return;
        auto dh = RE::TESDataHandler::GetSingleton();
        if (!dh || !dh->LookupModByName(g_settings.poserPlugin)) {
            logger::info("Poser Hotkeys ({}) not loaded: move-to-cancel off", g_settings.poserPlugin);
            return;
        }
        g_poserQuest = dh->LookupForm<RE::TESQuest>(g_settings.poserQuestID, g_settings.poserPlugin);
        if (g_poserQuest) logger::info("Poser Hotkeys found: moving cancels its pose");
        else logger::warn("Poser Hotkeys quest {:06X} not found in {}", g_settings.poserQuestID, g_settings.poserPlugin);
    }

    void TryCancelPoserPose()
    {
        g_poserQueued = false;
        auto player = RE::PlayerCharacter::GetSingleton();
        auto vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
        if (!g_poserQuest || !player || !vm) return;
        if (Clock::now() - g_poserLastStop < std::chrono::milliseconds(1500)) return;  // PoseStop still running

        auto policy = vm->GetObjectHandlePolicy();
        if (!policy) return;
        const auto handle = policy->GetHandleForObject(RE::TESQuest::FORMTYPE, g_poserQuest);
        if (handle == policy->EmptyHandle()) return;
        RE::BSTSmartPointer<RE::BSScript::Object> obj;
        if (!vm->FindBoundObject(handle, kPoserScript, obj) || !obj) return;
        auto posing = obj->GetProperty("PlayerIsPosing");
        if (!posing || !posing->IsBool() || !posing->GetBool()) return;

        std::unique_ptr<RE::BSScript::IFunctionArguments> args(RE::MakeFunctionArguments(static_cast<RE::Actor*>(player)));
        RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> result;
        if (vm->DispatchMethodCall(handle, kPoserScript, "PoseStop", args.get(), result)) {
            g_poserLastStop = Clock::now();
            logger::info("Moved: Poser Hotkeys pose stopped");
        }
    }

    void CheckPoserMove(const VRControllerState* a_in)
    {
        const auto& ax = a_in->rAxis[0];  // thumbstick
        const float dz = g_settings.poserMoveDeadzone;
        if (ax.x * ax.x + ax.y * ax.y < dz * dz) return;
        const auto now = Clock::now();
        if (now - g_poserLastCheck < std::chrono::milliseconds(200) || g_poserQueued.exchange(true)) return;
        g_poserLastCheck = now;
        SKSE::GetTaskInterface()->AddTask([]() { TryCancelPoserPose(); });
    }

    bool OnControllerState(std::uint32_t a_index, const VRControllerState* a_in, std::uint32_t, VRControllerState* a_out)
    {
        if (!a_in || !g_settings.enabled) return true;

        const auto& set = g_settings;
        if (g_poserQuest && a_index == DeviceIndex(set.poserMoveStickLeft)) CheckPoserMove(a_in);

        if (!g_vrik) return true;
        const bool isLeft = a_index == DeviceIndex(true);
        const bool isRight = !isLeft && a_index == DeviceIndex(false);
        if (!isLeft && !isRight) return true;
        const int hand = isLeft ? 0 : 1;

        const bool down = GripDown(a_in);
        bool projecting = false;
        {
            std::lock_guard lock(g_inputLock);
            const auto now = Clock::now();
            Track(g_grip[hand], down, now);
            Track(g_trig[hand], TriggerDown(a_in), now);
            if (down && !g_active) QueueHiggsCheck();
            UpdateState();
            projecting = g_selfie;
        }

        // While the projection is on, the triggers belong to PoseMod (no firing or casting).
        if (projecting && set.suppressTriggers && a_out) {
            a_out->ulButtonPressed &= ~(1ull << set.triggerButtonBit);
            a_out->ulButtonTouched &= ~(1ull << set.triggerButtonBit);
            if (set.triggerAxis >= 0) a_out->rAxis[set.triggerAxis] = { 0.0f, 0.0f };
        }

        if (g_active && g_settings.suppressGrips && a_out) {
            a_out->ulButtonPressed &= ~(1ull << g_settings.gripButtonBit);
            a_out->ulButtonTouched &= ~(1ull << g_settings.gripButtonBit);
            if (g_settings.gripAxis >= 0) a_out->rAxis[g_settings.gripAxis] = { 0.0f, 0.0f };
        }
        return true;
    }

    // Loading a save while the takeover is on: put VRIK back first so nothing sticks.
    void ForceRelease()
    {
        {
            std::lock_guard lock(g_inputLock);
            g_active = false;
            g_selfie = false;
            g_bothTiming = false;
            g_releaseTiming = false;
            g_trigTiming = false;
            g_trigReleaseTiming = false;
        }
        RestoreSelfie(false);
        Restore();
    }

    // ---------------------------------------------------------------- plugin plumbing
    SKSEVRInterface*   g_vr = nullptr;
    SKSE::PluginHandle g_handle = 0;

    void SetupLog()
    {
        auto dir = logger::log_directory();
        if (!dir) return;
        auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>((*dir / "PoseMod.log").string(), true);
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
                if (g_higgs) logger::info("Connected to HIGGS build {}", g_higgs->GetBuildNumber());
                else logger::info("HIGGS not found: IgnoreWhileHiggsHolding has no effect");

                if (g_higgs) g_higgs->AddPostVrikPostHiggsCallback(OnPostVrikPostHiggs);
                g_vr->RegisterForControllerState(g_handle, 0, OnControllerState);
                logger::info("Registered controller callback");
            }
            break;
        case SKSE::MessagingInterface::kDataLoaded:
            FindPoserQuest();
            break;
        case SKSE::MessagingInterface::kPreLoadGame:
        case SKSE::MessagingInterface::kPostLoadGame:
        case SKSE::MessagingInterface::kNewGame:
            SKSE::GetTaskInterface()->AddTask([]() { ForceRelease(); });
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
    logger::info("PoseMod {} loading", kVersion);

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
    logger::info("Settings: HoldTime={} ReleaseTime={} GripButtonBit={} GripAxis={} UseDisableVrik={} Selfie={} SelfieDistance={} SelfieAngleOffset={}",
        g_settings.holdTime, g_settings.releaseTime, g_settings.gripButtonBit, g_settings.gripAxis, g_settings.useDisableVrik,
        g_settings.selfie, g_settings.selfieDistance, g_settings.selfieAngleOffset);
    if (!SKSE::GetMessagingInterface()->RegisterListener(OnMessage)) {
        logger::critical("Could not register SKSE messaging listener");
        return false;
    }
    return true;
}
