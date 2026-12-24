// SPDX-License-Identifier: GPL-3.0-or-later
// (VR port, texture mode) The torn copy of a garment's own texture: which place of the body each texel lies on (rasterised once
// on the CPU), and a compute shader that runs KSAB's tear pattern (Tear.hlsli) over it. Nothing of the game in here.
#pragma once
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>
#pragma comment(lib, "d3dcompiler.lib")

namespace TexBake
{
	using Microsoft::WRL::ComPtr;

	struct Mesh
	{
		std::vector<std::array<float, 3>> pos;
		std::vector<std::array<float, 2>> uv;
		std::vector<std::uint32_t>        idx;
	};

	struct PosMap
	{
		int                               w = 0, h = 0;
		std::vector<std::array<float, 4>> px;  // xyz: bind-pose place, w: 1 = there is cloth here
	};

	// texture coordinates may run outside 0..1 (a repeating texture): every texel is taken modulo the size
	inline PosMap Rasterise(const Mesh& m, int a_w, int a_h)
	{
		PosMap o;
		o.w = a_w;
		o.h = a_h;
		o.px.assign(static_cast<std::size_t>(a_w) * a_h, { 0, 0, 0, 0 });
		auto wrap = [](int v, int n) { v %= n; return v < 0 ? v + n : v; };
		for (std::size_t t = 0; t + 2 < m.idx.size(); t += 3) {
			const std::uint32_t v[3]{ m.idx[t], m.idx[t + 1], m.idx[t + 2] };
			double              x[3], y[3];
			bool                ok = true;
			for (int k = 0; k < 3; ++k) {
				x[k] = static_cast<double>(m.uv[v[k]][0]) * a_w - 0.5;
				y[k] = static_cast<double>(m.uv[v[k]][1]) * a_h - 0.5;
				ok = ok && std::isfinite(x[k]) && std::isfinite(y[k]) && std::abs(x[k]) < 1e6 && std::abs(y[k]) < 1e6;
			}
			const double area = ok ? (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]) : 0.0;
			if (std::abs(area) < 1e-9) {
				continue;
			}
			const int x0 = static_cast<int>(std::floor(std::min({ x[0], x[1], x[2] }))), x1 = static_cast<int>(std::ceil(std::max({ x[0], x[1], x[2] })));
			const int y0 = static_cast<int>(std::floor(std::min({ y[0], y[1], y[2] }))), y1 = static_cast<int>(std::ceil(std::max({ y[0], y[1], y[2] })));
			if (x1 - x0 > a_w * 4 || y1 - y0 > a_h * 4) {
				continue;  // a triangle over many repeats: no place of its own
			}
			for (int py = y0; py <= y1; ++py) {
				for (int px = x0; px <= x1; ++px) {
					const double b1 = ((px - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (py - y[0])) / area;
					const double b2 = ((x[1] - x[0]) * (py - y[0]) - (px - x[0]) * (y[1] - y[0])) / area;
					const double b0 = 1.0 - b1 - b2;
					if (b0 < -1e-6 || b1 < -1e-6 || b2 < -1e-6) {
						continue;
					}
					auto& d = o.px[static_cast<std::size_t>(wrap(py, a_h)) * a_w + wrap(px, a_w)];
					if (d[3] > 0.0f) {
						continue;  // two sides sharing one part of the texture tear alike
					}
					for (int c = 0; c < 3; ++c) {
						d[c] = static_cast<float>(b0 * m.pos[v[0]][c] + b1 * m.pos[v[1]][c] + b2 * m.pos[v[2]][c]);
					}
					d[3] = 1.0f;
				}
			}
		}
		// past the seams: the nearest place carried outwards, so neither the filtering nor the mips meet an untorn border
		std::vector<std::uint32_t> front, next;
		for (std::uint32_t i = 0; i < o.px.size(); ++i) {
			if (o.px[i][3] > 0.0f) {
				front.push_back(i);
			}
		}
		for (int pass = 0; pass < 6; ++pass) {
			next.clear();
			for (const auto i : front) {
				const int cx = static_cast<int>(i % a_w), cy = static_cast<int>(i / a_w);
				for (const auto& n : { std::pair{ 1, 0 }, std::pair{ -1, 0 }, std::pair{ 0, 1 }, std::pair{ 0, -1 } }) {
					const std::uint32_t j = static_cast<std::uint32_t>(wrap(cy + n.second, a_h) * a_w + wrap(cx + n.first, a_w));
					if (o.px[j][3] <= 0.0f) {
						o.px[j] = o.px[i];
						next.push_back(j);
					}
				}
			}
			front.swap(next);
		}
		return o;
	}

	inline ComPtr<ID3D11ShaderResourceView> Upload(ID3D11Device* a_dev, const PosMap& a_map)
	{
		D3D11_TEXTURE2D_DESC d{};
		d.Width = a_map.w;
		d.Height = a_map.h;
		d.MipLevels = d.ArraySize = 1;
		d.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
		d.SampleDesc.Count = 1;
		d.Usage = D3D11_USAGE_IMMUTABLE;
		d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		D3D11_SUBRESOURCE_DATA           init{ a_map.px.data(), static_cast<UINT>(a_map.w * 16), 0 };
		ComPtr<ID3D11Texture2D>          t;
		ComPtr<ID3D11ShaderResourceView> v;
		if (SUCCEEDED(a_dev->CreateTexture2D(&d, &init, &t))) {
			a_dev->CreateShaderResourceView(t.Get(), nullptr, &v);
		}
		return v;
	}

	struct Shaders
	{
		ComPtr<ID3D11ComputeShader> bake, mip;
		ComPtr<ID3D11Buffer>        cbTear, cbBake;
		std::string                 error;

		bool Create(ID3D11Device* a_dev, const std::filesystem::path& a_file)
		{
			auto one = [&](const char* a_entry, ComPtr<ID3D11ComputeShader>& o) {
				ComPtr<ID3DBlob> code, err;
				const HRESULT    hr = D3DCompileFromFile(a_file.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, a_entry, "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &err);
				if (FAILED(hr)) {
					error = err ? std::string(static_cast<const char*>(err->GetBufferPointer()), err->GetBufferSize()) : "the shader file could not be read";
					return false;
				}
				return SUCCEEDED(a_dev->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &o));
			};
			D3D11_BUFFER_DESC b{};
			b.Usage = D3D11_USAGE_DYNAMIC;
			b.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
			b.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
			b.ByteWidth = 144;
			if (FAILED(a_dev->CreateBuffer(&b, nullptr, &cbTear))) {
				return false;
			}
			b.ByteWidth = 16;
			return SUCCEEDED(a_dev->CreateBuffer(&b, nullptr, &cbBake)) && one("CSBake", bake) && one("CSMip", mip);
		}
	};

	inline bool IsSrgb(DXGI_FORMAT f)
	{
		return f == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || f == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB || f == DXGI_FORMAT_B8G8R8X8_UNORM_SRGB || f == DXGI_FORMAT_BC1_UNORM_SRGB ||
		       f == DXGI_FORMAT_BC2_UNORM_SRGB || f == DXGI_FORMAT_BC3_UNORM_SRGB || f == DXGI_FORMAT_BC7_UNORM_SRGB;
	}

	struct Target
	{
		UINT                                          w = 0, h = 0, srcMip = 0;
		bool                                          srgb = false;
		ComPtr<ID3D11Texture2D>                       tex;
		ComPtr<ID3D11ShaderResourceView>              view;  // what the game draws with
		std::vector<ComPtr<ID3D11ShaderResourceView>> mipIn;
		std::vector<ComPtr<ID3D11UnorderedAccessView>> mipOut;

		// as large as the garment's own texture, at most a_cap
		bool Create(ID3D11Device* a_dev, ID3D11ShaderResourceView* a_src, UINT a_cap)
		{
			D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
			a_src->GetDesc(&sd);
			ComPtr<ID3D11Resource> res;
			a_src->GetResource(&res);
			ComPtr<ID3D11Texture2D> st;
			if (sd.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D || !res || FAILED(res.As(&st))) {
				return false;
			}
			D3D11_TEXTURE2D_DESC td{};
			st->GetDesc(&td);
			const UINT first = sd.Texture2D.MostDetailedMip;
			const UINT n = sd.Texture2D.MipLevels == static_cast<UINT>(-1) ? td.MipLevels - first : sd.Texture2D.MipLevels;
			w = std::max(1u, td.Width >> first);
			h = std::max(1u, td.Height >> first);
			srcMip = 0;
			while (std::max(w, h) > a_cap && srcMip + 1 < n) {
				w = std::max(1u, w / 2);
				h = std::max(1u, h / 2);
				++srcMip;
			}
			if (std::max(w, h) > 8192) {
				return false;
			}
			srgb = IsSrgb(sd.Format);
			UINT levels = 1;
			for (UINT m = std::max(w, h); m > 1; m /= 2) {
				++levels;
			}
			D3D11_TEXTURE2D_DESC d{};
			d.Width = w;
			d.Height = h;
			d.MipLevels = levels;
			d.ArraySize = 1;
			d.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS;
			d.SampleDesc.Count = 1;
			d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
			if (FAILED(a_dev->CreateTexture2D(&d, nullptr, &tex))) {
				return false;
			}
			D3D11_SHADER_RESOURCE_VIEW_DESC vd{};
			vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
			vd.Format = srgb ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM;
			vd.Texture2D.MipLevels = levels;
			if (FAILED(a_dev->CreateShaderResourceView(tex.Get(), &vd, &view))) {
				return false;
			}
			mipIn.resize(levels);
			mipOut.resize(levels);
			for (UINT i = 0; i < levels; ++i) {
				vd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
				vd.Texture2D.MostDetailedMip = i;
				vd.Texture2D.MipLevels = 1;
				D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
				ud.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
				ud.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
				ud.Texture2D.MipSlice = i;
				if (FAILED(a_dev->CreateShaderResourceView(tex.Get(), &vd, &mipIn[i])) || FAILED(a_dev->CreateUnorderedAccessView(tex.Get(), &ud, &mipOut[i]))) {
					return false;
				}
			}
			return true;
		}
	};

	// Only the compute stage is touched, and put back as it was: it can run in the middle of the game's own drawing.
	inline bool Run(ID3D11DeviceContext* c, const Shaders& s, const Target& t, ID3D11ShaderResourceView* a_src, ID3D11ShaderResourceView* a_pos, const void* a_tear144, bool a_keepAlpha)
	{
		ComPtr<ID3D11ComputeShader>       oCs;
		ID3D11ClassInstance*              inst[16]{};
		UINT                              nInst = 16;
		ID3D11Buffer*                     oCb[2]{};
		ID3D11ShaderResourceView*         oSrv[2]{};
		ComPtr<ID3D11UnorderedAccessView> oUav;
		c->CSGetShader(&oCs, inst, &nInst);
		c->CSGetConstantBuffers(0, 2, oCb);
		c->CSGetShaderResources(0, 2, oSrv);
		c->CSGetUnorderedAccessViews(0, 1, &oUav);
		auto put = [&](ID3D11Buffer* b, const void* p, std::size_t n) {
			D3D11_MAPPED_SUBRESOURCE m{};
			if (FAILED(c->Map(b, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
				return false;
			}
			std::memcpy(m.pData, p, n);
			c->Unmap(b, 0);
			return true;
		};
		ID3D11Buffer*              cb[2]{ s.cbTear.Get(), s.cbBake.Get() };
		ID3D11UnorderedAccessView* noUav = nullptr;
		ID3D11ShaderResourceView*  noSrv[2]{};
		const UINT                 b0[4]{ t.w, t.h, t.srcMip, (a_keepAlpha ? 1u : 0u) | (t.srgb ? 2u : 0u) };
		const bool                 ok = put(s.cbTear.Get(), a_tear144, 144) && put(s.cbBake.Get(), b0, 16);
		if (ok) {
			ID3D11ShaderResourceView* in[2]{ a_src, a_pos };
			c->CSSetUnorderedAccessViews(0, 1, &noUav, nullptr);
			c->CSSetShaderResources(0, 2, in);
			c->CSSetConstantBuffers(0, 2, cb);
			c->CSSetUnorderedAccessViews(0, 1, t.mipOut[0].GetAddressOf(), nullptr);
			c->CSSetShader(s.bake.Get(), nullptr, 0);
			c->Dispatch((t.w + 7) / 8, (t.h + 7) / 8, 1);
			c->CSSetShader(s.mip.Get(), nullptr, 0);
			for (UINT i = 1; i < t.mipOut.size(); ++i) {
				c->CSSetUnorderedAccessViews(0, 1, &noUav, nullptr);
				ID3D11ShaderResourceView* mi[2]{ t.mipIn[i - 1].Get(), nullptr };
				c->CSSetShaderResources(0, 2, mi);
				c->CSSetUnorderedAccessViews(0, 1, t.mipOut[i].GetAddressOf(), nullptr);
				c->Dispatch((std::max(1u, t.w >> i) + 7) / 8, (std::max(1u, t.h >> i) + 7) / 8, 1);
			}
		}
		c->CSSetUnorderedAccessViews(0, 1, &noUav, nullptr);
		c->CSSetShaderResources(0, 2, noSrv);
		c->CSSetShader(oCs.Get(), inst, nInst);
		c->CSSetConstantBuffers(0, 2, oCb);
		c->CSSetShaderResources(0, 2, oSrv);
		c->CSSetUnorderedAccessViews(0, 1, oUav.GetAddressOf(), nullptr);
		for (auto* p : oCb) {
			if (p) {
				p->Release();
			}
		}
		for (auto* p : oSrv) {
			if (p) {
				p->Release();
			}
		}
		for (UINT i = 0; i < nInst; ++i) {
			if (inst[i]) {
				inst[i]->Release();
			}
		}
		return ok;
	}
}
