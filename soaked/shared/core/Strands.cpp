// SPDX-License-Identifier: GPL-3.0-or-later
#include "Strands.h"

#include <algorithm>
#include <cmath>

namespace wet
{
    namespace
    {
        constexpr float kGravity = 686.0f;   // 9.8 m/s^2 in game units (70 per metre)
        constexpr float kSub = 1.0f / 240.0f;
        constexpr int   kIter = 8;           // constraint passes per substep
        float Smooth(float a, float b, float x)
        {
            const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
            return t * t * (3 - 2 * t);
        }
        float Dist(const std::array<float, 3>& a, const std::array<float, 3>& b)
        {
            const float d[3]{ b[0] - a[0], b[1] - a[1], b[2] - a[2] };
            return std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        }
        void Norm3(float v[3])
        {
            const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
            if (l > 1e-6f) { v[0] /= l; v[1] /= l; v[2] /= l; }
        }
        void Cross3(const float a[3], const float b[3], float o[3])
        {
            o[0] = a[1] * b[2] - a[2] * b[1];
            o[1] = a[2] * b[0] - a[0] * b[2];
            o[2] = a[0] * b[1] - a[1] * b[0];
        }
        // a leg's own frame: its axis, and two directions round it
        void LegFrame(const Strands::Capsule& c, float ax[3], float u[3], float v[3])
        {
            for (int k = 0; k < 3; ++k) ax[k] = c.b[k] - c.a[k];
            Norm3(ax);
            const float ref[3]{ std::fabs(ax[2]) < 0.9f ? 0.0f : 1.0f, 0.0f, std::fabs(ax[2]) < 0.9f ? 1.0f : 0.0f };
            Cross3(ax, ref, u);
            Norm3(u);
            Cross3(ax, u, v);
        }
    }

    float Strands::Rand()
    {
        m_rng ^= m_rng << 13;
        m_rng ^= m_rng >> 17;
        m_rng ^= m_rng << 5;
        return (m_rng & 0xffffff) / 16777216.0f;
    }

    void Strands::Shift(float dx, float dy, float dz)
    {
        const float d[3]{ dx, dy, dz };
        for (auto& it : m_items) {
            for (int i = 0; i < kNodes; ++i) {
                for (int k = 0; k < 3; ++k) { it.p[i][k] += d[k]; it.q[i][k] += d[k]; }
            }
        }
        for (int k = 0; k < 3; ++k) m_lastAnchor[k] += d[k];
    }

    void Strands::LegPoint(const Capsule& c, const Item& it, float out[3], float n[3]) const
    {
        float ax[3], u[3], v[3];
        LegFrame(c, ax, u, v);
        for (int k = 0; k < 3; ++k) {
            n[k] = u[k] * it.legU + v[k] * it.legV;
        }
        Norm3(n);
        for (int k = 0; k < 3; ++k) {
            out[k] = c.a[k] + (c.b[k] - c.a[k]) * it.legT + n[k] * (c.r + it.r * 0.15f);
        }
    }

    // one substep of a hanging strand: Verlet nodes, the anchor pinned, the drop heavy, the strand as long as its rest length
    void Strands::StepHang(Item& it, const float a[3], float dt)
    {
        const int n = it.nodes;
        if (it.phase == Phase::Hang) {
            // the drop fills up, the strand creeps longer (faster as it gets heavier and longer)
            it.r += (it.rTarget - it.r) * std::min(1.0f, dt / 1.2f);
            const float heavy = (it.r / 0.18f) * (it.r / 0.18f);
            it.rest += dt * 0.9f * heavy * (1.0f + 0.35f * it.rest) * m_creep * it.creepMul;
        }
        const float damp = std::exp(-1.2f * dt);
        for (int i = 1; i < n; ++i) {
            auto& p = it.p[i];
            auto& q = it.q[i];
            for (int k = 0; k < 3; ++k) {
                const float v = (p[k] - q[k]) * damp;
                q[k] = p[k];
                p[k] += v + (k == 2 ? -kGravity * dt * dt : 0.0f);
            }
        }
        for (int k = 0; k < 3; ++k) it.p[0][k] = a[k];
        // constraints: each piece as long as its share of the rest length (it does not stretch: it creeps); the drop is heavy
        const float seg = it.rest / static_cast<float>(std::max(n - 1, 1));
        for (int pass = 0; pass < kIter; ++pass) {
            for (int i = 0; i + 1 < n; ++i) {
                auto& p0 = it.p[i];
                auto& p1 = it.p[i + 1];
                const float d[3]{ p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2] };
                const float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                if (len < 1e-6f || len <= seg) continue;   // (a strand pulls, it does not push)
                const float w0 = i == 0 ? 0.0f : 1.0f;
                const float w1 = (it.phase == Phase::Hang && i + 1 == n - 1) ? 0.15f : 1.0f;   // the drop: heavy
                const float corr = (len - seg) / len / (w0 + w1);
                for (int k = 0; k < 3; ++k) {
                    p0[k] += d[k] * corr * w0;
                    p1[k] -= d[k] * corr * w1;
                }
            }
        }
    }

    // it snaps in the middle: the upper part goes back to the anchor, the drop falls, a tiny droplet is left where it broke
    void Strands::Snap(Item& it, const float a[3])
    {
        ++m_snapped;
        const int mid = (kNodes * 3) / 4;   // (at the pinch above the drop)
        Item drop;
        drop.phase = Phase::Fall;
        drop.p[0] = it.p[kNodes - 1];
        drop.q[0] = it.q[kNodes - 1];
        drop.p[1] = it.p[kNodes - 2];   // (where its tail points to, for the drawing)
        drop.r = it.r;
        drop.white = it.white;
        Item bit;
        bit.phase = Phase::Fall;
        bit.p[0] = it.p[mid];
        bit.q[0] = it.q[mid];
        bit.p[1] = it.p[mid - 1];
        bit.r = 0.03f + 0.02f * Rand();
        bit.white = it.white;
        // the upper part goes back (its rest length shrinks fast; its nodes follow the anchor)
        it.phase = Phase::Back;
        it.nodes = mid + 1;
        it.rest = Dist(it.p[0], it.p[mid]);
        for (int k = 0; k < 3; ++k) it.p[0][k] = a[k];
        if (static_cast<int>(m_items.size()) < kMax) m_items.push_back(drop);
        if (static_cast<int>(m_items.size()) < kMax) m_items.push_back(bit);
    }

    void Strands::Step(const Input& in, float dtAll)
    {
        dtAll = std::clamp(dtAll, 0.0f, 0.1f);
        m_landed.clear();
        m_legs = in.legs;
        m_creep = std::clamp(in.creep, 0.05f, 2.0f);
        m_legCount = std::clamp(in.legCount, 0, static_cast<int>(m_legs.size()));
        // a new one: a few times a minute at most, from a fair amount of slick up (rarely at first; from 0.25, the user 11-30: test 30's
        // scene only reached 0.45, where the old start was, and showed none)
        const float wantSlick = in.on ? in.rate * 0.05f * Smooth(0.25f, 1.0f, in.slick) : 0.0f;
        // (C3: while the white liquid seeps out of her, more strands, most of them white; about every 3 s at a full flow)
        const float milk = std::clamp(in.milk, 0.0f, 1.0f);
        const float wantMilk = in.on ? in.milkRate * 0.15f * milk : 0.0f;
        // (a wave: one drops now, more likely the stronger it is; the user 12-02 「垂れるのが均一なタイミングすぎるので動的に」)
        if (in.on && in.milkRate > 0.0f && in.milkKick > 0.0f && Rand() < std::min(1.0f, 0.75f * in.milkKick * in.milkRate)) m_wait = 0.0f;
        const float want = wantSlick + wantMilk;
        if (m_wait < 0.0f) {
            m_wait = 2.0f + 6.0f * Rand();
        }
        if (want > 0.0f) {
            m_wait -= dtAll;
            const int most = (in.rate > 4.0f ? 3 : in.rate > 1.5f ? 2 : 1) + (wantMilk > 0.01f ? 1 : 0);
            if (m_wait <= 0.0f && Hanging() < most && static_cast<int>(m_items.size()) + 3 <= kMax) {
                Item it;
                it.offAlong = (Rand() - 0.5f) * 1.6f;    // along the slit
                it.offAcross = (Rand() - 0.5f) * 0.3f;   // across it: hardly
                for (int k = 0; k < 3; ++k) it.off[k] = in.slitAlong[k] * it.offAlong + in.slitAcross[k] * it.offAcross;
                for (int i = 0; i < kNodes; ++i) {
                    for (int k = 0; k < 3; ++k) it.p[i][k] = in.anchor[k] + it.off[k];
                    it.p[i][2] -= 0.3f * static_cast<float>(i) / (kNodes - 1);
                    it.q[i] = it.p[i];
                }
                it.limit = 2.4f + 3.0f * Rand() * (0.6f + 0.4f * in.slick);   // (it snaps a little sooner: the user, 11-30)
                it.rTarget = 0.13f + 0.09f * Rand();
                it.r0 = 0.045f + 0.025f * Rand();
                it.white = Rand() * want < wantMilk || (in.milkKick > 0.0f && wantMilk > 0.0f);
                if (!it.white) {
                    // (the slick too: some let go soon, some hang long; each creeps at its own pace)
                    const float kind = Rand();
                    it.limit = kind < 0.25f ? 1.2f + 1.0f * Rand() : (kind < 0.8f ? 2.4f + 3.0f * Rand() * (0.6f + 0.4f * in.slick) : 5.0f + 2.5f * Rand());
                    it.creepMul = 0.5f + 1.4f * Rand() * Rand();
                }
                if (it.white) {
                    // (the white liquid: a heavier drop on a thicker strand; some let go almost at once, some hang and stretch long)
                    it.rTarget = 0.16f + 0.16f * Rand();
                    it.r0 = 0.075f + 0.05f * Rand();
                    const float kind = Rand();
                    it.limit = kind < 0.3f ? 0.8f + 0.8f * Rand() : (kind < 0.8f ? 2.0f + 2.0f * Rand() : 4.0f + 2.5f * Rand());
                    it.creepMul = 0.4f + 1.6f * Rand() * Rand() + (in.milkKick > 0.0f ? 0.8f * in.milkKick : 0.0f);
                }
                m_items.push_back(it);
                // the next: about 1 / want seconds (20 s at rate 1 and full slick), never sooner than 4 s. While the white liquid seeps
                // the gaps are random (long and short ones; the waves add more)
                // (the slick: random gaps too, about as many as before; now and then two come close together)
                if (wantMilk > 0.01f) m_wait = std::max(1.0f, -std::log(std::max(1.0f - Rand(), 1e-3f)) / want);
                else m_wait = Rand() < 0.2f ? 1.5f + 1.5f * Rand() : std::max(2.0f, -std::log(std::max(1.0f - Rand(), 1e-3f)) / want);
            }
        }

        // each strand hangs from its own point on the slit, which turns with the body
        for (auto& it : m_items) {
            for (int k = 0; k < 3; ++k) it.off[k] = in.slitAlong[k] * it.offAlong + in.slitAcross[k] * it.offAcross;
        }
        float left = dtAll;
        while (left > 1e-6f) {
            const float dt = std::min(left, kSub);
            left -= dt;
            const std::size_t count = m_items.size();   // (Snap adds items: they start next substep)
            for (std::size_t idx = 0; idx < count && idx < m_items.size(); ++idx) {
                Item& it = m_items[idx];
                it.age += dt;
                float a[3];
                for (int k = 0; k < 3; ++k) a[k] = in.anchor[k] + it.off[k];
                if (it.phase == Phase::Hang) {
                    StepHang(it, a, dt);
                    if (it.rest > it.limit) {
                        Snap(it, a);
                        break;   // (the vector may have grown and moved: the next substep takes them all)
                    }
                } else if (it.phase == Phase::Back) {
                    // the broken end springs back up: the rest length goes quickly, the nodes follow
                    it.rest = std::max(0.0f, it.rest - dt * (6.0f + 8.0f * it.rest));
                    StepHang(it, a, dt);
                } else if (it.phase == Phase::Fall) {
                    auto& p = it.p[0];
                    auto& q = it.q[0];
                    for (int k = 0; k < 3; ++k) {
                        const float v = (p[k] - q[k]) * std::exp(-0.2f * dt);
                        q[k] = p[k];
                        p[k] += v + (k == 2 ? -kGravity * dt * dt : 0.0f);
                    }
                    // its tail trails behind it
                    for (int k = 0; k < 3; ++k) it.p[1][k] += (p[k] + (q[k] - p[k]) * 3.0f - it.p[1][k]) * std::min(1.0f, dt * 30.0f);
                    // it meets a leg: it sticks there
                    for (int l = 0; l < m_legCount; ++l) {
                        const Capsule& c = m_legs[l];
                        const float ab[3]{ c.b[0] - c.a[0], c.b[1] - c.a[1], c.b[2] - c.a[2] };
                        const float ap[3]{ p[0] - c.a[0], p[1] - c.a[1], p[2] - c.a[2] };
                        const float L2 = ab[0] * ab[0] + ab[1] * ab[1] + ab[2] * ab[2];
                        if (L2 < 1e-4f) continue;
                        const float t = std::clamp((ap[0] * ab[0] + ap[1] * ab[1] + ap[2] * ab[2]) / L2, 0.0f, 1.0f);
                        float rad[3]{ ap[0] - ab[0] * t, ap[1] - ab[1] * t, ap[2] - ab[2] * t };
                        const float dist = std::sqrt(rad[0] * rad[0] + rad[1] * rad[1] + rad[2] * rad[2]);
                        if (dist < c.r + it.r * 0.5f && t > 0.02f && t < 0.98f) {
                            float ax[3], u[3], v[3];
                            LegFrame(c, ax, u, v);
                            Norm3(rad);
                            it.phase = Phase::OnLeg;
                            it.leg = l;
                            it.legT = t;
                            it.legU = rad[0] * u[0] + rad[1] * u[1] + rad[2] * u[2];
                            it.legV = rad[0] * v[0] + rad[1] * v[1] + rad[2] * v[2];
                            it.stuck = 0;
                            it.r *= 1.2f;   // (it spreads a little as it lands)
                            if (it.white) {
                                m_landed.push_back({ { p[0], p[1], p[2] }, it.r });
                                it.r = 0.0f;   // (gone: the host lays it on the skin)
                            }
                            break;
                        }
                    }
                    // it reaches the ground: a flat bead there
                    if (it.phase == Phase::Fall && p[2] < in.floorZ + it.r * 0.3f) {
                        it.phase = Phase::OnGround;
                        p[2] = in.floorZ + it.r * 0.3f;
                        it.q[0] = p;
                        it.stuck = 0;
                        it.r *= 1.5f;   // (it splats out)
                    }
                } else if (it.phase == Phase::OnLeg) {
                    // it creeps down the leg (slowly: the slick is thick) and thins away as it leaves a film behind
                    it.stuck += dt;
                    if (it.leg >= m_legCount) { it.r = 0; continue; }
                    const Capsule& c = m_legs[it.leg];
                    const float ab[3]{ c.b[0] - c.a[0], c.b[1] - c.a[1], c.b[2] - c.a[2] };
                    const float L = std::max(std::sqrt(ab[0] * ab[0] + ab[1] * ab[1] + ab[2] * ab[2]), 1e-3f);
                    const float downness = -ab[2] / L;   // 1: the leg goes straight down from a to b
                    it.legT = std::clamp(it.legT + dt * 0.8f * std::max(downness, 0.0f) * (it.r / 0.15f) / L, 0.0f, 1.0f);
                    it.r = std::max(0.0f, it.r - dt * it.r * 0.12f);
                    float pos[3], n[3];
                    LegPoint(c, it, pos, n);
                    it.q[0] = it.p[0];
                    for (int k = 0; k < 3; ++k) { it.p[0][k] = pos[k]; it.p[1][k] = pos[k] + n[k]; }
                } else {
                    // on the ground: it dries
                    it.stuck += dt;
                    it.r = std::max(0.0f, it.r - dt * it.r * 0.08f);
                    it.q[0] = it.p[0];
                    it.p[1] = it.p[0];
                    it.p[1][2] += 1.0f;
                }
            }
        }
        // gone: long fallen, gone back, dried
        m_items.erase(std::remove_if(m_items.begin(), m_items.end(), [&](const Item& it) {
            if (it.phase == Phase::Fall) return it.age > 30.0f;
            if (it.phase == Phase::Back) return it.rest < 0.04f;
            if (it.phase == Phase::OnLeg) return it.r < 0.03f || it.legT >= 0.999f || it.stuck > 25.0f;
            if (it.phase == Phase::OnGround) return it.r < 0.03f || it.stuck > 30.0f;
            return false;
        }), m_items.end());
        if (!in.on) {
            // switched off: what hangs lets go
            for (auto& it : m_items) {
                if (it.phase == Phase::Hang) {
                    float a[3]{ in.anchor[0] + it.off[0], in.anchor[1] + it.off[1], in.anchor[2] + it.off[2] };
                    Snap(it, a);
                    break;
                }
            }
        }
        m_lastAnchor[0] = in.anchor[0];
        m_lastAnchor[1] = in.anchor[1];
        m_lastAnchor[2] = in.anchor[2];
    }

    // a strand's radius at node i: thickest at the anchor and above the drop, thinnest in the middle; thinner as it stretches; a pinch
    // just above the drop as it nears its limit, and beads along the thread just before it breaks
    float Strands::NodeRadius(const Item& it, int i, float neck, float stretch, float dropR) const
    {
        const float u = static_cast<float>(i) / static_cast<float>(kNodes - 1);
        // (drawn round as one body the old flare at the anchor, 1.9 x, read as a ball stuck under her: a small fillet now)
        const float profile = 1.0f + 0.45f * (1.0f - Smooth(0.0f, 0.2f, u)) + 0.3f * Smooth(0.7f, 1.0f, u);
        const float pinch = (u - 0.74f) / 0.13f;
        const float mid = 1.0f - 0.75f * neck * std::exp(-pinch * pinch);
        float r = std::max(0.012f, it.r0 * stretch * profile * mid);
        if (it.phase == Phase::Hang) {
            const float bead = Smooth(0.72f, 0.98f, it.rest / it.limit);
            if (bead > 0.0f && u > 0.2f && u < 0.68f) r *= 1.0f + bead * 0.3f * std::sin((u - 0.2f) / 0.48f * 3.14159265f * 3.0f);
        }
        if (it.white) {
            r *= 1.0f + 0.06f * std::sin(static_cast<float>(i) * 2.1f + it.offAlong * 7.0f);
            if (it.phase == Phase::Hang) r = std::max(r, dropR * 0.3f * Smooth(0.8f, 1.0f, u));
        }
        return r;
    }

    bool FinishChain(StrandChain& c, int n)
    {
        c.count = static_cast<float>(n);
        float lo[3]{ 1e9f, 1e9f, 1e9f }, hi[3]{ -1e9f, -1e9f, -1e9f }, rmax = 0;
        for (int i = 0; i < n; ++i) {
            for (int k = 0; k < 3; ++k) { lo[k] = std::min(lo[k], c.node[i][k]); hi[k] = std::max(hi[k], c.node[i][k]); }
            rmax = std::max(rmax, c.node[i][3]);
        }
        float d2 = 0;
        for (int k = 0; k < 3; ++k) { c.center[k] = (lo[k] + hi[k]) * 0.5f; d2 += (hi[k] - lo[k]) * (hi[k] - lo[k]); }
        c.bound = std::sqrt(d2) * 0.5f + rmax * 1.2f + 0.05f;
        return n >= 2 && rmax > 0.005f;
    }

    void Strands::FillChains(std::vector<StrandChain>& out, bool whiteOnly) const
    {
        out.clear();
        const float inv = 1.0f / kSub;
        for (const auto& it : m_items) {
            if (whiteOnly && !it.white) continue;
            StrandChain c{};
            int n = 0;
            auto add = [&](const float* p, float r) {
                if (n >= 12) return;
                c.node[n][0] = p[0]; c.node[n][1] = p[1]; c.node[n][2] = p[2]; c.node[n][3] = r;
                ++n;
            };
            if (it.phase == Phase::OnLeg || it.phase == Phase::OnGround) {
                // a bead sitting on a leg or the ground: a low dome (a sphere sunk into the surface, its cap above it)
                float nr[3]{ it.p[1][0] - it.p[0][0], it.p[1][1] - it.p[0][1], it.p[1][2] - it.p[0][2] };
                const float l = std::sqrt(nr[0] * nr[0] + nr[1] * nr[1] + nr[2] * nr[2]);
                if (l > 1e-4f) for (int k = 0; k < 3; ++k) nr[k] /= l;
                else { nr[0] = 0; nr[1] = 0; nr[2] = 1; }
                const float sink = it.r * 0.6f;
                const float a[3]{ it.p[0][0] - nr[0] * sink, it.p[0][1] - nr[1] * sink, it.p[0][2] - nr[2] * sink };
                // (along the leg it is a little long: it runs that way)
                const float b[3]{ a[0], a[1], a[2] - (it.phase == Phase::OnLeg ? it.r * 0.6f : 0.0f) };
                add(a, it.r);
                add(b, it.r * 0.85f);
                for (int k = 0; k < 3; ++k) c.vel[k] = (it.p[0][k] - it.q[0][k]) * 60.0f;
                c.white = it.white ? 1.0f : 0.0f;
                if (FinishChain(c, n)) out.push_back(c);
                continue;
            }
            const int last = it.phase == Phase::Fall ? 0 : it.nodes - 1;
            for (int k = 0; k < 3; ++k) c.vel[k] = (it.p[last][k] - it.q[last][k]) * inv;
            if (it.phase == Phase::Fall) {
                // a falling drop: a tear, its tail up behind it, longer the faster it goes; just torn off it rings between long and round
                const float sp = std::sqrt(c.vel[0] * c.vel[0] + c.vel[1] * c.vel[1] + c.vel[2] * c.vel[2]);
                float dir[3]{ 0.0f, 0.0f, -1.0f };
                if (sp > 1.0f) for (int k = 0; k < 3; ++k) dir[k] = c.vel[k] / sp;
                const float ring = 0.35f * std::exp(-it.age * 4.0f) * std::sin(it.age * 38.0f);
                const float len = it.r * std::max(0.5f, 0.9f + std::min(sp * 0.004f, 0.6f) * 2.0f + ring * 2.0f);
                const float tail[3]{ it.p[0][0] - dir[0] * len, it.p[0][1] - dir[1] * len, it.p[0][2] - dir[2] * len };
                add(tail, it.r * 0.3f);
                add(it.p[0].data(), it.r * (1.0f - 0.15f * ring));
            } else {
                const float stretch = std::sqrt(0.6f / std::max(it.rest, 0.6f));
                const float neck = it.phase == Phase::Hang ? Smooth(0.7f, 1.0f, it.rest / it.limit) : 0.0f;
                const float dropR = it.phase == Phase::Hang ? it.r : 0.035f + 0.02f * std::max(0.0f, 1.0f - it.rest);
                const int nn = it.nodes;
                for (int i = 0; i + 1 < nn; ++i) add(it.p[i].data(), NodeRadius(it, i, neck, stretch, dropR));
                // the drop: drawn up into a pear above it (a point above it on the thread's line, as wide as the thread meets it), longer
                // as the thread stretches toward breaking, longer for the heavier white liquid
                const float* pd = it.p[nn - 1].data();
                if (it.phase == Phase::Hang && nn >= 2) {
                    const float* pu = it.p[nn - 2].data();
                    float up[3]{ pu[0] - pd[0], pu[1] - pd[1], pu[2] - pd[2] };
                    const float l = std::sqrt(up[0] * up[0] + up[1] * up[1] + up[2] * up[2]);
                    if (l > 1e-4f) for (int k = 0; k < 3; ++k) up[k] /= l;
                    else { up[0] = 0; up[1] = 0; up[2] = 1; }
                    const float stretchNow = Smooth(0.4f, 1.0f, it.rest / it.limit);
                    const float drawn = dropR * ((it.white ? 1.0f : 0.8f) + (it.white ? 0.9f : 0.5f) * stretchNow);
                    const float neckP[3]{ pd[0] + up[0] * drawn, pd[1] + up[1] * drawn, pd[2] + up[2] * drawn };
                    add(neckP, std::max(NodeRadius(it, nn - 2, neck, stretch, dropR), dropR * 0.32f));
                }
                add(pd, dropR);
            }
            c.white = it.white ? 1.0f : 0.0f;
            if (FinishChain(c, n)) out.push_back(c);
        }
    }

    void Strands::Fill(std::vector<StrandDraw>& out, bool beadsOnly, bool clearOnly) const
    {
        out.clear();
        const float inv = 1.0f / kSub;   // (Verlet: a step's move is the speed x the substep)
        for (const auto& it : m_items) {
            if (beadsOnly && it.phase != Phase::OnLeg && it.phase != Phase::OnGround) continue;
            if (clearOnly && it.white) continue;
            if (it.phase == Phase::Fall || it.phase == Phase::OnLeg || it.phase == Phase::OnGround) {
                StrandDraw d{};
                for (int k = 0; k < 3; ++k) { d.b[k] = it.p[0][k]; d.a[k] = it.p[1][k]; d.vb[k] = (it.p[0][k] - it.q[0][k]) * (it.phase == Phase::Fall ? inv : 60.0f); }
                d.rb = it.r;
                d.kind = (it.phase == Phase::Fall ? 1.0f : 2.0f) + (it.white ? 8.0f : 0.0f);
                if (it.phase == Phase::Fall) {
                    const float sp = std::sqrt(d.vb[0] * d.vb[0] + d.vb[1] * d.vb[1] + d.vb[2] * d.vb[2]);
                    // it trails longer as it speeds up and wobbles as it falls (just torn off, it rings between long and round)
                    const float ring = 0.35f * std::exp(-it.age * 4.0f) * std::sin(it.age * 38.0f);
                    d.ra = std::max(0.7f, 1.0f + std::min(sp * 0.004f, 0.6f) + ring);
                }
                out.push_back(d);
                continue;
            }
            const int n = it.nodes;
            // the strand: thickest at the anchor and above the drop, thinnest in the middle; thinner as it stretches; necking
            // in the middle as it nears its limit
            const float stretch = std::sqrt(0.6f / std::max(it.rest, 0.6f));
            const float neck = it.phase == Phase::Hang ? Smooth(0.7f, 1.0f, it.rest / it.limit) : 0.0f;
            const float dropR = it.phase == Phase::Hang ? it.r : 0.035f + 0.02f * std::max(0.0f, 1.0f - it.rest);
            auto radiusAt = [&](int i) { return NodeRadius(it, i, neck, stretch, dropR); };
            for (int i = 0; i + 1 < n; ++i) {
                StrandDraw d{};
                for (int k = 0; k < 3; ++k) {
                    d.a[k] = it.p[i][k];
                    d.b[k] = it.p[i + 1][k];
                    d.vb[k] = (it.p[i + 1][k] - it.q[i + 1][k]) * inv;
                }
                d.ra = radiusAt(i);
                d.rb = radiusAt(i + 1);
                if (i + 2 == n) d.rb = std::max(d.rb, dropR * 0.35f);   // the neck: the strand meets the drop's drawn-up top
                d.kind = it.white ? 8.0f : 0.0f;
                out.push_back(d);
            }
            // the drop at the end (Back: the bead the rest gathers into at its end)
            StrandDraw d{};
            const int last = n - 1;
            for (int k = 0; k < 3; ++k) {
                d.b[k] = it.p[last][k];
                d.a[k] = it.p[std::max(0, last - 1)][k];
                d.vb[k] = (it.p[last][k] - it.q[last][k]) * inv;
            }
            d.rb = dropR;
            // (a drop: how long its drawn-up top is for its width: a pear; longer as the thread stretches toward breaking, and longer for
            // the white liquid, which is heavier and stringier)
            {
                const float stretchNow = it.phase == Phase::Hang ? Smooth(0.4f, 1.0f, it.rest / it.limit) : 0.0f;
                d.ra = (it.white ? 1.3f : 1.12f) + (it.white ? 0.75f : 0.45f) * stretchNow;
            }
            d.kind = it.white ? 9.0f : 1.0f;
            out.push_back(d);
        }
    }

    int Strands::Hanging() const
    {
        int n = 0;
        for (const auto& it : m_items) n += it.phase == Phase::Hang ? 1 : 0;
        return n;
    }

    int Strands::Falling() const
    {
        int n = 0;
        for (const auto& it : m_items) n += it.phase == Phase::Fall ? 1 : 0;
        return n;
    }

    int Strands::Stuck() const
    {
        int n = 0;
        for (const auto& it : m_items) n += (it.phase == Phase::OnLeg || it.phase == Phase::OnGround) ? 1 : 0;
        return n;
    }
}
