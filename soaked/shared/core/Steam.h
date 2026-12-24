// SPDX-License-Identifier: GPL-3.0-or-later
// Wet and Sweat: steam and breath (the user, 2026-11-28: the author's own effect instead of Arousal Heat's Cold Breath NG models).
// A small particle system on the CPU, shared by the game plugin and WetSim (no game headers). The host emits:
//  - Puff:  one breath out of the mouth (a soft jet that slows at once, then drifts up and spreads)
//  - Clump: a lump of steam off warm skin (it sits a moment, then rises slowly straight up and thins out)
// and steps it; the drawing reads the particles (soft round blobs, drawn as a stippled surface that TAA turns into a haze).
// The look starts from Arousal Heat v12, which the user approved (white, damp, rising slowly, faint, not flying sideways).
// Units: game units (70 = 1 m), seconds, z up. Positions are whatever space the host uses (world, or near an origin).
#pragma once
#include <cstdint>
#include <vector>

namespace wet
{
    struct SteamParticle
    {
        float pos[3]{};
        float size = 0;        // radius now
        float vel[3]{};
        float alpha = 0;       // how dense now (fade in / out applied), 0..1
        float age = 0;         // seconds (negative: not born yet; a puff lets its particles out one after the other)
        float life = 0;        // seconds in all (0 = a free slot)
        float size0 = 0, size1 = 0;  // radius at birth .. at the end
        float alpha0 = 0;      // the density it was born with
        float rise = 0;        // the upward speed it settles to
        float drag = 0;        // how fast its own motion dies away (1/s)
        float seed = 0;        // 0..1, for its wobble and its shape
        float kind = 0;        // 0 breath, 1 skin steam
        float stretch = 1;     // drawn this much taller than wide (a wisp)
        float warm = 0;        // 1 just out of the warm body .. 0 cooled (a little denser while warm)
        float fade = 1;        // 1 .. 0 at the end of its life: the drawing frays it away (the gas's thin parts go first)
    };

    struct SteamLook
    {
        // breath (one puff per exhale)
        int   puffCount = 20;
        float puffSpeed = 24.0f;     // the jet out of the mouth
        float puffSpread = 0.22f;    // its cone (share of the speed, sideways)
        float puffLife = 1.7f, puffLifeVar = 0.4f;
        float puffSize0 = 0.9f, puffSize1 = 4.8f;   // (smaller: in test 17 a breath grew to the size of the head)
        float puffAlpha = 0.08f;   // (test 19: more subtle, the user)
        float puffStretch = 1.3f;
        float puffRise = 6.0f;   // (4.0 until test 25, and the drag kept it to about 1.4 units / s)
        float puffDrag = 2.6f;
        float puffDuration = 0.45f;  // the particles of one puff come out over this long
        // skin steam: a thin wisp (a thread of small particles out of one spot, one after the other, rising and curling)
        int   clumpCount = 18;   // (24 until test 19: fewer overlapping particles, no whiter core)
        float clumpBox = 0.6f;       // how far apart the particles of one wisp start
        float clumpLife = 2.3f, clumpLifeVar = 0.5f;   // (3.0 until test 23: wisps rose far from the body as columns)
        float clumpSize0 = 1.1f, clumpSize1 = 5.0f;   // (thin at the skin, spreading as it rises: test 17 showed round lumps by the body)
        float clumpAlpha = 0.15f;   // (more see-through: the user, 2026-11-28, twice; more, softer, overlapping particles: less grainy)
        float clumpRise = 9.0f;   // (6.5 until test 25, and the drag kept it to about 4.3 units / s)
        float clumpDuration = 1.2f;  // a wisp comes out over this long
        float clumpStretch = 1.35f;   // (2.2 until test 19, 1.8 until test 23: tall columns)
        float clumpDrag = 0.7f;
        float clumpOut = 1.2f;       // a small push away from the skin
        // both
        float fadeIn = 0.45f;        // share of the life it takes to appear (slower: no lump popping up) ..
        float fadeOut = 0.7f;        // .. and to fade away at the end
        float wobble = 1.6f;         // slow sideways wandering (units / s), growing as it rises (a wisp curls higher up)
        float sway = 4.5f;           // a faster sideways flicker as it rises (units / s at the top; test 27, the user: 「揺らぎがあるように」)
        float windShare = 0.8f;      // how much of the wind it takes
        float sizeLo = 0.4f, sizeHi = 1.6f;  // each particle's size is scaled by a factor in this range (more small ones)
        float warmSkin = 0.45f;      // share of its life a wisp takes to cool (the warm colour fades)
        float warmBreath = 0.35f;    // .. a breath (it starts a little less warm)
    };

    class Steam
    {
    public:
        static constexpr int kMax = 1536;

        Steam();
        // a breath: at the mouth, along the breath's direction (normalised or not), strength 0..1
        void Puff(const float a_at[3], const float a_dir[3], float a_strength, const SteamLook& a_look);
        // a lump of steam off the skin at a_at; a_out: away from the body (horizontal is best), strength 0..1
        void Clump(const float a_at[3], const float a_out[3], float a_strength, const SteamLook& a_look);
        // moves everything a_dt seconds; a_wind: the wind's velocity (units / s)
        void Step(float a_dt, const float a_wind[3], const SteamLook& a_look);
        // the host moved its origin by a_d (positions are relative to it): keeps the particles where they are
        void Shift(const float a_d[3]);
        void Clear();
        const std::vector<SteamParticle>& Particles() const { return m_p; }
        int Alive() const;
        // a random number 0..1 (the host's emission timing uses the same stream)
        float Rand();
        // a particle's size factor (sizeLo .. sizeHi, small ones more often) and the density that goes with it
        float SizeFactor(const SteamLook& a_look);

    private:
        int Slot();
        std::vector<SteamParticle> m_p;
        int m_next = 0;
        std::uint32_t m_rng = 0x9E3779B9u;
    };
}
