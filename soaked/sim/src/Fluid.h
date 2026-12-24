// SPDX-License-Identifier: GPL-3.0-or-later
// WetMod L3 driver: water on the skin in the body's UV atlas (shaders: shared/shaders/WetFluid.hlsl).
// Kept free of WetSim's UI so the game plugin can use the same steps with the game's device.
#pragma once
#include "Gfx.h"

#include <functional>
#include <string>
#include <vector>

namespace ws
{
    struct FluidParams
    {
        float rain = 0;           // 0..1 (0 when sheltered)
        float sweat = 0;          // 0..1 how hard the body sweats now
        float waterZ = -1e6f;     // water surface (world), -1e6 none
        float evaporate = 0.012f;
        float pinRadius = 2.0f;
        float slideSpeed = 60.0f;
        float wander = 1.0f;          // drops stray from the straight way down
        float filmFlow = 0.0005f;
        float filmRest = 0.08f;
        float beadThreshold = 0.35f;
        float inertia = 1.0f;
        float detach = 1.2f;
        float dropHeight = 0.3f;
        float sweatDrop = 2.0f;
        float rainDrop = 14.0f;
        float spawnPerSecond = 900.0f;
        bool enabled = true;
        // rain and sweat (sizes in texels^3: a drop of volume V has a contact radius ~1.35 * cbrt(V) texels)
        float rainVolMin = 6.0f, rainVolMax = 26.0f, sweatVolMin = 0.6f, sweatVolMax = 3.0f;
        int rainMax = 1700, sweatMax = 1300;
        float rainPin = 2.0f, sweatPin = 2.0f;
        float rainSlide = 60.0f, sweatSlide = 18.0f;
        float rainTrail = 0.06f, sweatTrail = 0.16f;
        float rainCreep = 3.0f, sweatCreep = 1.2f;
        float sweatGrow = 0.8f;
        float stillDry = 0.5f;
        float sweatFastShare = 0.08f, sweatFastMul = 3.0f;
        bool falls = true;            // L4: drops that come off the skin fall and splash
        float fallMinRadius = 2.0f;   // texels (body atlas)
        // the white liquid (semen; the user 2026-12-01: true to life but plenty, amount and thickness are settings)
        float milkFlow = 0.0001f;     // its film runs slowly
        float milkRest = 0.06f;       // .. and this much of it clings where it is
        float milkFade = 1.0f / 120.0f;   // fades per second (about 2 minutes to a third; "a few minutes" is a setting)
        float milkWash = 0.45f;       // washed off per second under water (rain: a share of it)
        float milkPin = 3.0f;         // drops hold on longer than water
        float milkSlide = 7.0f;       // .. and run slowly
        float milkTrail = 0.35f;      // .. leaving a thick white track
        float milkCreep = 0.6f;
        float milkVolMax = 900.0f;    // texels^3 (a big gob)
        unsigned zoneBase = 0;        // where this actor's zones start in the zone buffer (stage A, 12-06: 0 the player)
        float milkFilmShow = 2.6f;
        // (test 92, the user: "the drops are all about the same size and shape") 0 = as before, 1 = as real water
        float sizeSpread = 0.0f;      // new drops: many small, a few big
        float smallStay = 1.0f;       // (test 95) how long a small still drop stays (0 = soaks in as fast as a big one, 1 = lasts as long)
        float shapeVary = 0.0f;       // drops not all round: ovals each their own way, ragged edges, a running one a long tear
        // (test 105, the user 12-11: "the layer on the arm moves sideways", "the drops move choppily") 0 = as before
        float accFix = 0.0f;          // the skin's own acceleration smoothed (about 0.12 s) and capped lower (6000 -> 1000 at 1)
        float slipSoft = 0.0f;        // a drop goes from held (creeping) to sliding smoothly, not at a step
        float filmSplit = 0.0f;       // (test 105) the film runs the exact way down, split between the two nearest neighbours
        float flowView = 0.0f;        // (test 105) check view of the way down in the height texture (1, 2)
        float bigFlow = 0.0f;         // (12-18) a drop grown big on flat skin runs off (0 = as before, 1 = on)
        // (12-18 the user: 「流れる水滴が跡を残すように」, 「光る筋を残す」) a running drop leaves a thin shining streak, drawn over the film
        float trailOn = 0.0f;         // 0 = as before, 1 = on
        float trailSeconds = 6.0f;    // how long a streak takes to fade
        float trailHeight = 0.22f;    // how high it stands over the film (the height map: a full film reads 0.5)
        float sweatSeep = 3.0f;   // (12-18, the user: 「点から膨らむ」) seconds a new sweat bead takes to swell from a point to its size
    };

    // white liquid put on the skin at a world point (the jet hits it, or it seeps out at the entrance)
    struct MilkSplash
    {
        float at[3]{};
        float radius = 3.0f;      // game units
        float film = 0.6f;        // film put at the middle
        float dropChance = 0.02f; // chance per texel of a thick drop
        float dropVol = 60.0f;    // texels^3 (body atlas; scaled like the other drop sizes)
        bool line = false;        // a rope of it laid from `at` to `to` (a jet lands as a line, not a disc)
        bool blob = false;        // a lump landing (C2): a round dome, its edge smooth
        bool chain = false;       // .. a piece of a stream landing (C2, shared/core/Spurts): sets the film to at least its profile
        float to[3]{};
        float dir[3]{};           // the way the jet travels (unit; all 0 = none: then a plain distance in 3D)
        float depth = 12.0f;      // .. and how far before or behind the line it still lands (game units)
        bool water = false;       // clear water instead (a squirt): laid on the water's film, its drops are water drops
    };

    class Fluid
    {
    public:
        static constexpr int kAtlas = 1024;
        static constexpr unsigned kDrops = 16384;
        static constexpr unsigned kFalls = 2048;
        ID3D11ShaderResourceView* Falls() const { return m_fallSrv.Get(); }
        // (2026-12-07) for drawing the bigger drops on the skin as real round beads (the game's VSBead): the drops, and the skin's
        // place, normal and velocity per texel (all from the last Step)
        ID3D11ShaderResourceView* DropsSrv() const { return m_dropSrv.Get(); }
        ID3D11ShaderResourceView* PosSrv() const { return m_pos.srv.Get(); }
        ID3D11ShaderResourceView* NrmSrv() const { return m_nrm.srv.Get(); }
        ID3D11ShaderResourceView* VelSrv() const { return m_vel.srv.Get(); }
        ID3D11ShaderResourceView* DuSrv() const { return m_du.srv.Get(); }   // (12-10 review) dP/du, w the cloth's cover (VSBead)
        float texelWorld = 0.11f;   // game units per texel (from the atlas)
        float floorZ = 0.0f;

        // shaders: another Fluid that is ready; its compiled shaders are shared (they do not depend on the size), only the
        // textures and buffers are made (a few ms instead of seconds of compiling)
        bool Init(Gfx& g, const D3D11_INPUT_ELEMENT_DESC* elems, UINT nElems, std::string& error, int atlasSize = 1024, const Fluid* shaders = nullptr);
        bool Ready() const { return m_ok; }
        void SetTwins(Gfx& g, const std::vector<std::uint32_t>& twins);
        int Size() const { return m_n; }
        // drops keep the same real size on every atlas: sizes (texels) x sizeScale; spawn candidates x spawnScale; count limits x countScale
        float sizeScale = 1.0f, spawnScale = 1.0f, countScale = 1.0f;
        // drawAtlas: called with the atlas shader bound; it binds each atlas part's vertex / index / bone / cover buffers and draws
        void Step(Gfx& g, const FluidParams& p, float dt, ID3D11ShaderResourceView* blobs, ID3D11ShaderResourceView* zones, unsigned blobCount,
                  const std::function<void()>& drawAtlas);
        void Reset() { m_reset = true; }
        // set for one step when the positions jumped (the host moved its origin, a load, a teleport): the water keeps its place on
        // the skin but feels no inertia from the jump
        bool noHistory = false;
        ID3D11ShaderResourceView* Height() const { return m_height.srv.Get(); }
        ID3D11ShaderResourceView* Milk() const { return m_milkHeight.srv.Get(); }   // how much white liquid lies on each texel
        void AddMilk(const MilkSplash& s) { if (m_splashes.size() < kSplashes) m_splashes.push_back(s); }   // used in the next Step
        static constexpr unsigned kSplashes = 96;
        std::string error;
        // counts drops (alive, sliding, mean radius): a GPU readback, for logs only
        std::string Stats(Gfx& g);
        // (2026-12-08, after test 86: black discs on the skin at sgtm 0.001) values gone bad or huge: the drops (not finite, fastest),
        // the skin's per-texel velocity (not finite, fastest), the height the skin shader reads (not finite, highest). A GPU readback
        // of three 1024^2 textures: for tests only (the control file's fluidDiag)
        std::string Diag(Gfx& g);

    private:
        Shader m_atlas;
        ComPtr<ID3D11ComputeShader> m_csDilate, m_csForce, m_csFilmOut, m_csFilmIn, m_csSpawn, m_csDrops, m_csMergeMark, m_csMerge, m_csSplat, m_csCompose;
        Target m_posRaw, m_duRaw, m_dvRaw, m_nrm;   // drawn
        Target m_pos, m_du, m_dv;                   // dilated
        Target m_prevPos, m_vel, m_prevVel, m_force;
        Target m_film[2], m_filmOut, m_deposit, m_occupancy, m_splat, m_height;
        ComPtr<ID3D11Buffer> m_dropBuf, m_counterBuf, m_gainBuf, m_cb, m_atlasCb;
        ComPtr<ID3D11UnorderedAccessView> m_dropUav, m_counterUav, m_gainUav, m_countsUav;
        ComPtr<ID3D11ShaderResourceView> m_dropSrv;
        ComPtr<ID3D11Buffer> m_countsBuf, m_countsLastBuf;
        ComPtr<ID3D11ShaderResourceView> m_countsLastSrv;
        ComPtr<ID3D11RasterizerState> m_rs;
        int m_filmIndex = 0;
        int m_n = 1024;
        float m_spawnCarry = 0;
        ComPtr<ID3D11ShaderResourceView> m_twinSrv, m_fallSrv;
        ComPtr<ID3D11Buffer> m_fallBuf;
        ComPtr<ID3D11UnorderedAccessView> m_fallUav;
        ComPtr<ID3D11ComputeShader> m_csFall;
        ComPtr<ID3D11ComputeShader> m_csMilkOut, m_csMilkIn, m_csMilkAdd, m_csWaterAdd;
        Target m_milk[2], m_milkDeposit, m_milkHeight;
        Target m_trail;   // (12-18) the streaks running drops leave
        ComPtr<ID3D11Buffer> m_splashBuf;
        ComPtr<ID3D11ShaderResourceView> m_splashSrv;
        std::vector<MilkSplash> m_splashes;
        int m_milkIndex = 0;
        unsigned m_frame = 0;
        bool m_reset = true;
        bool m_ok = false;
    };
}
