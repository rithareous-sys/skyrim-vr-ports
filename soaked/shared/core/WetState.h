// SPDX-License-Identifier: GPL-3.0-or-later
// WetMod L1: per body zone water, sweat, cloth water and body heat of one actor.
// Shared by the game plugin and WetSim: no game headers. All amounts are 0..1 (1 = dripping / soaked through).
#pragma once
#include <array>
#include <cstdint>

namespace wet
{
    enum Zone : int
    {
        Hair, Face, Neck,
        ChestL, ChestR, UnderBreast, Belly,
        BackUpper, BackLower,
        ArmpitL, ArmpitR,
        Hips, Butt, Crotch,
        UpperArmL, UpperArmR, ForearmL, ForearmR, HandL, HandR,
        ThighL, ThighR, CalfL, CalfR, FootL, FootR,
        ZoneCount
    };

    struct ZoneDef
    {
        const char* id;        // short ascii id
        const char* nameJa;    // UI
        float sweat;           // how much this zone sweats (glands), 0..1
        float rain;            // how much rain reaches it when standing (faces the sky), 0..1
        float hold;            // skin water it holds before it runs down to `down`
        int down;              // where excess water runs (-1 = drips off)
        int down2;             // a second place it runs (-1 = none)
    };
    const ZoneDef& Def(int zone);

    // what the actor is doing and where it is (the host fills this every tick)
    struct Env
    {
        float rain = 0;            // 0..1 how hard it rains where the actor is
        bool sheltered = false;    // roof / tree above
        float waterDepth = 0;      // water surface above the feet (game units, 0 = dry); per zone height is compared with it
        bool swimming = false;
        float exertion = 0;        // 0 resting .. 1 sprinting / fighting
        float armorWeight = 0;     // 0 naked .. 1 full heavy armour
        float arousal = 0;         // 0..100
        float sceneExcitement = 0; // OStim 0..100 (0 when not in a scene)
        float sceneSpeed = 0;      // 0..1
        float ambientC = 15;       // air temperature (deg C-like scale: -20 cold region .. 40 hot)
        float fire = 0;            // 0..1 how close / strong a fire or forge is
        bool hotSpring = false;    // the water is hot
        float wind = 0;            // 0..1
        float sun = 0;             // 0..1 outdoors in the sun
        // arousal fluids (SPEC_AROUSAL_FLUIDS.md): what the body has and what it is doing in a scene now (0..1 each)
        bool hasVulva = false;
        bool hasPenis = false;
        float oralReceive = 0;     // its genitals are licked or sucked
        float oralGive = 0;        // its mouth is on someone's genitals (saliva around the mouth)
        float penetration = 0;     // vaginal sex (either side)
        float touched = 0;         // fingered, rubbed
        float partnerSlick = 0;    // the vulva's slick of the partner it is inside (a penis takes it on)
        float partnerSaliva = 0;   // the saliva of the mouth on it
        bool fluidsOn = true;      // the setting (optional part)
    };

    struct ZoneState
    {
        float skin = 0;     // water on the skin (rain, swimming, from above)
        float sweat = 0;    // sweat on the skin: on the part of the zone that shows (cloth does not take it away from there)
        float cloth = 0;    // water in the cloth over this zone
        float covered = 0;  // 0..1 how much of the zone the worn cloth covers (host)
        float outer = 0;    // the part of `cloth` that came from outside (rain, a swim, a splash): it is on the outer face too
                            // (sweat soaks cloth from the inside: no beads on armour plates, no rain spots)
        float height = 0;   // zone centre above the feet now (host, game units): the waterline uses it
    };

    struct Params
    {
        float timeScale = 1.0f;     // multiplies every rate (WetSim fast forward; the game plugin's setting)
        float sweatRate = 0.010f;   // per second at full heat over the threshold
        float sweatThreshold = 0.30f;
        float heatUp = 1.0f / 20.0f;    // heat follows its target this fast (1/s) when rising
        float heatDown = 1.0f / 70.0f;  // .. and when falling
        float rainRate = 0.030f;        // per second in a downpour
        float evapRate = 0.0017f;       // per second, mild weather, no wind, skin (0.1.0: 0.0025; 12-16 the user: wet skin in the sun dries in about 3 minutes;
                                        // 0.0014 at first, 0.0017 with skinHold 1.4 so the wetter skin still dries in about 3 minutes)
        float skinHold = 1.4f;          // (12-16 the user: "it gets too little wet overall") each zone holds this much more rain water on the
                                        // skin before it runs down (the chest about 0.49 -> about 0.62 in a downpour); sweat is not changed
        float clothEvap = 0.35f;        // cloth dries this much slower .. (multiplier)
        float hairEvap = 0.30f;
        float absorb = 0.20f;           // skin water moves into covering cloth (per second)
        // Sweat and cloth: a film of sweat is little water next to what a cloth holds, and a sweaty shirt clings in damp patches,
        // it does not drip like one from the rain.
        float sweatWick = 0.80f;        // share of the sweat made under cloth that the cloth takes straight off the skin
        float sweatToCloth = 0.30f;     // how far one unit of sweat wets the cloth
        float sweatClothCap = 0.60f;    // sweat alone never wets cloth beyond this
        float clothCap = 1.0f;
        float runRate = 0.25f;          // excess skin water runs down (per second)
        float soakRate = 0.8f;          // in water (per second)
        float orgasmSweat = 0.35f;
        float soakSink = 0.6f;          // the waterline sinks this fast (units per second) once out of the water
        float soakDry = 0.6f;           // .. and dries this much slower than skin
        // arousal fluids: slick builds up over some tens of seconds and dries slowly (it is thick); saliva comes and goes faster
        float slickUp = 1.0f / 25.0f;
        float slickDown = 1.0f / 150.0f;
        float salivaUp = 1.0f / 8.0f;
        float salivaDown = 1.0f / 45.0f;
        float penisUp = 1.0f / 15.0f;   // a penis takes it on stroke by stroke: it is spread from the tip to the root over some 15..30 s (the user, 11-29)
        float penisDown = 1.0f / 90.0f;
        float orgasmSlick = 0.7f;       // share of an orgasm's burst that comes as slick (a vulva only)
    };

    struct State
    {
        std::array<ZoneState, ZoneCount> z{};
        float heat = 0;        // 0..1 body heat
        float heatTarget = 0;  // last target (UI)
        float burst = 0;       // remaining burst of sweat (orgasm, ModEvent)
        float time = 0;
        float soakHeight = 0;  // the line (above the feet) the body was in water up to; it sinks as the water runs off and dries
        float soakAmount = 0;  // how wet below that line (0..1)
        // arousal fluids, 0..1
        float slick = 0;       // the vulva's slick (thick, glossy; cloudy when there is much); it spreads slowly onto the inner thighs
        float saliva = 0;      // around the mouth and on the chin
        float penis = 0;       // on a penis: taken from the vulva it was in, or the mouth on it
        float streak = 0;      // how fast it has been moving (more streaks along the shaft)
        float slickBurst = 0;  // an orgasm's rush, not yet added
    };

    void Step(State& s, const Env& e, const Params& p, float dt);
    void Burst(State& s, float amount);                        // a sudden sweat (orgasm; and a rush of slick when it has a vulva)
    void StepFluids(State& s, const Env& e, const Params& p, float dt);   // (Step calls it)
    void AddWater(State& s, float amount, bool fromAbove);    // splash, ModEvent
    void AddWaterZone(State& s, int zone, float amount);      // a splash on one zone (a squirt: her thighs, a partner it hits)
    void DryAll(State& s);

    // what the shader reads per zone: x skin water, y sweat, z cloth water, w heat flush
    struct ZoneOut { float skin, sweat, cloth, heat; };
    void Output(const State& s, std::array<ZoneOut, ZoneCount>& out);
}
