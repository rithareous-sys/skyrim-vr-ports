// SPDX-License-Identifier: GPL-3.0-or-later
// Wet and Sweat: steam and breath particles (see Steam.h).
#include "Steam.h"

#include <algorithm>
#include <cmath>

namespace wet
{
    namespace
    {
        float Smooth(float e0, float e1, float x)
        {
            x = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
            return x * x * (3 - 2 * x);
        }
    }

    Steam::Steam() : m_p(kMax) {}

    float Steam::Rand()
    {
        m_rng ^= m_rng << 13;
        m_rng ^= m_rng >> 17;
        m_rng ^= m_rng << 5;
        return static_cast<float>(m_rng & 0xFFFFFF) / static_cast<float>(0x1000000);
    }

    float Steam::SizeFactor(const SteamLook& L)
    {
        const float lo = std::max(L.sizeLo, 0.05f), hi = std::max(L.sizeHi, lo);
        const float r = std::pow(Rand(), 1.6f);   // small ones more often
        return lo * std::pow(hi / lo, r);         // even on a log scale
    }

    int Steam::Slot()
    {
        // a free slot after the last one used; when all are taken, the oldest-looking of a few
        for (int i = 0; i < kMax; ++i) {
            const int s = (m_next + i) % kMax;
            if (m_p[s].life <= 0) {
                m_next = (s + 1) % kMax;
                return s;
            }
        }
        int best = m_next;
        float most = -1;
        for (int i = 0; i < 8; ++i) {
            const int s = (m_next + i) % kMax;
            const float done = m_p[s].age / std::max(m_p[s].life, 1e-3f);
            if (done > most) {
                most = done;
                best = s;
            }
        }
        m_next = (best + 1) % kMax;
        return best;
    }

    int Steam::Alive() const
    {
        int n = 0;
        for (const auto& p : m_p)
            n += p.life > 0 ? 1 : 0;
        return n;
    }

    void Steam::Clear()
    {
        for (auto& p : m_p)
            p = SteamParticle();
    }

    void Steam::Shift(const float a_d[3])
    {
        for (auto& p : m_p)
            for (int k = 0; k < 3; ++k)
                p.pos[k] -= a_d[k];
    }

    void Steam::Puff(const float a_at[3], const float a_dir[3], float a_strength, const SteamLook& L)
    {
        if (a_strength <= 0.01f)
            return;
        float d[3]{ a_dir[0], a_dir[1], a_dir[2] };
        const float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (len < 1e-4f) {
            d[0] = 0; d[1] = 1; d[2] = 0;
        } else {
            for (float& v : d) v /= len;
        }
        const int n = std::max(1, static_cast<int>(std::round(L.puffCount * (0.5f + 0.5f * a_strength))));
        for (int i = 0; i < n; ++i) {
            SteamParticle& p = m_p[Slot()];
            p = SteamParticle();
            const float speed = L.puffSpeed * (0.55f + 0.45f * a_strength) * (0.75f + 0.5f * Rand());
            for (int k = 0; k < 3; ++k) {
                p.pos[k] = a_at[k] + (Rand() - 0.5f) * 0.6f;
                p.vel[k] = d[k] * speed + (Rand() - 0.5f) * 2.0f * speed * L.puffSpread;
            }
            p.age = -L.puffDuration * (static_cast<float>(i) + Rand() * 0.5f) / static_cast<float>(n);   // one after the other
            p.life = L.puffLife + (Rand() - 0.5f) * 2.0f * L.puffLifeVar;
            const float f = SizeFactor(L);
            p.size0 = L.puffSize0 * f;
            p.size1 = L.puffSize1 * f * (0.7f + 0.3f * a_strength);
            p.size = p.size0;
            p.alpha0 = L.puffAlpha * (0.45f + 0.55f * a_strength) * std::clamp(1.0f / std::sqrt(f), 0.6f, 1.4f);   // a big one is thinner
            p.rise = L.puffRise;
            p.drag = L.puffDrag;
            p.seed = Rand();
            p.kind = 0;
            p.stretch = L.puffStretch;
        }
    }

    void Steam::Clump(const float a_at[3], const float a_out[3], float a_strength, const SteamLook& L)
    {
        if (a_strength <= 0.01f)
            return;
        float o[3]{ a_out[0], a_out[1], 0.0f };
        const float len = std::sqrt(o[0] * o[0] + o[1] * o[1]);
        if (len > 1e-4f) {
            o[0] /= len; o[1] /= len;
        }
        const int n = std::max(3, static_cast<int>(std::round(L.clumpCount * (0.6f + 0.4f * a_strength))));
        // one wisp: its particles share one wander (seed) and one rise, so the later ones follow the earlier ones' path
        const float seed = Rand();
        const float rise = L.clumpRise * (0.8f + 0.4f * Rand());
        const float life = L.clumpLife + (Rand() - 0.5f) * 2.0f * L.clumpLifeVar;
        for (int i = 0; i < n; ++i) {
            SteamParticle& p = m_p[Slot()];
            p = SteamParticle();
            for (int k = 0; k < 3; ++k)
                p.pos[k] = a_at[k] + (Rand() - 0.5f) * 2.0f * L.clumpBox;
            for (int k = 0; k < 2; ++k)
                p.vel[k] = o[k] * L.clumpOut * (0.6f + 0.4f * Rand());
            p.vel[2] = rise * 0.1f;
            p.age = -L.clumpDuration * (static_cast<float>(i) + 0.3f * Rand()) / static_cast<float>(n);
            p.life = life * (0.85f + 0.3f * Rand());
            const float f = SizeFactor(L);
            p.size0 = L.clumpSize0 * f;
            p.size1 = L.clumpSize1 * f * (0.75f + 0.25f * a_strength);
            p.size = p.size0;
            p.alpha0 = L.clumpAlpha * (0.4f + 0.6f * a_strength) * std::clamp(1.0f / std::sqrt(f), 0.6f, 1.4f);   // a big one is thinner
            p.rise = rise;
            p.drag = L.clumpDrag;
            p.seed = seed;
            p.kind = 1;
            p.stretch = L.clumpStretch;
        }
    }

    void Steam::Step(float a_dt, const float a_wind[3], const SteamLook& L)
    {
        if (a_dt <= 0)
            return;
        const float dt = std::min(a_dt, 0.1f);
        for (auto& p : m_p) {
            if (p.life <= 0)
                continue;
            p.age += dt;
            if (p.age >= p.life) {
                p = SteamParticle();
                continue;
            }
            if (p.age < 0) {
                p.alpha = 0;
                continue;   // not out yet: it waits at the mouth
            }
            const float t = p.age / p.life;
            // its own motion dies away; it takes the air's (the wind, a slow wandering) and rises as warm air does
            const float keep = std::exp(-p.drag * dt);
            const float toAir = 1.0f - std::exp(-0.9f * dt);
            const float ph = p.seed * 6.2832f, w = 0.6f + 0.8f * p.seed;
            const float wob = L.wobble * (0.3f + 1.2f * t);
            const float wander[2]{ std::sin(p.age * w + ph) * wob, std::cos(p.age * w * 0.8f + ph * 1.7f) * wob };
            for (int k = 0; k < 2; ++k) {
                p.vel[k] *= keep;
                p.vel[k] += (a_wind[k] * L.windShare + wander[k] - p.vel[k]) * toAir * 0.5f;
            }
            // (until test 25 the drag also pulled the rise toward 0: a breath settled at about a third of its rise speed and barely went
            // up. The user, test 25: 「上に立ち上っていく動きを」. Now the drag only takes away what differs from the rise, so it reaches
            // it soon, and warm air speeds up a little as it goes)
            const float lift = p.rise * Smooth(0.0f, 0.2f, t) * (0.85f + 0.3f * t);
            p.vel[2] = lift + (p.vel[2] - lift) * keep * std::exp(-1.4f * dt);
            // a flicker as it rises (the user, test 26: 「揺らぎがあるように」): the wander above is slow and smoothed away, so a
            // faster sway of two mixed waves is added straight to the position, small at the skin and wider higher up. The particles
            // of one wisp share it by their age, so the thread curls like a snake; the rise itself also surges and slows a little
            const float sw = L.sway * (0.25f + 1.0f * t);
            const float f1 = 2.2f + 1.6f * p.seed, f2 = 4.1f + 2.3f * p.seed;
            const float sway[3]{
                (std::sin(p.age * f1 + ph) + 0.55f * std::sin(p.age * f2 + ph * 2.3f)) * sw,
                (std::cos(p.age * f1 * 0.9f + ph * 1.7f) + 0.55f * std::sin(p.age * f2 * 1.1f + ph * 0.6f)) * sw,
                std::sin(p.age * 3.1f + ph * 1.3f) * 0.22f * lift
            };
            for (int k = 0; k < 3; ++k)
                p.pos[k] += (p.vel[k] + sway[k]) * dt;
            // it spreads as it goes (fast at first), appears softly and fades at the end
            p.size = p.size0 + (p.size1 - p.size0) * (1.0f - (1.0f - t) * (1.0f - t));
            const float in = Smooth(0.0f, std::max(L.fadeIn, 0.01f), t);
            const float out = 1.0f - Smooth(1.0f - std::max(L.fadeOut, 0.01f), 1.0f, t);
            p.warm = p.kind > 0.5f ? 1.0f - Smooth(0.0f, std::max(L.warmSkin, 0.01f), t) : 0.6f * (1.0f - Smooth(0.0f, std::max(L.warmBreath, 0.01f), t));
            p.fade = out;
            p.alpha = p.alpha0 * in * (0.35f + 0.65f * out) * (1.0f + 0.5f * p.warm);   // (most of the fade is the fraying, in the drawing)
        }
    }
}
