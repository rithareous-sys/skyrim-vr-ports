// SPDX-License-Identifier: GPL-3.0-or-later
// WetSim: reads skinned shapes and skeletons from Skyrim SE .nif files (through nifly, GPL-3.0).
#pragma once
#include "WsMath.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace ws
{
    enum class MatKind : int
    {
        Other = 0,   // armour, cloth
        Skin = 1,    // skin tint / face tint shader (body, hands, feet, skin pieces inside outfits)
        Hair = 2,
    };

    struct MeshCPU
    {
        std::string name;
        std::vector<V3> pos;      // global (character) space, bind pose
        std::vector<V3> nrm;
        std::vector<V3> tan;      // computed from UVs (du direction)
        std::vector<V3> bit;      // (dv direction)
        std::vector<float> uv;    // 2 per vertex
        std::vector<std::uint32_t> idx;
        std::vector<std::string> bones;
        std::vector<Xf> boneBind;               // bone-to-global at bind, from this shape's skin data
        std::vector<std::array<std::uint8_t, 4>> bi;
        std::vector<std::array<float, 4>> bw;
        bool skinned = false;

        std::array<std::string, 9> tex;  // texture set slots (0 diffuse, 1 normal, 2 skin tint / glow, 3 height, 4 env, 5 env mask, 6 multilayer, 7 specular / back light)
        MatKind kind = MatKind::Other;
        bool modelSpaceNormals = false;
        bool doubleSided = false;
        bool alphaTest = false;
        bool alphaBlend = false;
        float alphaRef = 0.5f;
        float glossiness = 30.0f;
        float specStrength = 1.0f;
        V3 specColor{ 1, 1, 1 };
        float uvScale[2] = { 1, 1 };
        float uvOffset[2] = { 0, 0 };
        std::uint32_t shaderType = 0;
        float alpha = 1.0f;
    };

    struct NodeInfo
    {
        std::string name;
        int parent = -1;
        Xf local;   // to parent
        Xf global;  // to root
    };

    struct NifData
    {
        std::vector<MeshCPU> meshes;
        std::vector<NodeInfo> nodes;
        std::string error;
    };

    bool LoadNif(const std::filesystem::path& path, NifData& out, bool wantMeshes, bool wantNodes);
}
