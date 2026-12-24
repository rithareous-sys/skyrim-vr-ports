// SPDX-License-Identifier: GPL-3.0-or-later
// WetMod: what the water needs to know about a UV atlas, computed once from the bind pose on the CPU:
//  - seam twins: for a texel at the edge of a UV island, the texel on the other side of the seam (the same place on the body),
//    found by 3D nearness (the idea of DripSim's SeamTwin, written anew for this atlas layout)
//  - how big a texel is on the body, and the skin area (to give drops the same real size on every atlas)
#pragma once
#include "NifLoad.h"

#include <cstdint>
#include <vector>

namespace ws
{
    struct AtlasInfo
    {
        std::vector<std::uint32_t> twins;  // per texel: (y << 16) | x of the twin, 0xFFFFFFFF = none
        float texelWorld = 0.1f;           // game units per texel (average)
        float worldArea = 0;               // skin area in the atlas (game units^2)
        int bandTexels = 0, twinTexels = 0;
    };

    AtlasInfo BuildAtlasInfo(const std::vector<const MeshCPU*>& meshes, int size);
}
