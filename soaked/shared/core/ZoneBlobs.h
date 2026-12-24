// SPDX-License-Identifier: GPL-3.0-or-later
// WetMod: where each body zone is, as blobs fixed to skeleton bones (used by the L2 shader to blend zone values per pixel).
// Ellipsoid: centre = bind position of `bone` + offset (character axes at bind: +X the actor's right... see note), radii in game units.
// Capsule: from bone to bone2 (bind positions + offsets), radius.
// Character axes (Skyrim, bind pose): +Y forward (the actor faces +Y), +Z up, "L" bones are on -X.
// Measured on the GT Softbody 3.38 / XPMSE skeleton (skeleton_female.nif): Pelvis z 68.9, Spine2 z 91.3, Neck z 113.1, Head z 120.3,
// L Breast (-6.0, 1.4, 100.4), L UpperArm (-13.0, -5.2, 106.5), L Forearm (-22.4, -5.1, 85.7), L Hand (-28.9, 1.8, 72.8),
// L Thigh (-6.6, 0, 68.9), L Calf (-10.1, -1.3, 33.5), L Foot (-12.7, -6.0, 6.1).
#pragma once
#include "WetState.h"

namespace wet
{
    struct BlobDef
    {
        const char* bone;
        const char* bone2;   // capsule end (nullptr = ellipsoid)
        int zone;
        float off[3];        // ellipsoid centre offset, or capsule start offset
        float off2[3];       // capsule end offset
        float r[3];          // ellipsoid radii (x y z) or capsule radius in r[0]
    };

    // "L" blobs are mirrored for "R" by the loader (bone names L<->R, x offsets negated, zone L->R)
    inline constexpr BlobDef kBlobs[] = {
        // head and neck
        { "NPC Head [Head]", nullptr, Face, { 0, 4, 3 }, {}, { 8, 6, 10 } },
        { "NPC Head [Head]", nullptr, Hair, { 0, -3, 9 }, {}, { 10, 10, 9 } },
        { "NPC Neck [Neck]", nullptr, Neck, { 0, 0, 0 }, {}, { 6, 6, 6 } },
        // torso front
        { "NPC L Breast", nullptr, ChestL, { 0, 5, -1 }, {}, { 6, 6, 6 } },
        { "NPC Spine2 [Spn2]", nullptr, UnderBreast, { 0, 10, 0 }, {}, { 11, 5, 3.5f } },
        { "NPC Spine1 [Spn1]", nullptr, Belly, { 0, 10, -1 }, {}, { 10, 5, 8 } },
        { "NPC Spine2 [Spn2]", nullptr, ChestL, { -4, 9, 14 }, {}, { 6, 5, 5 } },   // upper chest (collarbone) counts as chest
        // torso back
        { "NPC Spine2 [Spn2]", nullptr, BackUpper, { 0, -4, 10 }, {}, { 13, 5, 11 } },
        { "NPC Spine1 [Spn1]", nullptr, BackLower, { 0, -4, -3 }, {}, { 12, 5, 8 } },
        // armpits
        { "NPC L UpperArm [LUar]", nullptr, ArmpitL, { 4, 3, -5 }, {}, { 3.5f, 4.5f, 4 } },
        // hips, butt, crotch
        { "NPC Pelvis [Pelv]", nullptr, Hips, { 0, 0, 6 }, {}, { 15, 9, 6 } },
        { "NPC L Butt", nullptr, Butt, { 0, -1, -3 }, {}, { 7, 6, 7 } },
        { "NPC Pelvis [Pelv]", nullptr, Crotch, { 0, 1, -4 }, {}, { 4.5f, 7, 4 } },
        // arms
        { "NPC L UpperArm [LUar]", "NPC L Forearm [LLar]", UpperArmL, { 0, 0, 0 }, { 0, 0, 0 }, { 4.5f } },
        { "NPC L Forearm [LLar]", "NPC L Hand [LHnd]", ForearmL, { 0, 0, 0 }, { 0, 0, 0 }, { 3.6f } },
        { "NPC L Hand [LHnd]", nullptr, HandL, { -2, 1, -4 }, {}, { 5, 4, 6 } },
        // legs
        { "NPC L Thigh [LThg]", "NPC L Calf [LClf]", ThighL, { 0, 0, -3 }, { 0, 0, 0 }, { 8 } },
        { "NPC L Calf [LClf]", "NPC L Foot [Lft ]", CalfL, { 0, 0, -1 }, { 0, 0, 2 }, { 5.5f } },
        { "NPC L Foot [Lft ]", nullptr, FootL, { 0, 5, -3 }, {}, { 4.5f, 9, 4 } },
    };

    inline int MirrorZone(int z)
    {
        switch (z) {
        case ChestL: return ChestR; case ArmpitL: return ArmpitR; case UpperArmL: return UpperArmR; case ForearmL: return ForearmR;
        case HandL: return HandR; case ThighL: return ThighR; case CalfL: return CalfR; case FootL: return FootR;
        default: return z;
        }
    }
}
