// SPDX-License-Identifier: GPL-3.0-or-later
// The part of the D3D11 helpers that needs only a device and a context: textures, buffers, shaders compiled at run time.
// Shared by WetSim and the game plugin (which fills dev / ctx with the game's own).
#include "Gfx.h"

#include <d3dcompiler.h>

#include <cstring>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace ws
{
    namespace
    {
        std::string U8(const fs::path& p) { const auto s = p.u8string(); return std::string(s.begin(), s.end()); }
    }

    bool Gfx::MakeTexture(Target& t, int w, int h, DXGI_FORMAT fmt, bool rtv, bool uav)
    {
        t = {};
        t.w = w;
        t.h = h;
        t.fmt = fmt;
        D3D11_TEXTURE2D_DESC td{};
        td.Width = w;
        td.Height = h;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.SampleDesc.Count = 1;
        td.Format = fmt;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | (rtv ? D3D11_BIND_RENDER_TARGET : 0) | (uav ? D3D11_BIND_UNORDERED_ACCESS : 0);
        if (FAILED(dev->CreateTexture2D(&td, nullptr, &t.tex))) return false;
        dev->CreateShaderResourceView(t.tex.Get(), nullptr, &t.srv);
        if (rtv) dev->CreateRenderTargetView(t.tex.Get(), nullptr, &t.rtv);
        if (uav) dev->CreateUnorderedAccessView(t.tex.Get(), nullptr, &t.uav);
        return t.srv && (!rtv || t.rtv) && (!uav || t.uav);   // (12-19 review: a view that failed is a failure too)
    }

    namespace
    {
        class Includer : public ID3DInclude
        {
        public:
            explicit Includer(const std::vector<fs::path>& dirs) : m_dirs(dirs) {}
            HRESULT __stdcall Open(D3D_INCLUDE_TYPE, LPCSTR name, LPCVOID, LPCVOID* data, UINT* bytes) override
            {
                for (const auto& d : m_dirs) {
                    std::ifstream f(d / name, std::ios::binary);
                    if (!f) continue;
                    std::ostringstream ss;
                    ss << f.rdbuf();
                    m_bufs.push_back(ss.str());
                    *data = m_bufs.back().data();
                    *bytes = static_cast<UINT>(m_bufs.back().size());
                    return S_OK;
                }
                return E_FAIL;
            }
            HRESULT __stdcall Close(LPCVOID) override { return S_OK; }

        private:
            const std::vector<fs::path>& m_dirs;
            std::vector<std::string> m_bufs;
        };
    }

    bool Gfx::Compile(Shader& out, const std::string& file, const char* vsEntry, const char* psEntry, const D3D11_INPUT_ELEMENT_DESC* elems, UINT nElems,
                      const std::vector<std::pair<std::string, std::string>>& defines)
    {
        out.error.clear();
        fs::path path;
        for (const auto& d : shaderDirs)
            if (fs::exists(d / file)) { path = d / file; break; }
        if (path.empty()) { out.error = "shader not found: " + file; return false; }
        std::ifstream f(path, std::ios::binary);
        std::ostringstream ss;
        ss << f.rdbuf();
        const std::string src = ss.str();
        std::vector<D3D_SHADER_MACRO> macros;
        for (const auto& [k, v] : defines) macros.push_back({ k.c_str(), v.c_str() });
        if (g_stereo) macros.push_back({ "WET_VR", "1" });
        macros.push_back({ nullptr, nullptr });
        Includer inc(shaderDirs);
        const UINT cflags = D3DCOMPILE_OPTIMIZATION_LEVEL3 | D3DCOMPILE_PACK_MATRIX_ROW_MAJOR;
        auto build = [&](const char* entry, const char* target, ComPtr<ID3DBlob>& code) {
            ComPtr<ID3DBlob> err;
            const HRESULT hr = D3DCompile(src.data(), src.size(), U8(path).c_str(), macros.data(), &inc, entry, target, cflags, 0, &code, &err);
            if (err) out.error += std::string(static_cast<const char*>(err->GetBufferPointer()), err->GetBufferSize());
            return SUCCEEDED(hr);
        };
        ComPtr<ID3DBlob> vsCode, psCode;
        Shader s;
        if (vsEntry) {
            if (!build(vsEntry, "vs_5_0", vsCode)) return false;
            dev->CreateVertexShader(vsCode->GetBufferPointer(), vsCode->GetBufferSize(), nullptr, &s.vs);
            if (elems) dev->CreateInputLayout(elems, nElems, vsCode->GetBufferPointer(), vsCode->GetBufferSize(), &s.layout);
        }
        if (psEntry) {
            if (!build(psEntry, "ps_5_0", psCode)) return false;
            dev->CreatePixelShader(psCode->GetBufferPointer(), psCode->GetBufferSize(), nullptr, &s.ps);
        }
        s.error = out.error;
        out = s;
        return true;
    }

    ComPtr<ID3D11ComputeShader> Gfx::CompileCS(const std::string& file, const char* entry, std::string& error)
    {
        fs::path path;
        for (const auto& d : shaderDirs)
            if (fs::exists(d / file)) { path = d / file; break; }
        if (path.empty()) { error = "shader not found: " + file; return nullptr; }
        std::ifstream f(path, std::ios::binary);
        std::ostringstream ss;
        ss << f.rdbuf();
        const std::string src = ss.str();
        Includer inc(shaderDirs);
        const D3D_SHADER_MACRO vr[]{ { "WET_VR", "1" }, { nullptr, nullptr } };
        ComPtr<ID3DBlob> code, err;
        const HRESULT hr = D3DCompile(src.data(), src.size(), U8(path).c_str(), g_stereo ? vr : nullptr, &inc, entry, "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3 | D3DCOMPILE_PACK_MATRIX_ROW_MAJOR, 0, &code, &err);
        if (err) error += std::string(static_cast<const char*>(err->GetBufferPointer()), err->GetBufferSize());
        if (FAILED(hr)) return nullptr;
        ComPtr<ID3D11ComputeShader> cs;
        dev->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &cs);
        return cs;
    }

    ComPtr<ID3D11Buffer> Gfx::MakeBuffer(UINT bytes, UINT bind, bool dynamic, UINT stride, const void* init, UINT misc)
    {
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = (bind & D3D11_BIND_CONSTANT_BUFFER) ? ((bytes + 15) & ~15u) : bytes;
        bd.Usage = dynamic ? D3D11_USAGE_DYNAMIC : D3D11_USAGE_IMMUTABLE;
        bd.BindFlags = bind;
        bd.CPUAccessFlags = dynamic ? D3D11_CPU_ACCESS_WRITE : 0;
        bd.MiscFlags = misc;
        bd.StructureByteStride = stride;
        D3D11_SUBRESOURCE_DATA sd{ init, 0, 0 };
        ComPtr<ID3D11Buffer> b;
        dev->CreateBuffer(&bd, init ? &sd : nullptr, &b);
        return b;
    }

    ComPtr<ID3D11ShaderResourceView> Gfx::MakeStructured(ComPtr<ID3D11Buffer>& buf, UINT stride, UINT count, const void* init, bool dynamic)
    {
        buf = MakeBuffer(stride * count, D3D11_BIND_SHADER_RESOURCE, dynamic, stride, init, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED);
        D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
        sd.Format = DXGI_FORMAT_UNKNOWN;
        sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        sd.Buffer.NumElements = count;
        ComPtr<ID3D11ShaderResourceView> srv;
        dev->CreateShaderResourceView(buf.Get(), &sd, &srv);
        return srv;
    }

    void Gfx::Upload(ID3D11Buffer* buf, const void* data, size_t bytes)
    {
        D3D11_MAPPED_SUBRESOURCE m{};
        if (SUCCEEDED(ctx->Map(buf, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
            std::memcpy(m.pData, data, bytes);
            ctx->Unmap(buf, 0);
        }
    }
}
