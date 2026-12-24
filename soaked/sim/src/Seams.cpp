// SPDX-License-Identifier: GPL-3.0-or-later
#include "Seams.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace ws
{
    AtlasInfo BuildAtlasInfo(const std::vector<const MeshCPU*>& meshes, int N)
    {
        AtlasInfo info;
        info.twins.assign(static_cast<std::size_t>(N) * N, 0xFFFFFFFFu);
        std::vector<V3> pos(static_cast<std::size_t>(N) * N);
        std::vector<std::uint8_t> valid(static_cast<std::size_t>(N) * N, 0);
        double area3 = 0, areaUv = 0;

        // 1. the bind pose drawn into the atlas (the same layout the GPU draws every frame)
        for (const MeshCPU* m : meshes) {
            auto uvOf = [&](std::uint32_t v, float& u, float& w) {
                u = m->uv[v * 2] * m->uvScale[0] + m->uvOffset[0];
                w = m->uv[v * 2 + 1] * m->uvScale[1] + m->uvOffset[1];
                u -= std::floor(u);
                w -= std::floor(w);
            };
            for (std::size_t t = 0; t + 2 < m->idx.size(); t += 3) {
                const std::uint32_t ia = m->idx[t], ib = m->idx[t + 1], ic = m->idx[t + 2];
                if (std::max({ ia, ib, ic }) >= std::min(m->pos.size(), m->uv.size() / 2)) continue;   // (12-19 review: a bad index)
                float ua, va, ub, vb, uc, vc;
                uvOf(ia, ua, va); uvOf(ib, ub, vb); uvOf(ic, uc, vc);
                if (std::max({ ua, ub, uc }) - std::min({ ua, ub, uc }) > 0.5f || std::max({ va, vb, vc }) - std::min({ va, vb, vc }) > 0.5f) continue;  // wraps
                const V3& pa = m->pos[ia];
                const V3& pb = m->pos[ib];
                const V3& pc = m->pos[ic];
                const float det = (ub - ua) * (vc - va) - (uc - ua) * (vb - va);
                if (std::fabs(det) < 1e-12f) continue;
                area3 += 0.5 * Len(Cross(pb - pa, pc - pa));
                areaUv += 0.5 * std::fabs(det);
                const float ax = ua * N, ay = va * N, bx = ub * N, by = vb * N, cx = uc * N, cy = vc * N;
                const int x0 = std::max(0, static_cast<int>(std::floor(std::min({ ax, bx, cx })))), x1 = std::min(N - 1, static_cast<int>(std::ceil(std::max({ ax, bx, cx }))));
                const int y0 = std::max(0, static_cast<int>(std::floor(std::min({ ay, by, cy })))), y1 = std::min(N - 1, static_cast<int>(std::ceil(std::max({ ay, by, cy }))));
                const float d = (bx - ax) * (cy - ay) - (cx - ax) * (by - ay);
                for (int y = y0; y <= y1; ++y)
                    for (int x = x0; x <= x1; ++x) {
                        const float px = x + 0.5f, py = y + 0.5f;
                        const float w1 = ((px - ax) * (cy - ay) - (cx - ax) * (py - ay)) / d;
                        const float w2 = ((bx - ax) * (py - ay) - (px - ax) * (by - ay)) / d;
                        const float w0 = 1 - w1 - w2;
                        if (w0 < -0.02f || w1 < -0.02f || w2 < -0.02f) continue;
                        const std::size_t i = static_cast<std::size_t>(y) * N + x;
                        pos[i] = pa * w0 + pb * w1 + pc * w2;
                        valid[i] = 1;
                    }
            }
        }
        if (areaUv <= 0) return info;
        info.worldArea = static_cast<float>(area3);
        info.texelWorld = static_cast<float>(std::sqrt(area3 / areaUv)) / N;

        // 2. the band: texels within 2 of the edge of an island
        std::vector<int> band;
        for (int y = 0; y < N; ++y)
            for (int x = 0; x < N; ++x) {
                if (!valid[static_cast<std::size_t>(y) * N + x]) continue;
                bool edge = false;
                for (int dy = -2; dy <= 2 && !edge; ++dy)
                    for (int dx = -2; dx <= 2 && !edge; ++dx) {
                        const int qx = x + dx, qy = y + dy;
                        if (qx < 0 || qy < 0 || qx >= N || qy >= N || !valid[static_cast<std::size_t>(qy) * N + qx]) edge = true;
                    }
                if (edge) band.push_back(y * N + x);
            }
        info.bandTexels = static_cast<int>(band.size());

        // 3. twins: the nearest band texel in 3D that is somewhere else in the atlas
        const float maxD = std::max(2.5f * info.texelWorld, 0.3f);
        const float cell = maxD;
        auto key = [&](const V3& p) {
            const long long x = static_cast<long long>(std::floor(p.x / cell)) + 4096, y = static_cast<long long>(std::floor(p.y / cell)) + 4096, z = static_cast<long long>(std::floor(p.z / cell)) + 4096;
            return (x << 42) | (y << 21) | z;
        };
        std::unordered_map<long long, std::vector<int>> grid;
        for (int i : band) grid[key(pos[i])].push_back(i);
        for (int i : band) {
            const V3& p = pos[i];
            const int ix = i % N, iy = i / N;
            float best = maxD * maxD;
            int twin = -1;
            for (int dz = -1; dz <= 1; ++dz)
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        auto it = grid.find(key(p + V3(dx * cell, dy * cell, dz * cell)));
                        if (it == grid.end()) continue;
                        for (int j : it->second) {
                            const int jx = j % N, jy = j / N;
                            if (std::max(std::abs(jx - ix), std::abs(jy - iy)) <= 8) continue;  // the same edge, next door
                            const V3 d = pos[j] - p;
                            const float dd = Dot(d, d);
                            if (dd < best) { best = dd; twin = j; }
                        }
                    }
            if (twin >= 0) {
                info.twins[i] = (static_cast<std::uint32_t>(twin / N) << 16) | static_cast<std::uint32_t>(twin % N);
                ++info.twinTexels;
            }
        }
        return info;
    }
}
