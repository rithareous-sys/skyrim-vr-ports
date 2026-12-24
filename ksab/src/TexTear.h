// SPDX-License-Identifier: GPL-3.0-or-later
// (VR port, texture mode) Holes without Community Shaders: each torn garment draws with its own torn copy of its texture
// (TexBake.h), through the game's own alpha test. ENB and the plain game see a garment whose texture has holes.
// Included by main.cpp inside its namespace, after the snapshot.
#pragma once

namespace TexTear
{
	using TexBake::ComPtr;
	using SClock = std::chrono::steady_clock;

	inline bool g_on = false;  // decided at kDataLoaded

	struct Piece
	{
		enum State : int { kNew, kWorking, kReady, kFailed };
		RE::NiPointer<RE::BSGeometry>      geo;
		std::atomic<int>                   state{ kNew };
		ComPtr<ID3D11ShaderResourceView>   pos;   // written by the worker before kReady
		ComPtr<ID3D11ShaderResourceView>   src;   // the garment's own texture
		TexBake::Target                    out;   // render thread
		TearCB                             baked{};
		SClock::time_point                 bakedAt{};
		std::atomic<std::uint32_t>         version{ 0 };
		std::atomic<bool>                  painted{ false };
		std::atomic<bool>                  cut{ false };       // main thread: its alpha test is on
		bool                               ownAlpha = false;   // it had alpha test or blending of its own
		bool                               swapped = false;    // main thread: the alpha property is ours
		RE::NiPointer<RE::NiAlphaProperty> oldAlpha;
		SClock::time_point                 seen{};
		UINT                               cap = 1024;
	};
	using PieceP = std::shared_ptr<Piece>;

	inline std::mutex                                       g_lock;
	inline std::unordered_map<const RE::BSGeometry*, PieceP> g_pieces;
	inline TexBake::Shaders                                 g_shaders;
	inline std::atomic<int>                                 g_shaderState = 0;  // 0 not yet, 1 ok, -1 failed
	inline std::atomic<std::uint64_t>                       g_draws{ 0 }, g_bakes{ 0 };
	inline SClock::time_point                               g_lastBake{};
	inline ID3D11ShaderResourceView*                        g_before = nullptr;  // what slot 0 held before our draw (render thread)

	// ---- worker: the places of the texels
	struct Job
	{
		PieceP        piece;
		TexBake::Mesh mesh;
		int           w, h;
	};
	inline std::mutex              g_jobLock;
	inline std::condition_variable g_jobCv;
	inline std::deque<Job>         g_jobs;

	inline void Worker()
	{
		::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
		// compiled here, once at the start: on the render thread it would be a hitch at the first tear
		ID3D11Device* device = nullptr;
		while (!(device = reinterpret_cast<ID3D11Device*>(RE::BSGraphics::Renderer::GetDevice()))) {
			std::this_thread::sleep_for(500ms);
		}
		{
			const bool ok = g_shaders.Create(device, std::filesystem::absolute(L"Data\\Shaders\\KSAB\\TearBake.hlsl"));
			Log("texture mode: shaders {}{}", ok ? "ok" : "FAILED - no holes: ", ok ? "" : g_shaders.error);
			g_shaderState = ok ? 1 : -1;
			if (!ok) {
				return;
			}
		}
		for (;;) {
			Job j;
			{
				std::unique_lock l(g_jobLock);
				g_jobCv.wait(l, [] { return !g_jobs.empty(); });
				j = std::move(g_jobs.front());
				g_jobs.pop_front();
			}
			const auto map = TexBake::Rasterise(j.mesh, j.w, j.h);
			auto       dev = reinterpret_cast<ID3D11Device*>(RE::BSGraphics::Renderer::GetDevice());
			j.piece->pos = dev ? TexBake::Upload(dev, map) : nullptr;
			j.piece->state.store(j.piece->pos ? Piece::kReady : Piece::kFailed, std::memory_order_release);
		}
	}

	inline float Half(std::uint16_t h)
	{
		const std::uint32_t s = (h & 0x8000u) << 16, e = (h >> 10) & 31u, m = h & 1023u;
		if (e == 0) {
			const float f = static_cast<float>(m) * (1.0f / 16777216.0f);
			return s ? -f : f;
		}
		return std::bit_cast<float>(e == 31 ? (s | 0x7F800000u | (m << 13)) : (s | ((e + 112u) << 23) | (m << 13)));
	}

	// a buffer of the game's as the CPU sees it: its own copy where the game kept one, else read back (once per garment)
	inline bool Bytes(ID3D11Device* a_dev, ID3D11DeviceContext* a_ctx, void* a_buf, const void* a_raw, std::vector<std::uint8_t>& o)
	{
		auto buf = static_cast<ID3D11Buffer*>(a_buf);
		if (!buf) {
			return false;
		}
		D3D11_BUFFER_DESC d{};
		buf->GetDesc(&d);
		if (d.ByteWidth == 0 || d.ByteWidth > (64u << 20)) {
			return false;
		}
		(void)a_raw;  // (its length is not known for sure: the buffer itself is read)
		d.Usage = D3D11_USAGE_STAGING;
		d.BindFlags = d.MiscFlags = 0;
		d.StructureByteStride = 0;
		d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		ComPtr<ID3D11Buffer> st;
		if (FAILED(a_dev->CreateBuffer(&d, nullptr, &st))) {
			return false;
		}
		a_ctx->CopyResource(st.Get(), buf);
		D3D11_MAPPED_SUBRESOURCE m{};
		if (FAILED(a_ctx->Map(st.Get(), 0, D3D11_MAP_READ, 0, &m))) {
			return false;
		}
		o.assign(static_cast<const std::uint8_t*>(m.pData), static_cast<const std::uint8_t*>(m.pData) + d.ByteWidth);
		a_ctx->Unmap(st.Get(), 0);
		return true;
	}

	// one vertex / index buffer pair of the game's into the mesh
	inline bool AddPart(ID3D11Device* a_dev, ID3D11DeviceContext* a_ctx, const RE::BSGraphics::TriShape* a_ts, std::uint32_t a_nv, std::uint32_t a_partVerts, std::uint32_t a_tris,
		const std::uint16_t* a_map, const std::vector<std::array<float, 3>>& a_dyn, TexBake::Mesh& m, std::string& o_why)
	{
		std::vector<std::uint8_t> vb, ib;
		if (!a_ts || !Bytes(a_dev, a_ctx, a_ts->vertexBuffer, a_ts->rawVertexData, vb) || !Bytes(a_dev, a_ctx, a_ts->indexBuffer, a_ts->rawIndexData, ib)) {
			o_why = "its buffers cannot be read";
			return false;
		}
		std::uint64_t desc = 0;
		std::memcpy(&desc, &a_ts->vertexDesc, sizeof(desc));
		const std::uint64_t flags = desc >> 44;
		const std::size_t   stride = (desc & 0xF) * 4, posOff = ((desc >> 4) & 0xF) * 4, uvOff = ((desc >> 8) & 0xF) * 4;
		const bool          dyn = a_dyn.size() == a_nv;
		if (stride == 0 || !(flags & 2) || uvOff + 4 > stride || (!dyn && (!(flags & 1) || posOff + 12 > stride))) {
			o_why = "no positions or texture coordinates";
			return false;
		}
		const bool shared = vb.size() >= a_nv * stride;
		if (!shared && (!a_map || vb.size() < a_partVerts * stride)) {
			o_why = "vertex buffer too small";
			return false;
		}
		const std::uint32_t n = shared ? a_nv : a_partVerts;
		for (std::uint32_t i = 0; i < n; ++i) {
			const std::size_t g = shared ? i : a_map[i];
			if (g >= a_nv) {
				continue;
			}
			const auto* v = vb.data() + i * stride;
			if (dyn) {
				m.pos[g] = a_dyn[g];
			} else {
				std::memcpy(m.pos[g].data(), v + posOff, 12);
			}
			std::uint16_t h[2];
			std::memcpy(h, v + uvOff, 4);
			m.uv[g] = { Half(h[0]), Half(h[1]) };
		}
		const auto*       ix = reinterpret_cast<const std::uint16_t*>(ib.data());
		const std::size_t count = std::min<std::size_t>(a_tris, ib.size() / 6);
		for (std::size_t t = 0; t < count; ++t) {
			std::uint32_t tri[3];
			bool          ok = true;
			for (int k = 0; k < 3; ++k) {
				const std::uint32_t l = ix[t * 3 + k];
				tri[k] = shared ? l : l < a_partVerts ? a_map[l] : a_nv;
				ok = ok && tri[k] < a_nv;
			}
			if (ok) {
				m.idx.insert(m.idx.end(), tri, tri + 3);
			}
		}
		return true;
	}

	inline bool Read(ID3D11Device* a_dev, ID3D11DeviceContext* a_ctx, RE::BSGeometry* a_geo, TexBake::Mesh& m, std::string& o_why)
	{
		auto& gd = a_geo->GetGeometryRuntimeData();
		auto  tri = a_geo->AsTriShape();
		auto  skin = gd.skinInstance.get();
		auto  part = skin ? skin->skinPartition.get() : nullptr;
		const std::uint32_t nv = part ? part->vertexCount : tri ? tri->GetTrishapeRuntimeData().vertexCount : 0;
		if (nv == 0 || nv > 65535) {
			o_why = "vertex count";
			return false;
		}
		m.pos.assign(nv, {});
		m.uv.assign(nv, {});
		std::vector<std::array<float, 3>> dynPos;
		if (auto dyn = a_geo->AsDynamicTriShape()) {
			auto& rd = dyn->GetDynamicTrishapeRuntimeData();
			rd.lock.Lock();
			const std::size_t stride = rd.dataSize / nv;
			if (rd.dynamicData && (stride == 16 || stride == 12)) {
				dynPos.resize(nv);
				for (std::uint32_t i = 0; i < nv; ++i) {
					std::memcpy(dynPos[i].data(), static_cast<const std::uint8_t*>(rd.dynamicData) + i * stride, 12);
				}
			}
			rd.lock.Unlock();
		}
		if (part) {
			for (std::uint32_t p = 0; p < part->numPartitions; ++p) {
				const auto& pt = part->partitions[p];
				if (!AddPart(a_dev, a_ctx, pt.buffData, nv, pt.vertices, pt.triangles, pt.vertexMap, dynPos, m, o_why)) {
					return false;
				}
			}
		} else if (!AddPart(a_dev, a_ctx, reinterpret_cast<const RE::BSGraphics::TriShape*>(gd.rendererData), nv, nv, tri->GetTrishapeRuntimeData().triangleCount, nullptr, dynPos, m, o_why)) {
			return false;
		}
		if (m.idx.empty()) {
			o_why = "no triangles";
			return false;
		}
		return true;
	}

	inline ID3D11ShaderResourceView* DiffuseOf(RE::BSGeometry* a_geo)
	{
		auto prop = a_geo->GetGeometryRuntimeData().shaderProperty.get();
		auto lsp = prop ? netimmerse_cast<RE::BSLightingShaderProperty*>(prop) : nullptr;
		auto mat = lsp && lsp->material ? static_cast<RE::BSLightingShaderMaterialBase*>(lsp->material) : nullptr;
		auto tex = mat ? mat->diffuseTexture.get() : nullptr;
		return tex && tex->rendererTexture ? reinterpret_cast<ID3D11ShaderResourceView*>(tex->rendererTexture->resourceView) : nullptr;
	}

	// the game sets its textures through this state when it draws, not at once: ours goes the same way
	inline ID3D11ShaderResourceView* Slot0()
	{
		auto ss = RE::BSGraphics::RendererShadowState::GetSingleton();
		return reinterpret_cast<ID3D11ShaderResourceView*>(REL::Module::IsVR() ? ss->GetVRRuntimeData().PSTexture[0] : ss->GetRuntimeData().PSTexture[0]);
	}
	inline void SetSlot0(ID3D11ShaderResourceView* a_view)
	{
		auto ss = RE::BSGraphics::RendererShadowState::GetSingleton();
		auto set = [&](auto& rd) {
			rd.PSTexture[0] = reinterpret_cast<REX::W32::ID3D11ShaderResourceView*>(a_view);
			rd.PSResourceModifiedBits |= 1u;
		};
		if (REL::Module::IsVR()) {
			set(ss->GetVRRuntimeData());
		} else {
			set(ss->GetRuntimeData());
		}
	}

	// render thread, after the game set up this draw. a_cb: its tear as it is this moment
	inline void Draw(ID3D11DeviceContext* a_ctx, RE::BSGeometry* a_geo, const TearCB& a_cb)
	{
		g_before = nullptr;
		if (a_cb.params[0] <= 0.0f || g_shaderState != 1) {
			return;
		}
		PieceP p;
		{
			std::scoped_lock l(g_lock);
			if (auto it = g_pieces.find(a_geo); it != g_pieces.end()) {
				p = it->second;
			}
		}
		if (!p || p->state.load(std::memory_order_acquire) == Piece::kFailed) {
			return;
		}
		auto dev = reinterpret_cast<ID3D11Device*>(RE::BSGraphics::Renderer::GetDevice());
		if (!dev) {
			return;
		}
		const auto name = a_geo->name.c_str() ? a_geo->name.c_str() : "";
		if (p->state.load() == Piece::kNew) {
			auto src = DiffuseOf(a_geo);
			if (!src) {
				return;  // still loading
			}
			TexBake::Mesh mesh;
			std::string   why;
			p->src = src;
			if (!p->out.Create(dev, src, p->cap)) {
				why = "its texture cannot be copied";
			} else {
				Read(dev, a_ctx, a_geo, mesh, why);
			}
			if (!why.empty()) {
				p->state = Piece::kFailed;
				Log("texture mode: '{}' cannot tear ({})", name, why);
				return;
			}
			p->state = Piece::kWorking;
			if (g_settings.verboseLog) {
				Log("texture mode: '{}' {}x{}, {} triangles", name, p->out.w, p->out.h, mesh.idx.size() / 3);
			}
			const int w = static_cast<int>(std::clamp(p->out.w / 2, 64u, 1024u)), h = static_cast<int>(std::clamp(p->out.h / 2, 64u, 1024u));
			{
				std::scoped_lock l(g_jobLock);
				g_jobs.push_back({ p, std::move(mesh), w, h });
			}
			g_jobCv.notify_one();
			return;
		}
		if (p->state.load(std::memory_order_acquire) != Piece::kReady) {
			return;
		}
		const auto now = SClock::now();
		if (std::memcmp(&p->baked, &a_cb, sizeof(TearCB)) != 0 && now - g_lastBake >= 4ms && now - p->bakedAt >= 40ms) {
			if (TexBake::Run(a_ctx, g_shaders, p->out, p->src.Get(), p->pos.Get(), &a_cb, p->ownAlpha)) {
				p->baked = a_cb;
				p->painted = true;
				p->version.fetch_add(1);
				g_bakes.fetch_add(1, std::memory_order_relaxed);
			}
			p->bakedAt = g_lastBake = now;
		}
		if (p->painted && p->cut) {
			auto cur = Slot0();
			if (cur && cur == p->src.Get()) {
				g_before = cur;
				SetSlot0(p->out.view.Get());
				g_draws.fetch_add(1, std::memory_order_relaxed);
			}
		}
	}

	// render thread, after the draw: the next garment may share the material, and the game would not set its texture again
	inline void AfterDraw()
	{
		if (g_before) {
			SetSlot0(g_before);
			g_before = nullptr;
		}
	}

	inline void PassesAgain(RE::BSGeometry* a_geo)
	{
		if (auto prop = a_geo->GetGeometryRuntimeData().shaderProperty.get()) {
			prop->lastRenderPassState = (std::numeric_limits<std::int32_t>::max)();
		}
	}

	inline RE::NiAlphaProperty* NewAlphaTest()
	{
		auto p = RE::malloc<RE::NiAlphaProperty>(sizeof(RE::NiAlphaProperty));
		if (!p) {
			return nullptr;
		}
		std::memset(static_cast<void*>(p), 0, sizeof(RE::NiAlphaProperty));
		SKSE::stl::emplace_vtable(p);
		p->name = "KSABTexAlpha";  // (Soaked Through looks for it)
		p->alphaFlags = 0x12EC;  // test on, "greater"; blending off
		p->alphaThreshold = 127;
		return p;
	}

	inline bool Named(const RE::NiAlphaProperty* a, const char* a_name) { return a && a->name.c_str() && std::strcmp(a->name.c_str(), a_name) == 0; }

	inline void Uncut(Piece& p)
	{
		p.cut = false;
		if (p.swapped && p.geo && Named(p.geo->GetGeometryRuntimeData().alphaProperty.get(), "KSABTexAlpha")) {
			p.geo->GetGeometryRuntimeData().alphaProperty = p.oldAlpha;
			PassesAgain(p.geo.get());
		}
		p.swapped = false;
		p.oldAlpha.reset();
	}

	// main thread, with every new snapshot
	inline void Sync()
	{
		if (!g_on) {
			return;
		}
		const auto          snap = g_snapshot.load(std::memory_order_acquire);
		const auto          now = SClock::now();
		std::vector<PieceP> cut, uncut;
		{
			std::scoped_lock l(g_lock);
			if (snap) {
				auto player = RE::PlayerCharacter::GetSingleton();
				auto root = player ? player->Get3D(false) : nullptr;
				for (const auto& k : snap->keep) {
					auto it = snap->map.find(k.get());
					if (!k || it == snap->map.end() || (it->second.cb.params[0] <= 0.0f && it->second.ripDur <= 0.0f)) {
						continue;
					}
					auto& p = g_pieces[k.get()];
					if (!p) {
						bool mine = false;
						for (RE::NiAVObject* o = k.get(); o && !mine; o = o->parent) {
							mine = o == root;
						}
						if (g_pieces.size() > static_cast<std::size_t>(std::max(1, g_settings.texMaxPieces)) && !mine) {
							g_pieces.erase(k.get());
							continue;
						}
						p = std::make_shared<Piece>();
						p->geo = k;
						p->cap = static_cast<UINT>(std::clamp(mine ? g_settings.texSizePlayer : g_settings.texSizeOthers, 256, 4096));
						auto a = k->GetGeometryRuntimeData().alphaProperty.get();
						p->ownAlpha = a && !Named(a, "SoakTexAlpha") && !Named(a, "KSABTexAlpha") && (a->GetAlphaTesting() || a->GetAlphaBlending());
					}
					p->seen = now;
					// (Soaked Through's see-through property cuts the holes as well; when it takes it away, ours goes back on)
					const auto now2 = k->GetGeometryRuntimeData().alphaProperty.get();
					const bool lost = p->cut && !p->ownAlpha && !Named(now2, "KSABTexAlpha") && !Named(now2, "SoakTexAlpha");
					if (p->painted && (!p->cut || lost)) {
						p->swapped = p->swapped && !lost;
						cut.push_back(p);
					}
				}
			}
			for (auto it = g_pieces.begin(); it != g_pieces.end();) {
				auto& p = it->second;
				if (p->seen != now && p->cut) {
					uncut.push_back(p);
				}
				// a changed texture (a dye, a texture swap): from the start again
				if (p->seen == now && p->src && DiffuseOf(p->geo.get()) != p->src.Get()) {
					uncut.push_back(p);
					it = g_pieces.erase(it);
					continue;
				}
				if (p->seen != now && now - p->seen > 20s) {
					it = g_pieces.erase(it);
					continue;
				}
				++it;
			}
		}
		for (auto& p : uncut) {
			Uncut(*p);
		}
		for (auto& p : cut) {
			if (std::find(uncut.begin(), uncut.end(), p) != uncut.end()) {
				continue;
			}
			if (!p->ownAlpha && !p->swapped && !Named(p->geo->GetGeometryRuntimeData().alphaProperty.get(), "SoakTexAlpha")) {
				auto a = NewAlphaTest();
				if (!a) {
					continue;
				}
				auto& slot = p->geo->GetGeometryRuntimeData().alphaProperty;
				p->oldAlpha = slot;
				slot.reset(a);
				p->swapped = true;
				PassesAgain(p->geo.get());
			}
			p->cut = true;
		}
	}

	inline void Install()
	{
		const bool cs = GetModuleHandleW(L"CommunityShaders.dll") != nullptr;
		g_on = g_settings.holeMode == 2 || (g_settings.holeMode != 1 && !cs);
		Log("holes: {} (iHoleMode={}, Community Shaders / Open Shaders {})", g_on ? "texture mode (ENB or the game's own shaders)" : "shader mode", g_settings.holeMode, cs ? "loaded" : "not loaded");
		if (g_on) {
			std::thread(Worker).detach();
		}
	}
}
