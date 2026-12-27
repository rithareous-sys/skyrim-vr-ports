#pragma once

// CommonLib port of HIGGS's public mod API (include/higgsinterface001.h in github.com/adamhynek/higgs).
// The virtual function ORDER must match HIGGS exactly: it is a vtable we call into.

namespace HiggsPluginAPI
{
    static_assert(sizeof(RE::NiTransform) == 52, "NiTransform must match HIGGS's SKSE64 layout (rot 36 + pos 12 + scale 4)");

    struct IHiggsInterface001
    {
        using NoArgCallback = void (*)();
        using RefrCallback = void (*)(bool isLeft, RE::TESObjectREFR* refr);
        using FormCallback = void (*)(bool isLeft, RE::TESForm* form);

        virtual unsigned int GetBuildNumber() = 0;

        virtual void AddPulledCallback(RefrCallback cb) = 0;
        virtual void AddGrabbedCallback(RefrCallback cb) = 0;
        virtual void AddDroppedCallback(RefrCallback cb) = 0;
        virtual void AddStashedCallback(FormCallback cb) = 0;
        virtual void AddConsumedCallback(FormCallback cb) = 0;
        virtual void AddCollisionCallback(void* cb) = 0;

        // The object must have collision (HIGGS waits up to LootSpawnInTime for a freshly dropped item
        // to spawn in) and the hand must be able to grab (CanGrabObject).
        virtual void GrabObject(RE::TESObjectREFR* object, bool isLeft) = 0;
        virtual RE::TESObjectREFR* GetGrabbedObject(bool isLeft) = 0;
        virtual bool IsHandInGrabbableState(bool isLeft) = 0;

        // A disabled hand drops whatever it is holding on HIGGS's next update.
        virtual void DisableHand(bool isLeft) = 0;
        virtual void EnableHand(bool isLeft) = 0;
        virtual bool IsDisabled(bool isLeft) = 0;

        virtual void DisableWeaponCollision(bool isLeft) = 0;
        virtual void EnableWeaponCollision(bool isLeft) = 0;
        virtual bool IsWeaponCollisionDisabled(bool isLeft) = 0;

        virtual bool IsTwoHanding() = 0;
        virtual void AddStartTwoHandingCallback(NoArgCallback cb) = 0;
        virtual void AddStopTwoHandingCallback(NoArgCallback cb) = 0;

        virtual bool CanGrabObject(bool isLeft) = 0;
        virtual void AddCollisionFilterComparisonCallback(void* cb) = 0;
        virtual void AddPrePhysicsStepCallback(void* cb) = 0;

        virtual std::uint64_t GetHiggsLayerBitfield() = 0;
        virtual void SetHiggsLayerBitfield(std::uint64_t bitfield) = 0;

        virtual RE::NiObject* GetHandRigidBody(bool isLeft) = 0;
        virtual RE::NiObject* GetWeaponRigidBody(bool isLeft) = 0;
        virtual RE::NiObject* GetGrabbedRigidBody(bool isLeft) = 0;
        virtual void ForceWeaponCollisionEnabled(bool isLeft) = 0;
        virtual bool IsHoldingObject(bool isLeft) = 0;
        virtual void GetFingerValues(bool isLeft, float values[5]) = 0;

        virtual void AddPreVrikPreHiggsCallback(NoArgCallback cb) = 0;
        virtual void AddPreVrikPostHiggsCallback(NoArgCallback cb) = 0;
        virtual void AddPostVrikPreHiggsCallback(NoArgCallback cb) = 0;
        virtual void AddPostVrikPostHiggsCallback(NoArgCallback cb) = 0;

        virtual bool Deprecated1(const std::string_view& name, double& out) = 0;
        virtual bool Deprecated2(const std::string& name, double val) = 0;

        // Hand-to-grabbed-node transform of the held object.
        virtual RE::NiTransform GetGrabTransform(bool isLeft) = 0;
        virtual void SetGrabTransform(bool isLeft, const RE::NiTransform& transform) = 0;

        virtual bool GetSettingDouble(const char* name, double& out) = 0;
        virtual bool SetSettingDouble(const char* name, double val) = 0;
    };

    struct HiggsMessage
    {
        enum : std::uint32_t { kMessage_GetInterface = 0xF9279A57 };
        void* (*GetApiFunction)(unsigned int revisionNumber) = nullptr;
    };

    // Call in kPostPostLoad or later.
    inline IHiggsInterface001* GetHiggsInterface001()
    {
        HiggsMessage msg;
        SKSE::GetMessagingInterface()->Dispatch(HiggsMessage::kMessage_GetInterface, &msg, sizeof(HiggsMessage*), "HIGGS");
        if (!msg.GetApiFunction) return nullptr;
        return static_cast<IHiggsInterface001*>(msg.GetApiFunction(1));
    }
}
