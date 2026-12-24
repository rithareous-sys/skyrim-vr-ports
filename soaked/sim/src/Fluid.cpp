// SPDX-License-Identifier: GPL-3.0-or-later
#include "Fluid.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace ws
{
    namespace
    {
        struct FluidCB
        {
            float gravity[4];
            float dt, invDt;
            std::uint32_t atlasSize, frame;
            float rain, sweatRate, waterZ, evaporate;
            std::uint32_t dropCount, spawnCount, spawnSeed;
            float pinRadius;
            float slideSpeed, wander, filmFlow, filmRest;
            float beadThreshold, inertia, detach, dropHeight;
            std::uint32_t blobCount, firstFrame;
            float sweatFastShare, sweatFastMul;
            float rainVolMin, rainVolMax, sweatVolMin, sweatVolMax;
            std::uint32_t rainMax, sweatMax;
            float rainPin, sweatPin, rainSlide, sweatSlide, rainTrail, sweatTrail, rainCreep, sweatCreep, sweatGrow, stillDry;
            std::uint32_t fallCount;
            float floorZ, texelWorld, fallMinRadius;
            float milkFlow, milkRest, milkFade, milkWash, milkPin, milkSlide, milkTrail, milkCreep;
            std::uint32_t splashCount;
            float milkVolMax, milkFilmShow;
            std::uint32_t zoneBase;   // (was milkPad; stage A)
            float sizeSpread, shapeVary, smallStay, accFix;   // (test 92; test 105: pad1 -> accFix)
            float slipSoft, filmSplit, flowView, bigFlow;   // (test 105; 12-18 trialPad3 -> bigFlow)
            float trailOn, trailFade, trailHeight, sweatSeep;   // (12-18) the shining streak a running drop leaves
        };
        struct SplashGpu { float at[4], p[4], to[4], dir[4]; };
        struct FallP { float pos[3], size, vel[3], life; };
        struct Drop { float pos[2], vel[2], vol, age; std::uint32_t flags; float pad; };
    }

    bool Fluid::Init(Gfx& g, const D3D11_INPUT_ELEMENT_DESC* elems, UINT nElems, std::string& err, int atlasSize, const Fluid* shaders)
    {
        m_n = atlasSize;
        m_reset = true;
        m_ok = false;   // (12-19 review: until every texture, buffer and view below was made)
        auto& dev = g.dev;
        struct { ComPtr<ID3D11ComputeShader>* cs; const char* entry; } list[] = {
            { &m_csDilate, "CSDilate" }, { &m_csForce, "CSForce" }, { &m_csFilmOut, "CSFilmOut" }, { &m_csFilmIn, "CSFilmIn" }, { &m_csSpawn, "CSSpawn" },
            { &m_csDrops, "CSDrops" }, { &m_csMergeMark, "CSMergeMark" }, { &m_csMerge, "CSMerge" }, { &m_csSplat, "CSSplat" }, { &m_csCompose, "CSCompose" }, { &m_csFall, "CSFall" },
            { &m_csMilkOut, "CSMilkOut" }, { &m_csMilkIn, "CSMilkIn" }, { &m_csMilkAdd, "CSMilkAdd" }, { &m_csWaterAdd, "CSWaterAdd" },
        };
        if (shaders && shaders != this && shaders->m_ok) {
            // the same members of the other Fluid, in the same order as the list
            const ComPtr<ID3D11ComputeShader>* from[] = {
                std::addressof(shaders->m_csDilate), std::addressof(shaders->m_csForce), std::addressof(shaders->m_csFilmOut), std::addressof(shaders->m_csFilmIn), std::addressof(shaders->m_csSpawn),
                std::addressof(shaders->m_csDrops), std::addressof(shaders->m_csMergeMark), std::addressof(shaders->m_csMerge), std::addressof(shaders->m_csSplat), std::addressof(shaders->m_csCompose), std::addressof(shaders->m_csFall),
                std::addressof(shaders->m_csMilkOut), std::addressof(shaders->m_csMilkIn), std::addressof(shaders->m_csMilkAdd), std::addressof(shaders->m_csWaterAdd),
            };
            static_assert(std::size(from) == std::size(list));
            m_atlas = shaders->m_atlas;
            for (std::size_t i = 0; i < std::size(list); ++i) {
                *list[i].cs = *from[i];
                if (!*list[i].cs) { err = std::string("shared shader missing: ") + list[i].entry; return false; }
            }
            if (!m_atlas.vs || !m_atlas.ps) { err = "shared atlas shader missing"; return false; }
        } else {
            if (!g.Compile(m_atlas, "WetFluid.hlsl", "VSAtlas", "PSAtlas", elems, nElems)) { err = m_atlas.error; return false; }
            for (auto& l : list) {
                *l.cs = g.CompileCS("WetFluid.hlsl", l.entry, err);
                if (!*l.cs) return false;
            }
        }
        const int N = m_n;
        bool made = true;
        made &= g.MakeTexture(m_posRaw, N, N, DXGI_FORMAT_R32G32B32A32_FLOAT, true, false);
        made &= g.MakeTexture(m_duRaw, N, N, DXGI_FORMAT_R16G16B16A16_FLOAT, true, false);
        made &= g.MakeTexture(m_dvRaw, N, N, DXGI_FORMAT_R16G16B16A16_FLOAT, true, false);
        made &= g.MakeTexture(m_nrm, N, N, DXGI_FORMAT_R16G16B16A16_FLOAT, true, false);
        made &= g.MakeTexture(m_pos, N, N, DXGI_FORMAT_R32G32B32A32_FLOAT, false, true);
        made &= g.MakeTexture(m_du, N, N, DXGI_FORMAT_R16G16B16A16_FLOAT, false, true);
        made &= g.MakeTexture(m_dv, N, N, DXGI_FORMAT_R16G16B16A16_FLOAT, false, true);
        made &= g.MakeTexture(m_prevPos, N, N, DXGI_FORMAT_R32G32B32A32_FLOAT, false, false);
        made &= g.MakeTexture(m_vel, N, N, DXGI_FORMAT_R32G32B32A32_FLOAT, false, true);
        made &= g.MakeTexture(m_prevVel, N, N, DXGI_FORMAT_R32G32B32A32_FLOAT, false, false);
        made &= g.MakeTexture(m_force, N, N, DXGI_FORMAT_R32G32B32A32_FLOAT, false, true);
        made &= g.MakeTexture(m_film[0], N, N, DXGI_FORMAT_R32_FLOAT, false, true);
        made &= g.MakeTexture(m_film[1], N, N, DXGI_FORMAT_R32_FLOAT, false, true);
        made &= g.MakeTexture(m_filmOut, N, N, DXGI_FORMAT_R32G32B32A32_FLOAT, false, true);
        made &= g.MakeTexture(m_deposit, N, N, DXGI_FORMAT_R32_UINT, false, true);
        made &= g.MakeTexture(m_occupancy, N, N, DXGI_FORMAT_R32_UINT, false, true);
        made &= g.MakeTexture(m_splat, N, N, DXGI_FORMAT_R32_UINT, false, true);
        made &= g.MakeTexture(m_height, N, N, DXGI_FORMAT_R16G16_FLOAT, false, true);  // height, cloth cover
        // the white liquid: its film (two, flipped each step), the track drops leave, and what the skin shader reads
        made &= g.MakeTexture(m_milk[0], N, N, DXGI_FORMAT_R32_FLOAT, false, true);
        made &= g.MakeTexture(m_milk[1], N, N, DXGI_FORMAT_R32_FLOAT, false, true);
        made &= g.MakeTexture(m_milkDeposit, N, N, DXGI_FORMAT_R32_UINT, false, true);
        made &= g.MakeTexture(m_trail, N, N, DXGI_FORMAT_R32_UINT, false, true);   // (12-18) where drops ran lately (fixed point, fades)
        made &= g.MakeTexture(m_milkHeight, N, N, DXGI_FORMAT_R16G16_FLOAT, false, true);   // x height, y the shade round a thick lump (test 73)
        m_splashSrv = g.MakeStructured(m_splashBuf, sizeof(SplashGpu), kSplashes, nullptr, true);

        // drops (structured), spawn cursor (raw), merge gains (structured)
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = sizeof(Drop) * kDrops;
        bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;   // (SRV: the game draws the bigger drops as beads)
        bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        bd.StructureByteStride = sizeof(Drop);
        dev->CreateBuffer(&bd, nullptr, &m_dropBuf);
        D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
        ud.Format = DXGI_FORMAT_UNKNOWN;
        ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        ud.Buffer.NumElements = kDrops;
        dev->CreateUnorderedAccessView(m_dropBuf.Get(), &ud, &m_dropUav);
        {
            D3D11_SHADER_RESOURCE_VIEW_DESC ds{};
            ds.Format = DXGI_FORMAT_UNKNOWN;
            ds.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
            ds.Buffer.NumElements = kDrops;
            dev->CreateShaderResourceView(m_dropBuf.Get(), &ds, &m_dropSrv);
        }
        {
            D3D11_BUFFER_DESC fd = bd;
            fd.ByteWidth = sizeof(FallP) * kFalls;
            fd.StructureByteStride = sizeof(FallP);
            fd.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
            dev->CreateBuffer(&fd, nullptr, &m_fallBuf);
            D3D11_UNORDERED_ACCESS_VIEW_DESC fu = ud;
            fu.Buffer.NumElements = kFalls;
            dev->CreateUnorderedAccessView(m_fallBuf.Get(), &fu, &m_fallUav);
            D3D11_SHADER_RESOURCE_VIEW_DESC fs{};
            fs.Format = DXGI_FORMAT_UNKNOWN;
            fs.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
            fs.Buffer.NumElements = kFalls;
            dev->CreateShaderResourceView(m_fallBuf.Get(), &fs, &m_fallSrv);
        }
        bd.ByteWidth = 4 * kDrops;
        bd.StructureByteStride = 4;
        dev->CreateBuffer(&bd, nullptr, &m_gainBuf);
        dev->CreateUnorderedAccessView(m_gainBuf.Get(), &ud, &m_gainUav);
        bd.ByteWidth = 16;
        bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
        bd.StructureByteStride = 0;
        dev->CreateBuffer(&bd, nullptr, &m_counterBuf);
        ud.Format = DXGI_FORMAT_R32_TYPELESS;
        ud.Buffer.NumElements = 4;
        ud.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
        dev->CreateUnorderedAccessView(m_counterBuf.Get(), &ud, &m_counterUav);
        dev->CreateBuffer(&bd, nullptr, &m_countsBuf);
        dev->CreateUnorderedAccessView(m_countsBuf.Get(), &ud, &m_countsUav);
        {
            D3D11_BUFFER_DESC cd = bd;
            cd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            dev->CreateBuffer(&cd, nullptr, &m_countsLastBuf);
            D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
            sd.Format = DXGI_FORMAT_R32_TYPELESS;
            sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
            sd.BufferEx.NumElements = 4;
            sd.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
            dev->CreateShaderResourceView(m_countsLastBuf.Get(), &sd, &m_countsLastSrv);
        }
        m_cb = g.MakeCB<FluidCB>();
        m_atlasCb = g.MakeBuffer(16, D3D11_BIND_CONSTANT_BUFFER, true, 0, nullptr);

        D3D11_RASTERIZER_DESC rd{};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;
        dev->CreateRasterizerState(&rd, &m_rs);
        SetTwins(g, std::vector<std::uint32_t>(static_cast<std::size_t>(m_n) * m_n, 0xFFFFFFFFu));
        // (12-19 review) out of video memory (several actors at 1024) left null views here, and Step / Stats then used them
        if (!made || !m_splashSrv || !m_dropUav || !m_dropSrv || !m_fallUav || !m_fallSrv || !m_gainUav || !m_counterUav || !m_countsUav ||
            !m_countsLastSrv || !m_cb || !m_atlasCb || !m_rs || !m_twinSrv) {
            err = "could not make the water's textures or buffers (video memory?)";
            return false;
        }
        m_ok = true;
        return true;
    }

    void Fluid::SetTwins(Gfx& g, const std::vector<std::uint32_t>& twins)
    {
        if (twins.size() != static_cast<std::size_t>(m_n) * m_n) return;
        D3D11_TEXTURE2D_DESC td{};
        td.Width = td.Height = m_n;
        td.MipLevels = td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R32_UINT;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_IMMUTABLE;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA init{ twins.data(), static_cast<UINT>(m_n * 4), 0 };
        ComPtr<ID3D11Texture2D> t;
        ComPtr<ID3D11ShaderResourceView> v;
        if (SUCCEEDED(g.dev->CreateTexture2D(&td, &init, &t)) && SUCCEEDED(g.dev->CreateShaderResourceView(t.Get(), nullptr, &v))) {
            m_twinSrv = v;   // (12-19 review: on a failure the last twins stay; a null one read as texel 0,0 for every drop at a seam)
        }
    }

    std::string Fluid::Stats(Gfx& g)
    {
        if (!m_ok) return "";
        D3D11_BUFFER_DESC bd{};
        m_dropBuf->GetDesc(&bd);
        bd.Usage = D3D11_USAGE_STAGING;
        bd.BindFlags = 0;
        bd.MiscFlags = 0;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Buffer> st;
        if (FAILED(g.dev->CreateBuffer(&bd, nullptr, &st)) || !st) return "";   // (12-19 review)
        g.ctx->CopyResource(st.Get(), m_dropBuf.Get());
        D3D11_MAPPED_SUBRESOURCE m{};
        if (FAILED(g.ctx->Map(st.Get(), 0, D3D11_MAP_READ, 0, &m))) return "";
        const Drop* d = static_cast<const Drop*>(m.pData);
        unsigned n[2] = {}, slide[2] = {}, still[2] = {};
        double rsum[2] = {}, rmax[2] = {};
        unsigned milkN = 0, milkSlide = 0;
        for (unsigned i = 0; i < kDrops; ++i) {
            if (d[i].vol <= 0) continue;
            if (d[i].flags & 8) {
                ++milkN;
                if (std::hypot(d[i].vel[0], d[i].vel[1]) > 2.0) ++milkSlide;
                continue;
            }
            const int k = (d[i].flags & 1) ? 1 : 0;
            ++n[k];
            const double r = std::cbrt(d[i].vol);
            rsum[k] += r;
            rmax[k] = std::max(rmax[k], r);
            const double v = std::hypot(d[i].vel[0], d[i].vel[1]);
            if (v > 2.0) ++slide[k];
            else if (v < 0.3) ++still[k];
        }
        g.ctx->Unmap(st.Get(), 0);
        unsigned falling = 0;
        {
            D3D11_BUFFER_DESC fd{};
            m_fallBuf->GetDesc(&fd);
            fd.Usage = D3D11_USAGE_STAGING;
            fd.BindFlags = 0;
            fd.MiscFlags = 0;
            fd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            ComPtr<ID3D11Buffer> fst;
            g.dev->CreateBuffer(&fd, nullptr, &fst);
            g.ctx->CopyResource(fst.Get(), m_fallBuf.Get());
            D3D11_MAPPED_SUBRESOURCE fm{};
            if (SUCCEEDED(g.ctx->Map(fst.Get(), 0, D3D11_MAP_READ, 0, &fm))) {
                const FallP* f = static_cast<const FallP*>(fm.pData);
                for (unsigned i = 0; i < kFalls; ++i) if (f[i].life > 0) ++falling;
                g.ctx->Unmap(fst.Get(), 0);
            }
        }
        unsigned fallen = 0;   // drops that left the skin so far (and their splash droplets)
        {
            D3D11_BUFFER_DESC cd{};
            m_counterBuf->GetDesc(&cd);
            cd.Usage = D3D11_USAGE_STAGING;
            cd.BindFlags = 0;
            cd.MiscFlags = 0;
            cd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            ComPtr<ID3D11Buffer> cst;
            g.dev->CreateBuffer(&cd, nullptr, &cst);
            g.ctx->CopyResource(cst.Get(), m_counterBuf.Get());
            D3D11_MAPPED_SUBRESOURCE cm{};
            if (SUCCEEDED(g.ctx->Map(cst.Get(), 0, D3D11_MAP_READ, 0, &cm))) { fallen = static_cast<const std::uint32_t*>(cm.pData)[1]; g.ctx->Unmap(cst.Get(), 0); }
        }
        // the white film: how much there is and how far it has spread (texels with some / with more than what clings)
        double milkSum = 0;
        unsigned milkSome = 0, milkRun = 0;
        {
            D3D11_TEXTURE2D_DESC td{};
            m_milk[m_milkIndex].tex->GetDesc(&td);
            td.Usage = D3D11_USAGE_STAGING;
            td.BindFlags = 0;
            td.MiscFlags = 0;
            td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            ComPtr<ID3D11Texture2D> mt;
            if (SUCCEEDED(g.dev->CreateTexture2D(&td, nullptr, &mt))) {
                g.ctx->CopyResource(mt.Get(), m_milk[m_milkIndex].tex.Get());
                D3D11_MAPPED_SUBRESOURCE mm{};
                if (SUCCEEDED(g.ctx->Map(mt.Get(), 0, D3D11_MAP_READ, 0, &mm))) {
                    for (UINT y = 0; y < td.Height; ++y) {
                        const float* row = reinterpret_cast<const float*>(static_cast<const char*>(mm.pData) + y * mm.RowPitch);
                        for (UINT x = 0; x < td.Width; ++x) {
                            const float v = row[x];
                            if (v > 0.004f) { milkSum += v; ++milkSome; }
                            if (v > 0.05f) ++milkRun;
                        }
                    }
                    g.ctx->Unmap(mt.Get(), 0);
                }
            }
        }
        char buf[280];
        std::snprintf(buf, sizeof(buf), "rain %u (sliding %u, still %u, r %.2f/%.2f)  sweat %u (sliding %u, still %u, r %.2f/%.2f)",
                      n[0], slide[0], still[0], n[0] ? rsum[0] / n[0] : 0.0, rmax[0], n[1], slide[1], still[1], n[1] ? rsum[1] / n[1] : 0.0, rmax[1]);
        char mbuf[96];
        std::snprintf(mbuf, sizeof(mbuf), " film %.1f over %u texels (%u thick)", milkSum, milkSome, milkRun);
        return std::string(buf) + "  white " + std::to_string(milkN) + " (sliding " + std::to_string(milkSlide) + ")" + mbuf + "  falling " + std::to_string(falling) + " (so far " + std::to_string(fallen) + ")";
        return buf;
    }

    std::string Fluid::Diag(Gfx& g)
    {
        if (!m_ok) return "";
        auto readTex = [&](ID3D11Texture2D* a_tex, const std::function<void(const char*, UINT, UINT, UINT)>& a_row) {
            D3D11_TEXTURE2D_DESC td{};
            a_tex->GetDesc(&td);
            td.Usage = D3D11_USAGE_STAGING;
            td.BindFlags = 0;
            td.MiscFlags = 0;
            td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            ComPtr<ID3D11Texture2D> st;
            if (FAILED(g.dev->CreateTexture2D(&td, nullptr, &st))) return;
            g.ctx->CopyResource(st.Get(), a_tex);
            D3D11_MAPPED_SUBRESOURCE m{};
            if (FAILED(g.ctx->Map(st.Get(), 0, D3D11_MAP_READ, 0, &m))) return;
            for (UINT y = 0; y < td.Height; ++y) {
                a_row(static_cast<const char*>(m.pData) + y * m.RowPitch, td.Width, y, td.Height);
            }
            g.ctx->Unmap(st.Get(), 0);
        };
        // the drops
        unsigned dBad = 0, dAlive = 0;
        double dFast = 0, dVolMax = 0;
        {
            D3D11_BUFFER_DESC bd{};
            m_dropBuf->GetDesc(&bd);
            bd.Usage = D3D11_USAGE_STAGING;
            bd.BindFlags = 0;
            bd.MiscFlags = 0;
            bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            ComPtr<ID3D11Buffer> st;
            if (SUCCEEDED(g.dev->CreateBuffer(&bd, nullptr, &st))) {
                g.ctx->CopyResource(st.Get(), m_dropBuf.Get());
                D3D11_MAPPED_SUBRESOURCE m{};
                if (SUCCEEDED(g.ctx->Map(st.Get(), 0, D3D11_MAP_READ, 0, &m))) {
                    const Drop* d = static_cast<const Drop*>(m.pData);
                    for (unsigned i = 0; i < kDrops; ++i) {
                        const bool fin = std::isfinite(d[i].pos[0]) && std::isfinite(d[i].pos[1]) && std::isfinite(d[i].vel[0]) && std::isfinite(d[i].vel[1]) &&
                                         std::isfinite(d[i].vol);
                        if (!fin) { ++dBad; continue; }
                        if (d[i].vol <= 0) continue;
                        ++dAlive;
                        dFast = std::max(dFast, static_cast<double>(std::hypot(d[i].vel[0], d[i].vel[1])));
                        dVolMax = std::max(dVolMax, static_cast<double>(d[i].vol));
                    }
                    g.ctx->Unmap(st.Get(), 0);
                }
            }
        }
        // the skin's velocity per texel (units / s; from the positions of the last two steps)
        unsigned vBad = 0, vOver = 0;
        double vFast = 0;
        readTex(m_vel.tex.Get(), [&](const char* a_row, UINT a_w, UINT, UINT) {
            const float* r = reinterpret_cast<const float*>(a_row);
            for (UINT x = 0; x < a_w; ++x) {
                const float* v = r + x * 4;
                if (!std::isfinite(v[0]) || !std::isfinite(v[1]) || !std::isfinite(v[2])) { ++vBad; continue; }
                const double s = std::sqrt(double(v[0]) * v[0] + double(v[1]) * v[1] + double(v[2]) * v[2]);
                vFast = std::max(vFast, s);
                if (s > 1000.0) ++vOver;
            }
        });
        // the height the skin shader reads (half floats: height, cloth cover)
        unsigned hBad = 0, hSome = 0;
        float hMax = 0;
        readTex(m_height.tex.Get(), [&](const char* a_row, UINT a_w, UINT, UINT) {
            const std::uint16_t* r = reinterpret_cast<const std::uint16_t*>(a_row);
            for (UINT x = 0; x < a_w; ++x) {
                const std::uint16_t h = r[x * 2];
                if ((h & 0x7C00) == 0x7C00) { ++hBad; continue; }
                // half -> float (normal numbers; subnormals count as 0)
                const int e = (h >> 10) & 0x1F;
                const float f = e == 0 ? 0.0f : std::ldexp(1.0f + (h & 0x3FF) / 1024.0f, e - 15) * ((h & 0x8000) ? -1.0f : 1.0f);
                if (f > 0.004f) ++hSome;
                hMax = std::max(hMax, f);
            }
        });
        char buf[320];
        std::snprintf(buf, sizeof(buf), "diag: drops %u alive, %u not finite, fastest %.1f, biggest %.1f; skin velocity %u not finite, %u over 1000, fastest %.0f; height %u not finite, %u wet, highest %.3f",
                      dAlive, dBad, dFast, dVolMax, vBad, vOver, vFast, hBad, hSome, hMax);
        return buf;
    }

    void Fluid::Step(Gfx& g, const FluidParams& p, float dt, ID3D11ShaderResourceView* blobs, ID3D11ShaderResourceView* zones, unsigned blobCount,
                     const std::function<void()>& drawAtlas)
    {
        if (!m_ok || !p.enabled) return;
        auto& ctx = g.ctx;
        dt = std::clamp(dt, 1.0f / 240.0f, 1.0f / 20.0f);
        ++m_frame;
        const UINT zero4[4] = {};
        if (m_reset) {
            const float z[4] = {};
            ctx->ClearUnorderedAccessViewFloat(m_film[0].uav.Get(), z);
            ctx->ClearUnorderedAccessViewFloat(m_film[1].uav.Get(), z);
            ctx->ClearUnorderedAccessViewUint(m_dropUav.Get(), zero4);
            ctx->ClearUnorderedAccessViewUint(m_gainUav.Get(), zero4);
            ctx->ClearUnorderedAccessViewUint(m_fallUav.Get(), zero4);
            ctx->ClearUnorderedAccessViewUint(m_deposit.uav.Get(), zero4);
            ctx->ClearUnorderedAccessViewFloat(m_milk[0].uav.Get(), z);
            ctx->ClearUnorderedAccessViewFloat(m_milk[1].uav.Get(), z);
            ctx->ClearUnorderedAccessViewUint(m_milkDeposit.uav.Get(), zero4);
            ctx->ClearUnorderedAccessViewUint(m_trail.uav.Get(), zero4);
            m_splashes.clear();
        }

        FluidCB cb{};
        cb.gravity[2] = -686.0f;
        cb.dt = dt;
        cb.invDt = 1.0f / dt;
        cb.atlasSize = static_cast<std::uint32_t>(m_n);
        cb.frame = m_frame;
        cb.rain = p.rain;
        cb.sweatRate = p.sweat;
        cb.waterZ = p.waterZ;
        cb.evaporate = p.evaporate;
        cb.dropCount = kDrops;
        m_spawnCarry += p.spawnPerSecond * spawnScale * dt * (p.rain > 0.01f || p.sweat > 0.01f ? 1.0f : 0.3f);
        cb.spawnCount = static_cast<std::uint32_t>(m_spawnCarry);
        m_spawnCarry -= cb.spawnCount;
        cb.spawnSeed = m_frame * 2654435761u;
        cb.pinRadius = p.pinRadius;
        cb.slideSpeed = p.slideSpeed;
        cb.wander = p.wander;
        cb.filmFlow = p.filmFlow;
        cb.filmRest = p.filmRest;
        cb.beadThreshold = p.beadThreshold;
        cb.inertia = p.inertia;
        cb.detach = p.detach;
        cb.dropHeight = p.dropHeight;
        cb.blobCount = blobCount;
        cb.zoneBase = p.zoneBase;
        cb.sizeSpread = p.sizeSpread;
        cb.shapeVary = p.shapeVary;
        cb.smallStay = p.smallStay;
        cb.accFix = p.accFix;
        cb.slipSoft = p.slipSoft;
        cb.filmSplit = p.filmSplit;
        cb.flowView = p.flowView;
        cb.bigFlow = p.bigFlow;
        cb.trailOn = p.trailOn;
        cb.trailFade = p.trailSeconds > 0.05f ? 1.0f / p.trailSeconds : 20.0f;
        cb.trailHeight = p.trailHeight;
        cb.sweatSeep = std::max(p.sweatSeep, 0.0f);   // (12-18) a new sweat bead swells from a point
        cb.firstFrame = (m_reset || noHistory) ? 1 : 0;
        noHistory = false;
        cb.sweatFastShare = p.sweatFastShare;
        cb.sweatFastMul = p.sweatFastMul;
        const float s3 = sizeScale * sizeScale * sizeScale;
        cb.rainVolMin = std::min(p.rainVolMin, p.rainVolMax) * s3;
        cb.rainVolMax = std::max(p.rainVolMin, p.rainVolMax) * s3;
        cb.sweatVolMin = std::min(p.sweatVolMin, p.sweatVolMax) * s3;
        cb.sweatVolMax = std::max(p.sweatVolMin, p.sweatVolMax) * s3;
        cb.rainMax = static_cast<std::uint32_t>(std::max(0.0f, p.rainMax * countScale));
        cb.sweatMax = static_cast<std::uint32_t>(std::max(0.0f, p.sweatMax * countScale));
        cb.rainPin = p.rainPin * sizeScale;
        cb.sweatPin = p.sweatPin * sizeScale;
        cb.rainSlide = p.rainSlide;
        cb.sweatSlide = p.sweatSlide;
        cb.rainTrail = p.rainTrail;
        cb.sweatTrail = p.sweatTrail;
        cb.rainCreep = p.rainCreep * sizeScale;
        cb.sweatCreep = p.sweatCreep * sizeScale;
        cb.sweatGrow = p.sweatGrow * s3;
        cb.stillDry = p.stillDry;
        cb.fallCount = p.falls ? kFalls : 0;
        cb.floorZ = floorZ;
        cb.texelWorld = texelWorld;
        cb.fallMinRadius = p.fallMinRadius * sizeScale;
        cb.milkFlow = p.milkFlow;
        cb.milkRest = p.milkRest;
        cb.milkFade = p.milkFade;
        cb.milkWash = p.milkWash;
        cb.milkPin = p.milkPin * sizeScale;
        cb.milkSlide = p.milkSlide;
        cb.milkTrail = p.milkTrail;
        cb.milkCreep = p.milkCreep * sizeScale;
        cb.milkVolMax = p.milkVolMax * s3;
        cb.milkFilmShow = p.milkFilmShow;
        cb.splashCount = static_cast<std::uint32_t>(std::min<std::size_t>(m_splashes.size(), kSplashes));
        std::uint32_t waterSplashes = 0;   // (a squirt's: laid on the water's film after it has run this step)
        if (cb.splashCount > 0) {
            SplashGpu sg[kSplashes]{};
            for (std::uint32_t k = 0; k < cb.splashCount; ++k) {
                const auto& m = m_splashes[k];
                sg[k] = { { m.at[0], m.at[1], m.at[2], m.radius }, { m.film, m.dropChance, m.dropVol * s3, static_cast<float>((m_frame * 7 + k * 13) % 997) },
                          { m.to[0], m.to[1], m.to[2], (m.blob ? 3.0f : (m.chain ? 2.0f : (m.line ? 1.0f : 0.0f))) + (m.water ? 10.0f : 0.0f) },
                          { m.dir[0], m.dir[1], m.dir[2], m.depth } };
                if (m.water) ++waterSplashes;
            }
            g.Upload(m_splashBuf.Get(), sg, sizeof(sg));
        }
        m_splashes.clear();
        g.Upload(m_cb.Get(), &cb, sizeof(cb));

        // 1. the body into the atlas
        const float clear[4] = { 0, 0, 0, 0 };
        ID3D11RenderTargetView* rtvs[4] = { m_posRaw.rtv.Get(), m_duRaw.rtv.Get(), m_dvRaw.rtv.Get(), m_nrm.rtv.Get() };
        for (auto* r : rtvs) ctx->ClearRenderTargetView(r, clear);
        ctx->OMSetRenderTargets(4, rtvs, nullptr);
        ctx->OMSetDepthStencilState(nullptr, 0);
        ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        D3D11_VIEWPORT vp{ 0, 0, static_cast<float>(m_n), static_cast<float>(m_n), 0, 1 };
        ctx->RSSetViewports(1, &vp);
        ctx->RSSetState(m_rs.Get());
        ctx->IASetInputLayout(m_atlas.layout.Get());
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(m_atlas.vs.Get(), nullptr, 0);
        ctx->PSSetShader(m_atlas.ps.Get(), nullptr, 0);
        drawAtlas();
        ctx->OMSetRenderTargets(0, nullptr, nullptr);

        // compute passes
        ID3D11Buffer* cbs[] = { m_cb.Get() };
        ctx->CSSetConstantBuffers(0, 1, cbs);
        ID3D11ShaderResourceView* wet[2] = { blobs, zones };
        ctx->CSSetShaderResources(22, 2, wet);
        ID3D11ShaderResourceView* nullSrv[16] = {};
        ID3D11UnorderedAccessView* nullUav[8] = {};
        const UINT groups = static_cast<UINT>(m_n) / 8;
        const UINT dropGroups = (kDrops + 63) / 64;
        using Srvs = std::vector<ID3D11ShaderResourceView*>;
        using Uavs = std::vector<std::pair<UINT, ID3D11UnorderedAccessView*>>;
        auto bind = [&](const Srvs& srvs, const Uavs& uavs) {
            ctx->CSSetShaderResources(0, 16, nullSrv);
            ctx->CSSetUnorderedAccessViews(0, 8, nullUav, nullptr);
            UINT i = 0;
            for (auto* s : srvs) { if (s) ctx->CSSetShaderResources(i, 1, &s); ++i; }
            for (auto& [slot, u] : uavs) ctx->CSSetUnorderedAccessViews(slot, 1, &u, nullptr);
        };
        Target& filmCur = m_film[m_filmIndex];
        Target& filmNext = m_film[1 - m_filmIndex];

        // 2. dilate
        bind(Srvs{ m_posRaw.srv.Get(), m_duRaw.srv.Get(), m_dvRaw.srv.Get() }, Uavs{ { 0, m_pos.uav.Get() }, { 1, m_du.uav.Get() }, { 2, m_dv.uav.Get() } });
        ctx->CSSetShader(m_csDilate.Get(), nullptr, 0);
        ctx->Dispatch(groups, groups, 1);
        // 3. force (and the texel velocity)
        bind(Srvs{ m_pos.srv.Get(), m_du.srv.Get(), m_dv.srv.Get(), m_nrm.srv.Get(), m_prevPos.srv.Get(), m_prevVel.srv.Get() }, Uavs{ { 3, m_vel.uav.Get() }, { 4, m_force.uav.Get() } });
        ctx->CSSetShader(m_csForce.Get(), nullptr, 0);
        ctx->Dispatch(groups, groups, 1);
        // 4. film: out, then in (with the trail water drops left last step)
        bind(Srvs{ nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, m_force.srv.Get(), filmCur.srv.Get() }, Uavs{ { 6, m_filmOut.uav.Get() } });
        ctx->CSSetShader(m_csFilmOut.Get(), nullptr, 0);
        ctx->Dispatch(groups, groups, 1);
        bind(Srvs{ m_pos.srv.Get(), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, filmCur.srv.Get(), m_filmOut.srv.Get() }, Uavs{ { 5, filmNext.uav.Get() }, { 7, m_deposit.uav.Get() } });
        ctx->CSSetShader(m_csFilmIn.Get(), nullptr, 0);
        ctx->Dispatch(groups, groups, 1);
        ctx->ClearUnorderedAccessViewUint(m_deposit.uav.Get(), zero4);
        // 4a. clear water put on the skin this step (a squirt): the water's film and water drops
        if (waterSplashes > 0) {
            bind(Srvs{ m_pos.srv.Get(), nullptr, nullptr, m_nrm.srv.Get() }, Uavs{ { 1, m_dropUav.Get() }, { 2, m_counterUav.Get() }, { 5, filmNext.uav.Get() } });
            ID3D11ShaderResourceView* ss = m_splashSrv.Get();
            ctx->CSSetShaderResources(13, 1, &ss);
            ctx->CSSetShader(m_csWaterAdd.Get(), nullptr, 0);
            ctx->Dispatch(groups, groups, 1);
        }
        // 4b. the white film: out, in (with the white track drops left last step), and what was put on it this step
        Target& milkCur = m_milk[m_milkIndex];
        Target& milkNext = m_milk[1 - m_milkIndex];
        {
            ID3D11ShaderResourceView* mc = milkCur.srv.Get();
            bind(Srvs{ m_pos.srv.Get(), nullptr, nullptr, nullptr, nullptr, nullptr, m_force.srv.Get() }, Uavs{ { 6, m_filmOut.uav.Get() } });
            ctx->CSSetShaderResources(12, 1, &mc);
            ctx->CSSetShader(m_csMilkOut.Get(), nullptr, 0);
            ctx->Dispatch(groups, groups, 1);
            bind(Srvs{ m_pos.srv.Get(), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, m_filmOut.srv.Get() }, Uavs{ { 5, milkNext.uav.Get() }, { 7, m_milkDeposit.uav.Get() } });
            ctx->CSSetShaderResources(12, 1, &mc);
            ctx->CSSetShader(m_csMilkIn.Get(), nullptr, 0);
            ctx->Dispatch(groups, groups, 1);
            ctx->ClearUnorderedAccessViewUint(m_milkDeposit.uav.Get(), zero4);
            if (cb.splashCount > 0) {
                bind(Srvs{ m_pos.srv.Get(), nullptr, nullptr, m_nrm.srv.Get() }, Uavs{ { 1, m_dropUav.Get() }, { 2, m_counterUav.Get() }, { 5, milkNext.uav.Get() } });
                ID3D11ShaderResourceView* ss = m_splashSrv.Get();
                ctx->CSSetShaderResources(13, 1, &ss);
                ctx->CSSetShader(m_csMilkAdd.Get(), nullptr, 0);
                ctx->Dispatch(groups, groups, 1);
            }
        }
        // 5. spawn
        if (cb.spawnCount > 0) {
            bind(Srvs{ m_pos.srv.Get(), m_du.srv.Get(), nullptr, m_nrm.srv.Get(), nullptr, nullptr, nullptr, filmNext.srv.Get() }, Uavs{ { 1, m_dropUav.Get() }, { 2, m_counterUav.Get() } });
            ID3D11ShaderResourceView* cl = m_countsLastSrv.Get();
            ctx->CSSetShaderResources(10, 1, &cl);
            ctx->CSSetShader(m_csSpawn.Get(), nullptr, 0);
            ctx->Dispatch((cb.spawnCount + 63) / 64, 1, 1);
        }
        // 6. drops
        ctx->ClearUnorderedAccessViewUint(m_countsUav.Get(), zero4);
        bind(Srvs{ m_pos.srv.Get(), m_du.srv.Get(), nullptr, m_nrm.srv.Get(), nullptr, m_vel.srv.Get(), m_force.srv.Get() }, Uavs{ { 0, m_trail.uav.Get() }, { 1, m_dropUav.Get() }, { 2, m_counterUav.Get() }, { 3, m_gainUav.Get() }, { 4, m_countsUav.Get() }, { 5, m_milkDeposit.uav.Get() }, { 6, m_fallUav.Get() }, { 7, m_deposit.uav.Get() } });   // (u0: the streaks, 12-18)
        { ID3D11ShaderResourceView* tw = m_twinSrv.Get(); ctx->CSSetShaderResources(11, 1, &tw); }
        ctx->CSSetShader(m_csDrops.Get(), nullptr, 0);
        ctx->Dispatch(dropGroups, 1, 1);
        // 6b. falling drops
        bind(Srvs{}, Uavs{ { 2, m_counterUav.Get() }, { 6, m_fallUav.Get() } });
        ctx->CSSetShader(m_csFall.Get(), nullptr, 0);
        ctx->Dispatch((kFalls + 63) / 64, 1, 1);
        // 7. merge
        ctx->ClearUnorderedAccessViewUint(m_occupancy.uav.Get(), zero4);
        bind(Srvs{}, Uavs{ { 1, m_dropUav.Get() }, { 7, m_occupancy.uav.Get() } });
        ctx->CSSetShader(m_csMergeMark.Get(), nullptr, 0);
        ctx->Dispatch(dropGroups, 1, 1);
        bind(Srvs{}, Uavs{ { 1, m_dropUav.Get() }, { 3, m_gainUav.Get() }, { 7, m_occupancy.uav.Get() } });
        ctx->CSSetShader(m_csMerge.Get(), nullptr, 0);
        ctx->Dispatch(dropGroups, 1, 1);
        // 8. splat, compose
        ctx->ClearUnorderedAccessViewUint(m_splat.uav.Get(), zero4);
        ctx->ClearUnorderedAccessViewUint(m_occupancy.uav.Get(), zero4);   // (now the white drops' heights)
        bind(Srvs{}, Uavs{ { 1, m_dropUav.Get() }, { 5, m_splat.uav.Get() }, { 7, m_occupancy.uav.Get() } });
        ctx->CSSetShader(m_csSplat.Get(), nullptr, 0);
        ctx->Dispatch(dropGroups, 1, 1);
        ID3D11ShaderResourceView* splatSrv = m_splat.srv.Get();
        bind(Srvs{ m_pos.srv.Get(), m_du.srv.Get(), m_dv.srv.Get(), nullptr, nullptr, nullptr, m_force.srv.Get(), filmNext.srv.Get() }, Uavs{ { 0, m_height.uav.Get() }, { 1, m_milkHeight.uav.Get() }, { 2, m_trail.uav.Get() } });   // (test 105: pos, dv, force for the check views)
        ctx->CSSetShaderResources(9, 1, &splatSrv);
        { ID3D11ShaderResourceView* mn = milkNext.srv.Get(); ctx->CSSetShaderResources(12, 1, &mn); }
        { ID3D11ShaderResourceView* ms = m_occupancy.srv.Get(); ctx->CSSetShaderResources(14, 1, &ms); }
        ctx->CSSetShader(m_csCompose.Get(), nullptr, 0);
        ctx->Dispatch(groups, groups, 1);
        bind(Srvs{}, Uavs{});
        ctx->CSSetShader(nullptr, nullptr, 0);

        // history for the next step
        ctx->CopyResource(m_prevPos.tex.Get(), m_pos.tex.Get());
        ctx->CopyResource(m_prevVel.tex.Get(), m_vel.tex.Get());
        ctx->CopyResource(m_countsLastBuf.Get(), m_countsBuf.Get());
        m_filmIndex = 1 - m_filmIndex;
        m_milkIndex = 1 - m_milkIndex;
        m_reset = false;
    }
}
