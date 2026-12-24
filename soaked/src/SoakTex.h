// SPDX-License-Identifier: GPL-3.0-or-later
// (VR port, texture mode) The wet look without Community Shaders: a wet shape draws with its own wet copies of its textures
// (WetBake.hlsl). See-through cloth is drawn with the game's own alpha blending. Included by main.cpp inside its namespace.
#pragma once

namespace SoakTex
{
	using TexBake::ComPtr;
	using SClock = std::chrono::steady_clock;
	inline bool  g_on = false;
	inline float g_shine = 1.0f;
	inline bool  g_seeOn = true;
	inline int   g_capPlayer = 2048, g_capOthers = 1024;
	constexpr const char* kAlphaName = "SoakTexAlpha";
	constexpr const char* kKsabAlphaName = "KSABTexAlpha";

	// ------------------------------------------------ KSAB's torn copy of a garment (KSAB.dll, when it is there)
	using KsabViewFn = void* (*)(const void*, std::uint32_t*);
	inline KsabViewFn g_ksab = nullptr;

	struct Out
	{
		int                              slot = -1;  // the game's texture slot
		int                              mode = 0;   // WetBake.hlsl's Mode
		ComPtr<ID3D11ShaderResourceView> orig;       // the shape's own texture
		ComPtr<ID3D11ShaderResourceView> src;        // what the copy was made from (orig, or KSAB's torn copy)
		TexBake::Target                  t;
	};
	struct Piece
	{
		enum State : int { kNew, kWorking, kReady, kFailed };
		RE::NiPointer<RE::BSGeometry>    geo;
		int                              kind = 0, variant = 0;  // variant: 0 cloth, 1 body skin, 2 face, 3 hair
		bool                             player = false, blendable = false;
		std::atomic<int>                 state{ kNew };
		ComPtr<ID3D11ShaderResourceView> pos, nrm, wetIn, coatIn;
		ComPtr<ID3D11UnorderedAccessView> wetOut, coatOut;
		int                              mw = 0, mh = 0;
		std::vector<Out>                 outs;
		std::uint64_t                    key = 0;
		SClock::time_point               bakedAt{}, seen{};
		std::atomic<bool>                painted{ false }, wet{ false }, wantBlend{ false };
		std::atomic<bool>                blended{ false };
		float                            ownCut = -1.0f;  // its own alpha test's threshold, -1 none
		bool                             ownBlend = false;
		RE::NiPointer<RE::NiAlphaProperty> old;           // main thread
		bool                             swapped = false;
	};
	using PieceP = std::shared_ptr<Piece>;
	inline std::mutex                                        g_lock;
	inline std::unordered_map<const RE::BSGeometry*, PieceP> g_pieces;
	inline std::atomic<int>                                  g_shaderState{ 0 };
	inline std::atomic<std::uint64_t>                        g_draws{ 0 }, g_bakes{ 0 };
	inline ComPtr<ID3D11ComputeShader>                       g_csWet[4], g_csCompose, g_csMip;
	inline ComPtr<ID3D11Buffer>                              g_cb;
	inline ComPtr<ID3D11SamplerState>                        g_samp;
	inline SClock::time_point                                g_lastBake{};

	struct Boost
	{
		float              div = 1.0f, wet = 0.0f;
		SClock::time_point at{};
	};
	inline std::unordered_map<const void*, Boost> g_boost;  // render thread: material -> how wet

	// ------------------------------------------------ worker
	struct Job
	{
		PieceP        piece;
		TexBake::Mesh mesh;
	};
	inline std::mutex              g_jobLock;
	inline std::condition_variable g_jobCv;
	inline std::deque<Job>         g_jobs;

	inline ComPtr<ID3D11ComputeShader> Compile(ID3D11Device* a_dev, const char* a_entry, std::initializer_list<const char*> a_defs)
	{
		std::vector<D3D_SHADER_MACRO> m;
		for (auto d : a_defs) {
			m.push_back({ d, "1" });
		}
		m.push_back({ nullptr, nullptr });
		// the includes are written "WetAndSweat/..." from Data\Shaders: D3D's own include handler looks beside the file, so ours
		struct Inc : ID3DInclude
		{
			std::filesystem::path root;
			HRESULT __stdcall Open(D3D_INCLUDE_TYPE, LPCSTR a_name, LPCVOID, LPCVOID* a_data, UINT* a_bytes) override
			{
				std::ifstream f(root / a_name, std::ios::binary);
				if (!f) {
					return E_FAIL;
				}
				std::string s((std::istreambuf_iterator<char>(f)), {});
				auto        p = new char[s.size() + 1];
				std::memcpy(p, s.data(), s.size());
				*a_data = p;
				*a_bytes = static_cast<UINT>(s.size());
				return S_OK;
			}
			HRESULT __stdcall Close(LPCVOID a_data) override
			{
				delete[] static_cast<const char*>(a_data);
				return S_OK;
			}
		} inc;
		inc.root = std::filesystem::absolute(L"Data\\Shaders");
		ComPtr<ID3DBlob>            code, err;
		ComPtr<ID3D11ComputeShader> cs;
		std::ifstream               f(inc.root / L"WetAndSweat" / L"WetBake.hlsl", std::ios::binary);
		const std::string           text((std::istreambuf_iterator<char>(f)), {});
		const HRESULT hr = D3DCompile(text.data(), text.size(), "WetBake.hlsl", m.data(), &inc, a_entry, "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &err);
		if (FAILED(hr)) {
			Log("texture mode: {} does not compile: {}", a_entry, err ? std::string(static_cast<const char*>(err->GetBufferPointer()), err->GetBufferSize()) : std::string("no file"));
			return cs;
		}
		a_dev->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &cs);
		return cs;
	}

	inline ComPtr<ID3D11ShaderResourceView> UploadHalf(ID3D11Device* a_dev, const TexBake::PosMap& a_map)
	{
		// (the places need full floats: half floats step by 0.06 units at the head)
		return TexBake::Upload(a_dev, a_map);
	}

	inline bool MakeMap(ID3D11Device* a_dev, int a_w, int a_h, ComPtr<ID3D11ShaderResourceView>& o_in, ComPtr<ID3D11UnorderedAccessView>& o_out)
	{
		D3D11_TEXTURE2D_DESC d{};
		d.Width = a_w;
		d.Height = a_h;
		d.MipLevels = d.ArraySize = 1;
		d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
		d.SampleDesc.Count = 1;
		d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
		ComPtr<ID3D11Texture2D> t;
		return SUCCEEDED(a_dev->CreateTexture2D(&d, nullptr, &t)) && SUCCEEDED(a_dev->CreateShaderResourceView(t.Get(), nullptr, &o_in)) &&
		       SUCCEEDED(a_dev->CreateUnorderedAccessView(t.Get(), nullptr, &o_out));
	}

	// smooth normals out of the triangles, pointing out of the shape
	inline TexBake::Mesh Normals(const TexBake::Mesh& m)
	{
		TexBake::Mesh n;
		n.uv = m.uv;
		n.idx = m.idx;
		n.pos.assign(m.pos.size(), {});
		std::unordered_map<std::uint64_t, std::array<float, 3>> weld;
		auto key = [&](std::uint32_t i) {
			std::uint64_t k = 0;
			for (float v : m.pos[i]) {
				k = k * 2097152u + static_cast<std::uint64_t>(static_cast<std::int64_t>(std::llround(v * 256.0f)) + 1048576);
			}
			return k;
		};
		for (std::size_t t = 0; t + 2 < m.idx.size(); t += 3) {
			const auto &a = m.pos[m.idx[t]], &b = m.pos[m.idx[t + 1]], &c = m.pos[m.idx[t + 2]];
			const float u[3]{ b[0] - a[0], b[1] - a[1], b[2] - a[2] }, v[3]{ c[0] - a[0], c[1] - a[1], c[2] - a[2] };
			const float x[3]{ u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0] };
			for (int k = 0; k < 3; ++k) {
				auto& w = weld[key(m.idx[t + k])];
				for (int j = 0; j < 3; ++j) {
					w[j] += x[j];
				}
			}
		}
		double mid[3]{}, out = 0;
		for (auto& p : m.pos) {
			for (int j = 0; j < 3; ++j) {
				mid[j] += p[j] / static_cast<double>(m.pos.size());
			}
		}
		for (std::uint32_t i = 0; i < m.pos.size(); ++i) {
			auto        w = weld[key(i)];
			const float l = std::sqrt(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);
			for (int j = 0; j < 3; ++j) {
				n.pos[i][j] = l > 1e-9f ? w[j] / l : 0.0f;
				out += n.pos[i][j] * (m.pos[i][j] - mid[j]);
			}
		}
		if (out < 0) {
			for (auto& p : n.pos) {
				p = { -p[0], -p[1], -p[2] };
			}
		}
		return n;
	}

	inline void Worker()
	{
		::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
		ID3D11Device* dev = nullptr;
		while (!(dev = reinterpret_cast<ID3D11Device*>(RE::BSGraphics::Renderer::GetDevice()))) {
			std::this_thread::sleep_for(500ms);
		}
		g_csWet[0] = Compile(dev, "CSWet", { "BAKE_WET", "SKINNED" });
		g_csWet[1] = Compile(dev, "CSWet", { "BAKE_WET", "SKINNED", "FACEGEN", "FACEGEN_RGB_TINT" });
		g_csWet[2] = Compile(dev, "CSWet", { "BAKE_WET", "SKINNED", "FACEGEN" });
		g_csWet[3] = Compile(dev, "CSWet", { "BAKE_WET", "SKINNED", "HAIR" });
		g_csCompose = Compile(dev, "CSCompose", {});
		g_csMip = Compile(dev, "CSMip", {});
		D3D11_BUFFER_DESC b{};
		b.ByteWidth = 48;
		b.Usage = D3D11_USAGE_DYNAMIC;
		b.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
		b.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
		dev->CreateBuffer(&b, nullptr, &g_cb);
		D3D11_SAMPLER_DESC s{};
		s.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
		s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
		s.MaxLOD = D3D11_FLOAT32_MAX;
		dev->CreateSamplerState(&s, &g_samp);
		const bool ok = g_csWet[0] && g_csWet[1] && g_csWet[2] && g_csWet[3] && g_csCompose && g_csMip && g_cb && g_samp;
		Log("texture mode: shaders {}", ok ? "ok" : "FAILED - no wet look");
		g_shaderState = ok ? 1 : -1;
		while (ok) {
			Job j;
			{
				std::unique_lock l(g_jobLock);
				g_jobCv.wait(l, [] { return !g_jobs.empty(); });
				j = std::move(g_jobs.front());
				g_jobs.pop_front();
			}
			auto& p = *j.piece;
			p.pos = UploadHalf(dev, TexBake::Rasterise(j.mesh, p.mw, p.mh));
			p.nrm = UploadHalf(dev, TexBake::Rasterise(Normals(j.mesh), p.mw / 2, p.mh / 2));
			const bool good = p.pos && p.nrm && MakeMap(dev, p.mw, p.mh, p.wetIn, p.wetOut) && MakeMap(dev, p.mw, p.mh, p.coatIn, p.coatOut);
			p.state.store(good ? Piece::kReady : Piece::kFailed, std::memory_order_release);
		}
	}

#include "SoakTexMesh.inl"

	// ------------------------------------------------ the game's pending texture slots
	inline ID3D11ShaderResourceView* GetSlot(int i)
	{
		auto ss = RE::BSGraphics::RendererShadowState::GetSingleton();
		return reinterpret_cast<ID3D11ShaderResourceView*>(REL::Module::IsVR() ? ss->GetVRRuntimeData().PSTexture[i] : ss->GetRuntimeData().PSTexture[i]);
	}
	inline void SetSlot(int i, ID3D11ShaderResourceView* a_view)
	{
		auto ss = RE::BSGraphics::RendererShadowState::GetSingleton();
		auto set = [&](auto& rd) {
			rd.PSTexture[i] = reinterpret_cast<REX::W32::ID3D11ShaderResourceView*>(a_view);
			rd.PSResourceModifiedBits |= 1u << i;
		};
		if (REL::Module::IsVR()) {
			set(ss->GetVRRuntimeData());
		} else {
			set(ss->GetRuntimeData());
		}
	}
	struct Undo
	{
		int                       slot;
		ID3D11ShaderResourceView* was;
	};
	inline Undo g_undo[4];
	inline int  g_undoN = 0;

	inline void Bind(const Piece& p)
	{
		if (!p.painted) {
			return;
		}
		for (auto& o : p.outs) {
			auto cur = GetSlot(o.slot);
			if (cur && (cur == o.orig.Get() || cur == o.src.Get()) && g_undoN < 4) {
				g_undo[g_undoN++] = { o.slot, cur };
				SetSlot(o.slot, o.t.view.Get());
			}
		}
		g_draws.fetch_add(1, std::memory_order_relaxed);
	}
	inline void AfterDraw()
	{
		while (g_undoN > 0) {
			--g_undoN;
			SetSlot(g_undo[g_undoN].slot, g_undo[g_undoN].was);
		}
	}

	inline PieceP Find(const RE::BSGeometry* a_geo)
	{
		std::scoped_lock l(g_lock);
		auto             it = g_pieces.find(a_geo);
		return it == g_pieces.end() ? nullptr : it->second;
	}

	// the depth and shadow passes: only the texture the colour pass uses
	inline void DrawDepth(const RE::BSGeometry* a_geo)
	{
		g_undoN = 0;
		if (auto p = Find(a_geo); p && (p->wet || p->blended)) {
			Bind(*p);
		}
	}
	inline void Dry(const RE::BSGeometry* a_geo)
	{
		g_undoN = 0;
		if (auto p = Find(a_geo)) {
			p->wet = false;  // (not seen as wet for 20 s: let go)
			if (p->blended) {
				Bind(*p);  // until the main thread has taken the blending away
			}
		}
	}

	inline RE::BSLightingShaderMaterialBase* MaterialOf(RE::BSGeometry* a_geo, RE::BSLightingShaderProperty** o_prop = nullptr)
	{
		auto prop = a_geo->GetGeometryRuntimeData().shaderProperty.get();
		auto lsp = prop ? netimmerse_cast<RE::BSLightingShaderProperty*>(prop) : nullptr;
		if (o_prop) {
			*o_prop = lsp;
		}
		return lsp && lsp->material ? static_cast<RE::BSLightingShaderMaterialBase*>(lsp->material) : nullptr;
	}
	inline ID3D11ShaderResourceView* ViewOf(const RE::NiPointer<RE::NiSourceTexture>& a_tex)
	{
		return a_tex && a_tex->rendererTexture ? reinterpret_cast<ID3D11ShaderResourceView*>(a_tex->rendererTexture->resourceView) : nullptr;
	}

	inline bool Prepare(ID3D11Device* a_dev, ID3D11DeviceContext* a_ctx, const PieceP& p, std::string& o_why)
	{
		RE::BSLightingShaderProperty* lsp = nullptr;
		auto                          geo = p->geo.get();
		auto                          mat = MaterialOf(geo, &lsp);
		if (!mat) {
			return false;
		}
		auto       dif = ViewOf(mat->diffuseTexture), nor = ViewOf(mat->normalTexture), spec = ViewOf(mat->specularBackLightingTexture);
		const bool msn = lsp->flags.any(RE::BSShaderProperty::EShaderPropertyFlag::kModelSpaceNormals);
		if (!dif) {
			return false;  // still loading
		}
		auto add = [&](int a_slot, int a_mode, ID3D11ShaderResourceView* a_view) {
			if (!a_view) {
				return;
			}
			D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
			a_view->GetDesc(&sd);
			if (sd.Format == DXGI_FORMAT_BC5_SNORM || sd.Format == DXGI_FORMAT_BC4_SNORM || sd.Format == DXGI_FORMAT_R8G8B8A8_SNORM) {
				return;  // (signed: would not fit the copy)
			}
			Out o;
			o.slot = a_slot;
			o.mode = a_mode;
			o.orig = a_view;
			o.src = a_view;
			if (o.t.Create(a_dev, a_view, static_cast<UINT>(p->player ? g_capPlayer : g_capOthers))) {
				p->outs.push_back(std::move(o));
			}
		};
		if (p->kind != kSkin) {
			add(0, 1, dif);
		}
		if (msn) {
			add(2, 3, spec);
		} else {
			add(1, 2, nor);
		}
		if (p->outs.empty()) {
			o_why = "no texture to paint into";
			return false;
		}
		TexBake::Mesh mesh;
		if (!Read(a_dev, a_ctx, geo, mesh, o_why)) {
			return false;
		}
		const int cap = p->kind == kSkin && p->player ? 1024 : 512;
		p->mw = static_cast<int>(std::clamp<UINT>(p->outs[0].t.w, 64u, cap));
		p->mh = static_cast<int>(std::clamp<UINT>(p->outs[0].t.h, 64u, cap));
		p->state = Piece::kWorking;
		{
			std::scoped_lock l(g_jobLock);
			g_jobs.push_back({ p, std::move(mesh) });
		}
		g_jobCv.notify_one();
		return true;
	}

	struct CB
	{
		std::uint32_t w, h, mip, mode;
		float         alphaMode, cut, div, gain, srgb, pad[3];
	};
	static_assert(sizeof(CB) == 48);

	// a_srvs: blobs, zones, game rows, body volume
	inline void Paint(ID3D11DeviceContext* c, Piece& p, ID3D11ShaderResourceView* const (&a_srvs)[4], float a_div)
	{
		constexpr UINT            kN = 50;
		ComPtr<ID3D11ComputeShader> oCs;
		ID3D11ClassInstance*      inst[16]{};
		UINT                      nInst = 16;
		ID3D11ShaderResourceView* oSrv[kN]{};
		ID3D11UnorderedAccessView* oUav[2]{};
		ID3D11Buffer*             oCb = nullptr;
		ID3D11SamplerState*       oSm = nullptr;
		c->CSGetShader(&oCs, inst, &nInst);
		c->CSGetShaderResources(0, kN, oSrv);
		c->CSGetUnorderedAccessViews(0, 2, oUav);
		c->CSGetConstantBuffers(1, 1, &oCb);
		c->CSGetSamplers(0, 1, &oSm);
		ID3D11UnorderedAccessView* none[2]{};
		ID3D11ShaderResourceView*  noSrv[kN]{};
		auto put = [&](const CB& v) {
			D3D11_MAPPED_SUBRESOURCE m{};
			if (SUCCEEDED(c->Map(g_cb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
				std::memcpy(m.pData, &v, sizeof(v));
				c->Unmap(g_cb.Get(), 0);
			}
		};
		c->CSSetUnorderedAccessViews(0, 2, none, nullptr);
		c->CSSetConstantBuffers(1, 1, g_cb.GetAddressOf());
		c->CSSetSamplers(0, 1, g_samp.GetAddressOf());
		// 1. the mod's own material over the texture layout
		ID3D11ShaderResourceView* gloss = nullptr;
		ID3D11ShaderResourceView* col = nullptr;
		for (auto& o : p.outs) {
			(o.mode == 1 ? col : gloss) = o.mode == 1 ? o.orig.Get() : o.mode == 2 ? o.orig.Get() : gloss;
		}
		if (!col) {
			col = p.outs[0].orig.Get();
		}
		UINT big = p.outs[0].t.w << p.outs[0].t.srcMip, mip = 0;
		while (big > static_cast<UINT>(p.mw) && mip < 12) {
			big /= 2;
			++mip;
		}
		CB cb{ static_cast<std::uint32_t>(p.mw), static_cast<std::uint32_t>(p.mh), mip, 0, 0, 0, 1, 0, 0, {} };
		put(cb);
		ID3D11ShaderResourceView* in[4]{ col, p.pos.Get(), p.nrm.Get(), gloss };
		c->CSSetShaderResources(0, 4, in);
		c->CSSetShaderResources(46, 4, a_srvs);
		ID3D11UnorderedAccessView* wo[2]{ p.wetOut.Get(), p.coatOut.Get() };
		c->CSSetUnorderedAccessViews(0, 2, wo, nullptr);
		c->CSSetShader(g_csWet[p.variant].Get(), nullptr, 0);
		c->Dispatch((p.mw + 7) / 8, (p.mh + 7) / 8, 1);
		c->CSSetUnorderedAccessViews(0, 2, none, nullptr);
		// 2. into each texture's copy, then its smaller levels
		for (auto& o : p.outs) {
			const bool torn = o.mode == 1 && o.src != o.orig;
			cb = { o.t.w, o.t.h, o.t.srcMip, static_cast<std::uint32_t>(o.mode), 0, 0.5f, a_div, 0.75f * g_shine, o.t.srgb ? 1.0f : 0.0f, {} };
			if (o.mode == 1 && p.kind == kCloth) {
				// (no see-through wanted: the alpha stays as it is, KSAB's holes in it too)
				cb.alphaMode = p.ownBlend ? (g_seeOn ? 3.0f : 0.0f) : !p.wantBlend ? 0.0f : (torn || p.ownCut >= 0.0f) ? 2.0f : 1.0f;
				cb.cut = torn ? 0.5f : p.ownCut;
			}
			put(cb);
			ID3D11ShaderResourceView* ci[3]{ o.src.Get(), p.wetIn.Get(), p.coatIn.Get() };
			c->CSSetShaderResources(0, 3, ci);
			c->CSSetUnorderedAccessViews(0, 1, o.t.mipOut[0].GetAddressOf(), nullptr);
			c->CSSetShader(g_csCompose.Get(), nullptr, 0);
			c->Dispatch((o.t.w + 7) / 8, (o.t.h + 7) / 8, 1);
			c->CSSetShader(g_csMip.Get(), nullptr, 0);
			for (UINT i = 1; i < o.t.mipOut.size(); ++i) {
				c->CSSetUnorderedAccessViews(0, 1, none, nullptr);
				c->CSSetShaderResources(0, 1, o.t.mipIn[i - 1].GetAddressOf());
				c->CSSetUnorderedAccessViews(0, 1, o.t.mipOut[i].GetAddressOf(), nullptr);
				c->Dispatch((std::max(1u, o.t.w >> i) + 7) / 8, (std::max(1u, o.t.h >> i) + 7) / 8, 1);
			}
			c->CSSetUnorderedAccessViews(0, 1, none, nullptr);
		}
		c->CSSetShaderResources(0, kN, noSrv);
		c->CSSetShader(oCs.Get(), inst, nInst);
		c->CSSetShaderResources(0, kN, oSrv);
		c->CSSetUnorderedAccessViews(0, 2, oUav, nullptr);
		c->CSSetConstantBuffers(1, 1, &oCb);
		c->CSSetSamplers(0, 1, &oSm);
		auto rel = [](auto* x) {
			if (x) {
				x->Release();
			}
		};
		for (auto* v : oSrv) {
			rel(v);
		}
		rel(oUav[0]);
		rel(oUav[1]);
		rel(oCb);
		rel(oSm);
		for (UINT i = 0; i < nInst; ++i) {
			rel(inst[i]);
		}
	}

	inline std::uint64_t KeyOf(const float (*a_rows)[4], const float (*a_zones)[4], std::uint32_t a_blobs)
	{
		std::uint64_t h = 1469598103934665603ull;
		auto          mix = [&](std::int64_t v) { h = (h ^ static_cast<std::uint64_t>(v)) * 1099511628211ull; };
		for (int r = 0; r < kGameRows; ++r) {
			if (r == 15 || (r >= 19 && r <= 25)) {
				continue;  // the clock, and what is not painted
			}
			for (int k = 0; k < 4; ++k) {
				mix(std::lround(std::clamp(a_rows[r][k], -1e6f, 1e6f) * 40.0f));
			}
		}
		for (std::uint32_t z = 0; z < static_cast<std::uint32_t>(wet::ZoneCount); ++z) {
			for (int k = 0; k < 4; ++k) {
				mix(std::lround(std::clamp(a_zones[z][k], 0.0f, 4.0f) * 40.0f));
			}
		}
		mix(a_blobs);
		return h;
	}

	// the colour pass of a wet shape. a_put: writes the rows to the buffer behind a_srvs[2]
	template <class F>
	inline void Draw(ID3D11DeviceContext* a_ctx, RE::BSGeometry* a_geo, const DrawInfo& a_info, const float (*a_rows)[4], const float (*a_zones)[4],
		std::uint32_t a_blobs, ID3D11ShaderResourceView* const (&a_srvs)[4], bool a_see, F&& a_put)
	{
		g_undoN = 0;
		if (g_shaderState != 1) {
			return;
		}
		const auto now = SClock::now();
		auto       p = Find(a_geo);
		if (!p) {
			std::scoped_lock l(g_lock);
			if (g_pieces.size() >= 160) {
				return;
			}
			p = std::make_shared<Piece>();
			p->geo.reset(a_geo);
			p->kind = a_info.kind;
			p->player = a_info.actor == 0;
			auto mat = MaterialOf(a_geo);
			p->variant = a_info.kind == kCloth ? 0 : a_info.kind == kHair ? 3 : (mat && mat->GetFeature() == RE::BSShaderMaterial::Feature::kFaceGen) ? 2 : 1;
			if (auto a = a_geo->GetGeometryRuntimeData().alphaProperty.get()) {
				const auto n = a->name.c_str();
				if (!n || (std::strcmp(n, kAlphaName) != 0 && std::strcmp(n, kKsabAlphaName) != 0)) {
					p->ownBlend = a->GetAlphaBlending();
					p->ownCut = a->GetAlphaTesting() ? static_cast<float>(a->alphaThreshold) / 255.0f : -1.0f;
				}
			}
			p->blendable = a_info.kind == kCloth && a_info.thin >= 0.25f && !p->ownBlend && g_seeOn;
			g_pieces.emplace(a_geo, p);
		}
		p->seen = now;
		p->wet = true;
		p->wantBlend = p->blendable && a_see;
		auto dev = reinterpret_cast<ID3D11Device*>(RE::BSGraphics::Renderer::GetDevice());
		int  st = p->state.load(std::memory_order_acquire);
		if (!dev || st == Piece::kFailed || st == Piece::kWorking) {
			return;
		}
		if (st == Piece::kNew) {
			if (now - g_lastBake < 11ms) {
				return;  // (one shape a frame: reading its mesh waits for the GPU)
			}
			g_lastBake = now;
			std::string why;
			if (!Prepare(dev, a_ctx, p, why) && !why.empty()) {
				p->state = Piece::kFailed;
				Log("texture mode: '{}' stays dry ({})", a_geo->name.c_str() ? a_geo->name.c_str() : "", why);
			}
			return;
		}
		// KSAB's tears: painted over its torn copy
		std::uint32_t tornVersion = 0;
		bool          changed = false;
		for (auto& o : p->outs) {
			if (o.mode != 1) {
				continue;
			}
			auto torn = g_ksab ? static_cast<ID3D11ShaderResourceView*>(g_ksab(a_geo, &tornVersion)) : nullptr;
			auto want = torn ? torn : o.orig.Get();
			if (want != o.src.Get()) {
				TexBake::Target t;
				if (t.Create(dev, want, static_cast<UINT>(p->player ? g_capPlayer : g_capOthers))) {
					o.src = want;
					o.t = std::move(t);
					changed = true;
				}
			}
		}
		// how wet it is over all: the material's own shine goes up with it (SetupMaterial)
		float sum = 0;
		for (std::uint32_t z = 0; z < static_cast<std::uint32_t>(wet::ZoneCount); ++z) {
			sum += p->kind == kCloth ? a_zones[z][2] : std::max(a_zones[z][0], a_zones[z][1]);
		}
		const float wet = std::clamp(sum / static_cast<float>(wet::ZoneCount) * 1.5f, 0.0f, 1.0f);
		const float div = 1.0f + 1.2f * wet * g_shine;
		const auto  key = KeyOf(a_rows, a_zones, a_blobs) * 31 + tornVersion * 7 + (p->wantBlend ? 3 : 0);
		if (changed || (key != p->key && now - g_lastBake >= 8ms && (!p->painted || now - p->bakedAt >= 700ms))) {
			a_put();
			Paint(a_ctx, *p, a_srvs, div);
			p->key = key;
			p->bakedAt = g_lastBake = now;
			p->painted = true;
			g_bakes.fetch_add(1, std::memory_order_relaxed);
		}
		if (p->painted) {
			if (auto mat = MaterialOf(a_geo)) {
				auto& b = g_boost[mat];
				if (now - b.at > 300ms || wet >= b.wet) {
					b.div = div;
					b.wet = wet;
				}
				b.at = now;
				if (g_boost.size() > 256) {
					std::erase_if(g_boost, [&](const auto& kv) { return now - kv.second.at > 2s; });
				}
			}
			Bind(*p);
		}
	}

	// the material's constants are written here: raised for the wet ones, put back at once (the material may be shared)
	struct SetupMaterialHook
	{
		static void thunk(RE::BSShader* a_this, const RE::BSShaderMaterial* a_mat)
		{
			auto it = a_mat ? g_boost.find(a_mat) : g_boost.end();
			if (it == g_boost.end() || SClock::now() - it->second.at > 300ms) {
				func(a_this, a_mat);
				return;
			}
			auto        m = const_cast<RE::BSLightingShaderMaterialBase*>(static_cast<const RE::BSLightingShaderMaterialBase*>(a_mat));
			const float pw = m->specularPower, sc = m->specularColorScale;
			m->specularPower = pw + (std::max(pw, 90.0f) - pw) * it->second.wet * 0.8f;
			m->specularColorScale = sc * it->second.div;
			func(a_this, a_mat);
			m->specularPower = pw;
			m->specularColorScale = sc;
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};
	template <int Tag>
	struct RestoreHook
	{
		static void thunk(RE::BSShader* a_this, RE::BSRenderPass* a_pass, std::uint32_t a_flags)
		{
			AfterDraw();
			func(a_this, a_pass, a_flags);
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};

	// ------------------------------------------------ main thread: see-through cloth blends, and the clean-up
	inline bool Named(const RE::NiAlphaProperty* a, const char* a_name) { return a && a->name.c_str() && std::strcmp(a->name.c_str(), a_name) == 0; }
	inline void PassesAgain(RE::BSGeometry* a_geo)
	{
		if (auto prop = a_geo->GetGeometryRuntimeData().shaderProperty.get()) {
			prop->lastRenderPassState = (std::numeric_limits<std::int32_t>::max)();
		}
	}
	constexpr std::uint16_t kBlendFlags = 0x12ED;  // blend: source alpha / one minus it; test: greater
	inline void SetBlend(Piece& p, bool a_on)
	{
		auto& slot = p.geo->GetGeometryRuntimeData().alphaProperty;
		if (a_on) {
			if (Named(slot.get(), kAlphaName)) {
				return;
			}
			if (Named(slot.get(), kKsabAlphaName)) {
				if (slot->alphaFlags != kBlendFlags) {  // KSAB's own, for this garment alone
					slot->alphaFlags = kBlendFlags;
					slot->alphaThreshold = 8;
					PassesAgain(p.geo.get());
				}
				p.blended = true;
				return;
			}
			auto a = RE::malloc<RE::NiAlphaProperty>(sizeof(RE::NiAlphaProperty));
			if (!a) {
				return;
			}
			std::memset(static_cast<void*>(a), 0, sizeof(RE::NiAlphaProperty));
			SKSE::stl::emplace_vtable(a);
			a->name = kAlphaName;
			a->alphaFlags = kBlendFlags;
			a->alphaThreshold = 8;
			p.old = slot;
			slot.reset(a);
			p.swapped = true;
			p.blended = true;
			PassesAgain(p.geo.get());
			return;
		}
		if (p.swapped && Named(slot.get(), kAlphaName)) {
			slot = p.old;
			PassesAgain(p.geo.get());
		} else if (Named(slot.get(), kKsabAlphaName) && slot->alphaFlags == kBlendFlags) {
			slot->alphaFlags = 0x12EC;
			slot->alphaThreshold = 127;
			PassesAgain(p.geo.get());
		}
		p.swapped = false;
		p.blended = false;
		p.old.reset();
	}

	inline void Sync()
	{
		if (!g_on) {
			return;
		}
		const auto          now = SClock::now();
		std::vector<PieceP> all, gone;
		{
			std::scoped_lock l(g_lock);
			for (auto it = g_pieces.begin(); it != g_pieces.end();) {
				auto&      p = it->second;
				auto       mat = MaterialOf(p->geo.get());
				bool       other = !mat;
				for (auto& o : p->outs) {
					if (p->state == Piece::kReady && mat) {
						auto v = ViewOf(o.slot == 0 ? mat->diffuseTexture : o.slot == 1 ? mat->normalTexture : mat->specularBackLightingTexture);
						other = other || v != o.orig.Get();
					}
				}
				if (other || now - p->seen > 20s) {
					gone.push_back(p);
					it = g_pieces.erase(it);
					continue;
				}
				all.push_back(p);
				++it;
			}
		}
		for (auto& p : gone) {
			SetBlend(*p, false);
		}
		for (auto& p : all) {
			const bool want = p->wet && p->painted && p->wantBlend;
			if (want || p->blended) {
				SetBlend(*p, want);
			}
		}
		static SClock::time_point told{};
		if (now - told > 10s && (g_draws > 0 || g_bakes > 0)) {
			told = now;
			std::size_t blended = 0;
			for (auto& p : all) {
				blended += p->blended;
			}
			Log("texture mode: {} shapes, {} see-through, {} paintings, {} draws", all.size(), blended, g_bakes.exchange(0), g_draws.exchange(0));
		}
	}

	inline void Decide()
	{
		std::error_code ec;
		const auto      ini = (std::filesystem::current_path(ec) / L"Data" / L"SKSE" / L"Plugins" / L"WetAndSweat.ini").wstring();
		auto            get = [&](const wchar_t* k, int d) { return static_cast<int>(GetPrivateProfileIntW(L"General", k, d, ini.c_str())); };
		const int       mode = get(L"texMode", 0);
		const bool      cs = GetModuleHandleW(L"CommunityShaders.dll") != nullptr;
		g_on = mode == 2 || (mode != 1 && !cs);
		g_shine = std::clamp(get(L"texShine", 100), 0, 300) * 0.01f;
		g_seeOn = get(L"texSeeThrough", 1) != 0;
		g_capPlayer = std::clamp(get(L"texSizePlayer", 2048), 256, 4096);
		g_capOthers = std::clamp(get(L"texSizeOthers", 1024), 256, 4096);
		Log("wet look: {} (texMode={}, Community Shaders / Open Shaders {})", g_on ? "texture mode (ENB or the game's own shaders)" : "shader mode", mode, cs ? "loaded" : "not loaded");
	}
	inline void Install()
	{
		if (!g_on) {
			return;
		}
		if (auto k = GetModuleHandleW(L"KSAB.dll")) {
			g_ksab = reinterpret_cast<KsabViewFn>(GetProcAddress(k, "KSAB_TornView"));
			Log("texture mode: Kagura Style Armor Break {}", g_ksab ? "found: its tears are kept" : "is there, but too old to share its tears");
		}
		REL::Relocation<std::uintptr_t> l{ RE::VTABLE_BSLightingShader[0] }, u{ RE::VTABLE_BSUtilityShader[0] };
		SetupMaterialHook::func = l.write_vfunc(0x4, SetupMaterialHook::thunk);
		RestoreHook<0>::func = l.write_vfunc(0x7, RestoreHook<0>::thunk);
		RestoreHook<1>::func = u.write_vfunc(0x7, RestoreHook<1>::thunk);
		std::thread(Worker).detach();
	}
}
