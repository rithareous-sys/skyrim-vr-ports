// SPDX-License-Identifier: GPL-3.0-or-later
#include "Seep.h"

#include <algorithm>
#include <cmath>

namespace wet
{
    float Seep::Rand()
    {
        m_rng = m_rng * 1664525u + 1013904223u;
        return static_cast<float>(m_rng >> 8) * (1.0f / 16777216.0f);
    }

    void Seep::Clear()
    {
        m_in = m_pending = m_flow = m_out = 0;
        m_since = -1.0f;
        m_waveWait = 2.0f;
        m_waveAge = 99.0f;
        m_wasIn = false;
    }

    void Seep::Add(float ml)
    {
        if (ml <= 0.0f) return;
        m_in += ml;
        if (m_since > 0.0f) m_since = 0.0f;   // (more after he left: it starts again from a gush)
    }

    void Seep::Step(const SeepSettings& s, bool inserted, float tilt, float dt, std::vector<SeepDrop>& out)
    {
        out.clear();
        m_kick = 0.0f;
        dt = std::clamp(dt, 0.0f, 0.1f);
        const bool left = m_wasIn && !inserted;
        m_wasIn = inserted;
        if (m_in <= 0.0f && m_pending <= 0.0f) {
            m_flow = 0;
            return;
        }
        // he leaves: a gob comes at once
        if (left && m_in > 0.0f) {
            const float gob = m_in * s.release;
            m_in -= gob;
            m_out += gob;
            out.push_back({ gob, (Rand() - 0.5f) * 0.6f, true, true });
            m_kick = 1.2f;
            m_since = 0.0f;
        }
        float k;
        if (inserted) {
            m_since = -1.0f;
            k = s.leakIn;
        } else {
            if (m_since < 0.0f) m_since = 0.0f;   // (it was put in with him already out)
            m_since += dt;
            k = s.slow + (s.gush - s.slow) * std::exp(-m_since / std::max(s.settle, 1.0f));
        }
        // waves: she clenches now and then and more comes for a moment; how strong and how far apart varies (a steady beat looked
        // mechanical, the user 12-02 「垂れるのが均一なタイミングすぎるので動的に」), sometimes two come close together
        m_waveWait -= dt;
        if (m_waveWait <= 0.0f) {
            m_waveAge = 0.0f;
            m_waveStrength = 0.5f + Rand();
            m_waveWait = Rand() < 0.25f ? 0.8f + 0.8f * Rand() : s.waveEvery * (0.3f + 1.4f * Rand());
            if (!inserted) m_kick = m_waveStrength;
        }
        m_waveAge += dt;
        const float wave = m_waveAge < 1.2f ? std::sin(3.14159265f * m_waveAge / 1.2f) * m_waveStrength : 0.0f;
        k *= (1.0f + s.waveGain * wave) * (0.3f + 0.7f * std::clamp(tilt, 0.0f, 1.0f));
        const float d = std::min(m_in, m_in * k * dt);
        m_in -= d;
        m_pending += d;
        if (m_in < 0.02f) { m_pending += m_in; m_in = 0.0f; }
        m_flow += (d / std::max(dt, 1e-4f) - m_flow) * std::min(1.0f, dt / 0.5f);
        // what gathered shows as a drop at the opening (a little more or less each time)
        if (m_pending >= m_nextEmit || (m_in <= 0.0f && m_pending > 0.0f)) {
            // (some run off along her skin, more in a wave)
            const bool run = !inserted && Rand() < s.trickleShare * (1.0f + std::min(wave, 1.0f));
            if (m_pending >= 0.03f) out.push_back({ m_pending, (Rand() - 0.5f) * 1.6f, false, run });
            m_out += m_pending;
            m_pending = 0.0f;
            m_nextEmit = s.emitMl * (0.6f + 0.8f * Rand());
        }
        if (m_in <= 0.0f && m_pending <= 0.0f) m_flow = 0;
    }

    float Trickles::Rand()
    {
        m_rng = m_rng * 1664525u + 1013904223u;
        return static_cast<float>(m_rng >> 8) * (1.0f / 16777216.0f);
    }

    void Trickles::Start(const float at[3], const float side[3], float ml)
    {
        if (ml <= 0.0f || m_runs.size() >= 24) return;
        Run r;
        for (int c = 0; c < 3; ++c) { r.p[c] = at[c]; r.last[c] = at[c]; r.sm[c] = at[c]; r.side[c] = side[c]; }
        r.ml = ml;
        r.speed = 2.5f + 3.0f * Rand();   // units / s at first (it is thick: slower than water)
        r.wob = Rand() * 6.283f;
        m_runs.push_back(r);
    }

    void Trickles::Step(float dt, const NearFn& nearest, std::vector<TrickleLay>& out)
    {
        out.clear();
        dt = std::clamp(dt, 0.0f, 0.1f);
        for (auto& r : m_runs) {
            r.age += dt;
            float at[3], n[3];
            if (!nearest(r.p, at, n)) { r.ml = -1.0f; continue; }
            // the way: down along the skin; off to its side at first (off the opening onto her inner thigh), wandering a little
            const float firstSide = std::max(0.0f, 1.0f - r.travelled / 5.0f);
            float g[3]{ 0.0f, 0.0f, -1.0f };
            float d[3];
            const float wob = 0.35f * std::sin(r.wob + r.travelled * 0.9f);
            for (int c = 0; c < 3; ++c) d[c] = g[c] + r.side[c] * (2.0f * firstSide + wob);
            const float dn = d[0] * n[0] + d[1] * n[1] + d[2] * n[2];
            for (int c = 0; c < 3; ++c) d[c] -= n[c] * dn;
            float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            if (len < 1e-3f) { r.ml = -1.0f; continue; }
            // (the way turns smoothly: each skin vertex's plane gave it a slightly different way, and the line zigzagged)
            {
                const bool first = r.dir[0] == 0.0f && r.dir[1] == 0.0f && r.dir[2] == 0.0f;
                const float k = first ? 1.0f : std::min(1.0f, dt * 5.0f);
                for (int c = 0; c < 3; ++c) r.dir[c] += (d[c] / len - r.dir[c]) * k;
                const float dl = std::sqrt(r.dir[0] * r.dir[0] + r.dir[1] * r.dir[1] + r.dir[2] * r.dir[2]);
                const float dd = (r.dir[0] * n[0] + r.dir[1] * n[1] + r.dir[2] * n[2]);
                for (int c = 0; c < 3; ++c) d[c] = r.dir[c] / std::max(dl, 1e-4f) - n[c] * dd / std::max(dl, 1e-4f);
                len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                if (len < 1e-3f) { r.ml = -1.0f; continue; }
            }
            // slower as it thins and where the skin is less steep (its head thickens and stops)
            const float steep = std::sqrt(std::max(0.0f, 1.0f - n[2] * n[2]));
            const float sp = r.speed * std::min(1.0f, r.ml / 0.15f + 0.2f) * (0.35f + 0.65f * std::max(steep, firstSide));
            const float ds = sp * dt;
            float q[3];
            for (int c = 0; c < 3; ++c) q[c] = at[c] + d[c] / len * ds;
            float qa[3], qn[3];
            if (!nearest(q, qa, qn)) { r.ml = -1.0f; continue; }
            // (how far it really went: where the skin turns away it may not get on)
            const float mv[3]{ qa[0] - r.p[0], qa[1] - r.p[1], qa[2] - r.p[2] };
            const float moved = std::sqrt(mv[0] * mv[0] + mv[1] * mv[1] + mv[2] * mv[2]);
            for (int c = 0; c < 3; ++c) r.p[c] = qa[c];
            r.travelled += moved;
            r.ml -= moved * 0.014f;   // what the line takes (ml per unit)
            r.speed *= std::exp(-0.12f * dt);
            r.lay += moved;
            // the line follows a smoothed copy of its head (no steps where the skin's planes meet), a short piece at a time
            for (int c = 0; c < 3; ++c) r.sm[c] += (r.p[c] - r.sm[c]) * std::min(1.0f, dt * 10.0f);
            if (r.lay > 0.15f) {
                TrickleLay l;
                for (int c = 0; c < 3; ++c) { l.from[c] = r.last[c]; l.to[c] = r.sm[c]; r.last[c] = r.sm[c]; }
                // (thinner as it runs out, and a little uneven along its way: an even ribbon looked like tape)
                l.r = (0.08f + 0.12f * std::cbrt(std::max(r.ml, 0.0f))) * (0.8f + 0.35f * std::sin(r.travelled * 1.3f + r.wob));
                out.push_back(l);
                r.lay = 0.0f;
            }
            // it ends: thinned out, stopped, or under the body where it would drip off
            const bool under = r.travelled > 6.0f && n[2] < -0.75f;
            const bool stuck = r.age > 2.0f && r.travelled < r.age * 0.15f;
            if (r.ml < 0.03f || sp < 0.15f || under || stuck || r.travelled > 25.0f || r.age > 20.0f) {
                TrickleLay l;
                for (int c = 0; c < 3; ++c) { l.from[c] = r.last[c]; l.to[c] = r.sm[c]; }
                l.r = 0.08f + 0.12f * std::cbrt(std::max(r.ml, 0.0f));
                l.ml = std::max(r.ml, 0.0f);
                l.end = true;
                out.push_back(l);
                r.ml = -1.0f;
            }
        }
        m_runs.erase(std::remove_if(m_runs.begin(), m_runs.end(), [](const Run& r) { return r.ml < 0.0f; }), m_runs.end());
    }
}
