// SPDX-License-Identifier: GPL-3.0-or-later
#include "Spurts.h"

#include <algorithm>
#include <array>
#include <vector>
#include <cmath>

namespace wet
{
    namespace
    {
        constexpr float kGravity = 686.0f;   // 9.8 m/s^2 in game units (70 per metre)
        constexpr float kSub = 1.0f / 240.0f;
        constexpr float kRate = 320.0f;      // parts per second leaving the tip
        constexpr float kPi = 3.14159265f;
        float Smooth(float a, float b, float x)
        {
            const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
            return t * t * (3 - 2 * t);
        }
        float Len3(const float v[3]) { return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }
        float Dist3(const float a[3], const float b[3])
        {
            const float d[3]{ b[0] - a[0], b[1] - a[1], b[2] - a[2] };
            return Len3(d);
        }
        void Norm3(float v[3])
        {
            const float l = Len3(v);
            if (l > 1e-6f) { v[0] /= l; v[1] /= l; v[2] /= l; }
        }
        void Cross3(const float a[3], const float b[3], float o[3])
        {
            o[0] = a[1] * b[2] - a[2] * b[1];
            o[1] = a[2] * b[0] - a[0] * b[2];
            o[2] = a[0] * b[1] - a[1] * b[0];
        }
        void Set(float o[3], float x, float y, float z) { o[0] = x; o[1] = y; o[2] = z; }
    }

    float Spurts::Rand()
    {
        m_rng ^= m_rng << 13;
        m_rng ^= m_rng >> 17;
        m_rng ^= m_rng << 5;
        return (m_rng & 0xffffff) / 16777216.0f;
    }

    void Spurts::Shift(float dx, float dy, float dz)
    {
        const float d[3]{ dx, dy, dz };
        for (auto& p : m_parts) for (int k = 0; k < 3; ++k) p.p[k] += d[k];
        for (auto& b : m_beads) for (int k = 0; k < 3; ++k) b.p[k] += d[k];
        for (auto& h : m_lastHit) for (int k = 0; k < 3; ++k) h.at[k] += d[k];
        for (auto& h : m_lastFloor) for (int k = 0; k < 3; ++k) h.at[k] += d[k];
    }

    void Spurts::Fire(const SpurtSettings& s)
    {
        m_s = s;
        m_left = std::max(0, s.count);
        m_cur = -1;
        m_wait = 0;
        m_lastU = Rand() < 0.5f ? -1.0f : 1.0f;
    }

    void Spurts::Splash(const float at[3], const float nrm[3], const float vin[3], float r, int count)
    {
        const float sp = Len3(vin);
        if (sp <= 1e-3f) return;
        // (the way it came, turned back off the surface: its part along the surface goes on, a little of it comes back up)
        const float vn = vin[0] * nrm[0] + vin[1] * nrm[1] + vin[2] * nrm[2];
        for (int q = 0; q < count && static_cast<int>(m_parts.size()) < kMaxParts; ++q) {
            Part p;
            const float keep = 0.15f + 0.2f * Rand();
            for (int c = 0; c < 3; ++c) {
                const float along = vin[c] - nrm[c] * vn;
                const float rnd = (Rand() * 2 - 1) * 0.45f;
                p.v[c] = (along * 0.7f + nrm[c] * std::fabs(vn) * (0.5f + 0.5f * Rand())) * keep + rnd * sp * keep;
            }
            p.r = r * (0.5f + 0.6f * Rand());
            for (int c = 0; c < 3; ++c) p.p[c] = at[c] + nrm[c] * (p.r + 0.3f);
            p.age = m_s.hitGrace;
            p.holdFor = 0;
            p.broke = true;
            p.splash = true;
            p.spurt = 15;
            p.jet = kMaxJets - 1;
            p.seq = (m_splashSeq += 5);   // (never joined: a hit or a bead joins up to three back)
            m_parts.push_back(p);
        }
    }

    void Spurts::Step(const Input& in, float dt, std::vector<SpurtHit>& hits)
    {
        if (dt <= 0) return;
        // the tip's frame: two directions across it (the stray and the turn)
        float D[3]{ in.dir[0], in.dir[1], in.dir[2] };
        Norm3(D);
        float U[3], W[3];
        {
            float ref[3]{ 0, 0, 1 };
            if (std::fabs(D[2]) > 0.9f) Set(ref, 1, 0, 0);
            Cross3(D, ref, U);
            Norm3(U);
            Cross3(U, D, W);   // (W: "up" across the tip)
        }
        // a spurt begins
        if (m_cur < 0 && m_left > 0) {
            m_wait -= dt;
            if (m_wait <= 0) {
                m_cur = m_s.count - m_left;
                --m_left;
                m_t = 0;
                m_emit = 0;
                m_seq = 0;
                const float sp = m_s.spreadDeg * kPi / 180.0f, sw = m_s.sweepDeg * kPi / 180.0f;
                m_aim[0] = (Rand() * 2 - 1) * sp;
                m_aim[1] = (Rand() * 2 - 1) * sp;
                // the turn: mostly sideways (a tip moves side to side more than up and down: the ropes land across the body)
                const float ang = (Rand() < 0.5f ? 0.0f : kPi) + (Rand() * 2 - 1) * 0.6f;
                m_sweep[0] = std::cos(ang) * sw * (0.5f + Rand() * 0.5f);
                m_sweep[1] = std::sin(ang) * sw * (0.5f + Rand() * 0.5f);
                // the jets of a spray: spread round the aim, each tilted out by most of the fan (one stays near the middle)
                {
                    const int   nj = std::clamp(m_s.jets, 1, kMaxJets);
                    const float fan = m_s.fanDeg * kPi / 180.0f, turn = Rand() * 2.0f * kPi;
                    for (int j = 0; j < nj; ++j) {
                        const float ang = turn + 2.0f * kPi * (static_cast<float>(j) + 0.35f * (Rand() - 0.5f)) / static_cast<float>(std::max(nj - 1, 1));
                        const float tilt = (nj > 1 && j == 0) ? fan * 0.15f * Rand() : fan * (0.55f + 0.45f * Rand());
                        m_jet[j][0] = std::cos(ang) * tilt;
                        m_jet[j][1] = std::sin(ang) * tilt * m_s.fanFlat;
                        m_jetSeq[j] = 0;
                        // its size: mostly thin, now and then thick; one jet (at random) is the main gush
                        const float v = std::clamp(m_s.jetVary, 0.0f, 1.0f);
                        const float pick = 0.3f + 1.0f * Rand() * Rand();   // (the user 12-05: 「細い筋がたくさん」: mostly thin)
                        m_jetR[j] = 1.0f + v * (pick - 1.0f);
                        m_jetW[j][0] = 14.0f + 16.0f * Rand();
                        m_jetW[j][1] = Rand() * 2.0f * kPi;
                        m_jetW[j][2] = 35.0f + 40.0f * Rand();
                        m_jetW[j][3] = Rand() * 2.0f * kPi;
                    }
                    if (m_s.jetVary > 0.0f && nj > 1) {
                        const int main = static_cast<int>(Rand() * static_cast<float>(nj)) % nj;
                        m_jetR[main] = 1.0f + std::clamp(m_s.jetVary, 0.0f, 1.0f) * (1.4f + 0.4f * Rand() - 1.0f);
                    }
                    for (int j = 0; j < nj; ++j) m_jetS[j] = 0.75f + 0.3f * std::sqrt(std::max(m_jetR[j], 0.0f));   // (a thick jet carries further)
                    // when each jet starts and how long it runs (jetStagger 0: all at once, for the spurt's length). The thick jets
                    // tend to lead (the gush opens, then the thin ones join), each runs 70..100% of the length
                    const float stg = nj > 1 ? std::clamp(m_s.jetStagger, 0.0f, 0.5f) : 0.0f;
                    m_runLen = m_s.length;
                    for (int j = 0; j < kMaxJets; ++j) {
                        m_jetT0[j] = 0.0f;
                        m_jetLen[j] = m_s.length;
                        if (stg > 0.0f && j < nj) {
                            const float lead = std::clamp(m_jetR[j] - 0.3f, 0.0f, 1.0f);   // (0 the thinnest, 1 a thick one)
                            m_jetT0[j] = stg * Rand() * (1.0f - 0.7f * lead);
                            m_jetLen[j] = m_s.length * (0.7f + 0.3f * Rand());
                            m_runLen = std::max(m_runLen, m_jetT0[j] + m_jetLen[j]);
                        }
                    }
                }
                // globs or a rope (the first is always a rope)
                {
                    const float late = m_s.count > 1 ? static_cast<float>(m_cur) / static_cast<float>(m_s.count - 1) : 0.0f;
                    m_glob = !m_s.water && m_cur > 1 && Rand() < m_s.globShare * (0.6f + 0.8f * late);
                    m_globs = 2 + static_cast<int>(Rand() * 2.0f);
                    m_globsOut = 0;
                    const int nk = m_s.water ? 0 : static_cast<int>(Rand() * static_cast<float>(m_s.knots + 1));
                    for (int q = 0; q < 3; ++q) m_knot[q] = q < nk ? 0.15f + Rand() * 0.6f : -1.0f;
                }
                for (int j = 0; j < kMaxJets; ++j) {
                    m_lastHit[LastIndex(m_cur, j)] = LastHit{};
                    m_lastFloor[LastIndex(m_cur, j)] = LastHit{};
                }
            }
        }
        // parts leave the tip (each one carried forward by the time it has been out within this step, so they are spread along
        // the stream and not bunched at the tip)
        if (m_cur >= 0) {
            const float k = static_cast<float>(m_cur);
            // (laterFlow, 12-06: 「一回めは今くらいに吹き出して、2回め以降はかなり控えめに」: the spurts after the first give this
            // share of the first one's flow, and leave a little slower too)
            const float later = m_cur > 0 ? std::clamp(m_s.laterFlow, 0.05f, 1.0f) : 1.0f;
            const float spd0 = m_s.speed * std::pow(m_s.speedFall, k) * (0.6f + 0.4f * later);
            const float r0 = m_s.radius * std::pow(m_s.sizeFall, k);
            // (every jet a stream of its own; past 10 jets each gets fewer parts, further apart: many thin jets stay within the parts)
            const float nJets = static_cast<float>(std::clamp(m_s.jets, 1, kMaxJets));
            m_emit += dt * kRate * nJets * std::clamp(10.0f / nJets, 0.4f, 1.0f) * std::clamp(m_s.flow, 0.1f, 5.0f) * later;
            int n = static_cast<int>(m_emit);
            m_emit -= static_cast<float>(n);
            // globs: a few thick lumps over the spurt's time, each on its own (no rope between them), slower than a rope
            while (m_glob && m_globsOut < m_globs && static_cast<float>(m_globsOut) / static_cast<float>(m_globs) * m_s.length <= m_t + dt &&
                   static_cast<int>(m_parts.size()) < kMaxParts) {
                const float f = static_cast<float>(m_globsOut) / static_cast<float>(m_globs);
                const float tEmit = f * m_s.length;
                const float outFor = std::max(0.0f, m_t + dt - tEmit);
                const float spd = spd0 * (0.85f - 0.25f * f) * (0.95f + 0.1f * Rand());
                const float a0 = m_aim[0] + m_sweep[0] * (f - 0.5f), a1 = m_aim[1] + m_sweep[1] * (f - 0.5f);
                float d[3];
                for (int c = 0; c < 3; ++c) d[c] = D[c] + U[c] * std::tan(a0) + W[c] * std::tan(a1);
                Norm3(d);
                Part p;
                for (int c = 0; c < 3; ++c) {
                    p.v[c] = d[c] * spd + in.tipVel[c];
                    p.p[c] = in.tip[c] + p.v[c] * outFor;
                }
                p.v[2] -= kGravity * outFor;
                p.r = r0 * (1.8f + Rand() * 0.8f) * (1.0f - 0.3f * f);
                p.lump = p.r;
                p.spurt = m_cur;
                p.seq = m_seq;
                m_seq += 3;   // (never joined to each other)
                p.holdFor = 0;
                m_parts.push_back(p);
                ++m_globsOut;
            }
            if (m_glob) n = 0;
            for (int e = 0; e < n && static_cast<int>(m_parts.size()) < kMaxParts; ++e) {
                const float tEmit = m_t + dt * (static_cast<float>(e) + 0.5f) / static_cast<float>(n);   // when within the spurt
                const int   nj = std::clamp(m_s.jets, 1, kMaxJets);
                const int   jet = nj > 1 ? static_cast<int>(m_emitted++ % static_cast<unsigned>(nj)) : 0;
                // (jetStagger: each jet starts and stops at its own time, f is along its own run)
                const float tj = tEmit - m_jetT0[jet];
                if (tj < 0.0f || tj > m_jetLen[jet]) continue;
                const float f = std::clamp(tj / std::max(m_jetLen[jet], 1e-3f), 0.0f, 1.0f);
                const float outFor = dt * (1.0f - (static_cast<float>(e) + 0.5f) / static_cast<float>(n));
                // the front leaves fastest and thickest; the tail is slow and thin
                // (smooth along the stream: parts that differed at random landed back and forth along the line, a zigzag of V's)
                const float spd = spd0 * (1.0f - 0.45f * f) * (1.0f + 0.03f * std::sin(f * 9.0f + static_cast<float>(m_cur) * 2.1f));
                // (water: the end of each pulse is a dribble that falls down over her, not out)
                const float spdW = m_s.water ? spd * (1.0f - 0.85f * Smooth(0.7f, 1.0f, f)) : spd;
                float r = r0 * (f < 0.12f ? 1.0f + 0.35f * (1.0f - f / 0.12f) : 1.0f - 0.55f * Smooth(0.55f, 1.0f, f));
                // a knot: the rope swells to a lump for a short way
                float knot = 0;
                for (float kf : m_knot) if (kf >= 0) knot = std::max(knot, 1.0f - std::fabs(f - kf) / 0.06f);
                knot = knot > 0 ? knot * knot * (3 - 2 * knot) : 0.0f;
                r *= 1.0f + 1.4f * knot;
                // this jet's size and flow just now (with jetVary 0: as one)
                float jr = 1.0f, js = 1.0f;
                if (m_s.jetVary > 0.0f) {
                    const float* w = m_jetW[jet];
                    const float wave = 0.55f * std::sin(tEmit * w[0] + w[1]) + 0.45f * std::sin(tEmit * w[2] + w[3]);
                    // (a thin jet stops for a moment more often: a sputter)
                    if (wave < -0.72f + 0.25f * std::clamp(1.0f - m_jetR[jet], 0.0f, 1.0f) * m_s.jetVary) {
                        ++m_jetSeq[jet];   // (the parts either side of the gap are not joined)
                        continue;
                    }
                    jr = std::max(0.2f, m_jetR[jet] * (1.0f + 0.45f * m_s.jetVary * wave));
                    js = m_jetS[jet] * (1.0f + 0.08f * m_s.jetVary * wave);
                }
                // (a thin jet scatters: it is a spray of drops more than a line)
                float jit = m_s.jitterDeg * kPi / 180.0f * (1.0f + 2.0f * std::clamp(1.0f - jr, 0.0f, 1.0f));
                // (water: each pulse opens with a sputter, a spray before the jets settle into streams)
                if (m_s.water && m_s.dropScatter > 0.0f) jit *= 1.0f + 2.0f * m_s.dropScatter * (1.0f - Smooth(0.0f, 0.12f, f));
                const float a0 = m_aim[0] + m_sweep[0] * (f - 0.5f) + m_jet[jet][0] + (jit > 0 ? (Rand() * 2 - 1) * jit : 0.0f);
                const float a1 = m_aim[1] + m_sweep[1] * (f - 0.5f) + m_jet[jet][1] + (jit > 0 ? (Rand() * 2 - 1) * jit : 0.0f);
                float d[3];
                for (int c = 0; c < 3; ++c) d[c] = D[c] + U[c] * std::tan(a0) + W[c] * std::tan(a1);
                Norm3(d);
                Part p;
                for (int c = 0; c < 3; ++c) {
                    p.v[c] = d[c] * spdW * js + in.tipVel[c];
                    p.p[c] = in.tip[c] + p.v[c] * outFor;
                }
                p.v[2] -= kGravity * outFor;
                p.r = r * jr;
                p.spurt = m_cur;
                p.jet = jet;
                p.seq = nj > 1 ? m_jetSeq[jet]++ : m_seq++;   // (a spray: each jet counts its own; Ordered() puts them together)
                // where the rope breaks into drops: rarely in its body, often in its thin tail
                p.holdFor = f > 0.75f ? 0.06f + Rand() * 0.2f : 0.3f + Rand() * 0.6f;
                if (m_s.water) p.holdFor /= std::max(m_s.breakup, 0.1f);   // (water does not hold together as a rope)
                p.holdFor *= std::clamp(jr < 1.0f && m_s.dropScatter > 0.0f ? jr * jr * jr : jr * jr, 0.06f, m_s.water && m_s.dropScatter > 0.0f ? 1.2f : 2.5f);   // (a thin jet breaks into drops soon, a thick one holds longer; 12-06: thin ones sooner still, and even the gush not as a long clean line)
                if (knot > 0.7f) { p.lump = r; p.holdFor = std::max(p.holdFor, 0.5f); }
                m_parts.push_back(p);
            }
            m_t += dt;
            if (m_t >= m_runLen) {
                m_cur = -1;
                m_wait = m_s.interval * (1.0f + 0.12f * k);
                // (not like clockwork; 12-06 「もう少しばらつかせて」: spread on a log scale, so a wait is as likely to be a third as three
                // times as long: some come quick on the last, some after a pause)
                // (each wait is clearly short or clearly long, and mostly not the same as the one before: left to chance, two or
                // three waits in a row often came out alike)
                if (m_s.intervalVary > 0.0f) {
                    const float side = (m_lastU >= 0.0f ? -1.0f : 1.0f) * (Rand() < 0.25f ? -1.0f : 1.0f);
                    const float u = side * (0.35f + 0.65f * Rand());
                    m_lastU = u;
                    m_wait *= std::exp(u * 1.4f * std::clamp(m_s.intervalVary, 0.0f, 1.5f));
                }
            }
        }
        // fly
        const int subs = std::max(1, static_cast<int>(std::ceil(dt / kSub)));
        const float h = dt / static_cast<float>(subs);
        for (auto& p : m_parts) {
            // water breaking into drops: a broken stream gathers into round drops (a drop is about twice the stream and several
            // of its widths apart, so most parts go into a neighbour's drop) that drift apart a little, the thin jets' more
            // (stringy: a thread between two drops snaps)
            if (p.lig && p.age > p.linkUntil) { p.r = -1; continue; }
            if (m_s.water && m_s.dropScatter > 0.0f && !p.broke && p.lump <= 0.0f && p.age >= p.holdFor) {
                p.broke = true;
                const float sc = std::clamp(m_s.dropScatter, 0.0f, 2.0f);
                // stringy (12-06: 「少しだけ粘度を感じる感じに」): as it breaks, the drops stay tied by a thin thread for a moment
                // (the parts between them, thinned), which stretches and snaps; and they drift apart less
                const float st = std::clamp(m_s.stringy, 0.0f, 0.3f);
                if (st > 0.0f) p.linkUntil = p.age + st * (0.4f + 0.6f * Rand());
                if (Rand() < std::min(0.55f * sc, 0.75f)) {
                    if (st <= 0.0f) { p.r = -1; continue; }
                    p.lig = true;
                    p.r *= 0.3f;
                } else {
                const float thin = std::clamp(1.0f - p.r / std::max(m_s.radius, 1e-4f), 0.0f, 1.0f);
                p.r *= 1.0f + std::min(sc, 1.5f) * (0.1f + 0.4f * Rand());   // (fewer kept: bigger)
                const float spd = Len3(p.v);
                const float side = spd * 0.06f * sc * (1.0f + 1.5f * thin) * (1.0f - 0.4f * std::min(st / 0.05f, 1.0f));
                float k[3]{ Rand() * 2 - 1, Rand() * 2 - 1, Rand() * 2 - 1 };
                const float along = 1.0f + (Rand() * 2 - 1) * 0.04f * sc;
                for (int c = 0; c < 3; ++c) p.v[c] = p.v[c] * along + k[c] * side;
                }
            }
            bool done = false;
            for (int s = 0; s < subs && !done; ++s) {
                const float p0[3]{ p.p[0], p.p[1], p.p[2] };
                p.v[2] -= kGravity * h;
                for (int c = 0; c < 3; ++c) p.p[c] += p.v[c] * h;
                p.age += h;
                float at[3], nrm[3];
                if (in.hit && p.age > m_s.hitGrace && in.hit(p0, p.p, p.r, at, nrm)) {
                    SpurtHit hit;
                    for (int c = 0; c < 3; ++c) hit.at[c] = at[c];
                    for (int c = 0; c < 3; ++c) { hit.dir[c] = p.v[c]; hit.nrm[c] = nrm[c]; }
                    hit.speed = Len3(p.v);
                    Norm3(hit.dir);
                    hit.r = p.r;
                    hit.spurt = p.spurt;
                    hit.lump = p.lump;
                    hit.splash = p.splash;
                    LastHit& lh = m_lastHit[LastIndex(p.spurt, p.jet)];
                    // joined to the part just before it (or one more back, close by): further back, the line went back on itself
                    const float gap = Dist3(lh.at, at);
                    // (up to three back when close: a part or two that went elsewhere left the line in dashes)
                    const int back = p.seq - lh.seq;
                    if ((back == 1 && gap < 4.0f) || (back >= 2 && back <= 3 && gap < 3.0f)) {
                        hit.link = true;
                        for (int c = 0; c < 3; ++c) hit.from[c] = lh.at[c];
                    }
                    lh.seq = p.seq;
                    for (int c = 0; c < 3; ++c) lh.at[c] = at[c];
                    hits.push_back(hit);
                    ++m_landed;
                    done = true;
                } else if (p.p[2] <= in.floorZ + p.r * 0.5f) {
                    Bead b;
                    // (a stream flattens out on the floor: a bead wider than the stream was)
                    Set(b.p, p.p[0], p.p[1], in.floorZ);
                    b.r = p.r * (m_s.water ? 9.0f : 2.2f);   // (water spreads thin and wide: a puddle; 12-06 at 4.5 the patches were specks)
                    b.spurt = p.spurt;
                    b.seq = p.seq;
                    if (m_beads.size() >= static_cast<std::size_t>(kMaxParts)) m_beads.erase(m_beads.begin());
                    m_beads.push_back(b);
                    done = true;
                } else if (p.age > 3.0f) {
                    done = true;
                }
            }
            if (done) p.r = -1;   // (removed below)
        }
        m_parts.erase(std::remove_if(m_parts.begin(), m_parts.end(), [](const Part& p) { return p.r < 0; }), m_parts.end());
        // the floor: beads fade
        for (auto& b : m_beads) b.age += dt;
        const float life = std::max(5.0f, m_s.floorSeconds);
        m_beads.erase(std::remove_if(m_beads.begin(), m_beads.end(), [&](const Bead& b) { return b.age > life; }), m_beads.end());
    }

    std::vector<Spurts::Part> Spurts::Ordered() const
    {
        std::vector<Part> parts(m_parts);
        if (m_s.jets > 1) {
            std::stable_sort(parts.begin(), parts.end(), [](const Part& a, const Part& b) { return a.spurt != b.spurt ? a.spurt < b.spurt : a.jet < b.jet; });
        }
        return parts;
    }

    void Spurts::FillChains(std::vector<StrandChain>& out) const
    {
        out.clear();
        const std::vector<Part> parts = Ordered();
        const int n = static_cast<int>(parts.size());
        auto joined = [&](int i) {
            if (i <= 0 || i >= n) return false;
            const Part& a = parts[i - 1];
            const Part& b = parts[i];
            return a.spurt == b.spurt && b.seq == a.seq + 1 && (b.age < b.holdFor || b.age < b.linkUntil) && Dist3(a.p, b.p) < 4.0f;
        };
        auto shown = [](const Part& p) {
            if (p.lump > 0) return p.r;
            const float amp = std::min(0.42f, p.age * 3.0f);
            return p.r * (1.0f + amp * std::sin(static_cast<float>(p.seq) * 2.4f + static_cast<float>(p.spurt) * 1.7f));
        };
        float patchAge = -1.0f;   // (>= 0: the floor's wet patch now being pushed, its age share 0..1)
        auto push = [&](StrandChain& c, int cnt) {
            c.white = m_s.water ? -1.0f : 2.0f;   // (-1: clear water, a squirt: see-through, no milky cast)
            if (m_s.water && patchAge >= 0.0f) c.white = -2.0f - std::clamp(patchAge, 0.0f, 1.0f);   // (-2 .. -3: a wet patch on the floor, drying)
            if (static_cast<int>(out.size()) < kMaxChains && FinishChain(c, cnt)) out.push_back(c);
        };
        // flying: each run of joined parts is a rope (in chains of up to 12 nodes, each sharing its first node with the one before);
        // a lone part is a tear, its tail back along its way
        int i = 0;
        while (i < n) {
            int e = i;
            while (e + 1 < n && joined(e + 1)) ++e;
            if (e == i) {
                const Part& p = parts[i];
                float v[3]{ p.v[0], p.v[1], p.v[2] };
                Norm3(v);
                const float r = shown(p) * 1.15f;
                StrandChain c{};
                const float len = r * (p.lump > 0 ? 1.3f : 2.0f);
                const float tail[3]{ p.p[0] - v[0] * len, p.p[1] - v[1] * len, p.p[2] - v[2] * len };
                for (int k = 0; k < 3; ++k) { c.node[0][k] = tail[k]; c.node[1][k] = p.p[k]; c.vel[k] = p.v[k]; }
                c.node[0][3] = r * 0.35f;
                c.node[1][3] = r;
                push(c, 2);
            } else {
                // (the rope is drawn along its parts' line smoothed a little: the parts' own small scatter, seen round and lit, made a
                // fraying rope zigzag; the ends stay where they are)
                const int len = e - i + 1;
                std::vector<std::array<float, 3>> sm(len);
                for (int j = 0; j < len; ++j) for (int k = 0; k < 3; ++k) sm[j][k] = parts[i + j].p[k];
                for (int pass = 0; pass < 2; ++pass) {
                    std::vector<std::array<float, 3>> nx = sm;
                    for (int j = 1; j + 1 < len; ++j)
                        for (int k = 0; k < 3; ++k) nx[j][k] = sm[j][k] * 0.5f + (sm[j - 1][k] + sm[j + 1][k]) * 0.25f;
                    sm.swap(nx);
                }
                int s = i;
                while (s < e) {
                    const int t = std::min(e, s + 11);
                    StrandChain c{};
                    int cnt = 0;
                    float vel[3]{ 0, 0, 0 };
                    for (int j = s; j <= t; ++j, ++cnt) {
                        const Part& p = parts[j];
                        for (int k = 0; k < 3; ++k) { c.node[cnt][k] = sm[j - i][k]; vel[k] += p.v[k]; }
                        c.node[cnt][3] = shown(p);
                    }
                    for (int k = 0; k < 3; ++k) c.vel[k] = vel[k] / static_cast<float>(cnt);
                    push(c, cnt);
                    s = t;
                }
            }
            i = e + 1;
        }
        // the floor: each run of beads that landed one after another is a low rope; a bead alone a low dome (spheres sunk in the floor)
        const float life = std::max(5.0f, m_s.floorSeconds);
        const int m = static_cast<int>(m_beads.size());
        std::vector<int> prev(m, -1), next(m, -1);
        for (int b = 0; b < m; ++b) {
            for (int j = b - 1; j >= std::max(0, b - 4); --j) {
                const Bead& o = m_beads[j];
                const Bead& x = m_beads[b];
                if (o.spurt != x.spurt || x.seq - o.seq > 3 || x.seq <= o.seq) continue;
                if (Dist3(o.p, x.p) < 3.0f && next[j] < 0) { prev[b] = j; next[j] = b; }
                break;
            }
        }
        // (water: a wet patch that spreads a little at first and darkens the floor, fading as it dries - drawn flat, see push below;
        // 12-06: as beads it showed as thin glinting trails)
        auto radius = [&](const Bead& b) {
            return m_s.water ? b.r * (1.0f + 1.2f * Smooth(0.0f, 3.0f, b.age)) : b.r * (1.0f - Smooth(life * 0.6f, life, b.age));
        };
        for (int b = 0; b < m; ++b) {
            if (prev[b] >= 0) continue;   // (each run from its first bead)
            StrandChain c{};
            int cnt = 0;
            int j = b;
            patchAge = m_beads[b].age / life;
            auto node = [&](int at) {
                const Bead& x = m_beads[at];
                const float r = radius(x);
                c.node[cnt][0] = x.p[0]; c.node[cnt][1] = x.p[1]; c.node[cnt][2] = x.p[2] - r * (m_s.water ? 0.9f : 0.55f); c.node[cnt][3] = r;
                ++cnt;
            };
            node(j);
            if (next[j] < 0) {
                // alone: a dome (two nodes at the same place)
                for (int k = 0; k < 4; ++k) c.node[1][k] = c.node[0][k];
                cnt = 2;
                push(c, cnt);
                continue;
            }
            while (next[j] >= 0) {
                j = next[j];
                node(j);
                if (cnt == 12) {
                    push(c, cnt);
                    StrandChain d{};
                    c = d;
                    cnt = 0;
                    node(j);
                }
            }
            if (cnt >= 2) push(c, cnt);
        }
    }

    void Spurts::Fill(std::vector<StrandDraw>& out) const
    {
        out.clear();
        const std::vector<Part> parts = Ordered();
        auto put = [&](const float a[3], float ra, const float b[3], float rb, const float vb[3], float kind) {
            if (static_cast<int>(out.size()) >= kMaxDraw) return;
            StrandDraw d{};
            for (int c = 0; c < 3; ++c) { d.a[c] = a[c]; d.b[c] = b[c]; d.vb[c] = vb[c]; }
            d.ra = ra;
            d.rb = rb;
            d.kind = kind + (m_s.water ? 0.0f : kWhiteKind);
            out.push_back(d);
        };
        const float still[3]{ 0, 0, 0 };
        // flying: each part joined to the one before it (while the join holds) as a piece of rope; the ends of each run of joined
        // parts are round drops (a lone part is a drop, drawn a little long along its way)
        const int n = static_cast<int>(parts.size());
        auto joined = [&](int i) {   // part i is joined to part i - 1
            if (i <= 0 || i >= n) return false;
            const Part& a = parts[i - 1];
            const Part& b = parts[i];
            return a.spurt == b.spurt && b.seq == a.seq + 1 && (b.age < b.holdFor || b.age < b.linkUntil) && Dist3(a.p, b.p) < 4.0f;
        };
        // a rope in the air beads up as it flies (it swells and necks along its length, more the longer it is out, until it
        // breaks at the necks: a plain even tube looked like a wire)
        auto shown = [](const Part& p) {
            if (p.lump > 0) return p.r;
            const float amp = std::min(0.42f, p.age * 3.0f);
            return p.r * (1.0f + amp * std::sin(static_cast<float>(p.seq) * 2.4f + static_cast<float>(p.spurt) * 1.7f));
        };
        for (int i = 0; i < n; ++i) {
            const Part& p = parts[i];
            const bool back = joined(i), front = joined(i + 1);
            if (back) put(parts[i - 1].p, shown(parts[i - 1]), p.p, shown(p), p.v, 0.0f);
            if (!back || !front) {
                float tail[3];
                float v[3]{ p.v[0], p.v[1], p.v[2] };
                Norm3(v);
                for (int c = 0; c < 3; ++c) tail[c] = p.p[c] - v[c];
                const bool lone = !back && !front;
                put(tail, lone ? (p.lump > 0 ? 1.25f : 1.5f) : 1.0f, p.p, shown(p) * (lone ? 1.15f : 1.0f), p.v, 1.0f);
            }
        }
        // the floor: what landed there lies as a flat rope (pieces as wide as the beads), with a round bead only where a run of it
        // ends or a part lies alone (a bead at every part stuck out across the rope); they shrink as they fade
        const float life = std::max(5.0f, m_s.floorSeconds);
        const int m = static_cast<int>(m_beads.size());
        std::vector<int> prev(m, -1);
        std::vector<char> hasNext(m, 0);
        for (int i = 0; i < m; ++i) {
            // (beads are kept in the order they landed: the part before in the same spurt is close behind in the list)
            for (int j = i - 1; j >= std::max(0, i - 4); --j) {
                const Bead& o = m_beads[j];
                const Bead& b = m_beads[i];
                if (o.spurt != b.spurt || b.seq - o.seq > 3 || b.seq <= o.seq) continue;
                if (Dist3(o.p, b.p) < 3.0f) { prev[i] = j; hasNext[j] = 1; }
                break;
            }
        }
        auto radius = [&](const Bead& b) { return b.r * (1.0f - Smooth(life * 0.6f, life, b.age)); };
        for (int i = 0; i < m; ++i) {
            const Bead& b = m_beads[i];
            const float r = radius(b);
            float at[3]{ b.p[0], b.p[1], b.p[2] + r * 0.1f };
            if (prev[i] >= 0) {
                const Bead& o = m_beads[prev[i]];
                const float ro = radius(o);
                float oa[3]{ o.p[0], o.p[1], o.p[2] + ro * 0.1f };
                put(oa, ro * 0.9f, at, r * 0.9f, still, 0.0f);
            }
            if (prev[i] < 0 || !hasNext[i]) {
                float up[3]{ at[0], at[1], at[2] + 1.0f };
                put(up, 1.0f, at, r * (prev[i] < 0 && !hasNext[i] ? 1.0f : 0.8f), still, 2.0f);
            }
        }
    }
}
