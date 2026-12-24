// SPDX-License-Identifier: GPL-3.0-or-later
#include "WetState.h"

#include <algorithm>
#include <cmath>

namespace wet
{
    namespace
    {
        //                      id            name           sweat rain  hold  down          down2
        const ZoneDef kZones[ZoneCount] = {
            { "hair",        "髪",            0.00f, 1.00f, 0.70f, Neck,        BackUpper },
            { "face",        "顔・額",        0.90f, 0.60f, 0.35f, Neck,        -1 },
            { "neck",        "首",            0.70f, 0.40f, 0.35f, ChestL,      BackUpper },
            { "chest_l",     "胸 左",         0.80f, 0.55f, 0.40f, UnderBreast, -1 },
            { "chest_r",     "胸 右",         0.80f, 0.55f, 0.40f, UnderBreast, -1 },
            { "underbreast", "胸の下",        0.85f, 0.05f, 0.45f, Belly,       -1 },
            { "belly",       "お腹",          0.60f, 0.20f, 0.40f, Crotch,      -1 },
            { "back_upper",  "背中 上",       0.80f, 0.65f, 0.40f, BackLower,   -1 },
            { "back_lower",  "背中 下",       0.75f, 0.30f, 0.40f, Butt,        -1 },
            { "armpit_l",    "腋 左",         1.00f, 0.00f, 0.50f, -1,          -1 },
            { "armpit_r",    "腋 右",         1.00f, 0.00f, 0.50f, -1,          -1 },
            { "hips",        "腰",            0.55f, 0.20f, 0.40f, ThighL,      ThighR },
            { "butt",        "お尻",          0.45f, 0.25f, 0.40f, ThighL,      ThighR },
            { "crotch",      "股",            0.80f, 0.00f, 0.50f, ThighL,      ThighR },
            { "upperarm_l",  "上腕 左",       0.35f, 0.55f, 0.35f, ForearmL,    -1 },
            { "upperarm_r",  "上腕 右",       0.35f, 0.55f, 0.35f, ForearmR,    -1 },
            { "forearm_l",   "前腕 左",       0.25f, 0.45f, 0.30f, HandL,       -1 },
            { "forearm_r",   "前腕 右",       0.25f, 0.45f, 0.30f, HandR,       -1 },
            { "hand_l",      "手 左",         0.30f, 0.50f, 0.25f, -1,          -1 },
            { "hand_r",      "手 右",         0.30f, 0.50f, 0.25f, -1,          -1 },
            { "thigh_l",     "太もも 左",     0.40f, 0.35f, 0.40f, CalfL,       -1 },
            { "thigh_r",     "太もも 右",     0.40f, 0.35f, 0.40f, CalfR,       -1 },
            { "calf_l",      "ふくらはぎ 左", 0.25f, 0.30f, 0.35f, FootL,       -1 },
            { "calf_r",      "ふくらはぎ 右", 0.25f, 0.30f, 0.35f, FootR,       -1 },
            { "foot_l",      "足 左",         0.40f, 0.40f, 0.25f, -1,          -1 },
            { "foot_r",      "足 右",         0.40f, 0.40f, 0.25f, -1,          -1 },
        };

        float Sat(float v) { return std::clamp(v, 0.0f, 1.0f); }
    }

    const ZoneDef& Def(int zone) { return kZones[std::clamp(zone, 0, ZoneCount - 1)]; }

    void Step(State& s, const Env& e, const Params& p, float dtReal)
    {
        const float dt = dtReal * p.timeScale;
        if (dt <= 0) return;
        s.time += dt;

        // ---- body heat
        const bool inWater = e.waterDepth > 1.0f || e.swimming;
        float work = e.exertion * (0.85f + 0.35f * e.armorWeight);
        float scene = e.sceneExcitement / 100.0f * (0.65f + 0.35f * e.sceneSpeed);
        float aroused = e.arousal / 100.0f * 0.55f;
        float target = std::max({ work, scene * 0.9f, aroused });
        // the air: 20 neutral, hot raises, cold lowers; fire and hot water warm; the sun a little
        target += std::clamp((e.ambientC - 20.0f) / 40.0f, -0.5f, 0.5f);
        target += 0.45f * e.fire + 0.08f * e.sun * (e.ambientC > 10 ? 1.0f : 0.0f);
        if (inWater) target = e.hotSpring ? std::max(target, 0.75f) : std::min(target, 0.15f);
        target = std::clamp(target, 0.0f, 1.2f);
        s.heatTarget = target;
        const float rate = target > s.heat ? p.heatUp : p.heatDown;
        s.heat = target + (s.heat - target) * std::exp(-rate * dt);

        // ---- drying (evaporation): warmer, windier, sunnier, near fire = faster; rain and cold = slower
        const float tempF = std::clamp(0.35f + (e.ambientC + 10.0f) / 40.0f, 0.15f, 1.8f);
        float evap = p.evapRate * tempF * (1.0f + 2.0f * e.wind) * (1.0f + 0.6f * e.sun) * (1.0f + 4.0f * e.fire);
        if (e.rain > 0.05f && !e.sheltered) evap *= 0.25f;
        // hot body evaporates its own sweat a bit faster
        evap *= 1.0f + 0.5f * s.heat;

        // ---- sweat
        const float coldShift = e.ambientC < 5 ? (5 - e.ambientC) / 50.0f : 0.0f;  // cold: needs more heat to sweat
        const float over = std::max(0.0f, s.heat - (p.sweatThreshold + coldShift));
        float sweatIn = over * p.sweatRate * 2.5f;
        if (s.burst > 0) {
            const float b = std::min(s.burst, 0.25f * dt);
            s.burst -= b;
            sweatIn += b;
        }

        for (int i = 0; i < ZoneCount; ++i) {
            ZoneState& z = s.z[i];
            const ZoneDef& d = kZones[i];
            const float cov = Sat(z.covered);

            // sweat comes out of the skin. `sweat` is what stands on the skin that shows (a neckline, a bare belly): cloth
            // over the rest of the zone does not take it from there. What the covered part makes goes into the cloth, which
            // takes little water from it (sweatToCloth) and only up to the dampness sweat alone gives (sweatClothCap).
            if (i != Hair) {
                const float made = sweatIn * d.sweat * dt;
                z.sweat += made;
                if (cov > 0.01f) {
                    const float room = std::max(0.0f, p.sweatClothCap - z.cloth);
                    z.cloth += std::min(made * cov * Sat(p.sweatWick) * p.sweatToCloth, room);
                }
            }

            // rain: cloth takes it first; a soaked cloth lets it through
            if (e.rain > 0 && !e.sheltered) {
                const float in = e.rain * p.rainRate * d.rain * dt;
                const float toCloth = in * cov;
                z.cloth += toCloth;
                z.outer += toCloth;
                const float through = z.cloth > p.clothCap ? (z.cloth - p.clothCap) : 0.0f;
                z.cloth = std::min(z.cloth, p.clothCap);
                z.skin += in * (1 - cov) + through * 0.8f;
            }

            // in water up to this zone's height (or swimming: everything)
            // a zone counts as under water when it is well below the surface; the band around the line is the shader's gradient (WetSoakLine)
            const bool under = e.swimming || (e.waterDepth > 0 && z.height + 8.0f < e.waterDepth);
            if (under) {
                const float k = 1 - std::exp(-p.soakRate * dt);
                z.skin += (1.0f - z.skin) * k;
                z.cloth += (p.clothCap - z.cloth) * k * cov;
                z.outer += (p.clothCap - z.outer) * k * cov;
                z.sweat *= 1 - k;  // washed off
            }

            // covered skin gives its water to the cloth
            if (cov > 0.01f && !under) {
                const float room = std::max(0.0f, p.clothCap - z.cloth);
                const float k = std::min(1.0f, p.absorb * cov * dt);
                const float fromSkin = std::min(z.skin, room) * k;
                z.skin -= fromSkin;
                z.cloth += fromSkin;
            }

            // evaporation: skin under wet cloth hardly dries; cloth dries slowly; hair slowly
            if (!under) {
                const float skinEvap = evap * (i == Hair ? p.hairEvap : 1.0f) * (1.0f - 0.85f * cov * Sat(z.cloth * 2));
                z.skin = std::max(0.0f, z.skin - skinEvap * dt);
                z.sweat = std::max(0.0f, z.sweat - evap * 0.8f * dt);   // on skin that shows: the cloth does not keep it wet
                z.cloth = std::max(0.0f, z.cloth - evap * p.clothEvap * dt);
                z.outer = std::max(0.0f, z.outer - evap * p.clothEvap * 1.5f * dt);   // the outer face dries first
            }
        }

        // ---- the waterline (for the gradient in the shader)
        if (inWater) {
            s.soakHeight = std::max(s.soakHeight, e.swimming ? 250.0f : e.waterDepth);
            s.soakAmount += (1.0f - s.soakAmount) * (1 - std::exp(-p.soakRate * dt));
        } else if (s.soakAmount > 0) {
            s.soakHeight = std::max(0.0f, s.soakHeight - p.soakSink * dt);
            s.soakAmount = std::max(0.0f, s.soakAmount - evap * p.soakDry * dt);
            if (s.soakAmount <= 0) s.soakHeight = 0;
        }

        // ---- water runs down: what a zone cannot hold goes to the zones below (sweat too, slower)
        std::array<float, ZoneCount> addSkin{}, addSweat{}, addCloth{};
        for (int i = 0; i < ZoneCount; ++i) {
            ZoneState& z = s.z[i];
            const ZoneDef& d = kZones[i];
            const float k = std::min(1.0f, p.runRate * dt);
            const float exSkin = std::max(0.0f, z.skin - d.hold * p.skinHold) * k;
            const float exSweat = std::max(0.0f, z.sweat - d.hold) * k * 0.6f;
            const float exCloth = std::max(0.0f, z.cloth - 0.92f * p.clothCap) * k * 0.3f;
            z.skin -= exSkin;
            z.sweat -= exSweat;
            z.cloth -= exCloth;
            z.outer = std::min(z.outer, z.cloth);
            const int targets[2] = { d.down, d.down2 };
            const int n = (d.down >= 0) + (d.down2 >= 0);
            for (int t : targets) {
                if (t < 0) continue;
                addSkin[t] += exSkin * 0.8f / n;    // some drips off
                addSweat[t] += exSweat * 0.8f / n;
                addCloth[t] += exCloth * 0.8f / n;
            }
        }
        for (int i = 0; i < ZoneCount; ++i) {
            s.z[i].skin = Sat(s.z[i].skin + addSkin[i]);
            s.z[i].sweat = Sat(s.z[i].sweat + addSweat[i]);
            s.z[i].cloth = std::clamp(s.z[i].cloth + addCloth[i], 0.0f, p.clothCap);
            s.z[i].outer = std::clamp(s.z[i].outer, 0.0f, s.z[i].cloth);
        }

        StepFluids(s, e, p, dtReal);
    }

    // The arousal fluids. Not tied to the zones' water: the shader draws them at the genitals and the mouth from these four numbers.
    void StepFluids(State& s, const Env& e, const Params& p, float dtReal)
    {
        const float dt = dtReal * p.timeScale;
        if (dt <= 0) return;
        auto follow = [dt](float& v, float target, float up, float down) {
            const float rate = target > v ? up : down;
            v = target + (v - target) * std::exp(-rate * dt);
        };
        const bool inWater = e.waterDepth > 40.0f || e.swimming;   // a swim washes it off
        if (!e.fluidsOn) {
            s.slick = s.saliva = s.penis = s.streak = s.slickBurst = 0;
            return;
        }
        // the vulva: from arousal 30 up, more with a scene's excitement, more again when licked or touched
        if (e.hasVulva) {
            const float a = Sat((e.arousal - 30.0f) / 70.0f);
            const float x = Sat(e.sceneExcitement / 100.0f);
            float target = std::max(a * 0.65f, x * (0.55f + 0.35f * Sat(e.sceneSpeed)));
            target = std::max(target, Sat(e.oralReceive) * (0.6f + 0.4f * x));
            target = std::min(1.0f, target + 0.15f * Sat(e.touched) + 0.1f * Sat(e.penetration));
            if (inWater) target = 0;
            follow(s.slick, target, p.slickUp * (1.0f + Sat(e.oralReceive)), inWater ? 0.3f : p.slickDown);
            if (s.slickBurst > 0) {
                const float b = std::min(s.slickBurst, 0.5f * dt);
                s.slickBurst -= b;
                s.slick = Sat(s.slick + b * p.orgasmSlick);
            }
        } else {
            s.slick = 0;
            s.slickBurst = 0;
        }
        // the mouth: wet while it is on someone's genitals
        follow(s.saliva, inWater ? 0.0f : Sat(e.oralGive) * 0.85f, p.salivaUp, inWater ? 0.3f : p.salivaDown);
        // a penis: what the vulva it is in has, or the mouth on it
        if (e.hasPenis) {
            const float target = std::max(Sat(e.penetration) * Sat(e.partnerSlick) * 0.95f, Sat(e.oralReceive) * std::max(0.5f, Sat(e.partnerSaliva)));
            follow(s.penis, inWater ? 0.0f : target, p.penisUp * (0.5f + Sat(e.sceneSpeed)), inWater ? 0.3f : p.penisDown);
            const float moving = std::max(Sat(e.penetration), Sat(e.oralReceive)) * Sat(e.sceneSpeed);
            follow(s.streak, moving, 1.0f / 4.0f, 1.0f / 30.0f);
        } else {
            s.penis = 0;
            s.streak = 0;
        }
    }

    void Burst(State& s, float amount)
    {
        s.burst += amount;
        s.slickBurst += amount;   // (StepFluids adds it, x orgasmSlick, only when the body has a vulva)
    }

    void AddWater(State& s, float amount, bool fromAbove)
    {
        for (int i = 0; i < ZoneCount; ++i) {
            const float w = fromAbove ? kZones[i].rain : 1.0f;
            ZoneState& z = s.z[i];
            const float toCloth = amount * w * Sat(z.covered);
            z.cloth = std::min(1.0f, z.cloth + toCloth);
            z.outer = std::min(z.cloth, z.outer + toCloth);
            z.skin = Sat(z.skin + amount * w * (1 - Sat(z.covered)));
        }
    }

    void AddWaterZone(State& s, int zone, float amount)
    {
        if (zone < 0 || zone >= ZoneCount || amount <= 0) return;
        ZoneState& z = s.z[zone];
        const float toCloth = amount * Sat(z.covered);
        z.cloth = std::min(1.0f, z.cloth + toCloth);
        z.outer = std::min(z.cloth, z.outer + toCloth);
        z.skin = Sat(z.skin + amount * (1 - Sat(z.covered)));
    }

    void DryAll(State& s)
    {
        for (auto& z : s.z) { z.skin = 0; z.sweat = 0; z.cloth = 0; z.outer = 0; }
        s.soakHeight = 0;
        s.soakAmount = 0;
        s.burst = 0;
        s.slick = s.saliva = s.penis = s.streak = s.slickBurst = 0;
    }

    void Output(const State& s, std::array<ZoneOut, ZoneCount>& out)
    {
        for (int i = 0; i < ZoneCount; ++i) {
            const ZoneState& z = s.z[i];
            out[i] = { Sat(z.skin), Sat(z.sweat), Sat(z.cloth), Sat(s.heat) };
        }
    }
}
