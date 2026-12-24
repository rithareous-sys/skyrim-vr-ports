// SPDX-License-Identifier: GPL-3.0-or-later
// Wet and Sweat, climax fluids C2 (SPEC_CLIMAX_FLUIDS.md): semen shot from the tip of a penis, flying, and landing.
// A climax is a few spurts (each weaker and smaller than the last). A spurt is a short stream: parts leave the tip one after
// another (the front fastest), fly under gravity and are drawn joined into a rope; the rope breaks into drops here and there,
// more toward its tail. A part that meets the body ends there and reports where (the host lays the white liquid on the skin,
// joining it to where the part before it landed: a rope lands as a line); one that misses lands on the floor and lies there as
// a flat bead, joined to its neighbours the same way, and fades.
// The body is the host's: it answers "does this path meet the skin, and where" (WetSim: its skinned mesh; the game: capsules).
// Shared by the game plugin and WetSim. World units (game units), +Z up.
#pragma once
#include "Strands.h"   // StrandDraw

#include <cstdint>
#include <functional>
#include <vector>

namespace wet
{
    // drawn with the strands' shader: kind + 4 (4 a piece of rope, 5 a drop, 6 a bead on a surface) = white
    constexpr float kWhiteKind = 4.0f;

    struct SpurtHit
    {
        float at[3]{};     // where it met the skin
        float dir[3]{};    // the way it was going (unit)
        float r = 0;       // the stream's radius there
        bool  link = false;   // .. it joins the part before it, which landed at `from`
        float from[3]{};
        int   spurt = 0;   // which spurt of the climax (0 the first)
        float nrm[3]{};    // the skin's normal there
        float speed = 0;   // how fast it came (units / s)
        float lump = 0;    // > 0: a lump (a glob, or a knot in the rope) landed here, this big (radius): laid as a thick blob
        bool  splash = false;   // a drop thrown off by an earlier hit (Splash): it splashes no further
    };

    struct SpurtSettings
    {
        int   count = 5;            // spurts in a climax
        float speed = 260.0f;       // the first one's speed at the tip (units / s; 70 units a metre)
        float speedFall = 0.82f;    // each next one this much of the one before
        float sizeFall = 0.86f;     // .. and its stream this much thinner
        float interval = 0.7f;      // seconds between them (a little longer each time)
        float length = 0.13f;       // seconds one lasts at the tip
        float radius = 0.17f;       // the first one's stream (units: ~2.4 mm)
        float spreadDeg = 3.0f;     // each spurt's aim strays this much at random
        float sweepDeg = 24.0f;     // .. and turns this much while it lasts (the tip moves: the rope lands as a line)
        float floorSeconds = 120.0f;   // a bead on the floor lasts about this long
        // lumps (the user 12-02: 「線でくっつく部分と塊でくっつく部分があるように」): a spurt may come out as a few thick globs instead of a
        // rope (the weak later ones more often), and a rope has a knot or two in it; both land as blobs
        float globShare = 0.45f;    // chance a spurt after the second is globs (x0.6 for the second .. x1.4 for the last)
        int   knots = 2;            // knots in a rope, up to this many (at random)
        // a squirt (PLAN_NEXT_STAGES.md D, the user 12-05: clear, in a few pulses): clear water instead of the white liquid. Drawn
        // clear, no globs or knots, and its stream breaks into drops sooner (breakup: how much sooner, 1 = as the white liquid)
        bool  water = false;
        float breakup = 1.0f;
        // .. sprayed out radially (the user 12-05: 「放射状に噴き出る」): a spurt leaves as this many jets fanned round the aim, each
        // tilted out by up to fanDeg (a little at random), each as thick a stream of parts as a single one
        int   jets = 1;
        float fanDeg = 0.0f;
        float jitterDeg = 0.0f;     // each part strays this much more (a spray, not clean ropes)
        float fanFlat = 1.0f;       // the fan's height to its width (the labia part it sideways: under 1 is a flat fan)
        // a part meets no body for this long after it leaves (the tip sits in a fold of skin: parts brushing its edges cut the stream
        // into pieces)
        float hitGrace = 0.0f;
        // jets of mixed sizes (the user 12-05: 「太いものや細いものでランダムに噴き出る感じに」): each pulse gives each jet its own
        // thickness and force at random (one of them the main gush), and while it lasts its flow swells, thins and now and then
        // stops for a moment. 0 = all alike and steady, 1 = as far apart as they go
        float jetVary = 0.0f;
        // water: where a stream breaks, it gathers into drops (fewer and rounder than the stream's parts) that drift apart a little
        // (12-06: the broken stream flew on as a dotted line on the same path, a ruler-straight rod). 0 = off, 1 = as water does
        float dropScatter = 0.0f;
        // how much leaves the tip at once (x the parts per second; 12-06: 「噴出する時間を短くして一度に噴き出る感じに」: one short gush)
        float flow = 1.0f;
        // each jet of a spray starts up to this many seconds late and runs a little shorter (12-06: 「それぞれの筋が噴き出るタイミングを少しバラけさせて」)
        float jetStagger = 0.0f;
        float laterFlow = 1.0f;     // the spurts after the first: this share of its flow (and a little slower)
        // water: as a stream breaks, its drops stay tied by thin threads for up to this many seconds (a little viscous; 12-06)
        float stringy = 0.0f;
        float intervalVary = 0.0f;  // each wait between spurts longer or shorter at random: x e^(±1.4 v) (1: a quarter to four times; 12-06: 「間隔はある程度ランダムな感じに」)
    };

    class Spurts
    {
    public:
        static constexpr int kMaxParts = 3000;   // (900 until 12-05: a spray of many jets needs more)
        static constexpr int kMaxDraw = kMaxParts * 2;
        // the body: does the path p0 -> p1 of a part of radius r meet the skin; where (at) and the skin's normal there
        using HitFn = std::function<bool(const float p0[3], const float p1[3], float r, float at[3], float nrm[3])>;
        struct Input
        {
            float tip[3]{};       // the tip now (world)
            float dir[3]{ 0, 1, 0 };   // the way it points now (unit)
            float tipVel[3]{};    // the tip's own velocity (a part leaves with it as well)
            float floorZ = -1e9f;
            HitFn hit;
        };

        void Seed(unsigned a_seed) { m_rng = a_seed ? a_seed : 1u; }
        void Clear() { m_parts.clear(); m_beads.clear(); m_left = 0; m_cur = -1; }   // (12-19 review: the spurt under way stops too)
        void Shift(float dx, float dy, float dz);
        // a climax starts now
        void Fire(const SpurtSettings& s);
        // water hitting something hard and fast throws off a few small drops (the host calls it for a hit it chooses): back off the
        // surface (nrm, unit) at a share of the speed it came with (vin), scattered
        void Splash(const float at[3], const float nrm[3], const float vin[3], float r, int count);
        // hits: the parts that met the skin this step (appended)
        void Step(const Input& in, float dt, std::vector<SpurtHit>& hits);
        void Fill(std::vector<StrandDraw>& out) const;
        static constexpr int kMaxChains = 1024;   // (512 until 12-05: a spray breaks into many drops)
        void FillChains(std::vector<StrandChain>& out) const;   // the same as one smooth body per run (ray-marched)
        bool Busy() const { return m_left > 0 || !m_parts.empty(); }
        int Flying() const { return static_cast<int>(m_parts.size()); }
        int OnFloor() const { return static_cast<int>(m_beads.size()); }
        int Landed() const { return m_landed; }

    private:
        struct Part
        {
            float p[3]{}, v[3]{};
            float r = 0;
            float age = 0;
            float holdFor = 1;    // its join to the part before it holds this long
            float lump = 0;       // a glob or a knot (its radius); 0 the rope
            int   spurt = 0;
            int   seq = 0;        // its place in the spurt (0 the front; in a spray, in its jet)
            int   jet = 0;        // which jet of a spray
            bool  broke = false;  // (dropScatter) it has broken off into a drop
            bool  splash = false; // thrown off by a hit (Splash)
            bool  lig = false;    // (stringy) a thin thread between two drops, gone at linkUntil
            float linkUntil = 0;  // (stringy) its join holds until this age even after it broke
        };
        struct Bead   // on the floor
        {
            float p[3]{};
            float r = 0;
            float age = 0;
            int   spurt = 0, seq = 0;
        };
        struct LastHit { int seq = -10; float at[3]{}; float age = 0; };
        float Rand();
        SpurtSettings m_s;
        std::vector<Part> m_parts;
        std::vector<Bead> m_beads;
        static constexpr int kLast = 128;   // per spurt and jet
        LastHit m_lastHit[kLast]{};
        LastHit m_lastFloor[kLast]{};
        static int LastIndex(int a_spurt, int a_jet) { return (a_spurt * 29 + a_jet) % kLast; }
        std::vector<Part> Ordered() const;   // the parts, each jet's together in the order they left (a spray's jets are interleaved)
        int   m_left = 0;         // spurts still to come
        int   m_cur = -1;         // the one leaving the tip now (-1 none)
        float m_lastU = 0;        // (intervalVary) the last wait was short (< 0) or long
        float m_wait = 0;         // seconds to the next one
        float m_t = 0;            // seconds into the one now
        float m_emit = 0;         // parts owed
        int   m_seq = 0;
        float m_aim[2]{}, m_sweep[2]{};
        static constexpr int kMaxJets = 24;   // (12 until 12-05: 「筋をもっと大幅に細くして数を多く」)
        float m_jet[kMaxJets][2]{};       // each jet's tilt off the aim (radians, two ways across the tip)
        int   m_jetSeq[kMaxJets]{};
        float m_jetR[kMaxJets]{};         // each jet's thickness this pulse (x the stream's)
        float m_jetS[kMaxJets]{};         // .. and force (x the speed)
        float m_jetW[kMaxJets][4]{};      // .. and how its flow swells and thins (two waves: rate, phase)
        float m_jetT0[kMaxJets]{};        // .. and when it starts (seconds into the spurt)
        float m_jetLen[kMaxJets]{};       // .. and how long it runs
        float m_runLen = 0;               // the spurt lasts this long (its last jet stops)
        unsigned m_emitted = 0;   // this spurt's stray and turn (radians, two ways across the tip)
        int   m_landed = 0;
        int   m_splashSeq = 1000000;   // (Splash's drops: their own numbers, never joined)
        bool  m_glob = false;     // this spurt is globs
        int   m_globs = 0, m_globsOut = 0;
        float m_knot[3]{ -1, -1, -1 };   // where in this rope its knots are (share of its length; < 0 none)
        unsigned m_rng = 0x2545f491u;
    };
}
