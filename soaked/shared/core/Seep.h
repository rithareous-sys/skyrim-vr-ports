// SPDX-License-Identifier: GPL-3.0-or-later
// Wet and Sweat, climax fluids C3: a creampie (SPEC_CLIMAX_FLUIDS.md). What he left in her (ml) seeps out of her opening: a
// little round him while he is still in, a gob as he leaves, then a gush that slows over a few minutes to a seep, in waves (she
// clenches). The host puts what comes out on her skin at the opening (the white liquid's drops and film run down from there) and
// hangs white strands from it (Strands::Input::milk). Shared by the game plugin and WetSim. Millilitres; seconds.
#pragma once
#include <functional>
#include <vector>

namespace wet
{
    struct SeepSettings
    {
        float mlPerClimax = 7.0f;   // (the user, 12-01: true to life but plenty; a setting)
        float leakIn = 0.004f;      // share of it per second that gets out round him while he is in
        float release = 0.12f;      // share that comes at once as he leaves (a gob)
        float gush = 0.035f;        // share per second just after
        float slow = 0.006f;        // .. and later (gone in a few minutes)
        float settle = 20.0f;       // seconds from the gush to the slow seep
        float waveEvery = 5.0f;     // seconds between waves on average (x 0.3 .. 1.7 at random; now and then two close together)
        float waveGain = 2.5f;      // how much more comes in a wave
        float emitMl = 0.2f;        // what gathers at the opening before it shows as a drop
        float trickleShare = 0.35f; // share of the drops that run off along her skin (in a wave, up to twice as many)
    };

    struct SeepDrop
    {
        float ml = 0;       // how much
        float along = 0;    // where on the opening: -1 .. 1 along the slit
        bool  gob = false;  // the gob as he leaves
        bool  trickle = false;  // it runs off along her skin (Trickles), not stays at the opening
    };

    // C3: a trickle of it running along her skin from her opening: its head creeps on over the skin (down, at first to one side,
    // off the opening onto the inner thigh), slowing as it thins, and lays a line behind it; what is left at its end is a drop
    // that the skin's water carries on (it runs on down slowly). The host gives the skin (the nearest point to a point and its
    // normal) and lays what this gives out.
    struct TrickleLay
    {
        float from[3]{}, to[3]{};
        float r = 0;        // the line's half width (game units)
        float ml = 0;       // the end: what is left
        bool  end = false;  // the end: a drop at `to`
    };

    class Trickles
    {
    public:
        using NearFn = std::function<bool(const float p[3], float at[3], float nrm[3])>;
        void Seed(unsigned a_seed) { m_rng = a_seed ? a_seed : 1u; }
        void Clear() { m_runs.clear(); }
        // at: on the skin; side: the way it goes off to at first (unit, along the skin)
        void Start(const float at[3], const float side[3], float ml);
        void Step(float dt, const NearFn& nearest, std::vector<TrickleLay>& out);
        int Count() const { return static_cast<int>(m_runs.size()); }

    private:
        struct Run
        {
            float p[3]{}, side[3]{};
            float ml = 0, speed = 0, travelled = 0, age = 0, wob = 0, lay = 0;
            float last[3]{};
            float sm[3]{};      // where its line is laid: p smoothed
            float dir[3]{};     // the way it goes, smoothed (0: not yet)
        };
        float Rand();
        std::vector<Run> m_runs;
        unsigned m_rng = 0x6c8e9cf5u;
    };

    class Seep
    {
    public:
        void Seed(unsigned a_seed) { m_rng = a_seed ? a_seed : 1u; }
        void Clear();
        void Add(float ml);   // a climax in her (the setting's amount is the host's)
        // inserted: he is in her now; tilt: 0 .. 1 how much her opening faces down (lying on her back, less comes)
        void Step(const SeepSettings& s, bool inserted, float tilt, float dt, std::vector<SeepDrop>& out);
        float Inside() const { return m_in; }
        float Flow() const { return m_flow; }     // ml per second coming out now (smoothed)
        float Out() const { return m_out; }       // ml out since the last Clear
        bool  Busy() const { return m_in > 0.0f || m_pending > 0.0f; }
        // a wave began in the last Step (0: none; else its strength 0.5 .. 1.5): a strand may drop now
        float Kick() const { return m_kick; }
        // the wave now: seconds into it and how strong (her opening clenches, then pushes); seconds since he left (< 0: in / none)
        float WaveAge() const { return m_waveAge; }
        float WaveStrength() const { return m_waveStrength; }
        float SinceOut() const { return m_since; }

    private:
        float Rand();
        float m_in = 0, m_pending = 0, m_flow = 0, m_out = 0;
        float m_since = -1.0f;     // seconds since he left (< 0: he is in, or nothing yet)
        float m_waveWait = 2.0f, m_waveAge = 99.0f, m_waveStrength = 1.0f, m_kick = 0.0f;
        float m_nextEmit = 0.2f;
        bool  m_wasIn = false;
        unsigned m_rng = 0x2545f491u;
    };
}
