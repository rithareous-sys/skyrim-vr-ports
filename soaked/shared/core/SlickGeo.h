// SPDX-License-Identifier: GPL-3.0-or-later
// Wet and Sweat, arousal fluids (SPEC_AROUSAL_FLUIDS.md): where they are drawn, in the bind-pose model space the zone blobs use
// (+Y forward, +Z up). Made from the bones' bind positions; shared by the game plugin and WetSim (no game headers).
//   vulva: between Clitoral1 (top, front) and VaginaB1 (bottom) of the 3BA / BHUNP body; without them, from the pelvis
//   mouth: from the head bone (the lips, about where the breath comes out)
//   penis: TNG's NPC Genitals01 (root) .. Genitals06 (tip)
#pragma once
#include <cmath>
#include <functional>

namespace wet
{
    struct SlickGeo
    {
        float vulva[4]{};      // xyz centre, w radius (0 = none)
        float vulvaDown[3]{};  // the way it runs (unit)
        float drip[3]{};       // where a strand hangs from (bind), relative to the bone named in dripBone
        float slit[3]{ 0.0f, 1.0f, 0.0f };   // the slit's direction (bind, unit): strands hang from points along it
        const char* dripBone = nullptr;
        float mouth[4]{};      // xyz, w radius (0 = none)
        float penA[4]{};       // xyz root, w radius (0 = none)
        float penB[3]{};       // xyz tip
        bool  vulvaFromBones = false;
    };

    // bindPos(name, xyz) -> false when the body has no such bone
    inline SlickGeo MakeSlickGeo(const std::function<bool(const char*, float*)>& bindPos, bool female, bool male)
    {
        SlickGeo g;
        float c[3], b[3], p[3], h[3], g1[3], g6[3];
        auto norm = [](float* v) {
            const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
            if (l > 1e-5f) { v[0] /= l; v[1] /= l; v[2] /= l; }
        };
        if (female) {
            if (bindPos("Clitoral1", c) && bindPos("VaginaB1", b)) {
                const float d[3]{ b[0] - c[0], b[1] - c[1], b[2] - c[2] };
                const float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                for (int k = 0; k < 3; ++k) g.vulva[k] = 0.5f * (c[k] + b[k]);
                g.vulva[3] = std::fmin(3.0f, std::fmax(1.8f, 0.45f * len));   // (the labia: a few units across)
                // down between the thighs: the slit's direction, pulled toward plain down
                float dn[3]{ d[0] / std::fmax(len, 1e-3f), d[1] / std::fmax(len, 1e-3f), d[2] / std::fmax(len, 1e-3f) - 1.0f };
                norm(dn);
                // where a strand hangs from: half way along the slit, on its skin (the line Clitoral1 -> VaginaB1 lies along the skin
                // under the crotch, WetSim 11-30; the old point past VaginaB1 hung in the air behind the labia)
                for (int k = 0; k < 3; ++k) { g.vulvaDown[k] = dn[k]; g.drip[k] = c[k] + 0.5f * (b[k] - c[k]); }
                g.drip[2] -= 0.05f;
                for (int k = 0; k < 3; ++k) g.slit[k] = d[k] / std::fmax(len, 1e-3f);
                g.dripBone = "VaginaB1";
                g.vulvaFromBones = true;
            } else if (bindPos("NPC Pelvis [Pelv]", p)) {
                g.vulva[0] = p[0]; g.vulva[1] = p[1] + 2.0f; g.vulva[2] = p[2] - 8.5f; g.vulva[3] = 2.8f;
                float dn[3]{ 0.0f, -0.3f, -1.0f };
                norm(dn);
                for (int k = 0; k < 3; ++k) { g.vulvaDown[k] = dn[k]; g.drip[k] = g.vulva[k] + dn[k] * 2.0f; }
                g.dripBone = "NPC Pelvis [Pelv]";
            }
        }
        if (bindPos("NPC Head [Head]", h)) {
            g.mouth[0] = h[0]; g.mouth[1] = h[1] + 8.5f; g.mouth[2] = h[2] - 2.0f; g.mouth[3] = 2.4f;
        }
        if (male && bindPos("NPC Genitals01 [Gen01]", g1) && bindPos("NPC Genitals06 [Gen06]", g6)) {
            for (int k = 0; k < 3; ++k) { g.penA[k] = g1[k]; g.penB[k] = g6[k]; }
            g.penA[3] = 2.0f;
        }
        return g;
    }
}
