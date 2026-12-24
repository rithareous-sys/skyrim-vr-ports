// SPDX-License-Identifier: GPL-3.0-or-later
// WetSim: D3D11 helpers (device, render targets, shaders compiled at run time so they can be edited without a rebuild, DDS textures).
#pragma once
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace ws
{
    using Microsoft::WRL::ComPtr;

    inline bool g_stereo = false;   // (VR port) the shaders are compiled with WET_VR

    struct Target
    {
        ComPtr<ID3D11Texture2D> tex;
        ComPtr<ID3D11RenderTargetView> rtv;
        ComPtr<ID3D11ShaderResourceView> srv;
        ComPtr<ID3D11DepthStencilView> dsv;
        ComPtr<ID3D11UnorderedAccessView> uav;
        int w = 0, h = 0;
        DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN;
    };

    struct Shader
    {
        ComPtr<ID3D11VertexShader> vs;
        ComPtr<ID3D11PixelShader> ps;
        ComPtr<ID3D11InputLayout> layout;
        std::string error;
    };

    class Gfx
    {
    public:
        bool Init(HWND hwnd, int w, int h);  // hwnd null = no window (batch)
        void Resize(int w, int h);
        void Present(bool vsync);

        bool MakeTarget(Target& t, int w, int h, DXGI_FORMAT fmt, bool depth = false);
        bool MakeTexture(Target& t, int w, int h, DXGI_FORMAT fmt, bool rtv, bool uav);  // srv always
        ComPtr<ID3D11ComputeShader> CompileCS(const std::string& file, const char* entry, std::string& error);
        // compiles `file` (searched in the shader folders) with the entry points; layout from the VS when `elems` is given
        bool Compile(Shader& out, const std::string& file, const char* vsEntry, const char* psEntry, const D3D11_INPUT_ELEMENT_DESC* elems, UINT nElems,
                     const std::vector<std::pair<std::string, std::string>>& defines = {});
        ID3D11ShaderResourceView* Texture(const std::filesystem::path& file, bool srgb);  // cached; null when missing / unreadable
        // cached: the texture's alpha is 1 everywhere, so it carries no information (a normal map without a specular mask)
        bool AlphaIsFlat(const std::filesystem::path& file);
        // the average colour (linear) of a diffuse texture's lit pixels (near-black padding left out); false when unreadable
        bool AverageColor(const std::filesystem::path& file, float out[3]);
        ID3D11ShaderResourceView* White() { return m_white.Get(); }
        ID3D11ShaderResourceView* Black() { return m_black.Get(); }
        ID3D11ShaderResourceView* FlatNormal() { return m_flat.Get(); }
        void ClearTextureCache() { m_textures.clear(); }

        template<class T>
        ComPtr<ID3D11Buffer> MakeCB() { return MakeBuffer(sizeof(T), D3D11_BIND_CONSTANT_BUFFER, true, 0, nullptr); }
        ComPtr<ID3D11Buffer> MakeBuffer(UINT bytes, UINT bind, bool dynamic, UINT stride, const void* init, UINT misc = 0);
        ComPtr<ID3D11ShaderResourceView> MakeStructured(ComPtr<ID3D11Buffer>& buf, UINT stride, UINT count, const void* init, bool dynamic);
        void Upload(ID3D11Buffer* buf, const void* data, size_t bytes);

        bool SavePng(ID3D11Texture2D* tex, const std::filesystem::path& file);

        std::vector<std::filesystem::path> shaderDirs;
        ComPtr<ID3D11Device> dev;
        ComPtr<ID3D11DeviceContext> ctx;
        ComPtr<IDXGISwapChain1> swap;
        Target back;
        int width = 0, height = 0;

    private:
        void MakeBackBuffer();
        ComPtr<ID3D11ShaderResourceView> Solid(UINT rgba);
        std::map<std::string, ComPtr<ID3D11ShaderResourceView>> m_textures;
        std::map<std::string, bool> m_alphaFlat;
        ComPtr<ID3D11ShaderResourceView> m_white, m_black, m_flat;
    };
}
