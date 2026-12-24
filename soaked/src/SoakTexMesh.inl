	// SPDX-License-Identifier: GPL-3.0-or-later
	// (the same as KSAB's TexTear.h) a shape's triangles, places and texture coordinates out of the game's buffers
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

