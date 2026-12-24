// SPDX-License-Identifier: GPL-3.0-or-later
// Wet and Sweat, arousal fluids: the slick that hangs from the vulva in a strand (SPEC_AROUSAL_FLUIDS.md, the player only).
// A drop gathers under the anchor and hangs on a thin strand that slowly stretches (the slick is thick: it creeps rather than
// falls). The strand is a short rope of nodes (it sways and bows as the body moves, the drop swings like a pendulum); it is
// thickest at the anchor and above the drop and thins in the middle, more as it stretches, and necks there before it snaps.
// It snaps in the middle: the upper part springs back to the anchor and gathers into a small bead there, the drop falls, and
// a tiny droplet is left where it broke. A falling drop that meets a leg sticks there and slowly creeps down it, thinning
// away; one that reaches the ground stays there as a flat bead and dries. Few by default (the user, 2026-11-28: 「控えめ、設定で
// 増やせる」); made more detailed 2026-11-30 (「雫の描写を作り込んで」「雫が垂れた場所にくっつくような描写」).
// Shared by the game plugin (stepped on the render thread every frame) and WetSim. World units (game units), +Z up.
#pragma once
#include <array>
#include <cstdint>
#include <vector>

namespace wet
{
    struct StrandDraw   // what the shader gets, 48 bytes
    {
        float a[3];   // a piece of strand: from a (radius ra) ..   (a drop: ra = how long it is for its width)
        float ra;
        float b[3];   // .. to b (radius rb). A drop (kind 1): at b, radius rb, its tail pointing to a. A bead on a surface
        float rb;     // (kind 2): at b, radius rb, flattened along the direction from b to a (the surface's normal)
        float vb[3];  // b's velocity (units / s; motion vectors)
        float kind;   // 0 a piece of strand, 1 a drop, 2 a bead stuck on a surface
    };

    // a strand and its drop as one body (WetSim draws it ray-marched: round cones between the nodes, joined smoothly, so the thread
    // is round, meets the skin in a little fillet and swells into a pear-shaped drop; drawn as flat pieces it read as a stick with a
    // ball). 240 bytes
    struct StrandChain
    {
        float node[12][4];   // xyz, w radius
        float vel[3];        // the drop's velocity (units / s; motion vectors)
        float count;         // nodes used
        float center[3];     // a sphere round all of it
        float bound;
        float white;         // 0 clear slick, 1 the white liquid hanging / falling (C3), 2 the white liquid of a spurt (C2), -1 clear water (a squirt)
        float pad[3];
    };
    // fills in a chain's bounding sphere and count from its nodes; false: nothing to draw
    bool FinishChain(StrandChain& c, int n);

    class Strands
    {
    public:
        static constexpr int kMax = 12;         // strands, drops and beads at once
        static constexpr int kNodes = 9;        // a strand's nodes, the anchor first and the drop last
        static constexpr int kMaxDraw = kMax * (kNodes + 1);

        struct Capsule   // a part of a body (from bone to bone), for a falling drop to stick to
        {
            float a[3]{}, b[3]{};
            float r = 0;
        };
        struct Input
        {
            float anchor[3]{};   // world, now
            float slick = 0;     // 0..1 (State::slick)
            float rate = 1;      // the setting: 0 none, 1 few (default) .. 3 (the test control file: up to 10)
            float creep = 1;     // how fast a hanging strand creeps longer (1; the test control file lowers it so that one hangs
                                 // longer for the camera)
            float floorZ = -1e9f;
            bool  on = true;
            float slitAlong[3]{ 0.0f, 1.0f, 0.0f };   // the slit's directions now (world): each strand hangs from a point a little
            float slitAcross[3]{ 1.0f, 0.0f, 0.0f };  // along it from the anchor, at random (the user, 11-30: 「若干ランダムに」)
            std::array<Capsule, 12> legs{};  // what a falling drop sticks to, now (same space as anchor): her thighs and calves, and
                                             // her partner's penis, thighs, calves and belly
            int   legCount = 0;
            float milk = 0;      // 0..1 how much of the white liquid comes out of her now (C3, Seep::Flow): white strands, more
            float milkRate = 1;  // the setting for those (0 none)
            float milkKick = 0;  // a wave began (Seep::Kick, its strength): a white one may drop now
        };

        void Seed(unsigned a_seed) { m_rng = a_seed ? a_seed : 1u; }
        void Clear() { m_items.clear(); m_landed.clear(); }   // (12-20 review: the landings too, or the next one gets them)
        // the positions' origin moved by (dx, dy, dz) less: everything keeps its place in the world
        void Shift(float dx, float dy, float dz);
        void Step(const Input& in, float dt);
        // everything to draw now (strands, the parts going back, drops, beads)
        // beadsOnly: only what sits on a leg or the ground; clearOnly: not the white liquid's (the game draws those as chains)
        void Fill(std::vector<StrandDraw>& out, bool beadsOnly = false, bool clearOnly = false) const;
        void FillChains(std::vector<StrandChain>& out, bool whiteOnly = false) const;   // as one smooth body each (ray-marched)
        int Hanging() const;
        int Falling() const;
        int Stuck() const;
        int Snapped() const { return m_snapped; }
        // white drops (C3) that met a leg in the last Step: the host puts them on the skin there (they are gone from here)
        struct Landing { float p[3]; float r; };
        const std::vector<Landing>& Landed() const { return m_landed; }

    private:
        enum class Phase : std::uint8_t { Hang, Back, Fall, OnLeg, OnGround };
        struct Item
        {
            Phase phase = Phase::Hang;
            std::array<std::array<float, 3>, kNodes> p{}, q{};   // nodes now and a step before (Verlet); a drop: p[0] (p[1] its tail)
            float off[3]{};           // its anchor point's offset from the anchor, now (from offAlong / offAcross and the slit)
            float offAlong = 0, offAcross = 0;   // where on the slit it hangs from (units from the anchor)
            float rest = 0.3f;        // the strand's length at rest (it creeps longer)
            float limit = 5.0f;       // where it snaps
            float r = 0.08f, rTarget = 0.2f;   // the drop
            float r0 = 0.06f;         // the strand's radius at the start
            float age = 0;
            int   nodes = kNodes;     // Back: how many are left
            // OnLeg: where on which leg (along it 0..1, round it as a direction in the leg's own frame); OnGround/OnLeg: how long
            int   leg = 0;
            float legT = 0, legU = 0, legV = 0;
            float stuck = 0;          // seconds since it stuck
            bool  white = false;      // the white liquid (C3: drawn as kind + 4)
            float creepMul = 1.0f;    // (white ones: each creeps longer at its own pace)
        };
        float Rand();
        float NodeRadius(const Item& it, int i, float neck, float stretch, float dropR) const;
        void StepHang(Item& it, const float a[3], float dt);
        void Snap(Item& it, const float a[3]);
        void LegPoint(const Capsule& c, const Item& it, float out[3], float n[3]) const;
        std::vector<Item> m_items;
        std::array<Capsule, 12> m_legs{};
        int m_legCount = 0;
        unsigned m_rng = 0x9e3779b9u;
        float m_wait = -1.0f;   // seconds to the next one (< 0: not drawn yet)
        float m_creep = 1.0f;   // Input::creep (StepHang reads it)
        int m_snapped = 0;
        float m_lastAnchor[3]{};
        std::vector<Landing> m_landed;
    };
}
