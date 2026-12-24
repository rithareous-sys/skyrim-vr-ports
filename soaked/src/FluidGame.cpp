// SPDX-License-Identifier: GPL-3.0-or-later
// Wet and Sweat, game plugin: the water on the skin (L3). See FluidGame.h.
// How a skinned shape's vertices, bone palette and triangles are read from the game follows DripSim's Body.cpp
// (AntiArc, GPL-3.0): partitions share one vertex buffer, their index buffers hold shape-wide vertex numbers, the bone
// indices of a vertex go through the partition's palette, a bone's matrix is its world transform times skin-to-bone.
#include "FluidGame.h"
#include "WetSlots.h"

#include "Fluid.h"
#include "Seams.h"
#include "Steam.h"
#include "Strands.h"
#include "Spurts.h"
#include "Seep.h"

#include <DirectXPackedVector.h>

#include "WfrSmooth.h"

namespace wetfluid
{
	namespace
	{
		using ws::ComPtr;
		using ws::V3;

		std::function<void(const std::string&)> g_logFn;
		template <class... Args>
		void Log(std::format_string<Args...> a_fmt, Args&&... a_args)
		{
			if (g_logFn) {
				g_logFn(std::format(a_fmt, std::forward<Args>(a_args)...));
			}
		}

		// ------------------------------------------------------------ small affine maths: p' = A p + t
		struct Aff
		{
			float m[3][4]{ { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 } };
		};
		Aff FromNi(const RE::NiTransform& a_t)
		{
			Aff         o;
			const float s = a_t.scale;
			for (int r = 0; r < 3; ++r) {
				for (int c = 0; c < 3; ++c) {
					o.m[r][c] = a_t.rotate.entry[r][c] * s;
				}
			}
			o.m[0][3] = a_t.translate.x;
			o.m[1][3] = a_t.translate.y;
			o.m[2][3] = a_t.translate.z;
			return o;
		}
		Aff Mul(const Aff& a, const Aff& b)  // a after b
		{
			Aff o;
			for (int r = 0; r < 3; ++r) {
				for (int c = 0; c < 3; ++c) {
					o.m[r][c] = a.m[r][0] * b.m[0][c] + a.m[r][1] * b.m[1][c] + a.m[r][2] * b.m[2][c];
				}
				o.m[r][3] = a.m[r][0] * b.m[0][3] + a.m[r][1] * b.m[1][3] + a.m[r][2] * b.m[2][3] + a.m[r][3];
			}
			return o;
		}
		Aff Inv(const Aff& a)
		{
			const float (*m)[4] = a.m;
			const float c00 = m[1][1] * m[2][2] - m[1][2] * m[2][1], c01 = m[1][2] * m[2][0] - m[1][0] * m[2][2], c02 = m[1][0] * m[2][1] - m[1][1] * m[2][0];
			const float det = m[0][0] * c00 + m[0][1] * c01 + m[0][2] * c02;
			Aff         o;
			if (std::fabs(det) < 1e-12f) {
				return o;
			}
			const float id = 1.0f / det;
			o.m[0][0] = c00 * id;
			o.m[0][1] = (m[0][2] * m[2][1] - m[0][1] * m[2][2]) * id;
			o.m[0][2] = (m[0][1] * m[1][2] - m[0][2] * m[1][1]) * id;
			o.m[1][0] = c01 * id;
			o.m[1][1] = (m[0][0] * m[2][2] - m[0][2] * m[2][0]) * id;
			o.m[1][2] = (m[0][2] * m[1][0] - m[0][0] * m[1][2]) * id;
			o.m[2][0] = c02 * id;
			o.m[2][1] = (m[0][1] * m[2][0] - m[0][0] * m[2][1]) * id;
			o.m[2][2] = (m[0][0] * m[1][1] - m[0][1] * m[1][0]) * id;
			for (int r = 0; r < 3; ++r) {
				o.m[r][3] = -(o.m[r][0] * m[0][3] + o.m[r][1] * m[1][3] + o.m[r][2] * m[2][3]);
			}
			return o;
		}
		V3 Apply(const Aff& a, const V3& p)
		{
			return { a.m[0][0] * p.x + a.m[0][1] * p.y + a.m[0][2] * p.z + a.m[0][3], a.m[1][0] * p.x + a.m[1][1] * p.y + a.m[1][2] * p.z + a.m[1][3],
				a.m[2][0] * p.x + a.m[2][1] * p.y + a.m[2][2] * p.z + a.m[2][3] };
		}
		V3 Turn(const Aff& a, const V3& d)  // a direction: the linear part only
		{
			return { a.m[0][0] * d.x + a.m[0][1] * d.y + a.m[0][2] * d.z, a.m[1][0] * d.x + a.m[1][1] * d.y + a.m[1][2] * d.z,
				a.m[2][0] * d.x + a.m[2][1] * d.y + a.m[2][2] * d.z };
		}
		bool NearIdentity(const Aff& a)
		{
			const Aff i;
			float     e = 0;
			for (int r = 0; r < 3; ++r) {
				for (int c = 0; c < 4; ++c) {
					e = std::max(e, std::fabs(a.m[r][c] - i.m[r][c]) * (c == 3 ? 1.0f : 50.0f));
				}
			}
			return e < 0.02f;
		}

		// ------------------------------------------------------------ what the render thread reads back
		struct RawPart
		{
			std::uint16_t              vertices = 0, triangles = 0, numBones = 0;
			std::vector<std::uint16_t> bones, vertexMap;
			std::uint64_t              desc = 0;
			int                        vb = -1, ib = -1;
		};
		struct RawShape
		{
			kk::Held<RE::BSGeometry>          geo;
			int                                    atlas = 0;  // 0 = cloth, -1 = hair (covers the head only)
			std::size_t                            nv = 0;
			std::vector<V3>                        dynPos;  // a dynamic shape (the face): its positions, which its vertex buffer may not hold
			std::vector<RawPart>                   parts;
			std::vector<std::vector<std::uint8_t>> buffers;
			std::vector<BoneRef>                   bones;
			std::vector<ComPtr<ID3D11Buffer>>      staging;   // render thread: copies of buffers[i] not read yet (null: read)
		};

		bool ReadBuffer(ID3D11Device* a_dev, ID3D11DeviceContext* a_ctx, ID3D11Buffer* a_src, std::vector<std::uint8_t>& a_out)
		{
			D3D11_BUFFER_DESC bd{};
			a_src->GetDesc(&bd);
			const UINT bytes = bd.ByteWidth;
			bd.Usage = D3D11_USAGE_STAGING;
			bd.BindFlags = 0;
			bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
			bd.MiscFlags = 0;
			bd.StructureByteStride = 0;
			ComPtr<ID3D11Buffer> staging;
			if (FAILED(a_dev->CreateBuffer(&bd, nullptr, &staging)) || !staging) {
				return false;
			}
			a_ctx->CopyResource(staging.Get(), a_src);
			D3D11_MAPPED_SUBRESOURCE ms{};
			if (FAILED(a_ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &ms)) || !ms.pData) {
				return false;
			}
			a_out.assign(static_cast<const std::uint8_t*>(ms.pData), static_cast<const std::uint8_t*>(ms.pData) + bytes);
			a_ctx->Unmap(staging.Get(), 0);
			return true;
		}

		// a buffer copied for reading at a later frame (CaptureShape with a_later; ReadCopies)
		bool CopyBuffer(ID3D11Device* a_dev, ID3D11DeviceContext* a_ctx, ID3D11Buffer* a_src, ComPtr<ID3D11Buffer>& a_out)
		{
			D3D11_BUFFER_DESC bd{};
			a_src->GetDesc(&bd);
			bd.Usage = D3D11_USAGE_STAGING;
			bd.BindFlags = 0;
			bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
			bd.MiscFlags = 0;
			bd.StructureByteStride = 0;
			if (FAILED(a_dev->CreateBuffer(&bd, nullptr, &a_out)) || !a_out) {
				return false;
			}
			a_ctx->CopyResource(a_out.Get(), a_src);
			return true;
		}

		// render thread: read the copies the GPU has made (never waits). 1 all read, 0 not yet, -1 a copy could not be read
		int ReadCopies(ID3D11DeviceContext* a_ctx, RawShape& a_s)
		{
			int result = 1;
			for (std::size_t i = 0; i < a_s.staging.size(); ++i) {
				auto& st = a_s.staging[i];
				if (!st) {
					continue;
				}
				D3D11_MAPPED_SUBRESOURCE ms{};
				const HRESULT            hr = a_ctx->Map(st.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &ms);
				if (hr == DXGI_ERROR_WAS_STILL_DRAWING) {
					result = std::min(result, 0);
					continue;
				}
				if (FAILED(hr) || !ms.pData) {
					st.Reset();
					result = -1;
					continue;
				}
				D3D11_BUFFER_DESC bd{};
				st->GetDesc(&bd);
				a_s.buffers[i].assign(static_cast<const std::uint8_t*>(ms.pData), static_cast<const std::uint8_t*>(ms.pData) + bd.ByteWidth);
				a_ctx->Unmap(st.Get(), 0);
				st.Reset();
			}
			return result;
		}

		// a_bones: the bones Ask took on the main thread (the request's shapes); null: read them from the skin here (ReadSkinned)
		bool CaptureShape(RE::BSGeometry* a_geo, int a_atlas, ID3D11Device* a_dev, ID3D11DeviceContext* a_ctx, RawShape& a_out, bool a_later = false,
			const std::vector<BoneRef>* a_bones = nullptr)
		{
			if (!a_geo || !a_geo->parent) {
				// (test 80) a shape no longer in the actor's 3D (OStim undressed him, or his 3D was made again): its skin's bones are
				// plain pointers into a skeleton that may be gone
				return false;
			}
			auto dyn = a_geo->AsDynamicTriShape();
			if (dyn && a_atlas != 3 && a_atlas != -1) {
				return false;  // only the face and the hair are read as dynamic shapes (the player's head parts with morphs are
				               // dynamic: test 14 read "0 hair shapes" while the hair was drawn)
			}
			auto skin = a_geo->GetGeometryRuntimeData().skinInstance.get();
			auto data = skin ? skin->skinData.get() : nullptr;
			auto part = skin ? skin->skinPartition.get() : nullptr;
			if (!data || !part || !skin->bones || part->numPartitions == 0) {
				return false;
			}
			a_out.geo.reset(a_geo);
			a_out.atlas = a_atlas;
			a_out.nv = part->vertexCount;
			if (dyn) {
				// the face's positions (with its morphs as they are now) live in the shape's own memory, a float4 per vertex
				auto& rd = dyn->GetDynamicTrishapeRuntimeData();
				rd.lock.Lock();
				const std::size_t n = a_out.nv;
				const std::size_t stride = n ? rd.dataSize / n : 0;
				if (rd.dynamicData && (stride == 16 || stride == 12)) {
					a_out.dynPos.resize(n);
					const auto* b = static_cast<const std::uint8_t*>(rd.dynamicData);
					for (std::size_t i = 0; i < n; ++i) {
						float f[3];
						std::memcpy(f, b + i * stride, 12);
						a_out.dynPos[i] = { f[0], f[1], f[2] };
					}
				}
				rd.lock.Unlock();
				if (a_out.dynPos.empty()) {
					return false;
				}
			}
			std::unordered_map<void*, int> seen;
			auto                           read = [&](void* a_buf) -> int {
                if (!a_buf) {
                    return -1;
                }
                if (auto it = seen.find(a_buf); it != seen.end()) {
                    return it->second;
                }
                std::vector<std::uint8_t> bytes;
                ComPtr<ID3D11Buffer>      copy;
                if (a_later ? !CopyBuffer(a_dev, a_ctx, reinterpret_cast<ID3D11Buffer*>(a_buf), copy) :
                              !ReadBuffer(a_dev, a_ctx, reinterpret_cast<ID3D11Buffer*>(a_buf), bytes)) {
                    return -1;
                }
                a_out.buffers.push_back(std::move(bytes));
                a_out.staging.push_back(std::move(copy));
                const int i = static_cast<int>(a_out.buffers.size()) - 1;
                seen.emplace(a_buf, i);
                return i;
			};
			for (std::uint32_t p = 0; p < part->numPartitions; ++p) {
				const auto& pt = part->partitions[p];
				auto        buf = pt.buffData;
				RawPart     rp;
				rp.vertices = pt.vertices;
				rp.triangles = pt.triangles;
				rp.numBones = pt.numBones;
				if (pt.bones) {
					rp.bones.assign(pt.bones, pt.bones + pt.numBones);
				}
				if (pt.vertexMap) {
					rp.vertexMap.assign(pt.vertexMap, pt.vertexMap + pt.vertices);
				}
				if (!buf) {
					return false;
				}
				std::memcpy(&rp.desc, &buf->vertexDesc, std::min(sizeof(rp.desc), sizeof(buf->vertexDesc)));
				rp.vb = read(buf->vertexBuffer);
				rp.ib = read(buf->indexBuffer);
				if (rp.vb < 0 || rp.ib < 0) {
					return false;
				}
				a_out.parts.push_back(std::move(rp));
			}
			const std::uint32_t nb = data->GetBoneCount();
			if (a_bones) {
				if (a_bones->size() != nb) {
					return false;  // (its skin changed since Ask)
				}
				a_out.bones = *a_bones;
				return true;
			}
			a_out.bones.resize(nb);
			for (std::uint32_t i = 0; i < nb; ++i) {
				a_out.bones[i].node.reset(skin->bones[i]);
				a_out.bones[i].skinToBone = data->GetBoneDataSkinToBone(i);
			}
			return true;
		}

		// ------------------------------------------------------------ worker: decode
		struct Mesh
		{
			std::vector<V3>                          pos;  // the shape's skin space (what its vertex buffer holds)
			std::vector<V3>                          nrm;
			std::vector<float>                       uv;
			std::vector<std::array<std::uint8_t, 4>> bi;
			std::vector<std::array<float, 4>>        bw;
			std::vector<std::uint32_t>               idx;
		};

		float Half(std::uint16_t h) { return DirectX::PackedVector::XMConvertHalfToFloat(h); }

		// vertex descriptor: nibbles = size, then the offsets of position, uv, uv2, normal, tangent, colour, skinning (x 4 bytes);
		// flags from bit 44: position, uv, uv2, normal, tangent, colours, skinned, .., full precision (bit 10)
		bool Decode(const RawShape& s, bool a_needSkin, Mesh& m, std::string& a_why)
		{
			const std::size_t nv = s.nv;
			if (nv == 0 || nv > 65535) {
				a_why = "vertex count";
				return false;
			}
			m.pos.assign(nv, V3());
			m.uv.assign(nv * 2, 0.0f);
			m.bi.assign(nv, { 0, 0, 0, 0 });
			m.bw.assign(nv, { 0, 0, 0, 0 });
			std::vector<std::uint8_t> have(nv, 0);
			for (const auto& p : s.parts) {
				const std::uint64_t desc = p.desc;
				const std::uint64_t flags = (desc >> 44) & 0x7FF;
				const std::size_t   stride = (desc & 0xF) * 4;
				const std::size_t   posOff = ((desc >> 4) & 0xF) * 4, uvOff = ((desc >> 8) & 0xF) * 4, skinOff = ((desc >> 28) & 0xF) * 4;
				const bool          hasPos = (flags & 1) != 0, hasUv = (flags & 2) != 0, hasSkin = (flags & 0x40) != 0;
				// Skyrim SE keeps a position as three floats whatever the "full precision" flag says (the half floats are Fallout 4's).
				// A dynamic shape brings its own positions (its vertex buffer may leave them out).
				const bool dynamic = s.dynPos.size() == nv;
				if (!dynamic && (!hasPos || stride < 16 || posOff + 12 > stride)) {
					a_why = "no positions";
					return false;
				}
				if (a_needSkin && (!hasUv || !hasSkin || uvOff + 4 > stride || skinOff + 12 > stride)) {
					a_why = "no uv or weights";
					return false;
				}
				const auto&       vb = s.buffers[p.vb];
				const auto&       ib = s.buffers[p.ib];
				const bool        shared = vb.size() >= nv * stride;
				const bool        mapped = !p.vertexMap.empty();
				if (vb.size() < static_cast<std::size_t>(p.vertices) * stride || (s.parts.size() > 1 && !mapped && !shared)) {
					a_why = "buffer too small or no vertex map";
					return false;
				}
				for (std::uint32_t j = 0; j < p.vertices; ++j) {
					const std::size_t gid = mapped ? p.vertexMap[j] : j;
					if (gid >= nv) {
						continue;
					}
					const std::uint8_t* v = vb.data() + (shared ? gid : static_cast<std::size_t>(j)) * stride;
					if (dynamic) {
						m.pos[gid] = s.dynPos[gid];
					} else {
						float f[3];
						std::memcpy(f, v + posOff, 12);
						m.pos[gid] = { f[0], f[1], f[2] };
					}
					have[gid] = 1;
					if (hasUv && uvOff + 4 <= stride) {
						std::uint16_t h[2];
						std::memcpy(h, v + uvOff, 4);
						m.uv[gid * 2] = Half(h[0]);
						m.uv[gid * 2 + 1] = Half(h[1]);
					}
					if (hasSkin && skinOff + 12 <= stride) {
						std::uint16_t w[4];
						std::memcpy(w, v + skinOff, 8);
						float sum = 0;
						for (int k = 0; k < 4; ++k) {
							m.bw[gid][k] = std::max(0.0f, Half(w[k]));
							sum += m.bw[gid][k];
							const std::uint8_t local = v[skinOff + 8 + k];
							const std::size_t  bone = (!p.bones.empty() && local < p.numBones) ? p.bones[local] : local;
							m.bi[gid][k] = static_cast<std::uint8_t>(bone < s.bones.size() ? bone : 0);
						}
						if (sum > 1e-5f) {
							for (int k = 0; k < 4; ++k) {
								m.bw[gid][k] /= sum;
							}
						} else {
							m.bw[gid] = { 1, 0, 0, 0 };
						}
					}
				}
				const auto*       ix = reinterpret_cast<const std::uint16_t*>(ib.data());
				const std::size_t count = std::min<std::size_t>(p.triangles, ib.size() / 6);
				for (std::size_t t = 0; t < count; ++t) {
					std::uint32_t tri[3];
					bool          ok = true;
					for (int k = 0; k < 3; ++k) {
						const std::size_t local = ix[t * 3 + k];
						tri[k] = static_cast<std::uint32_t>((!shared && mapped && local < p.vertices) ? p.vertexMap[local] : local);
						ok = ok && tri[k] < nv && have[tri[k]];
					}
					if (ok && tri[0] != tri[1] && tri[1] != tri[2] && tri[0] != tri[2]) {
						m.idx.insert(m.idx.end(), tri, tri + 3);
					}
				}
			}
			if (m.idx.empty()) {
				a_why = "no triangles";
				return false;
			}
			return true;
		}

		// smooth normals from the triangles, welded over vertices at the same place (the game splits vertices at uv seams). They
		// point out of the shape: the sum of (place - middle) . normal x area over a closed surface is three times its volume,
		// positive when the normals look outwards, wherever the middle is (two hands or two feet in one shape are no problem).
		void MakeNormals(Mesh& m)
		{
			auto key = [](const V3& p) {
				const long long x = static_cast<long long>(std::llround(p.x * 200.0f)) + (1ll << 20), y = static_cast<long long>(std::llround(p.y * 200.0f)) + (1ll << 20),
								z = static_cast<long long>(std::llround(p.z * 200.0f)) + (1ll << 20);
				return (x << 42) ^ (y << 21) ^ z;
			};
			std::unordered_map<long long, V3> sum;
			sum.reserve(m.pos.size());
			V3     mid;
			double out = 0;
			for (const auto& p : m.pos) {
				mid += p * (1.0f / static_cast<float>(m.pos.size()));
			}
			for (std::size_t t = 0; t + 2 < m.idx.size(); t += 3) {
				const V3& a = m.pos[m.idx[t]];
				const V3& b = m.pos[m.idx[t + 1]];
				const V3& c = m.pos[m.idx[t + 2]];
				const V3  n = ws::Cross(b - a, c - a);  // length = twice the area: big triangles count more
				sum[key(a)] += n;
				sum[key(b)] += n;
				sum[key(c)] += n;
				out += ws::Dot((a + b + c) * (1.0f / 3.0f) - mid, n);
			}
			m.nrm.assign(m.pos.size(), V3(0, 0, 1));
			for (std::size_t i = 0; i < m.pos.size(); ++i) {
				if (auto it = sum.find(key(m.pos[i])); it != sum.end()) {
					m.nrm[i] = ws::Norm(it->second);
				}
			}
			if (out < 0) {
				for (auto& n : m.nrm) {
					n = -n;
				}
			}
		}

		// which skin vertices lie under cloth: a ray from the skin outwards hits a cloth triangle (bind pose; WetSim's
		// Character::UpdateCoverage). Positions and normals in one common space.
		struct Tri
		{
			V3 a, b, c;
		};
		void MakeCover(const std::vector<V3>& a_pos, const std::vector<V3>& a_nrm, const std::vector<std::uint32_t>& a_idx, const std::vector<Tri>& a_tris,
			std::vector<float>& a_cover)
		{
			a_cover.assign(a_pos.size(), 0.0f);
			if (a_tris.empty()) {
				return;
			}
			const float cell = 6.0f;
			auto        key = [&](int x, int y, int z) {
                return (static_cast<long long>(x + 512) << 40) | (static_cast<long long>(y + 512) << 20) | static_cast<long long>(z + 512);
			};
			auto                                            fl = [&](float v) { return static_cast<int>(std::floor(v / cell)); };
			std::unordered_map<long long, std::vector<int>> grid;
			for (int i = 0; i < static_cast<int>(a_tris.size()); ++i) {
				const Tri& t = a_tris[i];
				const int  x0 = fl(std::min({ t.a.x, t.b.x, t.c.x })), x1 = fl(std::max({ t.a.x, t.b.x, t.c.x }));
				const int  y0 = fl(std::min({ t.a.y, t.b.y, t.c.y })), y1 = fl(std::max({ t.a.y, t.b.y, t.c.y }));
				const int  z0 = fl(std::min({ t.a.z, t.b.z, t.c.z })), z1 = fl(std::max({ t.a.z, t.b.z, t.c.z }));
				if (x1 - x0 > 40 || y1 - y0 > 40 || z1 - z0 > 40) {
					continue;  // not a piece of clothing
				}
				for (int x = x0; x <= x1; ++x) {
					for (int y = y0; y <= y1; ++y) {
						for (int z = z0; z <= z1; ++z) {
							grid[key(x, y, z)].push_back(i);
						}
					}
				}
			}
			auto rayTri = [](const V3& o, const V3& d, const Tri& t, float maxT) {
				const V3    e1 = t.b - t.a, e2 = t.c - t.a, pv = ws::Cross(d, e2);
				const float det = ws::Dot(e1, pv);
				if (std::fabs(det) < 1e-9f) {
					return false;
				}
				const float inv = 1.0f / det;
				const V3    tv = o - t.a;
				const float u = ws::Dot(tv, pv) * inv;
				if (u < 0 || u > 1) {
					return false;
				}
				const V3    qv = ws::Cross(tv, e1);
				const float v = ws::Dot(d, qv) * inv;
				if (v < 0 || u + v > 1) {
					return false;
				}
				const float tt = ws::Dot(e2, qv) * inv;
				return tt > 0 && tt < maxT;
			};
			for (std::size_t i = 0; i < a_pos.size(); ++i) {
				const V3 o = a_pos[i] - a_nrm[i] * 1.5f, d = a_nrm[i];  // start a little inside: cloth may dip into the body
				bool     hit = false;
				for (float s = 0; s <= 14.0f && !hit; s += cell * 0.5f) {
					const V3 q = o + d * s;
					auto     it = grid.find(key(fl(q.x), fl(q.y), fl(q.z)));
					if (it == grid.end()) {
						continue;
					}
					for (int ti : it->second) {
						if (rayTri(o, d, a_tris[ti], 15.0f)) {
							hit = true;
							break;
						}
					}
				}
				a_cover[i] = hit ? 1.0f : 0.0f;
			}
			// soften the edge of the covered area
			for (int pass = 0; pass < 3; ++pass) {
				std::vector<float> sum(a_cover.size(), 0.0f), cnt(a_cover.size(), 0.0f);
				for (std::size_t t = 0; t + 2 < a_idx.size(); t += 3) {
					const float avg = (a_cover[a_idx[t]] + a_cover[a_idx[t + 1]] + a_cover[a_idx[t + 2]]) / 3.0f;
					for (int k = 0; k < 3; ++k) {
						sum[a_idx[t + k]] += avg;
						cnt[a_idx[t + k]] += 1;
					}
				}
				for (std::size_t i = 0; i < a_cover.size(); ++i) {
					if (cnt[i] > 0) {
						a_cover[i] = sum[i] / cnt[i];
					}
				}
			}
		}

		// ------------------------------------------------------------ the rig: what a frame needs
		struct GpuVertex  // the layout of WetSim's vertex (VSAtlas reads position, normal, uv, bones)
		{
			float        pos[3], nrm[3], tan[3], bit[3], uv[2];
			std::uint8_t bi[4];
			float        bw[4];
			float        skinDist;
		};
		static_assert(sizeof(GpuVertex) == 80);
		struct BoneMat
		{
			float r[3][4];
		};
		struct BlobGPU
		{
			float         r0[4], r1[4], r2[4];
			std::uint32_t zone, type, pad0, pad1;
		};
		constexpr UINT kMaxBlobs = 64;
		// (12-19) the registers of WetFluidH / WetFluidM in WetGame.hlsli: t68 / t69 unless the installed shaders declare those
		inline UINT SlotHeight() { return WetSlots::Get().t[WetSlots::kFluidH]; }
		inline UINT SlotMilk() { return WetSlots::Get().t[WetSlots::kFluidM]; }

		struct RigPart
		{
			kk::Held<RE::BSGeometry>    geo;
			int                              atlas = 0;
			ComPtr<ID3D11Buffer>             vb, ib, boneBuf, coverBuf;
			ComPtr<ID3D11ShaderResourceView> boneSrv, coverSrv;
			UINT                             indexCount = 0;
			std::vector<BoneRef>             bones;
			std::vector<Aff>                 skinToBone;
			std::vector<BoneMat>             scratch;
			std::vector<GpuVertex>           sample;  // a few vertices, to check the first pose on the CPU (log only)
			// made by the worker, turned into the buffers above on the render thread (the game's device may be single-threaded)
			std::vector<GpuVertex>     cpuVerts;
			std::vector<std::uint32_t> cpuIdx;
			std::vector<float>         cpuCover;
		};
		struct Rig
		{
			std::uint32_t                 id = 0;
			std::vector<RigPart>          parts;
			ws::AtlasInfo                 info[3];
			bool                          has[3]{};
			std::vector<BlobRig>          blobs;
			kk::Held<RE::NiAVObject> root;
			bool                          adopted = false;  // render thread: its twins are in the water
			bool                          checked = false;  // render thread: the first pose was logged
		};

		ws::Gfx   g_gfx;
		constexpr int kAtlases = 3;
		std::atomic<int>                             g_ready{ 0 };  // the shared things (the player's water, the drawings): 0 not started, 1 starting, 2 ready, -1 failed
		constexpr int kZoneMax = 64;
		// One actor's water on the skin (stage A0, 12-06): 0 the player, 1 .. her partners (A1). The render thread owns it, but for
		// what the main thread hands over (request, env, wantSize, drop) and the cover (coverLock, read by the main thread).
		struct Who
		{
			ws::Fluid                                    water[kAtlases];   // body and feet, hands, head
			std::atomic<int>                             ready{ 0 };        // its textures: 0 none, 1 being made, 2 ready, -1 failed (the player's: g_ready)
			int                                          size = 1024;       // the body's texture: fixed when the first body is read or the water starts
			std::atomic<int>                             wantSize{ 1024 };  // the setting
			std::atomic<bool>                            drop{ false };     // main thread: the actor left (freed at the player's next frame)
			std::uint32_t                                resetSeen = 0;     // g_resetGen last taken (Frame)
			std::atomic<std::shared_ptr<const Request>>  request;
			std::atomic<std::shared_ptr<Rig>>            rigNew;
			// the body's buffers copied, waiting to be read (stage A1: the render thread no longer waits for the GPU)
			std::shared_ptr<const Request>               pendReq;
			std::shared_ptr<std::vector<RawShape>>       pendRaw;
			std::uint32_t                                pendFrame = 0;
			std::chrono::steady_clock::time_point        pendAt{};
			std::shared_ptr<Rig>                         rig;        // render thread
			std::uint32_t                                doneId = 0; // render thread
			std::mutex                                   envLock;
			Env                                          env;
			ComPtr<ID3D11Buffer>                         blobBuf;    // posed blobs for the compute passes
			ComPtr<ID3D11ShaderResourceView>             blobSrv;
			std::chrono::steady_clock::time_point        last{};
			float                                        carry = 0;
			std::uint32_t                                frame = 0;
			float                                        origin[3]{};
			bool                                         haveOrigin = false;
			std::uint64_t                                steps = 0;
			float                                        stepDt = 1.0f / 60.0f;
			// (after test 86: black discs at sgtm 0.001) how time ran since the last log line: frames that waited for a step, the
			// time multiplier, the steps' smallest and largest time step
			std::uint32_t                                waits = 0;
			float                                        lastMult = 1.0f, dtMin = 1.0f, dtMax = 0.0f;
			bool                                         headOn = true;   // its head's water is stepped (a setting)
			bool                                         beads = false;   // (2026-12-07) its bigger drops are drawn as round beads (Env)
			float                                        beadMin = 0.2f, beadHeight = 0.6f, beadBend = 1.0f;
			float                                        skin[4]{};
			// GPU time of the steps: timestamps around them, read a few frames later (one measurement in flight at a time)
			ComPtr<ID3D11Query>                          qDisjoint, qBegin, qEnd;
			bool                                         qPending = false, qTried = false;
			double                                       gpuMs = 0, gpuMax = 0;
			std::uint32_t                                gpuN = 0;
			double                                       cpuMs = 0;
			std::uint32_t                                cpuN = 0;
			std::chrono::steady_clock::time_point        statsAt{};
			std::string                                  stats;   // (under g_statusLock) 1 ..: the last line of its numbers
			int                                          npcSlot = -1;   // render thread (from env): main.cpp's NPC slot of this actor (-1 the player)
			// per zone: covered share and skin weight of the last body read (worker writes, main thread reads)
			std::mutex                                   coverLock;
			std::uint32_t                                coverId = 0;
			float                                        coverShare[kZoneMax]{}, coverWeight[kZoneMax]{};
		};
		Who         g_who[kWho];
		// (after test 76) where the render-thread side of the water last was, for the watchdog's log when the game freezes
		std::atomic<const char*> g_fluidStage{ "none yet" };
		std::string Tag(int a_who) { return a_who == 0 ? std::string() : std::format(" {}", a_who); }   // "water: " / "water 1: " in the log
		float                                        g_bump = 2.0f;
		float                                        g_filmNormal = 0.5f;
		float                                        g_dropNormal = 0.3f, g_lens = 1.0f;
		// L4: the falling drops' drawing (WetFall.hlsl)
		ws::Shader                                   g_fallShader;
		ws::Shader                                   g_beadShader;   // (2026-12-07) the drops sitting on the skin, as round beads
		std::uint32_t                                g_beadFrame = 0;
		std::uint64_t                                g_beadDraws = 0;
		// (2026-12-08, test 85) .. drawn over the lit scene instead (DrawStrandsBlended): in the G-buffer a bead's own colour, lit by
		// the sun alone, stood in for the skin under it, and indoors (the candles' and torches' light is added by the G-buffer's own
		// lighting, the bead had none) every bead came out a black dot. Into the G-buffer only when that pass is not there
		ws::Shader                                   g_beadFwdShader;
		bool                                         g_beadPending = false;
		std::uint32_t                                g_beadPendFrame = 0;
		float                                        g_beadPendCam[16]{};
		std::uint64_t                                g_beadFwdDraws = 0;
		// (2026-12-08, after test 86) the falling drops too: in the G-buffer (PSFall) they were lit by the sun alone, and where the
		// light is the candles' or the sun is weak a drop came out a dark dot (test 86, beside the hand). Over the lit scene (PSFallFwd)
		// when that pass is there; the control file's fallFwd 0 keeps the old way (to compare)
		ws::Shader                                   g_fallFwdShader;
		bool                                         g_fallPending = false;
		std::uint32_t                                g_fallPendFrame = 0;
		float                                        g_fallPendCam[16]{};
		std::uint64_t                                g_fallFwdDraws = 0;
		std::atomic<int>                             g_swFallFwd{ 1 };
		std::atomic<int>                             g_swFluidDiag{ 0 };   // (after test 86) the control file's fluidDiag: Fluid::Diag in the log
		std::atomic<int>                             g_swFluidStats{ 0 };  // (12-10 review) the control file's fluidStats: the drop counts in the log (a GPU readback that stalls)
		ComPtr<ID3D11Buffer>                         g_fallCB;
		ComPtr<ID3D11RasterizerState>                g_fallRS;
		std::uint32_t                                g_fallFrame = 0;
		// strands of slick
		std::mutex                                   g_strandLock;
		StrandEnv                                    g_strandEnv;
		wet::Strands                                 g_strands;
		std::vector<wet::StrandDraw>                 g_strandDraw;
		ws::Shader                                   g_strandShader;
		ComPtr<ID3D11Buffer>                         g_strandCB, g_strandBuf;
		ComPtr<ID3D11ShaderResourceView>             g_strandSrv;
		std::uint32_t                                g_strandFrame = 0;
		std::uint64_t                                g_strandDraws = 0;
		float                                        g_strandOrigin[3]{};
		bool                                         g_strandHaveOrigin = false;
		// what the last draw did (the status line; test 36 showed none on screen while two hung): the anchor and the first drop in
		// the world, the drop's place on the screen, and the depth test the skin's draw left bound
		float                                        g_strandDbgAnchor[3]{}, g_strandDbgDrop[3]{}, g_strandDbgNdc[4]{};
		bool                                         g_strandDbgHaveDrop = false;
		D3D11_DEPTH_STENCIL_DESC                     g_strandDbgDepth{};
		bool                                         g_strandDbgHaveDepth = false;
		std::atomic<int>                             g_swStrandFwd{ 1 }, g_swFallDepth{ 1 }, g_swStrandDepth{ 1 };
		ComPtr<ID3D11DepthStencilState>              g_strandDS;   // our own depth test in the G-buffer (LESS_EQUAL, writing)
		// the strands drawn over the lit scene (as the steam; test 38: in the G-buffer they came out dark, like tar)
		ws::Shader                                   g_strandFwdShader;
		ComPtr<ID3D11Buffer>                         g_strandB2;          // a copy of the skin draw's light (b2)
		UINT                                         g_strandB2Size = 0;
		ComPtr<ID3D11BlendState>                     g_strandBlend;       // premultiplied
		// the white liquid over the lit scene also clears the skin's mark under it in the G-buffer's masks (target 6, x: how much
		// subsurface scattering): Community Shaders scatters the skin after this pass, and a thin white rope over her skin was
		// scattered with it, its red spread wide and gone, the rest a blue-violet line (test 47)
		ComPtr<ID3D11BlendState>                     g_chainBlend;        // target 0 premultiplied, target 1 the masks' x times (1 - cover)
		ComPtr<ID3D11RenderTargetView>               g_maskRTV;           // the masks, as bound in her skin's draw
		std::uint32_t                                g_maskFrame = 0;
		std::uint64_t                                g_maskDraws = 0;
		ComPtr<ID3D11DepthStencilState>              g_strandFwdDS;       // LESS_EQUAL, not writing
		bool                                         g_strandPending = false;
		UINT                                         g_strandPendN = 0;
		std::uint32_t                                g_strandPendFrame = 0, g_strandFwdSeen = 0, g_strandFwdOk = 0;
		int                                          g_strandFwdMiss = 0;
		float                                        g_strandPendCam[16]{};
		std::uint64_t                                g_strandFwdCalls = 0, g_strandFwdDraws = 0;
		std::string                                  g_strandFwdDiag = "not drawn";
		// test 40: a copy of the lit scene, read bent through the strands (PSStrandFwd t1); the test switches for it
		ComPtr<ID3D11Texture2D>                      g_sceneCopy;
		ComPtr<ID3D11ShaderResourceView>             g_sceneCopySrv;
		D3D11_TEXTURE2D_DESC                         g_sceneCopyDesc{};
		std::string                                  g_sceneCopyDiag = "no copy yet";
		std::atomic<int>                             g_swStrandFwdDbg{ 0 };
		std::atomic<float>                           g_swStrandRefract{ 2.0f }, g_swStrandShine{ 2.0f };   // 2: the user, 2026-12-01, after test 41 (normal thickness, strength 2)
		// test 73: the white liquid on the skin lit as its own surface (WetGame row 26.z) and the shade round a thick lump (26.w)
		std::atomic<float>                           g_milkShade{ 0.4f }, g_milkContact{ 1.0f };
		bool                                         g_fallsOn = true;
		// climax fluids (C2 / C3)
		std::mutex                                   g_climaxLock;
		wet::SpurtSettings                           g_spurtSet;
		wet::SeepSettings                            g_seepSet;
		std::vector<wet::SpurtHit>                   g_spurtHits;
		std::vector<wet::SpurtHit>                   g_squirtHits;
		// (12-20, the user: "絶頂を相手キャラなどにも広げて") each woman who takes the climax fluids has her own: the player (who 0) and
		// her female partners with water on their skin (who 1 ..). What flies may land on any of them (the caps carry whose it is).
		struct Woman
		{
			ClimaxEnv                              env, envOld;   // (g_climaxLock) the last two the main thread said (the older one keeps
			                                                      // the bones held a frame longer than the render thread's copy)
			RE::FormID                             owner = 0;     // (g_climaxLock) whose fluids these are: a new owner starts them over
			std::atomic<std::uint32_t>             clearReq{ 0 };
			std::uint32_t                          clearSeen = 0;
			wet::Spurts                            spurts;        // his white ones fired at her
			wet::Spurts                            squirts;       // her squirt (stage D): clear water (it may fly while his white ones do)
			wet::Seep                              seep;
			wet::Trickles                          trickles;
			wet::Strands                           white;         // (who 1 ..) her white strands; the player's hang in g_strands with her slick
			std::array<float, 64>                  spurtLaid{};   // per spurt: where its line on a skin was last laid to (x, y, z, ok)
			std::array<float, 64>                  squirtLaid{};
			std::array<std::array<float, 64>, 33>  squirtLaidHim{};   // (stage A1) .. on each partner's (by NPC slot; 32 the player)
			std::uint32_t                          spurtSeen = 0, seepSeen = 0, squirtSeen = 0;
			bool                                   squirtSeenInit = false;
			bool                                   climaxSeen = false;   // the ids were read once (a load does not fire old ones)
			std::atomic<long long>                 busyAt{ 0 };          // (12-20 review) when busy was last worked out (steady clock ticks)
			float                                  seepTotalSeen = 0.0f;
			float                                  gapeNow = 0.0f;
			std::atomic<float>                     gape{ 0.0f }, push{ 0.0f };
			std::atomic<float>                     milkAge{ 1e9f };      // seconds since white liquid was last put on her
			std::atomic<int>                       waveSeq{ 0 };         // (test 72) the seep's waves so far (she clenches; Inside pushes a lump from her womb with each)
			std::atomic<float>                     waveStr{ 1.0f };
			std::atomic<bool>                      busy{ false };        // something of it is still on or in her, or in the air
			float                                  sqLast[3]{};
			bool                                   sqLastOk = false;
			bool                                   active = false;       // (render thread) the main thread said something for her
			std::uint64_t                          squirtFired = 0, squirtOnHer = 0;

			void Clear()
			{
				spurts.Clear();
				squirts.Clear();
				seep.Clear();
				trickles.Clear();
				white.Clear();
				spurtLaid.fill(0.0f);
				squirtLaid.fill(0.0f);
				for (auto& h : squirtLaidHim) h.fill(0.0f);
				gapeNow = 0.0f;
				gape.store(0.0f);
				push.store(0.0f);
				milkAge.store(1e9f);
				busy.store(false);
				sqLastOk = false;
			}
		};
		std::array<Woman, kWho>                      g_women;
		constexpr int                                kPlayerSlot = 32;   // a cap's slot: the player (as a partner of a woman who is not her)
		float                                        g_partnerWater[33][26]{};   // (g_climaxLock) what hit her partners, per NPC slot and zone (32 the player)
		std::uint64_t                                g_squirtOnPartner = 0, g_squirtOnHisSkin = 0;
		std::vector<wet::SeepDrop>                   g_seepDrops;
		std::vector<wet::TrickleLay>                 g_trickleLay;
		std::vector<wet::StrandChain>                g_chains, g_chainsMore;
		// (12-19 review) a load or a new game: the climax's fluids (DrawStrands, render thread) and every body's water (Frame) start
		// over; set on the main thread, taken where they live
		std::atomic<std::uint32_t>                   g_resetGen{ 0 };
		std::uint32_t                                g_rngClimax = 0x7f4a7c15u;
		ws::Shader                                   g_chainShader;
		ComPtr<ID3D11Buffer>                         g_chainCB, g_chainBuf;
		ComPtr<ID3D11ShaderResourceView>             g_chainSrv;
		std::uint64_t                                g_chainDraws = 0;
		int                                          g_chainLast = 0;
		// over the lit scene (test 45: in the G-buffer a white body came out a thin dark line): DrawStrands leaves it to DrawStrandsBlended
		ws::Shader                                   g_chainFwdShader;
		bool                                         g_chainPending = false;
		UINT                                         g_chainPendN = 0;
		std::uint32_t                                g_chainPendFrame = 0, g_chainFwdOk = 0;
		int                                          g_chainFwdMiss = 0;
		std::uint64_t                                g_chainFwdDraws = 0;
		std::uint64_t                                g_milkSplashes = 0;
		float                                        g_fallGlint = 1.0f, g_fallSize = 1.0f;
		// (2026-12-09, tuning the beads' look in the game) four free numbers for WetFall.hlsl (its Tune; 0 = as shipped), and a counter:
		// when the control file's fallReload changes, WetFall.hlsl is read and compiled again while the game runs
		float                                        g_fallTune[8]{};
		float                                        g_beadMirror = 0.25f;
		float                                        g_shapeVary = 0.0f;   // (test 92) the beads' shapes (WetFall's Shape.x)
		float                                        g_sizeSpread = 0.0f;  // (test 94) the drops' size spread (WetFall's Shape.y)
		// (test 96 probe) the game's own shadow and lights as her skin draw has them bound (Community Shaders): the shadow mask (t14,
		// copied), Light Limit Fix's list of every light (t35, kept) and the draw's own lights (b3, copied); the beads read them
		float                                        g_realLight = 0.0f;   // fluidRealLight (WetFall's Shape.z)
		float                                        g_beadLerp = 0.0f;     // (test 105) fluidBeadLerp (WetFall's Trial.x)
		float                                        g_glint[3]{};          // (test 99) fluidGlintSoft / Area / Vary (WetFall's Glint.xyz)
		const std::chrono::steady_clock::time_point  g_glintT0 = std::chrono::steady_clock::now();   // (Glint.w: seconds, for the wobble)
		std::uint32_t                                g_probeHave = 0;      // 1 shadow mask, 2 the lights, 4 the draw's own lights
		std::uint32_t                                g_probeShadowFrame = ~0u;  // (12-10 review) the frame whose shadow mask is in g_probeShadowTex
		ID3D11Resource*                              g_probeShadowFrom = nullptr;  // and which texture it came from (compared only, never used)
		ComPtr<ID3D11Texture2D>                      g_probeShadowTex;
		ComPtr<ID3D11ShaderResourceView>             g_probeShadowSrv;
		ComPtr<ID3D11ShaderResourceView>             g_probeLights;
		ComPtr<ID3D11Buffer>                         g_probeB3;
		UINT                                         g_probeB3Size = 0;
		// (test 100) which of Light Limit Fix's lights are in use this frame. Its list (t35) is a container of 1,024: the beads read all
		// of it and showed stale lights too (test 99: two golden points on every bead, at noon outside). Its clusters (t37: offset and
		// count into t36's indices) name the lights in use; CSLightUsed marks them, and the beads read only those.
		ComPtr<ID3D11ShaderResourceView>             g_probeList;          // t36 (stride 4)
		ComPtr<ID3D11ShaderResourceView>             g_probeGrid;          // t37 (stride 16)
		ComPtr<ID3D11ComputeShader>                  g_lightUsedCS;
		ComPtr<ID3D11Buffer>                         g_lightUsedBuf;
		ComPtr<ID3D11UnorderedAccessView>            g_lightUsedUav;
		ComPtr<ID3D11ShaderResourceView>             g_lightUsedSrv;
		UINT                                         g_lightUsedN = 0;
		std::uint32_t                                g_lightUsedLog = 0;
		std::uint32_t                                g_probeLogSkin = 0, g_probeLogBlend = 0;
		int                                          g_fallReloadWant = 0, g_fallReloadDone = 0;
		std::uint64_t                                g_fallDraws = 0;
		// steam and breath: the particles live on the render thread; the main thread queues where they come out
		struct SteamCmd
		{
			bool  clump = false;
			float at[3]{}, dir[3]{};
			float strength = 0;
		};
		struct SteamGPU  // = SteamDraw in WetSteam.hlsl
		{
			float cur[3], size, prev[3], alpha, seed, kind, pad[2];
		};
		static_assert(sizeof(SteamGPU) == 48);
		ws::Shader                                   g_steamShader;
		ComPtr<ID3D11Buffer>                         g_steamBuf;
		ComPtr<ID3D11ShaderResourceView>             g_steamSrv;
		std::mutex                                   g_steamLock;
		std::vector<SteamCmd>                        g_steamQueue;
		SteamEnv                                     g_steamEnv;
		wet::Steam                                   g_steam;      // render thread
		wet::SteamLook                               g_steamLook;
		std::vector<SteamGPU>                        g_steamGpu;
		std::uint32_t                                g_steamFrame = 0, g_steamCount = 0;
		std::chrono::steady_clock::time_point        g_steamLast{};
		std::uint64_t                                g_steamDraws = 0, g_steamPuffs = 0, g_steamClumps = 0;
		int                                          g_steamAlive = 0;
		float                                        g_steamTime = 0.0f;   // seconds of the game's time (the gas field moves with it)
		// the steam's own depth-stencil state (by the depth function it keeps from the bound one), and what was measured
		ComPtr<ID3D11DepthStencilState>              g_steamDS[9];
		struct SteamQuery
		{
			ComPtr<ID3D11Query> stats, occl;
			bool                pending = false;
		};
		SteamQuery                                   g_steamQ[4];
		int                                          g_steamQNext = 0;
		std::mutex                                   g_steamDiagLock;
		std::string                                  g_steamDiag = "not measured";
		int                                          g_steamOnScreen = 0;
		std::string                                  g_steamWhere;   // (under g_steamDiagLock) where the body and the particles land
		// the blended drawing (DrawSteamBlended): its own shader, constants, a copy of the skin draw's light (b2) and states;
		// DrawSteam steps and uploads, then leaves the draw to it when its hook has been seen lately
		ws::Shader                                   g_steamFwdShader;
		ComPtr<ID3D11Buffer>                         g_steamCB;
		ComPtr<ID3D11Buffer>                         g_steamB2;
		UINT                                         g_steamB2Size = 0;
		ComPtr<ID3D11BlendState>                     g_steamBlend;
		ComPtr<ID3D11DepthStencilState>              g_steamFwdDS;
		ComPtr<ID3D11RasterizerState>                g_steamRS;
		// Community Shaders' sun shadow for particles (its Volumetric Shadows: a variance shadow map at t18, the two cascades in its
		// mips, and the cascades' projections at t98). Found bound to the pixel or compute stage, checked by its shape, then read
		// by the steam per pixel so a tree's shade darkens it too (after test 28: the rays toward the sun do not hit leaves)
		bool                                         g_steamShadowOk = false;    // (render thread) found and of the right shape last frame
		bool                                         g_steamShadowUsed = false;  // the constants asked the shader to read it
		std::string                                  g_steamShadowDiag = "not looked for";   // (under g_steamDiagLock)
		bool                                         g_steamPending = false;
		std::uint32_t                                g_steamPendFrame = 0, g_steamFwdSeen = 0, g_steamFwdOk = 0;
		int                                          g_steamFwdMiss = 0;
		float                                        g_steamDepthAB[4]{};   // the depth terms A, B (and w, depth 100 ahead), for the status   // frames in a row it was left to the blended drawing and not drawn
		float                                        g_steamPendCam[16]{};
		std::uint64_t                                g_steamFwdCalls = 0, g_steamFwdDraws = 0, g_steamFwdOther = 0;
		std::string                                  g_steamFwdDiag = "not drawn";   // (under g_steamDiagLock)
		std::uint64_t                                g_steamPrims = 0, g_steamPs = 0, g_steamPassed = 0, g_steamMeasured = 0;
		std::mutex                                   g_statusLock;
		std::string                                  g_status = "not started";


		// a blob's weight at a bind-pose place (WetBlobWeight of WetShading.hlsli, k = 3)
		float BlobWeightBind(const BlobRig& b, const V3& p)
		{
			float d2;
			if (b.type == 1) {
				const V3    a{ b.c[0], b.c[1], b.c[2] }, c{ b.c2[0], b.c2[1], b.c2[2] };
				const V3    ab = c - a;
				const float t = std::clamp(ws::Dot(p - a, ab) / std::max(ws::Dot(ab, ab), 1e-6f), 0.0f, 1.0f);
				const float d = ws::Len(p - (a + ab * t)) / std::max(b.r[0], 1e-3f);
				d2 = d * d;
			} else {
				const float u[3]{ (p.x - b.c[0]) / std::max(b.r[0], 1e-3f), (p.y - b.c[1]) / std::max(b.r[1], 1e-3f), (p.z - b.c[2]) / std::max(b.r[2], 1e-3f) };
				d2 = u[0] * u[0] + u[1] * u[1] + u[2] * u[2];
			}
			return std::exp(-3.0f * d2);
		}

		void SetStatus(std::string a_s)
		{
			std::scoped_lock l(g_statusLock);
			g_status = std::move(a_s);
		}

		void SetStatusOf(int a_who, std::string a_s)
		{
			std::scoped_lock l(g_statusLock);
			(a_who == 0 ? g_status : g_who[a_who].stats) = std::move(a_s);
		}


		const D3D11_INPUT_ELEMENT_DESC kAtlasElems[] = {
			{ "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
			{ "NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0 },
			{ "TANGENT", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0 },
			{ "BINORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 36, D3D11_INPUT_PER_VERTEX_DATA, 0 },
			{ "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 48, D3D11_INPUT_PER_VERTEX_DATA, 0 },
			{ "BLENDINDICES", 0, DXGI_FORMAT_R8G8B8A8_UINT, 0, 56, D3D11_INPUT_PER_VERTEX_DATA, 0 },
			{ "BLENDWEIGHT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 60, D3D11_INPUT_PER_VERTEX_DATA, 0 },
			{ "TEXCOORD", 1, DXGI_FORMAT_R32_FLOAT, 0, 76, D3D11_INPUT_PER_VERTEX_DATA, 0 },
		};

		void InitWater()
		{
			const auto  t0 = std::chrono::steady_clock::now();
			std::string err;
			bool        ok = false;
			try {
				ws::g_stereo = REL::Module::IsVR();
				g_gfx.shaderDirs = { std::filesystem::path(L"Data") / L"Shaders" / L"WetAndSweat" };
				ok = g_who[0].water[0].Init(g_gfx, kAtlasElems, 8, err, g_who[0].size) && g_who[0].water[1].Init(g_gfx, kAtlasElems, 8, err, std::max(g_who[0].size / 2, 256)) &&
				     g_who[0].water[2].Init(g_gfx, kAtlasElems, 8, err, std::max(g_who[0].size / 2, 256));
				if (ok) {
					g_who[0].blobSrv = g_gfx.MakeStructured(g_who[0].blobBuf, sizeof(BlobGPU), kMaxBlobs, nullptr, true);
					ok = g_who[0].blobSrv != nullptr;
				}
				if (ok) {
					// L4: the falling drops' drawing; the water works without it (the drops then just vanish when they come off)
					// steam and breath: the same pass as the falling drops (without it there is just no steam)
				if (!g_gfx.Compile(g_steamShader, "WetSteam.hlsl", "VSSteam", "PSSteam", nullptr, 0)) {
					Log("water: steam: no drawing ({})", g_steamShader.error.substr(0, 600));
					g_steamShader = ws::Shader();
				} else {
					g_steamSrv = g_gfx.MakeStructured(g_steamBuf, sizeof(SteamGPU), wet::Steam::kMax, nullptr, true);
					g_steamCB = g_gfx.MakeBuffer(512, D3D11_BIND_CONSTANT_BUFFER, true, 0, nullptr);
					if (!g_steamSrv || !g_steamCB) {
						g_steamShader = ws::Shader();
					} else if (!g_gfx.Compile(g_steamFwdShader, "WetSteam.hlsl", "VSSteam", "PSSteamFwd", nullptr, 0)) {
						Log("water: steam: no blended drawing, the stipple instead ({})", g_steamFwdShader.error.substr(0, 600));
						g_steamFwdShader = ws::Shader();
					} else {
						D3D11_BLEND_DESC bd{};
						bd.RenderTarget[0].BlendEnable = TRUE;
						bd.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;   // premultiplied
						bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
						bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
						bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO;
						bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
						bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
						bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
						g_gfx.dev->CreateBlendState(&bd, &g_steamBlend);
						D3D11_DEPTH_STENCIL_DESC dd{};
						dd.DepthEnable = TRUE;
						dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
						dd.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
						g_gfx.dev->CreateDepthStencilState(&dd, &g_steamFwdDS);
						D3D11_RASTERIZER_DESC rd{};
						rd.FillMode = D3D11_FILL_SOLID;
						rd.CullMode = D3D11_CULL_NONE;
						rd.DepthClipEnable = TRUE;
						g_gfx.dev->CreateRasterizerState(&rd, &g_steamRS);
						if (!g_steamBlend || !g_steamFwdDS || !g_steamRS) {
							g_steamFwdShader = ws::Shader();
						}
					}
				}
				if (!g_gfx.Compile(g_fallShader, "WetFall.hlsl", "VSFall", "PSFall", nullptr, 0)) {
						Log("water: falling drops: no drawing ({})", g_fallShader.error.substr(0, 600));
						g_fallShader = ws::Shader();
					} else {
						g_fallCB = g_gfx.MakeBuffer(512, D3D11_BIND_CONSTANT_BUFFER, true, 0, nullptr);
						D3D11_RASTERIZER_DESC rd{};
						rd.FillMode = D3D11_FILL_SOLID;
						rd.CullMode = D3D11_CULL_NONE;
						rd.DepthClipEnable = TRUE;
						g_gfx.dev->CreateRasterizerState(&rd, &g_fallRS);
						if (!g_fallCB || !g_fallRS) {
							g_fallShader = ws::Shader();
						}
					}
					if (g_fallShader.vs && !g_gfx.Compile(g_beadShader, "WetFall.hlsl", "VSBead", "PSBead", nullptr, 0)) {
						Log("water: beads on the skin: no drawing ({})", g_beadShader.error.substr(0, 600));
						g_beadShader = ws::Shader();
					}
					if (g_fallShader.vs && !g_gfx.Compile(g_fallFwdShader, "WetFall.hlsl", "VSFall", "PSFallFwd", nullptr, 0)) {
						Log("water: falling drops: no drawing over the lit scene, into the G-buffer instead ({})", g_fallFwdShader.error.substr(0, 600));
						g_fallFwdShader = ws::Shader();
					}
					if (g_beadShader.vs && !g_gfx.Compile(g_beadFwdShader, "WetFall.hlsl", "VSBead", "PSBeadFwd", nullptr, 0)) {
						Log("water: beads on the skin: no drawing over the lit scene, into the G-buffer instead ({})", g_beadFwdShader.error.substr(0, 600));
						g_beadFwdShader = ws::Shader();
					}
					{
						std::string err;
						g_lightUsedCS = g_gfx.CompileCS("WetFall.hlsl", "CSLightUsed", err);
						if (!g_lightUsedCS) {
							Log("water: beads: the lights in use cannot be told ({}); fluidRealLight 2 reads no lamps", err.substr(0, 600));
						}
					}
					if (!g_gfx.Compile(g_strandShader, "WetFall.hlsl", "VSStrand", "PSStrand", nullptr, 0)) {
						Log("water: strands of slick: no drawing ({})", g_strandShader.error.substr(0, 600));
						g_strandShader = ws::Shader();
					} else {
						g_strandCB = g_gfx.MakeBuffer(512, D3D11_BIND_CONSTANT_BUFFER, true, 0, nullptr);
						if (!g_strandCB || !g_fallRS) {
							g_strandShader = ws::Shader();
						}
					}
					if (!g_gfx.Compile(g_chainShader, "WetFall.hlsl", "VSChain", "PSChain", nullptr, 0)) {
						Log("water: the white liquid in the air: no drawing ({})", g_chainShader.error.substr(0, 600));
						g_chainShader = ws::Shader();
					} else {
						g_chainCB = g_gfx.MakeBuffer(512, D3D11_BIND_CONSTANT_BUFFER, true, 0, nullptr);
						if (!g_chainCB || !g_fallRS) {
							g_chainShader = ws::Shader();
						}
					}
					if (g_chainShader.vs && !g_gfx.Compile(g_chainFwdShader, "WetFall.hlsl", "VSChain", "PSChainFwd", nullptr, 0)) {
						Log("water: the white liquid in the air: no drawing over the lit scene, into the G-buffer instead ({})", g_chainFwdShader.error.substr(0, 600));
						g_chainFwdShader = ws::Shader();
					}
					if (g_strandShader.vs && !g_gfx.Compile(g_strandFwdShader, "WetFall.hlsl", "VSStrand", "PSStrandFwd", nullptr, 0)) {
						Log("water: strands of slick: no blended drawing, into the G-buffer instead ({})", g_strandFwdShader.error.substr(0, 600));
						g_strandFwdShader = ws::Shader();
					} else if (g_strandFwdShader.ps) {
						D3D11_BLEND_DESC bd{};
						bd.RenderTarget[0].BlendEnable = TRUE;
						bd.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;   // premultiplied
						bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
						bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
						bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO;
						bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
						bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
						bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
						g_gfx.dev->CreateBlendState(&bd, &g_strandBlend);
						D3D11_DEPTH_STENCIL_DESC dd{};
						dd.DepthEnable = TRUE;
						dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
						dd.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
						g_gfx.dev->CreateDepthStencilState(&dd, &g_strandFwdDS);
						if (!g_strandBlend || !g_strandFwdDS) {
							g_strandFwdShader = ws::Shader();
						}
						D3D11_BLEND_DESC cb = bd;
						cb.IndependentBlendEnable = TRUE;
						cb.RenderTarget[1].BlendEnable = TRUE;
						cb.RenderTarget[1].SrcBlend = D3D11_BLEND_ONE;   // (it puts out 0, alpha its cover)
						cb.RenderTarget[1].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
						cb.RenderTarget[1].BlendOp = D3D11_BLEND_OP_ADD;
						cb.RenderTarget[1].SrcBlendAlpha = D3D11_BLEND_ZERO;
						cb.RenderTarget[1].DestBlendAlpha = D3D11_BLEND_ONE;
						cb.RenderTarget[1].BlendOpAlpha = D3D11_BLEND_OP_ADD;
						cb.RenderTarget[1].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED;
						g_gfx.dev->CreateBlendState(&cb, &g_chainBlend);
					}
				}
			} catch (const std::exception& e) {
				err = e.what();
			}
			const float ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count();
			if (ok) {
				Log("water: shaders and textures ready ({:.0f} ms), body {} x {}, hands {} x {}, head {} x {}", ms, g_who[0].water[0].Size(), g_who[0].water[0].Size(), g_who[0].water[1].Size(), g_who[0].water[1].Size(),
					g_who[0].water[2].Size(), g_who[0].water[2].Size());
				SetStatus("ready, no body yet");
			} else {
				Log("water: could not start ({:.0f} ms): {}", ms, err.substr(0, 1500));
				SetStatus("failed to start");
			}
			g_who[0].ready.store(ok ? 2 : -1, std::memory_order_release);
			g_ready.store(ok ? 2 : -1, std::memory_order_release);
		}

		// the water of an actor other than the player (stage A1): its own textures at its own size. The shaders are the player's
		// (shared, after test 76: compiling them again on a worker took 3.3 s, and the game froze once at the start of a scene while
		// that ran). Render thread, after the player's water is ready: textures and buffers only, a few ms.
		void InitWho(int a_who)
		{
			auto&       W = g_who[a_who];
			const auto  t0 = std::chrono::steady_clock::now();
			std::string err;
			bool        ok = false;
			try {
				const int n = W.size;
				const auto& P = g_who[0].water;
				ok = W.water[0].Init(g_gfx, kAtlasElems, 8, err, n, &P[0]) && W.water[1].Init(g_gfx, kAtlasElems, 8, err, std::max(n / 2, 256), &P[1]) &&
				     W.water[2].Init(g_gfx, kAtlasElems, 8, err, std::max(n / 2, 256), &P[2]);
				if (ok) {
					W.blobSrv = g_gfx.MakeStructured(W.blobBuf, sizeof(BlobGPU), kMaxBlobs, nullptr, true);
					ok = W.blobSrv != nullptr;
				}
			} catch (const std::exception& e) {
				err = e.what();
				ok = false;
			}
			const float ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count();
			if (ok) {
				Log("water{}: textures ready ({:.0f} ms), body {} x {}, hands and head {} x {}", Tag(a_who), ms, W.water[0].Size(), W.water[0].Size(), W.water[1].Size(),
					W.water[1].Size());
			} else {
				Log("water{}: could not start ({:.0f} ms): {}", Tag(a_who), ms, err.substr(0, 1500));
			}
			W.ready.store(ok ? 2 : -1, std::memory_order_release);
		}

		// render thread, at the player's Frame: the actors who left lose their water and textures
		void DropLeft()
		{
			for (int w = 1; w < kWho; ++w) {
				auto& W = g_who[w];
				if (!W.drop.load(std::memory_order_acquire) || W.ready.load(std::memory_order_acquire) == 1) {
					continue;   // (textures still being made: at a later frame)
				}
				W.drop.store(false, std::memory_order_release);
				W.rig.reset();
				W.rigNew.store(nullptr, std::memory_order_release);
				W.pendRaw.reset();
				W.pendReq.reset();
				for (auto& f : W.water) {
					f = ws::Fluid();
				}
				W.blobSrv.Reset();
				W.blobBuf.Reset();
				W.qDisjoint.Reset();
				W.qBegin.Reset();
				W.qEnd.Reset();
				W.qPending = W.qTried = false;
				W.gpuMs = W.gpuMax = W.cpuMs = 0;
				W.gpuN = W.cpuN = 0;
				W.doneId = 0;
				W.steps = 0;
				W.carry = 0;
				W.frame = 0;
				W.last = {};
				W.haveOrigin = false;
				{
					std::scoped_lock l(W.coverLock);
					W.coverId = 0;
				}
				SetStatusOf(w, std::string());
				const bool had = W.ready.exchange(0, std::memory_order_acq_rel) != 0;
				if (had) {
					Log("water {}: the actor left, its water and textures are freed", w);
				}
			}
		}

		// worker: from the buffers read back to a rig
		void BuildRig(int a_who, std::shared_ptr<const Request> a_req, std::shared_ptr<std::vector<RawShape>> a_raw)
		{
			// (12-10 review) this runs on a worker; the request and the raw shapes hold the game's shapes and bones (clothes, hair).
			// If the main thread let go of them meanwhile (undressed at a scene's start, gone with a cell change), ours would be the
			// last reference and the game's shape would be destroyed on this thread. Hand them to the main thread to let go there.
			struct LetGoOnMain
			{
				std::shared_ptr<const Request>&         req;
				std::shared_ptr<std::vector<RawShape>>& raw;
				~LetGoOnMain()
				{
					if (auto ti = SKSE::GetTaskInterface()) {
						ti->AddTask([q = std::move(req), w = std::move(raw)]() mutable {
							q.reset();
							w.reset();
						});
					}
				}
			} letGo{ a_req, a_raw };
			auto&      W = g_who[a_who];
			const auto t0 = std::chrono::steady_clock::now();
			auto       rig = std::make_shared<Rig>();
			rig->id = a_req->id;
			rig->blobs = a_req->blobs;
			rig->root = a_req->root;
			try {
				struct Work
				{
					const RawShape* raw;
					Mesh            mesh;
					Aff             toRef;  // this shape's skin space -> the first skin shape's
					bool            moved = false;
				};
				std::vector<Work> skin, cloth, hair;
				std::string       notes;
				for (const auto& s : *a_raw) {
					Work        w;
					std::string why;
					w.raw = &s;
					if (!Decode(s, s.atlas > 0, w.mesh, why)) {
						notes += std::format(" [{}: {}]", s.geo && s.geo->name.c_str() ? s.geo->name.c_str() : "?", why);
						continue;
					}
					(s.atlas > 0 ? skin : (s.atlas < 0 ? hair : cloth)).push_back(std::move(w));
				}
				if (skin.empty()) {
					Log("water{}: no skin shape could be read{}", Tag(a_who), notes);
					SetStatusOf(a_who, "no skin shape");
					return;
				}
				// one common space: through a bone both shapes are skinned to (their bind poses agree there)
				const RawShape* ref = skin[0].raw;
				auto            toRef = [&](Work& w) {
                    if (w.raw == ref) {
                        return;
                    }
                    for (const auto& b : w.raw->bones) {
                        if (!b.node) {
                            continue;
                        }
                        for (const auto& rb : ref->bones) {
                            if (rb.node == b.node) {
                                w.toRef = Mul(Inv(FromNi(rb.skinToBone)), FromNi(b.skinToBone));
                                w.moved = !NearIdentity(w.toRef);
                                return;
                            }
                        }
                    }
				};
				std::vector<Tri> tris;
				for (auto& w : cloth) {
					toRef(w);
					const auto& m = w.mesh;
					for (std::size_t t = 0; t + 2 < m.idx.size(); t += 3) {
						Tri tr{ m.pos[m.idx[t]], m.pos[m.idx[t + 1]], m.pos[m.idx[t + 2]] };
						if (w.moved) {
							tr = { Apply(w.toRef, tr.a), Apply(w.toRef, tr.b), Apply(w.toRef, tr.c) };
						}
						tris.push_back(tr);
					}
				}
				// the head's cover: the cloth (a hood, a helmet) and the hair
				std::vector<Tri> headTris = tris;
				// a hair is often skinned to the head bone only, which the body is not: then through a skin shape that shares a
				// bone with it (the face), whose own way to the common space is known
				auto sharesRef = [&](const RawShape& a_s) {
					for (const auto& b : a_s.bones) {
						for (const auto& rb : ref->bones) {
							if (b.node && rb.node == b.node) {
								return true;
							}
						}
					}
					return false;
				};
				for (auto& w : skin) {
					toRef(w);
				}
				for (auto& w : hair) {
					if (w.raw == ref || sharesRef(*w.raw)) {
						toRef(w);
					} else {
						bool found = false;
						for (const auto& k : skin) {
							for (const auto& b : w.raw->bones) {
								for (const auto& kb : k.raw->bones) {
									if (!found && b.node && kb.node == b.node) {
										w.toRef = Mul(k.toRef, Mul(Inv(FromNi(kb.skinToBone)), FromNi(b.skinToBone)));
										w.moved = !NearIdentity(w.toRef);
										found = true;
									}
								}
							}
						}
						if (!found) {
							notes += std::format(" [{}: no bone shared with the skin]", w.raw->geo && w.raw->geo->name.c_str() ? w.raw->geo->name.c_str() : "?");
							continue;
						}
					}
					const auto& m = w.mesh;
					for (std::size_t t = 0; t + 2 < m.idx.size(); t += 3) {
						Tri tr{ m.pos[m.idx[t]], m.pos[m.idx[t + 1]], m.pos[m.idx[t + 2]] };
						if (w.moved) {
							tr = { Apply(w.toRef, tr.a), Apply(w.toRef, tr.b), Apply(w.toRef, tr.c) };
						}
						headTris.push_back(tr);
					}
				}
				std::vector<ws::MeshCPU> cpu(skin.size());
				std::size_t              covered = 0, verts = 0;
				double                   zoneHit[kZoneMax]{}, zoneAll[kZoneMax]{};
				for (std::size_t i = 0; i < skin.size(); ++i) {
					auto& w = skin[i];
					auto& m = w.mesh;
					toRef(w);
					MakeNormals(m);
					std::vector<V3> posRef = m.pos, nrmRef = m.nrm;
					if (w.moved) {
						for (std::size_t v = 0; v < posRef.size(); ++v) {
							posRef[v] = Apply(w.toRef, m.pos[v]);
							nrmRef[v] = ws::Norm(Turn(w.toRef, m.nrm[v]));
						}
					}
					std::vector<float> cover;
					const bool head = w.raw->atlas == 3;
					MakeCover(posRef, nrmRef, m.idx, head ? headTris : tris, cover);
					for (float c : cover) {
						covered += c > 0.5f ? 1 : 0;
					}
					verts += cover.size();
					// the zones' share under cloth (every vertex counts for the zones whose blobs it lies in; not the head's: its zones
					// stay as they were before the head had water, and its hair is no cloth)
					for (std::size_t v = 0; v < posRef.size() && !head; ++v) {
						for (const auto& b : a_req->blobs) {
							if (b.zone >= kZoneMax) {
								continue;
							}
							const float wgt = BlobWeightBind(b, posRef[v]);
							if (wgt > 0.02f) {
								zoneAll[b.zone] += wgt;
								zoneHit[b.zone] += wgt * cover[v];
							}
						}
					}

					RigPart part;
					part.geo = w.raw->geo;
					part.atlas = w.raw->atlas;
					part.bones = w.raw->bones;
					part.skinToBone.reserve(part.bones.size());
					for (const auto& b : part.bones) {
						part.skinToBone.push_back(FromNi(b.skinToBone));
					}
					part.scratch.resize(std::max<std::size_t>(part.bones.size(), 1));
					std::vector<GpuVertex> gv(m.pos.size());
					for (std::size_t v = 0; v < gv.size(); ++v) {
						GpuVertex& g = gv[v];
						g = {};
						g.pos[0] = m.pos[v].x; g.pos[1] = m.pos[v].y; g.pos[2] = m.pos[v].z;
						g.nrm[0] = m.nrm[v].x; g.nrm[1] = m.nrm[v].y; g.nrm[2] = m.nrm[v].z;
						g.uv[0] = m.uv[v * 2]; g.uv[1] = m.uv[v * 2 + 1];
						std::memcpy(g.bi, m.bi[v].data(), 4);
						std::memcpy(g.bw, m.bw[v].data(), 16);
					}
					part.indexCount = static_cast<UINT>(m.idx.size());
					for (std::size_t v = 0; v < gv.size(); v += std::max<std::size_t>(gv.size() / 300, 1)) {
						part.sample.push_back(gv[v]);
					}
					part.cpuVerts = std::move(gv);
					part.cpuIdx = m.idx;
					part.cpuCover = std::move(cover);
					cpu[i].pos = std::move(posRef);
					cpu[i].uv = m.uv;
					cpu[i].idx = m.idx;
					rig->parts.push_back(std::move(part));
				}
				for (int ai = 1; ai <= kAtlases; ++ai) {
					std::vector<const ws::MeshCPU*> meshes;
					for (std::size_t i = 0; i < skin.size(); ++i) {
						if (skin[i].raw->atlas == ai && !cpu[i].idx.empty()) {
							meshes.push_back(&cpu[i]);
						}
					}
					if (meshes.empty()) {
						continue;
					}
					rig->info[ai - 1] = ws::BuildAtlasInfo(meshes, ai == 1 ? W.size : std::max(W.size / 2, 256));
					rig->has[ai - 1] = rig->info[ai - 1].worldArea > 0;
					const auto& in = rig->info[ai - 1];
					Log("water atlas {}: {} shapes, texel {:.3f} units, area {:.0f}, edge texels {}, with a twin {}", ai, meshes.size(), in.texelWorld, in.worldArea,
						in.bandTexels, in.twinTexels);
				}
				{
					std::scoped_lock l(W.coverLock);
					W.coverId = a_req->id;
					for (int z = 0; z < kZoneMax; ++z) {
						W.coverWeight[z] = static_cast<float>(zoneAll[z]);
						W.coverShare[z] = zoneAll[z] > 1e-4 ? static_cast<float>(zoneHit[z] / zoneAll[z]) : 0.0f;
					}
				}
				Log("water{}: body read: {} skin shapes ({} vertices, {} under cloth), {} cloth shapes ({} triangles), {} hair shapes, {:.0f} ms{}", Tag(a_who), rig->parts.size(), verts, covered,
					cloth.size(), tris.size(), hair.size(), std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count(), notes);
			} catch (const std::exception& e) {
				Log("water{}: reading the body failed: {}", Tag(a_who), e.what());
				return;
			}
			if (!rig->parts.empty() && (rig->has[0] || rig->has[1] || rig->has[2])) {
				W.rigNew.store(std::move(rig), std::memory_order_release);
			}
		}

		// ------------------------------------------------------------ the D3D state the game set, put back after our passes
		struct StateGuard
		{
			ID3D11DeviceContext*        c;
			ID3D11InputLayout*          il = nullptr;
			D3D11_PRIMITIVE_TOPOLOGY    topo{};
			ID3D11Buffer*               vb = nullptr;
			UINT                        vbStride = 0, vbOffset = 0;
			ID3D11Buffer*               ib = nullptr;
			DXGI_FORMAT                 ibFormat{};
			UINT                        ibOffset = 0;
			ID3D11VertexShader*         vs = nullptr;
			ID3D11PixelShader*          ps = nullptr;
			ID3D11GeometryShader*       gs = nullptr;
			ID3D11HullShader*           hs = nullptr;
			ID3D11DomainShader*         ds = nullptr;
			ID3D11ComputeShader*        cs = nullptr;
			ID3D11ShaderResourceView*   vsSrv[2]{};   // t20, t24
			ID3D11RasterizerState*      rs = nullptr;
			D3D11_VIEWPORT              vp[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE]{};
			UINT                        vpCount = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
			ID3D11RenderTargetView*     rtv[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
			ID3D11DepthStencilView*     dsv = nullptr;
			ID3D11BlendState*           blend = nullptr;
			float                       blendFactor[4]{};
			UINT                        sampleMask = 0;
			ID3D11DepthStencilState*    dss = nullptr;
			UINT                        stencilRef = 0;
			ID3D11Buffer*               csCb = nullptr;
			ID3D11ShaderResourceView*   csSrv[16]{};   // (12-19 review: 16, as many as Fluid::Step clears)
			ID3D11ShaderResourceView*   csSrvWet[2]{};
			ID3D11UnorderedAccessView*  csUav[8]{};

			explicit StateGuard(ID3D11DeviceContext* a_c) : c(a_c)
			{
				c->IAGetInputLayout(&il);
				c->IAGetPrimitiveTopology(&topo);
				c->IAGetVertexBuffers(0, 1, &vb, &vbStride, &vbOffset);
				c->IAGetIndexBuffer(&ib, &ibFormat, &ibOffset);
				c->VSGetShader(&vs, nullptr, nullptr);
				c->PSGetShader(&ps, nullptr, nullptr);
				c->GSGetShader(&gs, nullptr, nullptr);
				c->HSGetShader(&hs, nullptr, nullptr);
				c->DSGetShader(&ds, nullptr, nullptr);
				c->CSGetShader(&cs, nullptr, nullptr);
				c->VSGetShaderResources(20, 1, &vsSrv[0]);
				c->VSGetShaderResources(24, 1, &vsSrv[1]);
				c->RSGetState(&rs);
				c->RSGetViewports(&vpCount, vp);
				c->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rtv, &dsv);
				c->OMGetBlendState(&blend, blendFactor, &sampleMask);
				c->OMGetDepthStencilState(&dss, &stencilRef);
				c->CSGetConstantBuffers(0, 1, &csCb);
				c->CSGetShaderResources(0, 16, csSrv);
				c->CSGetShaderResources(22, 2, csSrvWet);
				c->CSGetUnorderedAccessViews(0, 8, csUav);
				// nothing of the game's may sit between our vertex and pixel shader
				c->GSSetShader(nullptr, nullptr, 0);
				c->HSSetShader(nullptr, nullptr, 0);
				c->DSSetShader(nullptr, nullptr, 0);
			}
			~StateGuard()
			{
				c->CSSetUnorderedAccessViews(0, 8, csUav, nullptr);
				c->CSSetShaderResources(0, 16, csSrv);
				c->CSSetShaderResources(22, 2, csSrvWet);
				c->CSSetConstantBuffers(0, 1, &csCb);
				c->CSSetShader(cs, nullptr, 0);
				c->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rtv, dsv);
				c->OMSetBlendState(blend, blendFactor, sampleMask);
				c->OMSetDepthStencilState(dss, stencilRef);
				c->RSSetViewports(vpCount, vp);
				c->RSSetState(rs);
				c->VSSetShaderResources(20, 1, &vsSrv[0]);
				c->VSSetShaderResources(24, 1, &vsSrv[1]);
				c->GSSetShader(gs, nullptr, 0);
				c->HSSetShader(hs, nullptr, 0);
				c->DSSetShader(ds, nullptr, 0);
				c->VSSetShader(vs, nullptr, 0);
				c->PSSetShader(ps, nullptr, 0);
				c->IASetIndexBuffer(ib, ibFormat, ibOffset);
				c->IASetVertexBuffers(0, 1, &vb, &vbStride, &vbOffset);
				c->IASetPrimitiveTopology(topo);
				c->IASetInputLayout(il);
				auto rel = [](IUnknown* p) {
					if (p) {
						p->Release();
					}
				};
				rel(il); rel(vb); rel(ib); rel(vs); rel(ps); rel(gs); rel(hs); rel(ds); rel(cs); rel(vsSrv[0]); rel(vsSrv[1]); rel(rs);
				for (auto p : rtv) rel(p);
				rel(dsv); rel(blend); rel(dss); rel(csCb);
				for (auto p : csSrv) rel(p);
				for (auto p : csSrvWet) rel(p);
				for (auto p : csUav) rel(p);
			}
			StateGuard(const StateGuard&) = delete;
			StateGuard& operator=(const StateGuard&) = delete;
		};

		// a bone's matrix now: skin space -> world, kept near the origin
		Aff BoneNow(const BoneRef& a_bone, const Aff& a_skinToBone, const float* a_origin)
		{
			if (!a_bone.node) {
				return Aff();
			}
			Aff m = Mul(FromNi(a_bone.node->world), a_skinToBone);
			m.m[0][3] -= a_origin[0];
			m.m[1][3] -= a_origin[1];
			m.m[2][3] -= a_origin[2];
			return m;
		}

		void ReadBack(int a_who, ID3D11Device* a_dev, ID3D11DeviceContext* a_ctx, std::shared_ptr<const Request> a_req)
		{
			auto        raw = std::make_shared<std::vector<RawShape>>();
			std::size_t missed = 0;
			auto        bonesOf = [&](const RE::BSGeometry* a_geo) -> const std::vector<BoneRef>* {
                for (const auto& [g, b] : a_req->bones) {
                    if (g == a_geo) {
                        return &b;
                    }
                }
                return nullptr;
			};
			for (const auto& [geo, atlas] : a_req->skin) {
				RawShape s;
				if (auto b = geo ? bonesOf(geo.get()) : nullptr; b && atlas != 0 && CaptureShape(geo.get(), atlas, a_dev, a_ctx, s, true, b)) {
					raw->push_back(std::move(s));
				} else {
					++missed;
				}
			}
			const std::size_t skinN = raw->size();
			for (const auto& geo : a_req->cloth) {
				RawShape s;
				if (auto b = geo ? bonesOf(geo.get()) : nullptr; b && CaptureShape(geo.get(), 0, a_dev, a_ctx, s, true, b)) {
					raw->push_back(std::move(s));
				} else {
					++missed;
				}
			}
			std::size_t hairRead = 0, hairDyn = 0, hairUnskinned = 0;
			for (const auto& geo : a_req->hair) {
				RawShape s;
				if (!geo) {
					continue;
				}
				if (geo->AsDynamicTriShape()) {
					++hairDyn;
				}
				if (!geo->GetGeometryRuntimeData().skinInstance) {
					++hairUnskinned;
				}
				if (auto b = bonesOf(geo.get()); b && CaptureShape(geo.get(), -1, a_dev, a_ctx, s, true, b)) {
					raw->push_back(std::move(s));
					++hairRead;
				}  // (a hair that is not skinned is no cover: no miss)
			}
			if (a_req->hair.empty() || hairRead != a_req->hair.size()) {
				Log("water{}: hair: {} asked, {} read ({} dynamic, {} not skinned)", Tag(a_who), a_req->hair.size(), hairRead, hairDyn, hairUnskinned);
			}
			if (skinN == 0) {
				Log("water{}: request {}: no skin shape to read ({} asked, {} not readable)", Tag(a_who), a_req->id, a_req->skin.size(), missed);
				return;
			}
			// read a later frame (ServePending), then the worker
			auto&       W = g_who[a_who];
			auto        gs = RE::BSGraphics::State::GetSingleton();
			W.pendReq = std::move(a_req);
			W.pendRaw = std::move(raw);
			W.pendFrame = gs ? gs->GetFrameCount() : 0;
			W.pendAt = std::chrono::steady_clock::now();
		}

		// render thread: the copies of a body that were made at an earlier frame
		void ServePending(int a_who, ID3D11DeviceContext* a_ctx)
		{
			auto& W = g_who[a_who];
			if (!W.pendRaw) {
				return;
			}
			auto gs = RE::BSGraphics::State::GetSingleton();
			if (gs && gs->GetFrameCount() == W.pendFrame) {
				return;   // (the copies were only just made)
			}
			int all = 1;
			for (auto& r : *W.pendRaw) {
				all = std::min(all, ReadCopies(a_ctx, r));
			}
			if (all == 0) {
				return;
			}
			const float waited = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - W.pendAt).count();
			if (all < 0) {
				Log("water{}: request {}: a copy of the body could not be read", Tag(a_who), W.pendReq ? W.pendReq->id : 0);
				W.pendRaw.reset();
				W.pendReq.reset();
				return;
			}
			if (waited > 50.0f || a_who != 0) {
				Log("water{}: the body's buffers read {:.0f} ms after the copies (the render thread did not wait)", Tag(a_who), waited);
			}
			std::thread(BuildRig, a_who, std::move(W.pendReq), std::move(W.pendRaw)).detach();
			W.pendReq.reset();
			W.pendRaw.reset();
		}
	}

	void SetLog(std::function<void(const std::string&)> a_log) { g_logFn = std::move(a_log); }

	const char* Stage() { return g_fluidStage.load(std::memory_order_relaxed); }

	void Ask(std::shared_ptr<Request> a_req, int a_who)
	{
		// (12-18 CTD, SoakedThrough.dll+DA882: a bone's reference given up after the bone was freed) take the bones here, on the
		// main thread, while each shape is in the actor's 3D. The render thread used to read them from the skin a frame or more
		// later, when the 3D might have been made again (a load, a change of clothes, a scene): the old shape we hold kept its
		// pointers into a skeleton already gone. A shape no longer under the request's root is left out.
		if (a_req) {
			const RE::NiAVObject* root = a_req->root.get();
			std::size_t           left = 0;
			auto                  under = [&](const RE::NiAVObject* a_obj) {
                for (auto p = a_obj; p; p = p->parent) {
                    if (p == root) {
                        return true;
                    }
                }
                return false;
			};
			auto take = [&](kk::Held<RE::BSGeometry>& a_geo) {
				if (!a_geo) {
					return;
				}
				if (!root || !under(a_geo.get())) {
					a_geo = nullptr;
					++left;
					return;
				}
				auto                 skin = a_geo->GetGeometryRuntimeData().skinInstance.get();
				auto                 data = skin ? skin->skinData.get() : nullptr;
				std::vector<BoneRef> b;
				if (data && skin->bones) {
					const std::uint32_t nb = data->GetBoneCount();
					b.resize(nb);
					for (std::uint32_t i = 0; i < nb; ++i) {
						b[i].node.reset(skin->bones[i]);
						b[i].skinToBone = data->GetBoneDataSkinToBone(i);
					}
				}
				a_req->bones.emplace_back(a_geo.get(), std::move(b));
			};
			for (auto& [geo, atlas] : a_req->skin) {
				take(geo);
			}
			for (auto& geo : a_req->cloth) {
				take(geo);
			}
			for (auto& geo : a_req->hair) {
				take(geo);
			}
			if (left) {
				Log("water{}: request {}: {} shape(s) no longer in the actor's 3D, left out", Tag(a_who), a_req->id, left);
			}
		}
		if (a_who >= 0 && a_who < kWho) {
			g_who[a_who].request.store(std::move(a_req), std::memory_order_release);
		}
	}

	void Release(int a_who)
	{
		if (a_who > 0 && a_who < kWho) {
			g_who[a_who].request.store(nullptr, std::memory_order_release);
			g_who[a_who].drop.store(true, std::memory_order_release);
		}
	}

	void SetSize(int a_size, int a_who)
	{
		if (a_who >= 0 && a_who < kWho) {
			g_who[a_who].wantSize.store(a_size);
		}
	}

	bool ReadSkinned(RE::BSGeometry* a_geo, ID3D11Device* a_dev, ID3D11DeviceContext* a_ctx, SkinnedMesh& a_out, std::string& a_why,
		const std::vector<BoneRef>* a_bones)
	{
		RawShape raw;
		// (12-19 review) a_bones: taken where the shape was chosen (the animation update, the skeleton alive then); read from the
		// skin here, at draw time, they could be a skeleton that a load or a 3D reset had freed (the pattern of the 12-18 CTD)
		if (!a_dev || !a_ctx || !CaptureShape(a_geo, 0, a_dev, a_ctx, raw, false, a_bones)) {
			a_why = "could not read its buffers";
			return false;
		}
		Mesh m;
		if (!Decode(raw, true, m, a_why)) {
			return false;
		}
		a_out = SkinnedMesh{};
		a_out.pos.reserve(m.pos.size());
		for (const auto& p : m.pos) {
			a_out.pos.push_back({ p.x, p.y, p.z });
		}
		a_out.bi = std::move(m.bi);
		a_out.bw = std::move(m.bw);
		a_out.bones = raw.bones;
		return !a_out.pos.empty() && !a_out.bones.empty();
	}

	RE::NiPoint3 PosedVertex(const SkinnedMesh& a_m, std::size_t a_i)
	{
		const auto&  p = a_m.pos[a_i];
		RE::NiPoint3 out{}, sk{ p[0], p[1], p[2] };
		float        sum = 0.0f;
		for (int k = 0; k < 4; ++k) {
			const float w = a_m.bw[a_i][k];
			const auto  b = a_m.bi[a_i][k];
			if (w <= 0.0f || b >= a_m.bones.size() || !a_m.bones[b].node) {
				continue;
			}
			const auto& br = a_m.bones[b];
			out += (br.node->world * (br.skinToBone * sk)) * w;
			sum += w;
		}
		return sum > 1e-5f ? out * (1.0f / sum) : out;
	}

	void SetEnv(const Env& a_env, int a_who)
	{
		if (a_who < 0 || a_who >= kWho) {
			return;
		}
		std::scoped_lock l(g_who[a_who].envLock);
		g_who[a_who].env = a_env;
	}

	std::string Status()
	{
		std::scoped_lock l(g_statusLock);
		std::string      out = g_status;
		for (int w = 1; w < kWho; ++w) {
			if (!g_who[w].stats.empty()) {
				out += std::format("  || actor {}: {}", w, g_who[w].stats);
			}
		}
		return out;
	}

	bool Coverage(std::uint32_t a_id, float* a_covered, float* a_weight, int a_zones, int a_who)
	{
		if (a_who < 0 || a_who >= kWho) {
			return false;
		}
		auto& W = g_who[a_who];
		std::scoped_lock l(W.coverLock);
		if (W.coverId != a_id || a_id == 0) {
			return false;
		}
		for (int z = 0; z < a_zones && z < kZoneMax; ++z) {
			a_covered[z] = W.coverShare[z];
			a_weight[z] = W.coverWeight[z];
		}
		return true;
	}

	void Serve(ID3D11Device* a_dev, ID3D11DeviceContext* a_ctx, int a_who)
	{
		if (a_who < 0 || a_who >= kWho) {
			return;
		}
		auto& W = g_who[a_who];
		// the body, when the main thread asked for a new one (also while the actor is dry: the cover of the zones comes from it)
		auto req = W.request.load(std::memory_order_acquire);
		if (a_ctx) {
			g_fluidStage.store(a_who ? "partner: reading his body's copies" : "player: reading her body's copies", std::memory_order_relaxed);
			ServePending(a_who, a_ctx);
		}
		if (!req || req->id == W.doneId || !a_dev || !a_ctx) {
			return;
		}
		g_fluidStage.store(a_who ? "partner: copying his body's buffers" : "player: copying her body's buffers", std::memory_order_relaxed);
		W.doneId = req->id;
		W.pendRaw.reset();   // (a body still being read is not wanted any more)
		W.pendReq.reset();
		if ((a_who == 0 ? g_ready : W.ready).load(std::memory_order_acquire) == 0) {
			const int want = W.wantSize.load();
			W.size = want >= 1024 ? 1024 : (want >= 512 ? 512 : 256);  // the atlas the seams are made for
		}
		if (req->skin.empty()) {
			W.rig.reset();
			SetStatusOf(a_who, "no body");
		} else {
			ReadBack(a_who, a_dev, a_ctx, std::move(req));
		}
	}

	void Frame(ID3D11Device* a_dev, ID3D11DeviceContext* a_ctx, ID3D11ShaderResourceView* a_zones, int a_who)
	{
		if (a_who < 0 || a_who >= kWho) {
			return;
		}
		auto& W = g_who[a_who];
		if (a_who == 0) {
			DropLeft();   // (the player's Frame comes every frame she is drawn)
		}
		Env env;
		{
			std::scoped_lock l(W.envLock);
			env = W.env;
		}
		if (!env.enabled || !a_dev || !a_ctx) {
			if (!env.enabled && a_who == 0) {
				g_fallsOn = false;   // (switched off: the drops in the air must not stay drawn where they hung)
			}
			W.beads = false;   // (.. nor the beads on the skin)
			return;
		}
		int ready = g_ready.load(std::memory_order_acquire);
		if (ready == 0) {
			if (a_who != 0) {
				return;   // the player's water starts the shared things
			}
			g_gfx.dev = a_dev;
			g_gfx.ctx = a_ctx;
			if (W.doneId == 0) {
				const int want = W.wantSize.load();
				W.size = want >= 1024 ? 1024 : (want >= 512 ? 512 : 256);  // (else: fixed when the first body was read)
			}
			g_ready.store(1, std::memory_order_release);
			SetStatus("starting");
			if (a_dev->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED) {
				Log("water{}: the game's device is single-threaded: shaders and textures are made here (one pause)", Tag(a_who));
				InitWater();
			} else {
				std::thread(InitWater).detach();
			}
			return;
		}
		if (ready != 2) {
			return;
		}
		if (a_who != 0) {
			// her partner's own textures, made when a body was first asked for (stage A1)
			const int mine = W.ready.load(std::memory_order_acquire);
			if (mine == 0) {
				if (!W.request.load(std::memory_order_acquire)) {
					return;
				}
				if (W.doneId == 0) {
					const int want = W.wantSize.load();
					W.size = want >= 1024 ? 1024 : (want >= 512 ? 512 : 256);
				}
				W.ready.store(1, std::memory_order_release);
				g_fluidStage.store("partner textures", std::memory_order_relaxed);
				InitWho(a_who);   // (here: the shaders are shared, so it is quick; no worker touches this actor's water)
				g_fluidStage.store("partner frame", std::memory_order_relaxed);
				return;
			}
			if (mine != 2) {
				return;
			}
		}
		Serve(a_dev, a_ctx, a_who);
		g_fluidStage.store(a_who ? "partner: stepping his water" : "player: stepping her water", std::memory_order_relaxed);
		if (auto fresh = W.rigNew.exchange(nullptr, std::memory_order_acq_rel)) {
			if (fresh->id == W.doneId) {
				W.rig = std::move(fresh);
			}
		}
		auto rig = W.rig;
		if (!rig) {
			return;
		}
		if (!rig->adopted) {
			rig->adopted = true;
			for (auto& part : rig->parts) {
				part.vb = g_gfx.MakeBuffer(static_cast<UINT>(part.cpuVerts.size() * sizeof(GpuVertex)), D3D11_BIND_VERTEX_BUFFER, false, 0, part.cpuVerts.data());
				part.ib = g_gfx.MakeBuffer(static_cast<UINT>(part.cpuIdx.size() * 4), D3D11_BIND_INDEX_BUFFER, false, 0, part.cpuIdx.data());
				part.coverSrv = g_gfx.MakeStructured(part.coverBuf, 4, static_cast<UINT>(part.cpuCover.size()), part.cpuCover.data(), false);
				part.boneSrv = g_gfx.MakeStructured(part.boneBuf, sizeof(BoneMat), static_cast<UINT>(part.scratch.size()), nullptr, true);
				if (!part.vb || !part.ib || !part.coverSrv || !part.boneSrv) {
					Log("water{}: a buffer could not be made for '{}'", Tag(a_who), part.geo && part.geo->name.c_str() ? part.geo->name.c_str() : "?");
					part.atlas = 0;  // left out
				}
				part.cpuVerts = {};
				part.cpuIdx = {};
				part.cpuCover = {};
			}
			for (int a = 0; a < kAtlases; ++a) {
				if (rig->has[a]) {
					W.water[a].SetTwins(g_gfx, rig->info[a].twins);
					W.water[a].texelWorld = rig->info[a].texelWorld;
				}
			}
			// Drops keep the same real size on every atlas and at every texture size (a setting): sizes are in texels of WetSim's
			// body atlas (1024 x 1024, a texel about 0.11 game units). Below half a texel per reference texel they would vanish.
			for (int a = 0; a < kAtlases; ++a) {
				if (!rig->has[a]) {
					continue;
				}
				const float s = std::clamp(0.11f / std::max(rig->info[a].texelWorld, 1e-3f), 0.5f, 2.0f);
				const float texels = static_cast<float>(W.water[a].Size()) * W.water[a].Size() / (1024.0f * 1024.0f);
				W.water[a].sizeScale = s;
				W.water[a].spawnScale = texels / (s * s);
				W.water[a].countScale = (a > 0 && rig->has[0]) ? rig->info[a].worldArea / std::max(rig->info[0].worldArea, 1.0f) : 1.0f;
			}
			for (auto& w : W.water) {
				w.noHistory = true;
			}
		}

		// once a frame, in the game's time
		const auto now = std::chrono::steady_clock::now();
		if (auto gs = RE::BSGraphics::State::GetSingleton()) {
			const std::uint32_t frame = gs->GetFrameCount();
			if (frame == W.frame && W.last.time_since_epoch().count()) {
				return;  // the same frame (the body is drawn more than once)
			}
			if (env.every > 1 && frame - W.frame < static_cast<std::uint32_t>(env.every) && W.last.time_since_epoch().count()) {
				return;  // a setting: only every n-th frame (the time adds up for the step that is made)
			}
			W.frame = frame;
		}
		const float real = W.last.time_since_epoch().count() ? std::chrono::duration<float>(now - W.last).count() : 0.0f;
		W.last = now;
		const auto rg = g_resetGen.load();
		if (real > 30.0f || rg != W.resetSeen) {
			// the water slept (the actor was dry or out of sight for long), or a load / a new game: what was left then is gone
			W.resetSeen = rg;
			for (auto& w : W.water) {
				w.Reset();
			}
			W.carry = 0;
		}
		auto ui = RE::UI::GetSingleton();
		if (ui && ui->GameIsPaused()) {
			return;
		}
		W.lastMult = std::clamp(RE::BSTimer::QGlobalTimeMultiplier(), 0.0f, 4.0f);
		W.carry += std::min(real, 0.1f) * W.lastMult;
		if (W.carry < 1.0f / 240.0f) {
			++W.waits;
			return;  // (nearly) frozen time: the water waits with the body
		}
		const float dt = std::min(W.carry, 1.0f / 20.0f);
		W.dtMin = std::min(W.dtMin, dt);
		W.dtMax = std::max(W.dtMax, dt);
		W.carry = 0;
		const auto t0 = std::chrono::steady_clock::now();

		// positions are kept near the actor (single floats lose the texel-sized steps far from the world's origin)
		if (rig->root) {
			const auto& p = rig->root->world.translate;
			if (!W.haveOrigin || std::fabs(p.x - W.origin[0]) > 1500.0f || std::fabs(p.y - W.origin[1]) > 1500.0f || std::fabs(p.z - W.origin[2]) > 1500.0f) {
				W.origin[0] = std::round(p.x);
				W.origin[1] = std::round(p.y);
				W.origin[2] = std::round(p.z);
				W.haveOrigin = true;
				for (auto& w : W.water) {
					w.noHistory = true;
				}
			}
		}
		// this frame's bones
		for (auto& part : rig->parts) {
			if (part.atlas == 0) {
				continue;
			}
			for (std::size_t i = 0; i < part.bones.size(); ++i) {
				const Aff m = BoneNow(part.bones[i], part.skinToBone[i], W.origin);
				std::memcpy(part.scratch[i].r, m.m, sizeof(m.m));
			}
			g_gfx.Upload(part.boneBuf.Get(), part.scratch.data(), part.scratch.size() * sizeof(BoneMat));
		}
		if (!rig->checked) {
			// once per body: where the skinned vertices are now, seen from the actor's root (a wrong bone order or matrix shows here)
			rig->checked = true;
			for (const auto& part : rig->parts) {
				if (part.atlas == 0) {
					continue;
				}
				float lo[3]{ 1e9f, 1e9f, 1e9f }, hi[3]{ -1e9f, -1e9f, -1e9f }, up = 0;
				const V3 root = rig->root ? V3(rig->root->world.translate.x - W.origin[0], rig->root->world.translate.y - W.origin[1], rig->root->world.translate.z - W.origin[2]) : V3();
				for (const auto& v : part.sample) {
					V3 p, n;
					for (int k = 0; k < 4; ++k) {
						const auto& b = part.scratch[std::min<std::size_t>(v.bi[k], part.scratch.size() - 1)];
						Aff         m;
						std::memcpy(m.m, b.r, sizeof(m.m));
						p += Apply(m, { v.pos[0], v.pos[1], v.pos[2] }) * v.bw[k];
						n += Turn(m, { v.nrm[0], v.nrm[1], v.nrm[2] }) * v.bw[k];
					}
					const float q[3]{ p.x - root.x, p.y - root.y, p.z - root.z };
					for (int a = 0; a < 3; ++a) {
						lo[a] = std::min(lo[a], q[a]);
						hi[a] = std::max(hi[a], q[a]);
					}
					up += ws::Norm(n).z;
				}
				Log("water{}: first pose of '{}' (atlas {}, {} bones, {} sampled): from the root x {:.0f}..{:.0f}  y {:.0f}..{:.0f}  z {:.0f}..{:.0f}  mean normal z {:.2f}", Tag(a_who),
					part.geo && part.geo->name.c_str() ? part.geo->name.c_str() : "?", part.atlas, part.bones.size(), part.sample.size(), lo[0], hi[0], lo[1], hi[1], lo[2], hi[2],
					part.sample.empty() ? 0.0f : up / static_cast<float>(part.sample.size()));
			}
		}
		// the zones' places now
		BlobGPU    blobs[kMaxBlobs]{};
		const UINT blobCount = static_cast<UINT>(std::min<std::size_t>(rig->blobs.size(), kMaxBlobs));
		for (UINT i = 0; i < blobCount; ++i) {
			const BlobRig& b = rig->blobs[i];
			BlobGPU&       o = blobs[i];
			o.zone = b.zone;
			o.type = b.type;
			const Aff ma = BoneNow(b.a, FromNi(b.a.skinToBone), W.origin);
			if (b.type == 1) {
				const Aff mb = BoneNow(b.b, FromNi(b.b.skinToBone), W.origin);
				const V3  ea = Apply(ma, { b.c[0], b.c[1], b.c[2] }), eb = Apply(mb, { b.c2[0], b.c2[1], b.c2[2] });
				o.r0[0] = ea.x; o.r0[1] = ea.y; o.r0[2] = ea.z; o.r0[3] = b.r[0];
				o.r1[0] = eb.x; o.r1[1] = eb.y; o.r1[2] = eb.z;
			} else {
				const Aff inv = Inv(ma);  // world -> skin; then (p - c) / r
				float*    rows[3]{ o.r0, o.r1, o.r2 };
				for (int r = 0; r < 3; ++r) {
					const float k = 1.0f / std::max(b.r[r], 1e-3f);
					rows[r][0] = inv.m[r][0] * k;
					rows[r][1] = inv.m[r][1] * k;
					rows[r][2] = inv.m[r][2] * k;
					rows[r][3] = (inv.m[r][3] - b.c[r]) * k;
				}
			}
		}
		g_gfx.Upload(W.blobBuf.Get(), blobs, sizeof(blobs));

		ws::FluidParams fp;  // WetSim's defaults
		fp.rain = env.rain;
		fp.sweat = env.sweat;
		fp.waterZ = env.swimming ? 1e6f : -1e6f;
		fp.rainMax = static_cast<int>(static_cast<float>(fp.rainMax) * std::clamp(env.rainLimit, 0.0f, 1.0f));
		fp.sweatMax = static_cast<int>(static_cast<float>(fp.sweatMax) * std::clamp(env.sweatLimit, 0.0f, 1.0f));
		const float share = std::clamp(env.drops, 0.05f, 1.0f);
		fp.rainMax = static_cast<int>(static_cast<float>(fp.rainMax) * share);
		fp.sweatMax = static_cast<int>(static_cast<float>(fp.sweatMax) * share);
		fp.spawnPerSecond *= share;
		// (12-19 review, the user: 「直して、見た目は合わせる」) CSSpawn's random numbers were 0 for 96 % of the candidates, so every candidate
		// on skin made a drop whatever the rain; now a candidate makes one with its chance (about a third in a full rain). x3 brings a
		// full rain back to the drops it had; a lighter rain now gets fewer, as meant (WetG1 fluidSpawnFix)
		fp.spawnPerSecond *= std::clamp(env.spawnFix, 0.1f, 10.0f);
		const float vol = std::clamp(env.dropVol, 0.25f, 4.0f);   // (test 91, the user: fewer drops) fewer may want bigger ones
		fp.rainVolMin *= vol;
		fp.rainVolMax *= vol;
		fp.sweatVolMin *= vol;
		fp.sweatVolMax *= vol;
		// (12-16 the user: "why are there no drops?" -> fix both) in the rain the drops were small (about 0.5 cm) and ran off fast,
		// and when the rain stopped a still drop soaked into the film in a few seconds, so none were left on the skin.
		// Rain drops now hold about 1.8x the water (about 1.2x wider) and slide slower (a bigger drop slides more easily, so 60 -> 25
		// makes the usual drop about a third slower, not faster); after the rain a still drop shrinks over the 1 to 2.5 minutes the
		// skin takes to dry (evapRate 0.0017 with skinHold 1.4: about 3 minutes in the sun) instead of soaking in at once
		fp.rainVolMin *= 1.8f;
		fp.rainVolMax *= 1.8f;
		fp.rainSlide = 25.0f;
		// (12-18 the user: 「大きさも滑りも雨と同じ」) sweat beads get the same fix: 1.8x the water, the rain's sliding speed, and no
		// more "runners" (8% of the beads slid 3x as fast, faster than any rain drop)
		fp.sweatVolMin *= 1.8f;
		fp.sweatVolMax *= 1.8f;
		fp.sweatSlide = fp.rainSlide;
		fp.sweatFastMul = 1.0f;
		{
			const float raining = std::clamp(env.rain * 4.0f, 0.0f, 1.0f);
			fp.stillDry = 0.04f + (fp.stillDry - 0.04f) * raining;
		}
		fp.falls = env.falls && g_fallShader.vs != nullptr;   // L4 (drawn by DrawFalls; without the drawing they just vanish)
		fp.zoneBase = env.zoneBase;   // (stage A0) where this actor's zones are in t47
		fp.sizeSpread = std::clamp(env.sizeSpread, 0.0f, 1.0f);   // (test 92)
		fp.smallStay = std::clamp(env.smallStay, 0.0f, 1.0f);     // (test 95)
		fp.accFix = std::clamp(env.accFix, 0.0f, 1.0f);           // (test 105)
		fp.slipSoft = std::clamp(env.slipSoft, 0.0f, 1.0f);
		fp.filmSplit = std::clamp(env.filmSplit, 0.0f, 1.0f);
		fp.flowView = std::clamp(env.flowView, 0.0f, 3.0f);
		fp.bigFlow = std::clamp(env.bigFlow, 0.0f, 1.0f);
		fp.trailOn = std::clamp(env.trailOn, 0.0f, 1.0f);
		fp.trailSeconds = std::clamp(env.trailSeconds, 0.5f, 60.0f);
		fp.trailHeight = std::clamp(env.trailHeight, 0.0f, 1.0f);
		fp.wander = std::clamp(env.wander, 0.0f, 2.0f);
		fp.shapeVary = std::clamp(env.shapeVary, 0.0f, 2.0f);
		W.npcSlot = env.npcSlot;
		if (a_who == 0) {
			g_fallsOn = fp.falls;
			g_fallGlint = env.fallGlint;
			g_fallSize = env.fallSize;
			std::memcpy(g_fallTune, env.fallTune, sizeof(g_fallTune));
			g_fallReloadWant = env.fallReload;
			g_beadMirror = env.beadMirror;
			g_shapeVary = std::clamp(env.shapeVary, 0.0f, 2.0f);
			g_sizeSpread = std::clamp(env.sizeSpread, 0.0f, 1.0f);
			g_realLight = std::clamp(env.realLight, 0.0f, 2.0f);
			g_glint[0] = std::clamp(env.glintSoft, 0.0f, 1.0f);
			g_glint[1] = std::clamp(env.glintArea, 0.0f, 1.0f);
			g_glint[2] = std::clamp(env.glintVary, 0.0f, 2.0f);
			g_beadLerp = std::clamp(env.beadLerp, 0.0f, 1.0f);   // (test 105)
		}
		W.stepDt = dt;
		if (rig->root) {
			// the ground: where the feet are (a slope or a step is not known; the drops land at the feet's height)
			const float floorZ = rig->root->world.translate.z - W.origin[2];
			for (auto& w : W.water) {
				w.floorZ = floorZ;
			}
		}
		if (!W.qTried) {
			W.qTried = true;
			D3D11_QUERY_DESC qd{ D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
			a_dev->CreateQuery(&qd, &W.qDisjoint);
			qd.Query = D3D11_QUERY_TIMESTAMP;
			a_dev->CreateQuery(&qd, &W.qBegin);
			a_dev->CreateQuery(&qd, &W.qEnd);
		}
		const bool timed = W.qDisjoint && W.qBegin && W.qEnd;
		if (timed && W.qPending) {
			D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
			std::uint64_t                       t0q = 0, t1q = 0;
			if (a_ctx->GetData(W.qDisjoint.Get(), &dj, sizeof(dj), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK &&
				a_ctx->GetData(W.qBegin.Get(), &t0q, sizeof(t0q), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK &&
				a_ctx->GetData(W.qEnd.Get(), &t1q, sizeof(t1q), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK) {
				W.qPending = false;
				if (!dj.Disjoint && dj.Frequency > 0 && t1q >= t0q) {
					const double ms = static_cast<double>(t1q - t0q) * 1000.0 / static_cast<double>(dj.Frequency);
					W.gpuMs += ms;
					W.gpuMax = std::max(W.gpuMax, ms);
					++W.gpuN;
				}
			}
		}
		const bool measure = timed && !W.qPending;
		if (a_who == 0) {
			g_bump = env.bump;
			g_filmNormal = env.filmNormal;
			g_dropNormal = env.dropNormal;
			g_lens = env.lens;
		}
		fp.inertia = std::clamp(env.inertia, 0.0f, 1.5f);
		{
			if (measure) {
				a_ctx->Begin(W.qDisjoint.Get());
				a_ctx->End(W.qBegin.Get());
			}
			StateGuard                guard(a_ctx);
			ID3D11ShaderResourceView* none = nullptr;
			a_ctx->PSSetShaderResources(SlotHeight(), 1, &none);  // the height is written below
			W.headOn = env.head;
			W.beads = env.beads;
			// (test 93) with many small drops (fluidSizeSpread) the small ones are round beads too: the smallest foot drawn so goes down
			W.beadMin = env.beadMin * (1.0f - 0.6f * std::clamp(env.sizeSpread, 0.0f, 1.0f));
			W.beadHeight = env.beadHeight;
			W.beadBend = env.beadBend;
			std::memcpy(W.skin, env.skin, sizeof(W.skin));
			for (int ai = 1; ai <= kAtlases; ++ai) {
				if (!rig->has[ai - 1] || (ai == 3 && !env.head)) {
					continue;
				}
				W.water[ai - 1].Step(g_gfx, fp, dt, W.blobSrv.Get(), a_zones, blobCount, [&]() {
					for (auto& part : rig->parts) {
						if (part.atlas != ai) {
							continue;
						}
						a_ctx->VSSetShaderResources(20, 1, part.boneSrv.GetAddressOf());
						a_ctx->VSSetShaderResources(24, 1, part.coverSrv.GetAddressOf());
						const UINT stride = sizeof(GpuVertex), off = 0;
						a_ctx->IASetVertexBuffers(0, 1, part.vb.GetAddressOf(), &stride, &off);
						a_ctx->IASetIndexBuffer(part.ib.Get(), DXGI_FORMAT_R32_UINT, 0);
						a_ctx->DrawIndexed(part.indexCount, 0, 0);
					}
				});
			}
		}
		if (measure) {
			a_ctx->End(W.qEnd.Get());
			a_ctx->End(W.qDisjoint.Get());
			W.qPending = true;
		}
		++W.steps;
		W.cpuMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
		++W.cpuN;
		if (now - W.statsAt > 5s) {
			W.statsAt = now;
			std::string s = std::format("steps {} (CPU {:.2f} ms each; GPU {:.2f} ms each, most {:.2f}, {} measured)  body: {}", W.steps, W.cpuN ? W.cpuMs / W.cpuN : 0.0,
				W.gpuN ? W.gpuMs / W.gpuN : 0.0, W.gpuMax, W.gpuN, g_swFluidStats.load() ? W.water[0].Stats(g_gfx) : std::string("(counts off)"));
			W.gpuMs = 0;
			W.gpuMax = 0;
			W.gpuN = 0;
			s += std::format("  | time x{:.3f}, frames waited {}, time step {:.4f}..{:.4f}", W.lastMult, W.waits, W.dtMin, W.dtMax);
			W.waits = 0;
			W.dtMin = 1.0f;
			W.dtMax = 0.0f;
			if (g_swFluidDiag.load()) {
				s += "  | body " + W.water[0].Diag(g_gfx);
			}
			// (12-10 review) the counts read the GPU back and wait for it: a hitch every 5 s while wet. Only when a test asks (fluidStats 1)
			if (g_swFluidStats.load()) {
				if (rig->has[1]) {
					s += "  | hands: " + W.water[1].Stats(g_gfx);
				}
				if (rig->has[2]) {
					s += env.head ? "  | head: " + W.water[2].Stats(g_gfx) : std::string("  | head: off");
				}
			}
			s += std::format("  | falls drawn {} times{} ({} over the lit scene)  | beads drawn {} times{} ({} over the lit scene)", g_fallDraws, g_fallShader.vs ? "" : " (no drawing)",
				g_fallFwdDraws, g_beadDraws, g_beadShader.vs ? (W.beads ? "" : " (off)") : " (no drawing)", g_beadFwdDraws);
			g_beadDraws = 0;
			g_beadFwdDraws = 0;
			g_fallFwdDraws = 0;
			g_fallDraws = 0;
			W.cpuMs = 0;
			W.cpuN = 0;
			SetStatusOf(a_who, std::move(s));
		}
	}

	namespace
	{
		// only the main view's deferred pass: Lighting's eight targets are bound there (not in reflections, the sky, a menu)
		bool InMainDeferred(ID3D11DeviceContext* a_ctx)
		{
			ID3D11RenderTargetView* rtv[8]{};
			ID3D11DepthStencilView* dsv = nullptr;
			a_ctx->OMGetRenderTargets(8, rtv, &dsv);
			const bool deferred = dsv && rtv[0] && rtv[1] && rtv[2] && rtv[3] && rtv[4] && rtv[5];
			for (auto p : rtv) {
				if (p) {
					p->Release();
				}
			}
			if (dsv) {
				dsv->Release();
			}
			return deferred;
		}

		// (VR port) the renderer's shadow state is laid out differently in VR, with two of each of these
		bool IsVR()
		{
			static const bool vr = REL::Module::IsVR();
			return vr;
		}
		auto CamOf(RE::BSGraphics::RendererShadowState* ss, std::uint32_t a_eye = 0)
		{
			return IsVR() ? ss->GetVRRuntimeData().cameraData.getEye(a_eye) : ss->GetRuntimeData().cameraData.getEye();
		}
		RE::NiPoint3 PosAdjustOf(RE::BSGraphics::RendererShadowState* ss, std::uint32_t a_eye = 0)
		{
			return IsVR() ? ss->GetVRRuntimeData().posAdjust.getEye(a_eye) : ss->GetRuntimeData().posAdjust.getEye();
		}
		RE::NiPoint3 PrevPosAdjustOf(RE::BSGraphics::RendererShadowState* ss, std::uint32_t a_eye = 0)
		{
			return IsVR() ? ss->GetVRRuntimeData().previousPosAdjust.getEye(a_eye) : ss->GetRuntimeData().previousPosAdjust.getEye();
		}

		// the camera of this frame (as Community Shaders' motion vectors use it)
		struct FallCB
		{
			float viewProj[16], viewProjUnj[16], prevViewProjUnj[16], view[16];
			float toCam[4], toCamPrev[4], look[4], look2[4];
			float eye[4];   // the camera's place, relative to posAdjust (from the view matrix)
			float bead[4], beadSkin[4];   // (VSBead) texel size, atlas size, smallest foot, height; the skin's colour
			float tune[4];                // (2026-12-09) the control file's fallTuneA..D, for tuning the look in the game (0 = as shipped)
			float tune2[4];               // (test 91) .. fallTuneE..H
			float shape[4];               // (test 92) x: how far the beads' shapes vary (0 = round)
			float glint[4];               // (test 99) x: the point softer, y: weaker as widened, z: each bead's own surface, w: seconds
			float trial[4];               // (test 105) x: a bead's place blended between texels (fluidBeadLerp)
		};
		static_assert(sizeof(FallCB) <= 512);

		// (VR port) everything in it that belongs to one eye
		void FillFallEye(FallCB& cb, RE::BSGraphics::RendererShadowState* ss, const float a_origin[3], std::uint32_t a_eye)
		{
			const auto cam = CamOf(ss, a_eye);
			const auto pa = PosAdjustOf(ss, a_eye);
			const auto ppa = PrevPosAdjustOf(ss, a_eye);
			std::memcpy(cb.viewProj, &cam.viewProjMat, sizeof(cb.viewProj));
			std::memcpy(cb.viewProjUnj, &cam.viewProjMatrixUnjittered, sizeof(cb.viewProjUnj));
			std::memcpy(cb.prevViewProjUnj, &cam.previousViewProjMatrixUnjittered, sizeof(cb.prevViewProjUnj));
			std::memcpy(cb.view, &cam.viewMat, sizeof(cb.view));
			{
				// (the game keeps it for a row vector, p M: the eye is where p M is the view's origin, -t R^T)
				const float* m = cb.view;
				for (int r = 0; r < 3; ++r) {
					cb.eye[r] = -(m[12] * m[r * 4 + 0] + m[13] * m[r * 4 + 1] + m[14] * m[r * 4 + 2]);
				}
				cb.eye[3] = 1.0f;
			}
			// the game keeps these for a row vector (v M) and WetFall.hlsl multiplies M v: transposed, as the steam's have been since
			// test 17 (test 37-38: as they came, a strand 50 units from the camera was put 700-2000 away and never seen)
			for (float* mm : { cb.viewProj, cb.viewProjUnj, cb.prevViewProjUnj, cb.view }) {
				for (int r = 0; r < 4; ++r) {
					for (int c = r + 1; c < 4; ++c) {
						std::swap(mm[r * 4 + c], mm[c * 4 + r]);
					}
				}
			}
			cb.toCam[0] = a_origin[0] - pa.x;
			cb.toCam[1] = a_origin[1] - pa.y;
			cb.toCam[2] = a_origin[2] - pa.z;
			cb.toCamPrev[0] = a_origin[0] - ppa.x;
			cb.toCamPrev[1] = a_origin[1] - ppa.y;
			cb.toCamPrev[2] = a_origin[2] - ppa.z;
		}

		// (VR port) what was last put into each buffer, to put it in again for the other eye
		struct LastFall
		{
			FallCB cb;
			float  origin[3];
		};
		std::unordered_map<ID3D11Buffer*, LastFall> g_lastFall;

		// (VR port) both eyes lie side by side in the game's targets: a_draw(eye, viewport) once for each half
		template <class F>
		void ForEyes(ID3D11DeviceContext* a_ctx, F&& a_draw)
		{
			D3D11_VIEWPORT vp[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE]{};
			UINT           n = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
			a_ctx->RSGetViewports(&n, vp);
			if (n == 0 || vp[0].Width < 2.0f) {
				return;
			}
			for (std::uint32_t e = 0; e < 2; ++e) {
				D3D11_VIEWPORT h = vp[0];
				h.Width = vp[0].Width * 0.5f;
				h.TopLeftX = vp[0].TopLeftX + h.Width * static_cast<float>(e);
				a_ctx->RSSetViewports(1, &h);
				a_draw(e, h);
			}
			a_ctx->RSSetViewports(n, vp);
		}

		// a draw of ours with one of the FallCB buffers: as it is, or in VR once for each eye
		void DrawFallCB(ID3D11DeviceContext* a_ctx, ID3D11Buffer* a_cb, UINT a_count)
		{
			if (!IsVR()) {
				a_ctx->Draw(a_count, 0);
				return;
			}
			auto       ss = RE::BSGraphics::RendererShadowState::GetSingleton();
			const auto it = g_lastFall.find(a_cb);
			if (!ss || it == g_lastFall.end()) {
				return;
			}
			ForEyes(a_ctx, [&](std::uint32_t e, const D3D11_VIEWPORT& h) {
				FallCB cb = it->second.cb;
				FillFallEye(cb, ss, it->second.origin, e);
				cb.trial[1] = static_cast<float>(e + 1);
				cb.trial[2] = std::floor(h.TopLeftX);
				cb.trial[3] = std::floor(h.TopLeftX + h.Width);
				D3D11_MAPPED_SUBRESOURCE m{};
				if (SUCCEEDED(a_ctx->Map(a_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
					std::memcpy(m.pData, &cb, sizeof(cb));
					a_ctx->Unmap(a_cb, 0);
					a_ctx->Draw(a_count, 0);
				}
			});
		}

		struct SteamCB
		{
			float viewProj[16], viewProjUnj[16], prevViewProjUnj[16], view[16];
			float look[4], look2[4], look3[4], look4[4];
			float look5[4];   // xyz: the camera's world position (whole: Community Shaders' shadow projections are in world space), w: 1 = read its shadow map
			float look6[4];   // x: how much of the sun reaches it when the shadow map is not read (the rays), y: the least light left in a shadow
		};
		static_assert(sizeof(SteamCB) <= 512);
		SteamCB      g_lastSteam{};              // (VR port) as last put into g_steamCB, and the left eye's places its particles are relative to
		RE::NiPoint3 g_lastSteamPa{}, g_lastSteamPpa{};

		void DrawSteamCB(ID3D11DeviceContext* a_ctx, ID3D11Buffer* a_cb, UINT a_count)
		{
			if (!IsVR()) {
				a_ctx->Draw(a_count, 0);
				return;
			}
			auto ss = RE::BSGraphics::RendererShadowState::GetSingleton();
			if (!ss) {
				return;
			}
			ForEyes(a_ctx, [&](std::uint32_t e, const D3D11_VIEWPORT&) {
				SteamCB    cb = g_lastSteam;
				const auto cam = CamOf(ss, e);
				// M v, v relative to the left eye's posAdjust: this eye's matrix after the step from the one to the other
				auto put = [](float* o_m, const void* a_game, const RE::NiPoint3& a_d) {
					float g[16];
					std::memcpy(g, a_game, sizeof(g));
					for (int r = 0; r < 4; ++r) {
						for (int c = 0; c < 4; ++c) {
							o_m[r * 4 + c] = g[c * 4 + r];
						}
						o_m[r * 4 + 3] += o_m[r * 4 + 0] * a_d.x + o_m[r * 4 + 1] * a_d.y + o_m[r * 4 + 2] * a_d.z;
					}
				};
				const RE::NiPoint3 d = g_lastSteamPa - PosAdjustOf(ss, e), dp = g_lastSteamPpa - PrevPosAdjustOf(ss, e);
				put(cb.viewProj, &cam.viewProjMat, d);
				put(cb.viewProjUnj, &cam.viewProjMatrixUnjittered, d);
				put(cb.prevViewProjUnj, &cam.previousViewProjMatrixUnjittered, dp);
				put(cb.view, &cam.viewMat, d);
				D3D11_MAPPED_SUBRESOURCE m{};
				if (SUCCEEDED(a_ctx->Map(a_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
					std::memcpy(m.pData, &cb, sizeof(cb));
					a_ctx->Unmap(a_cb, 0);
					a_ctx->Draw(a_count, 0);
				}
			});
		}

		bool UploadFallCB(ID3D11DeviceContext* a_ctx, ID3D11Buffer* a_cb, const float a_origin[3], float a_dt, const float a_look[4], const float a_look2[4],
			const float* a_bead = nullptr, const float* a_beadSkin = nullptr)
		{
			auto ss = RE::BSGraphics::RendererShadowState::GetSingleton();
			if (!ss || !a_cb) {
				return false;
			}
			FallCB      cb{};
			FillFallEye(cb, ss, a_origin, 0);
			cb.toCam[3] = std::clamp(a_dt, 0.0f, 0.1f);
			std::memcpy(cb.look, a_look, sizeof(cb.look));
			std::memcpy(cb.look2, a_look2, sizeof(cb.look2));
			if (a_bead) {
				std::memcpy(cb.bead, a_bead, sizeof(cb.bead));
			}
			if (a_beadSkin) {
				std::memcpy(cb.beadSkin, a_beadSkin, sizeof(cb.beadSkin));
			}
			std::memcpy(cb.tune, g_fallTune, sizeof(cb.tune));
			std::memcpy(cb.tune2, g_fallTune + 4, sizeof(cb.tune2));
			cb.shape[0] = g_shapeVary;
			cb.shape[1] = g_sizeSpread;
			cb.shape[2] = g_realLight;
			cb.shape[3] = static_cast<float>(g_probeHave);
			cb.glint[0] = g_glint[0];
			cb.glint[1] = g_glint[1];
			cb.glint[2] = g_glint[2];
			cb.trial[0] = g_beadLerp;
			cb.trial[1] = cb.trial[2] = cb.trial[3] = 0.0f;
			cb.glint[3] = std::fmod(std::chrono::duration<float>(std::chrono::steady_clock::now() - g_glintT0).count(), 20000.0f);   // (12-10 review: was 1000 s, a jump every 17 min)
			if (IsVR()) {
				auto& last = g_lastFall[a_cb];
				last.cb = cb;
				std::copy_n(a_origin, 3, last.origin);
			}
			D3D11_MAPPED_SUBRESOURCE m{};
			if (FAILED(a_ctx->Map(a_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
				return false;
			}
			std::memcpy(m.pData, &cb, sizeof(cb));
			a_ctx->Unmap(a_cb, 0);
			return true;
		}


		// our own depth test for what we draw into the G-buffer (test 37: the skin's draw had EQUAL and no writing, which draws
		// nothing new). Returns the state that was bound (to put back with RestoreDepth)
		struct SavedDepth
		{
			ID3D11DepthStencilState* ds = nullptr;
			UINT                     ref = 0;
			bool                     set = false;
		};
		SavedDepth OwnDepth(ID3D11DeviceContext* a_ctx)
		{
			SavedDepth s;
			if (!g_strandDS) {
				D3D11_DEPTH_STENCIL_DESC d{};
				d.DepthEnable = TRUE;
				d.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
				d.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
				d.StencilEnable = FALSE;
				g_gfx.dev->CreateDepthStencilState(&d, &g_strandDS);
			}
			if (g_strandDS) {
				a_ctx->OMGetDepthStencilState(&s.ds, &s.ref);
				a_ctx->OMSetDepthStencilState(g_strandDS.Get(), 0);
				s.set = true;
			}
			return s;
		}
		void RestoreDepth(ID3D11DeviceContext* a_ctx, SavedDepth& a_s)
		{
			if (a_s.set) {
				a_ctx->OMSetDepthStencilState(a_s.ds, a_s.ref);
			}
			if (a_s.ds) {
				a_s.ds->Release();
			}
			a_s = {};
		}

		// our own draw into the G-buffer: what it changes is put back as it was (the depth test and write stay the skin's)
		template <class F>
		void IntoGBuffer(ID3D11DeviceContext* a_ctx, const ws::Shader& a_sh, ID3D11Buffer* a_cb, F&& a_draw)
		{
			ID3D11InputLayout*        il = nullptr;
			D3D11_PRIMITIVE_TOPOLOGY  topo{};
			ID3D11VertexShader*       vs = nullptr;
			ID3D11PixelShader*        ps = nullptr;
			ID3D11GeometryShader*     gsh = nullptr;
			ID3D11HullShader*         hs = nullptr;
			ID3D11DomainShader*       dsh = nullptr;
			ID3D11ShaderResourceView* vsSrv = nullptr;
			ID3D11Buffer*             vsCb = nullptr;
			ID3D11Buffer*             psCb = nullptr;
			ID3D11RasterizerState*    rs = nullptr;
			ID3D11BlendState*         blend = nullptr;
			float                     blendFactor[4]{};
			UINT                      sampleMask = 0;
			a_ctx->IAGetInputLayout(&il);
			a_ctx->IAGetPrimitiveTopology(&topo);
			a_ctx->VSGetShader(&vs, nullptr, nullptr);
			a_ctx->PSGetShader(&ps, nullptr, nullptr);
			a_ctx->GSGetShader(&gsh, nullptr, nullptr);
			a_ctx->HSGetShader(&hs, nullptr, nullptr);
			a_ctx->DSGetShader(&dsh, nullptr, nullptr);
			a_ctx->VSGetShaderResources(0, 1, &vsSrv);
			a_ctx->VSGetConstantBuffers(10, 1, &vsCb);
			a_ctx->PSGetConstantBuffers(10, 1, &psCb);
			a_ctx->RSGetState(&rs);
			a_ctx->OMGetBlendState(&blend, blendFactor, &sampleMask);

			a_ctx->IASetInputLayout(nullptr);
			a_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
			a_ctx->GSSetShader(nullptr, nullptr, 0);
			a_ctx->HSSetShader(nullptr, nullptr, 0);
			a_ctx->DSSetShader(nullptr, nullptr, 0);
			a_ctx->VSSetShader(a_sh.vs.Get(), nullptr, 0);
			a_ctx->PSSetShader(a_sh.ps.Get(), nullptr, 0);
			a_ctx->VSSetConstantBuffers(10, 1, &a_cb);
			a_ctx->PSSetConstantBuffers(10, 1, &a_cb);   // (b2, the skin draw's direct light, stays as the game set it)
			a_ctx->RSSetState(g_fallRS.Get());
			a_ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);   // opaque, every target
			a_draw();

			a_ctx->OMSetBlendState(blend, blendFactor, sampleMask);
			a_ctx->RSSetState(rs);
			a_ctx->PSSetConstantBuffers(10, 1, &psCb);
			a_ctx->VSSetConstantBuffers(10, 1, &vsCb);
			a_ctx->VSSetShaderResources(0, 1, &vsSrv);
			a_ctx->DSSetShader(dsh, nullptr, 0);
			a_ctx->HSSetShader(hs, nullptr, 0);
			a_ctx->GSSetShader(gsh, nullptr, 0);
			a_ctx->PSSetShader(ps, nullptr, 0);
			a_ctx->VSSetShader(vs, nullptr, 0);
			a_ctx->IASetPrimitiveTopology(topo);
			a_ctx->IASetInputLayout(il);
			for (IUnknown* p : std::initializer_list<IUnknown*>{ il, vs, ps, gsh, hs, dsh, vsSrv, vsCb, psCb, rs, blend }) {
				if (p) {
					p->Release();
				}
			}
		}
	}

	namespace
	{
		bool CopyLight(ID3D11DeviceContext* a_ctx);   // (below, with the strands)
	}

	// (2026-12-07) the bigger drops sitting on the skin, as real round beads (WetFall.hlsl VSBead / PSBead). Once a frame, in the
	// main view's deferred pass, right before the player's skin (with the falling drops)
	void DrawBeads(ID3D11DeviceContext* a_ctx)
	{
		if (!g_beadShader.vs || !g_beadShader.ps || !g_fallCB || !a_ctx || g_ready.load(std::memory_order_acquire) == 1) {
			return;
		}
		bool any = false;
		for (const auto& W : g_who) {
			any = any || (W.rig && W.steps > 0 && W.beads);
		}
		if (!any) {
			return;
		}
		auto gs = RE::BSGraphics::State::GetSingleton();
		if (!gs) {
			return;
		}
		const std::uint32_t frame = gs->GetFrameCount();
		if (frame == g_beadFrame || !InMainDeferred(a_ctx)) {
			return;
		}
		g_beadFrame = frame;
		// (test 85) over the lit scene, when its hook has been seen lately: this skin draw's light (b2) is copied for it, and the beads
		// are drawn there (DrawStrandsBlended), the lit skin read through each
		if (g_beadFwdShader.ps && g_strandFwdShader.ps && g_strandBlend && g_strandFwdDS && g_swStrandFwd.load() && g_strandFwdSeen != 0 &&
			frame - g_strandFwdSeen <= 3 && g_strandFwdMiss < 30 && CopyLight(a_ctx)) {
			if (auto ss = RE::BSGraphics::RendererShadowState::GetSingleton()) {
				const auto cam = CamOf(ss);
				std::memcpy(g_beadPendCam, &cam.viewProjMat, sizeof(g_beadPendCam));
				g_beadPending = true;
				g_beadPendFrame = frame;
				return;
			}
		}
		const float look[4]{ g_fallGlint, 0.35f, g_beadMirror, 1.0f };   // (z: the beads' mirror, test 90 N1)
		const float look2[4]{ 0.05f, 0.0f, 0.0f, 0.0f };
		ID3D11ShaderResourceView* saved[7]{};   // (12-10 review: t1..t7; VSBead reads t4 and t7 now)
		a_ctx->VSGetShaderResources(1, 7, saved);
		SavedDepth depth = OwnDepth(a_ctx);   // (always: a bead has its own depth, so the skin's draw leaves it)
		for (auto& W : g_who) {
			if (!W.rig || W.steps == 0 || !W.beads) {
				continue;
			}
			for (int ai = 0; ai < kAtlases; ++ai) {
				if (!W.rig->has[ai] || (ai == 2 && !W.headOn)) {
					continue;
				}
				auto& wa = W.water[ai];
				ID3D11ShaderResourceView* srv[4]{ wa.DropsSrv(), wa.PosSrv(), wa.NrmSrv(), wa.VelSrv() };
				if (!srv[0] || !srv[1] || !srv[2] || !srv[3]) {
					continue;
				}
				const float bead[4]{ wa.texelWorld, static_cast<float>(wa.Size()), W.beadMin, std::clamp(W.beadHeight, 0.15f, 1.0f) };
				if (!UploadFallCB(a_ctx, g_fallCB.Get(), W.origin, W.stepDt, look, look2, bead, W.skin)) {
					continue;
				}
				IntoGBuffer(a_ctx, g_beadShader, g_fallCB.Get(), [&]() {
					a_ctx->VSSetShaderResources(0, 4, srv);
					ID3D11ShaderResourceView* more[4]{ nullptr, nullptr, nullptr, wa.DuSrv() };   // t4 none (the game's own otherwise), t7 the cover
					a_ctx->VSSetShaderResources(4, 4, more);
					DrawFallCB(a_ctx, g_fallCB.Get(), 6 * ws::Fluid::kDrops);
				});
				++g_beadDraws;
			}
		}
		RestoreDepth(a_ctx, depth);
		a_ctx->VSSetShaderResources(1, 7, saved);
		for (auto p : saved) {
			if (p) {
				p->Release();
			}
		}
	}

	namespace
	{
		// (2026-12-09) WetFall.hlsl read and compiled again while the game runs (the control file's fallReload): each of its
		// shaders that was made at the start is made again; one that fails keeps the old one (and the error goes to the log)
		void ReloadFallShaders()
		{
			struct Entry
			{
				ws::Shader* s;
				const char* vs;
				const char* ps;
			};
			const Entry list[]{
				{ &g_fallShader, "VSFall", "PSFall" }, { &g_beadShader, "VSBead", "PSBead" }, { &g_fallFwdShader, "VSFall", "PSFallFwd" },
				{ &g_beadFwdShader, "VSBead", "PSBeadFwd" }, { &g_strandShader, "VSStrand", "PSStrand" }, { &g_chainShader, "VSChain", "PSChain" },
				{ &g_chainFwdShader, "VSChain", "PSChainFwd" }, { &g_strandFwdShader, "VSStrand", "PSStrandFwd" },
			};
			int ok = 0, bad = 0;
			for (const auto& e : list) {
				if (!e.s->vs || !e.s->ps) {
					continue;
				}
				ws::Shader fresh;
				if (g_gfx.Compile(fresh, "WetFall.hlsl", e.vs, e.ps, nullptr, 0)) {
					*e.s = fresh;
					++ok;
				} else {
					++bad;
					Log("water: WetFall.hlsl reload: {} / {} failed, the old one stays ({})", e.vs, e.ps, fresh.error.substr(0, 600));
				}
			}
			Log("water: WetFall.hlsl reloaded ({} made again, {} failed)", ok, bad);
		}
	}

	void DrawFalls(ID3D11DeviceContext* a_ctx)
	{
		if (g_ready.load(std::memory_order_acquire) == 1) {
			return;   // (12-19 review) InitWater makes the shaders on its own thread and drops them when one fails: not while it runs
		}
		if (g_fallReloadWant != g_fallReloadDone && g_gfx.dev && g_fallShader.vs) {
			g_fallReloadDone = g_fallReloadWant;
			ReloadFallShaders();
		}
		DrawBeads(a_ctx);
		if (!g_fallsOn || !g_fallShader.vs || !g_fallShader.ps || !a_ctx) {
			return;
		}
		bool any = false;
		for (const auto& W : g_who) {
			any = any || (W.rig && W.steps > 0);
		}
		if (!any) {
			return;
		}
		auto gs = RE::BSGraphics::State::GetSingleton();
		if (!gs) {
			return;
		}
		const std::uint32_t frame = gs->GetFrameCount();
		if (frame == g_fallFrame || !InMainDeferred(a_ctx)) {
			return;
		}
		g_fallFrame = frame;
		// (after test 86) over the lit scene, as the beads: drawn there (DrawStrandsBlended), the light copied from this skin draw
		if (g_swFallFwd.load() && g_fallFwdShader.ps && g_strandFwdShader.ps && g_strandBlend && g_strandFwdDS && g_swStrandFwd.load() && g_strandFwdSeen != 0 &&
			frame - g_strandFwdSeen <= 3 && g_strandFwdMiss < 30 && CopyLight(a_ctx)) {
			if (auto ss = RE::BSGraphics::RendererShadowState::GetSingleton()) {
				const auto cam = CamOf(ss);
				std::memcpy(g_fallPendCam, &cam.viewProjMat, sizeof(g_fallPendCam));
				g_fallPending = true;
				g_fallPendFrame = frame;
				++g_fallDraws;
				return;
			}
		}
		// the sun in the drop, the surroundings' diffuse light (what is seen through the drop), reflections, size; direct diffuse light
		const float look[4]{ g_fallGlint, 0.35f, 1.0f, g_fallSize };
		const float look2[4]{ 0.05f, 0.0f, 0.0f, 0.0f };
		SavedDepth fallDepth;
		if (g_swFallDepth.load()) {
			fallDepth = OwnDepth(a_ctx);
		}
		for (auto& W : g_who) {   // (stage A0: each actor's drops, near its own origin)
			if (!W.rig || W.steps == 0 || !UploadFallCB(a_ctx, g_fallCB.Get(), W.origin, W.stepDt, look, look2)) {
				continue;
			}
			IntoGBuffer(a_ctx, g_fallShader, g_fallCB.Get(), [&]() {
				for (int ai = 0; ai < kAtlases; ++ai) {
					if (!W.rig->has[ai] || (ai == 2 && !W.headOn)) {
						continue;
					}
					ID3D11ShaderResourceView* falls = W.water[ai].Falls();
					if (!falls) {
						continue;
					}
					a_ctx->VSSetShaderResources(0, 1, &falls);
					DrawFallCB(a_ctx, g_fallCB.Get(), 6 * ws::Fluid::kFalls);
				}
			});
		}
		RestoreDepth(a_ctx, fallDepth);
		++g_fallDraws;
	}

	// ------------------------------------------------------------------ strands of slick (shared/core/Strands.cpp, the player only)

	// ------------------------------------------------------------------ climax fluids (C2 / C3), on the render thread with the strands
	namespace
	{
		float ClimaxRand()
		{
			g_rngClimax = g_rngClimax * 1664525u + 1013904223u;
			return static_cast<float>(g_rngClimax >> 8) * (1.0f / 16777216.0f);
		}

		struct LocalCap { float a[3], b[3]; float r; bool leg; int slot = -1; int zone = -1; int who = -1; };   // slot >= 0: a partner's (32 the player); who: whose skin's water it is (-1 none)

		// her body's capsules now, relative to the strands' origin
		void ClimaxCaps(const ClimaxEnv& a_env, int a_who, std::vector<LocalCap>& o_caps)
		{
			o_caps.clear();
			for (int i = 0; i < a_env.bodyCount && i < static_cast<int>(a_env.body.size()); ++i) {
				const auto& c = a_env.body[i];
				if (!c.a || !c.b) {
					continue;
				}
				const auto pa = c.a->world.translate, pb = c.b->world.translate;
				LocalCap l{};
				l.a[0] = pa.x - g_strandOrigin[0]; l.a[1] = pa.y - g_strandOrigin[1]; l.a[2] = pa.z - g_strandOrigin[2];
				l.b[0] = pa.x + (pb.x - pa.x) * c.extend - g_strandOrigin[0];
				l.b[1] = pa.y + (pb.y - pa.y) * c.extend - g_strandOrigin[1];
				l.b[2] = pa.z + (pb.z - pa.z) * c.extend - g_strandOrigin[2];
				l.r = c.r;
				l.leg = c.leg;
				l.who = a_who;
				l.slot = -1;    // (her own: her squirt on herself is not a partner's water)
				l.zone = -1;
				o_caps.push_back(l);
			}
		}

		// the nearest point on a capsule's axis to p (t 0..1)
		void CapAxis(const LocalCap& c, const float p[3], float o_q[3])
		{
			const float ab[3]{ c.b[0] - c.a[0], c.b[1] - c.a[1], c.b[2] - c.a[2] };
			const float ap[3]{ p[0] - c.a[0], p[1] - c.a[1], p[2] - c.a[2] };
			const float l2 = ab[0] * ab[0] + ab[1] * ab[1] + ab[2] * ab[2];
			const float t = l2 > 1e-6f ? std::clamp((ap[0] * ab[0] + ap[1] * ab[1] + ap[2] * ab[2]) / l2, 0.0f, 1.0f) : 0.0f;
			for (int k = 0; k < 3; ++k) o_q[k] = c.a[k] + ab[k] * t;
		}

		// the nearest point on the surface of her body's capsules (legsOnly: where a trickle runs), its outward normal
		bool NearestCap(const std::vector<LocalCap>& a_caps, const float p[3], bool a_legsOnly, float o_at[3], float o_n[3])
		{
			float best = 1e9f;
			bool  found = false;
			for (const auto& c : a_caps) {
				if (a_legsOnly && !c.leg) {
					continue;
				}
				float q[3];
				CapAxis(c, p, q);
				float d[3]{ p[0] - q[0], p[1] - q[1], p[2] - q[2] };
				const float l = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
				const float gap = std::fabs(l - c.r);
				if (gap >= best || l < 1e-4f) {
					continue;
				}
				best = gap;
				found = true;
				for (int k = 0; k < 3; ++k) { o_n[k] = d[k] / l; o_at[k] = q[k] + o_n[k] * c.r; }
			}
			return found && best < 6.0f;
		}

		// the first point along p0 -> p1 within reach of her body (its capsules), facing the way it comes from
		bool HitCaps(const std::vector<LocalCap>& a_caps, const float p0[3], const float p1[3], float a_r, float o_at[3], float o_n[3])
		{
			const float seg[3]{ p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2] };
			const float len = std::sqrt(seg[0] * seg[0] + seg[1] * seg[1] + seg[2] * seg[2]);
			const int   steps = std::max(1, static_cast<int>(std::ceil(len / 0.5f)));
			for (int s = 1; s <= steps; ++s) {
				const float f = static_cast<float>(s) / static_cast<float>(steps);
				const float q[3]{ p0[0] + seg[0] * f, p0[1] + seg[1] * f, p0[2] + seg[2] * f };
				for (const auto& c : a_caps) {
					float ax[3];
					CapAxis(c, q, ax);
					float d[3]{ q[0] - ax[0], q[1] - ax[1], q[2] - ax[2] };
					const float l = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
					if (l > c.r + a_r || l < 1e-4f) {
						continue;
					}
					for (int k = 0; k < 3; ++k) d[k] /= l;
					if (seg[0] * d[0] + seg[1] * d[1] + seg[2] * d[2] >= 0.0f) {
						continue;   // (going away from it: it came out of it)
					}
					for (int k = 0; k < 3; ++k) { o_n[k] = d[k]; o_at[k] = ax[k] + d[k] * c.r; }
					return true;
				}
			}
			return false;
		}

		// how much of the sun reaches a point (relative to the strands' origin): the open sky (the steam's rays), less where her own
		// body is between it and the sun
		float SunAt(const std::vector<LocalCap>& a_caps, const ClimaxEnv& a_env, const float p[3])
		{
			if (a_env.sun <= 0.001f || a_env.sunDir[2] < 0.02f) {
				return a_env.sun;
			}
			const float* d = a_env.sunDir;
			for (const auto& c : a_caps) {
				float ax[3];
				CapAxis(c, p, ax);
				const float in[3]{ p[0] - ax[0], p[1] - ax[1], p[2] - ax[2] };
				if (in[0] * in[0] + in[1] * in[1] + in[2] * in[2] < c.r * c.r * 1.2f) {
					continue;   // (it lies on this one)
				}
				for (float t = 2.0f; t < 60.0f; t += 2.0f) {
					const float q[3]{ p[0] + d[0] * t, p[1] + d[1] * t, p[2] + d[2] * t };
					CapAxis(c, q, ax);
					const float e[3]{ q[0] - ax[0], q[1] - ax[1], q[2] - ax[2] };
					if (e[0] * e[0] + e[1] * e[1] + e[2] * e[2] < c.r * c.r) {
						return a_env.sun * 0.12f;
					}
				}
			}
			return a_env.sun;
		}

		// (12-20) the actor slot (who) whose water a cap's NPC slot is (-1 none); kPlayerSlot is the player's (who 0)
		int SlotWho(int a_slot)
		{
			if (a_slot == kPlayerSlot) {
				return 0;
			}
			for (int w = 1; a_slot >= 0 && w < kWho; ++w) {
				const auto& W = g_who[w];
				if (W.npcSlot == a_slot && W.rig && W.steps > 0) {
					return w;
				}
			}
			return -1;
		}

		// a splash (positions relative to the strands' origin) laid on the skin's water of actor a_who (0 the player, 1 .. her
		// partners: stage A1). False: that actor has no water now.
		bool LayOn(int a_who, ws::MilkSplash a_s)
		{
			if (a_who < 0 || a_who >= kWho) {
				return false;
			}
			auto& W = g_who[a_who];
			if (!W.haveOrigin || (a_who > 0 && (!W.rig || W.steps == 0))) {
				return false;
			}
			const float off[3]{ g_strandOrigin[0] - W.origin[0], g_strandOrigin[1] - W.origin[1], g_strandOrigin[2] - W.origin[2] };
			for (int k = 0; k < 3; ++k) {
				a_s.at[k] += off[k];
				a_s.to[k] += off[k];
			}
			W.water[0].AddMilk(a_s);
			W.water[1].AddMilk(a_s);
			auto& wm = g_women[a_who];
			if (a_who == 0 || !a_s.water) {
				wm.milkAge.store(0.0f);   // (her skin's draws bind the white liquid's height for a while)
			}
			if (!a_s.water) {
				++g_milkSplashes;
			}
			return true;
		}

		// a drop of the white liquid at a point (one drop of this volume in the middle of a small dome, the film round it) on actor
		// a_who's skin. a_in: the way into her skin from there (unit; null = by plain distance)
		void MilkDrop(int a_who, const float a_at[3], float a_radius, float a_film, float a_vol, bool a_blob, const float* a_in = nullptr, float a_depth = 5.0f)
		{
			if (a_who < 0 || a_who >= kWho) {
				return;
			}
			ws::MilkSplash s;
			for (int k = 0; k < 3; ++k) { s.at[k] = a_at[k]; s.to[k] = a_at[k]; s.dir[k] = a_in ? a_in[k] : 0.0f; }
			s.radius = a_radius;
			s.film = a_film;
			s.blob = a_blob;
			const float tw = std::max(g_who[a_who].water[0].texelWorld, 0.02f);
			const float texels = 3.14159265f * (a_radius / tw) * (a_radius / tw) * 0.4f;
			s.dropChance = a_vol > 0.0f ? std::min(1.0f, 1.0f / std::max(texels, 1.0f)) : 0.0f;
			s.dropVol = std::min(std::max(a_vol, 30.0f), 900.0f);
			s.depth = a_in ? a_depth : 3.0f;
			LayOn(a_who, s);
		}

		bool Ring(const std::array<kk::Held<RE::NiAVObject>, 4>& a_ring, float o_mid[3], float o_bottom[3])
		{
			float sum[3]{};
			for (int s = 0; s < 4; ++s) {
				if (!a_ring[s]) {
					return false;
				}
				const auto p = a_ring[s]->world.translate;
				const float l[3]{ p.x - g_strandOrigin[0], p.y - g_strandOrigin[1], p.z - g_strandOrigin[2] };
				for (int k = 0; k < 3; ++k) sum[k] += l[k];
				if (s == 2) std::memcpy(o_bottom, l, sizeof(l));
			}
			for (int k = 0; k < 3; ++k) o_mid[k] = sum[k] * 0.25f;
			return true;
		}

		// one step of it all; fills the strands' input (the white strands while it seeps)
		// her squirt (stage D, PLAN_NEXT_STAGES.md; the look settled in WetSim 12-06, sim/scenarios/squirt_*.json): the settings as
		// there, more and harder the more aroused she was, times the setting
		wet::SpurtSettings SquirtSettings(float a_excite, float a_amount)
		{
			const float e = std::clamp(a_excite, 0.0f, 1.0f), amt = std::clamp(a_amount, 0.0f, 2.0f);
			wet::SpurtSettings s;
			s.water = true;
			s.count = 3 + (e > 0.5f ? 1 : 0) + (e > 0.85f ? 1 : 0);
			s.speed = 140.0f * (0.8f + 0.3f * e) * (amt > 1.0f ? 1.0f + 0.15f * (amt - 1.0f) : 1.0f);
			s.speedFall = 0.75f;
			s.sizeFall = 0.9f;
			s.interval = 0.2f;
			s.length = 0.3f;
			s.radius = 0.075f;
			s.spreadDeg = 2.0f;
			s.sweepDeg = 8.0f;
			s.floorSeconds = 40.0f;
			s.globShare = 0.0f;
			s.knots = 0;
			s.breakup = 8.0f;
			s.jets = 20;
			s.fanDeg = 32.0f;
			s.jitterDeg = 1.4f;
			s.fanFlat = 0.5f;
			s.hitGrace = 0.04f;
			s.jetVary = 1.0f;
			s.dropScatter = 1.4f;
			s.flow = 0.6f * amt * (0.5f + 0.7f * e);
			s.intervalVary = 1.0f;
			s.jetStagger = 0.1f;
			s.stringy = 0.03f;
			s.laterFlow = 0.3f;
			return s;
		}

		// the cap whose surface is nearest p
		const LocalCap* CapAt(const std::vector<LocalCap>& a_caps, const float p[3])
		{
			const LocalCap* best = nullptr;
			float           bd = 1e9f;
			for (const auto& c : a_caps) {
				float q[3];
				CapAxis(c, p, q);
				const float d[3]{ p[0] - q[0], p[1] - q[1], p[2] - q[2] };
				const float g = std::fabs(std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) - c.r);
				if (g < bd) { bd = g; best = &c; }
			}
			return best;
		}

		// her partners' caps (relative to the strands' origin): whom her squirt wets (each its slot: an NPC's, or the player's)
		void PartnerCaps(const ClimaxEnv& a_env, std::vector<LocalCap>& io_caps)
		{
			for (int i = 0; i < a_env.partnerCount && i < static_cast<int>(a_env.partner.size()); ++i) {
				const auto& c = a_env.partner[i];
				if (!c.a || !c.b) continue;
				const auto pa = c.a->world.translate, pb = c.b->world.translate;
				LocalCap l{};
				l.a[0] = pa.x - g_strandOrigin[0]; l.a[1] = pa.y - g_strandOrigin[1]; l.a[2] = pa.z - g_strandOrigin[2];
				l.b[0] = pb.x - g_strandOrigin[0]; l.b[1] = pb.y - g_strandOrigin[1]; l.b[2] = pb.z - g_strandOrigin[2];
				l.r = c.r;
				l.slot = c.slot;
				l.zone = c.zone;
				l.who = SlotWho(c.slot);
				io_caps.push_back(l);
			}
		}

		void StepSquirt(Woman& W, int a_who, const ClimaxEnv& a_env, float a_dt, const std::vector<LocalCap>& a_her)
		{
			// her urethra and the way out of her: from the entrance's ring of bones (front / right / back / left) and Clitoral1
			float tip[3]{}, dir[3]{};
			bool  have = false;
			if (a_env.ring3[0] && a_env.ring3[1] && a_env.ring3[2] && a_env.ring3[3]) {
				const auto F = a_env.ring3[0]->world.translate, R = a_env.ring3[1]->world.translate;
				const auto B = a_env.ring3[2]->world.translate, L = a_env.ring3[3]->world.translate;
				const RE::NiPoint3 mid = (F + R + B + L) * 0.25f;
				RE::NiPoint3 slit = F - B, across = R - L;
				slit = slit * (1.0f / std::max(slit.Length(), 1e-3f));
				across = across * (1.0f / std::max(across.Length(), 1e-3f));
				RE::NiPoint3 n = across.Cross(slit);
				n = n * (1.0f / std::max(n.Length(), 1e-3f));
				if (a_env.pelvis && n.Dot(mid - a_env.pelvis->world.translate) < 0.0f) n = -n;   // (out of her, away from her hips)
				const RE::NiPoint3 u = a_env.clit ? F + (a_env.clit->world.translate - F) * 0.45f : F + (F - B) * 0.3f;
				RE::NiPoint3       d = n + slit * 0.5f;   // (out, tilted toward her front: as WetSim's aim in her pelvis's frame)
				d = d * (1.0f / std::max(d.Length(), 1e-3f));
				const RE::NiPoint3 t = u + d * 1.0f;   // (out of her a little: from inside the labia every part met her own skin)
				for (int k = 0; k < 3; ++k) {
					tip[k] = (&t.x)[k] - g_strandOrigin[k];
					dir[k] = (&d.x)[k];
				}
				have = true;
			}
			// she came: a squirt (not one from before a load)
			if (!W.squirtSeenInit) {
				W.squirtSeenInit = true;
				W.squirtSeen = a_env.squirtId;
			}
			if (a_env.squirtId != W.squirtSeen) {
				W.squirtSeen = a_env.squirtId;
				if (a_env.on && a_env.squirtAmount > 0.0f && have) {
					W.squirts.Fire(SquirtSettings(a_env.squirtExcite, a_env.squirtAmount));
					for (int i = 0; i < 16; ++i) W.squirtLaid[i * 4 + 3] = 0.0f;
					for (auto& him : W.squirtLaidHim) for (int i = 0; i < 16; ++i) him[i * 4 + 3] = 0.0f;
					++W.squirtFired;
				}
			}
			if (!W.squirts.Busy() && W.squirts.OnFloor() == 0) {
				return;
			}
			// her body and her partners' (what hits them wets them)
			static std::vector<LocalCap> all;
			all = a_her;
			PartnerCaps(a_env, all);
			wet::Spurts::Input in;
			if (have) {
				for (int k = 0; k < 3; ++k) {
					in.tip[k] = tip[k];
					in.dir[k] = dir[k];
					// (her own motion: a part leaves with it)
					in.tipVel[k] = W.sqLastOk && a_dt > 1e-4f ? std::clamp((tip[k] - W.sqLast[k]) / a_dt, -300.0f, 300.0f) : 0.0f;
					W.sqLast[k] = tip[k];
				}
				W.sqLastOk = true;
			} else {
				in.dir[0] = 0; in.dir[1] = 0; in.dir[2] = -1;   // (her bones are gone: what is in the air falls on)
				W.sqLastOk = false;
			}
			in.floorZ = a_env.floorZ - g_strandOrigin[2];
			in.hit = [&](const float p0[3], const float p1[3], float r, float at[3], float n[3]) { return HitCaps(all, p0, p1, r, at, n); };
			g_squirtHits.clear();
			W.squirts.Step(in, a_dt, g_squirtHits);
			const float amt = std::clamp(a_env.squirtAmount, 0.0f, 2.0f);
			static std::uint32_t splashRng = 0x9e3779b9u;
			auto                 rnd01 = [&]() { splashRng = splashRng * 1664525u + 1013904223u; return (splashRng >> 8) * (1.0f / 16777216.0f); };
			for (const auto& h : g_squirtHits) {
				const LocalCap* c = CapAt(all, h.at);
				const float     k = std::clamp(h.r / 0.075f, 0.3f, 2.5f);
				const bool      onHim = c && c->slot >= 0 && c->slot <= kPlayerSlot;
				// water striking hard throws off a small drop or a few (12-06): off a partner often (his skin takes none of it to
				// draw), off her now and then; a drop thrown off splashes no further
				if (!h.splash && h.speed > 60.0f) {
					const bool  hisWater = onHim && c->who >= 0;   // (stage A1) his skin keeps water: as few drops are thrown off as off hers
					const float u = rnd01();
					if (u < (onHim && !hisWater ? 0.5f : (h.speed > 100.0f ? (onHim ? 0.25f : 0.15f) : 0.0f))) {
						const float vin[3] = { h.dir[0] * h.speed, h.dir[1] * h.speed, h.dir[2] * h.speed };
						const int   n = onHim ? 1 + static_cast<int>(rnd01() * 2.99f) : (u < 0.06f ? 2 : 1);
						W.squirts.Splash(h.at, h.nrm, vin, h.r, n);
					}
				}
				if (onHim) {
					// a partner: water on him there (his skin's L1 zone), and on his skin's water when he has it (stage A1)
					std::scoped_lock l(g_climaxLock);
					if (c->zone >= 0 && c->zone < 26) g_partnerWater[c->slot][c->zone] += 0.003f * k * std::max(amt, 0.3f);
					++g_squirtOnPartner;
				}
				// clear water laid as a line from where the last of it was laid (as his white ropes), on the water's film
				auto&     laid = onHim ? W.squirtLaidHim[c->slot] : W.squirtLaid;
				const int si = std::clamp(h.spurt, 0, 15);
				float     to[3]{ h.at[0], h.at[1], h.at[2] }, from[3];
				std::memcpy(from, h.link ? h.from : h.at, sizeof(from));
				if (h.link && laid[si * 4 + 3] > 0.5f) {
					for (int q = 0; q < 3; ++q) { from[q] = laid[si * 4 + q]; to[q] = from[q] + (to[q] - from[q]) * 0.6f; }
				}
				for (int q = 0; q < 3; ++q) laid[si * 4 + q] = to[q];
				laid[si * 4 + 3] = 1.0f;
				ws::MilkSplash sp;
				for (int q = 0; q < 3; ++q) { sp.at[q] = from[q]; sp.to[q] = to[q]; sp.dir[q] = h.dir[q]; }
				sp.water = true;
				sp.line = h.link;
				sp.chain = h.link;
				sp.radius = h.r * 3.0f + 0.3f;
				sp.film = 0.35f * std::sqrt(k) * std::max(amt, 0.3f);
				sp.dropChance = 0.002f * std::max(amt, 0.3f);
				sp.dropVol = 35.0f * k * k;
				sp.depth = 6.0f;
				if (onHim) {
					if (LayOn(c->who, sp)) {
						++g_squirtOnHisSkin;
					}
					continue;
				}
				LayOn(a_who, sp);
				++W.squirtOnHer;
			}
		}

		// one woman's climax fluids, one step. a_others: the other women's caps (his spurts at her may land on them too, each on
		// her own skin). io_in: her strands' input (the white ones while it seeps)
		void StepClimax(Woman& W, int a_who, const ClimaxEnv& a_env, wet::Strands::Input& io_in, float a_dt, const std::vector<LocalCap>& a_caps,
			const std::vector<LocalCap>& a_others)
		{
			W.milkAge.store(W.milkAge.load() + a_dt);
			const float amount = std::clamp(a_env.amount, 0.0f, 3.0f);
			// a climax outside her: the spurts
			if (a_env.spurtId != W.spurtSeen) {
				W.spurtSeen = a_env.spurtId;
				if (a_env.on && amount > 0.0f && ((a_env.penA && a_env.penB) || a_env.virt)) {
					W.spurts.Fire(g_spurtSet);
					for (int i = 0; i < 16; ++i) W.spurtLaid[i * 4 + 3] = 0.0f;
				}
			}
			// a climax in her
			// (each climax's ml is his own now - his arousal, main.cpp - so it comes as the total so far, not as one number per climax)
			W.seepSeen = a_env.seepId;
			if (a_env.seepTotal > W.seepTotalSeen) {
				const float add = a_env.seepTotal - W.seepTotalSeen;
				W.seepTotalSeen = a_env.seepTotal;
				if (a_env.on && amount > 0.0f) {
					W.seep.Add(add * amount);
				}
			}
			if (W.spurts.Busy() || W.spurts.OnFloor() > 0) {
				static std::vector<LocalCap> all;
				all = a_caps;
				all.insert(all.end(), a_others.begin(), a_others.end());
				wet::Spurts::Input in;
				bool                have = false;
				if (a_env.penA && a_env.penB) {
					const auto  pa = a_env.penA->world.translate, pb = a_env.penB->world.translate;
					const auto  ax = pb - pa;
					const float len = std::max(ax.Length(), 1e-3f);
					for (int k = 0; k < 3; ++k) {
						in.dir[k] = (&ax.x)[k] / len;
						in.tip[k] = (&pa.x)[k] + (&ax.x)[k] * 1.8f - g_strandOrigin[k];   // (the glans goes on past Gen06)
					}
					have = true;
				} else if (a_env.virt) {
					for (int k = 0; k < 3; ++k) {
						in.dir[k] = a_env.dir[k];
						in.tip[k] = a_env.tip[k] - g_strandOrigin[k];
					}
					have = true;
				}
				in.floorZ = a_env.floorZ - g_strandOrigin[2];
				in.hit = [&](const float p0[3], const float p1[3], float r, float at[3], float n[3]) { return HitCaps(all, p0, p1, r, at, n); };
				if (!have) {
					// (he is gone: what is in the air falls on, nothing new leaves)
					in.dir[0] = 0; in.dir[1] = 0; in.dir[2] = -1;
				}
				g_spurtHits.clear();
				W.spurts.Step(in, a_dt, g_spurtHits);
				// what landed: a piece of line on her skin from where the last of it was laid (smoothed), lumps as domes, fast ones spatter
				for (const auto& h : g_spurtHits) {
					const LocalCap* hc = CapAt(all, h.at);
					const int       on = hc ? hc->who : a_who;   // (whose skin it met: hers, or another woman's)
					const float k = std::clamp(h.r / 0.17f, 0.3f, 1.5f);
					const int   si = std::clamp(h.spurt, 0, 15);
					float       to[3]{ h.at[0], h.at[1], h.at[2] }, from[3];
					std::memcpy(from, h.link ? h.from : h.at, sizeof(from));
					if (h.link && W.spurtLaid[si * 4 + 3] > 0.5f) {
						for (int c = 0; c < 3; ++c) { from[c] = W.spurtLaid[si * 4 + c]; to[c] = from[c] + (to[c] - from[c]) * 0.6f; }
					}
					for (int c = 0; c < 3; ++c) W.spurtLaid[si * 4 + c] = to[c];
					W.spurtLaid[si * 4 + 3] = 1.0f;
					ws::MilkSplash sp;
					for (int c = 0; c < 3; ++c) { sp.at[c] = from[c]; sp.to[c] = to[c]; sp.dir[c] = h.dir[c]; }
					sp.line = true;
					sp.chain = true;
					sp.radius = h.r * 2.6f;
					sp.film = 0.5f * std::sqrt(k) * amount;
					sp.dropChance = 0.0012f * amount;
					sp.dropVol = 45.0f * k * k;
					sp.depth = 6.0f;
					LayOn(on, sp);
					if (h.lump > 0.0f) {
						const float kl = std::clamp(h.lump / 0.45f, 0.4f, 1.6f);
						ws::MilkSplash b;
						for (int c = 0; c < 3; ++c) { b.at[c] = h.at[c]; b.to[c] = h.at[c]; b.dir[c] = h.dir[c]; }
						b.blob = true;
						b.radius = h.lump * 1.6f;
						b.film = 0.55f * amount;
						b.dropChance = 0.012f * amount;
						b.dropVol = std::min(450.0f, 150.0f * kl * kl * kl);
						b.depth = 6.0f;
						LayOn(on, b);
					}
					if (h.speed > 120.0f && ClimaxRand() < 0.3f * std::min(1.0f, (h.speed - 120.0f) / 80.0f)) {
						// a fast one spatters: a speck or two thrown on along the skin the way it was going
						const float* n = h.nrm;
						float t[3]{ h.dir[0], h.dir[1], h.dir[2] };
						const float dn = t[0] * n[0] + t[1] * n[1] + t[2] * n[2];
						for (int c = 0; c < 3; ++c) t[c] -= n[c] * dn;
						const float tl = std::sqrt(t[0] * t[0] + t[1] * t[1] + t[2] * t[2]);
						if (tl > 1e-3f) {
							for (int c = 0; c < 3; ++c) t[c] /= tl;
							const float side[3]{ n[1] * t[2] - n[2] * t[1], n[2] * t[0] - n[0] * t[2], n[0] * t[1] - n[1] * t[0] };
							const int count = 1 + static_cast<int>(ClimaxRand() * 2.0f);
							for (int q = 0; q < count; ++q) {
								const float a1 = 0.6f + ClimaxRand() * 1.6f, a2 = (ClimaxRand() * 2 - 1) * 0.8f;
								ws::MilkSplash s;
								for (int c = 0; c < 3; ++c) { s.at[c] = h.at[c] + t[c] * a1 + side[c] * a2; s.to[c] = s.at[c]; s.dir[c] = h.dir[c]; }
								s.blob = true;
								s.radius = 0.15f + ClimaxRand() * 0.2f;
								s.film = 0.2f * amount;
								s.dropChance = 0;
								s.depth = 4.0f;
								LayOn(on, s);
							}
						}
					}
				}
			}
			StepSquirt(W, a_who, a_env, a_dt, a_caps);
			// in her: it seeps out of her vagina, coats its entrance, runs off down her skin, and gathers into white strands
			float mid[3]{}, bottom[3]{};
			const bool ring = Ring(a_env.ring3, mid, bottom);
			W.seep.Step(g_seepSet, a_env.inserted, 1.0f, a_dt, g_seepDrops);
			if (const float kick = W.seep.Kick(); kick > 0.0f) {
				W.waveStr.store(kick);
				W.waveSeq.fetch_add(1);
			}
			if (ring && a_env.on && !g_seepDrops.empty()) {
				const float down[3]{ bottom[0] - mid[0], bottom[1] - mid[1], bottom[2] - mid[2] };
				// across her slit (front to back is DF03 -> DB03): a trickle goes off to one side, onto her inner thigh
				float across[3]{ 1, 0, 0 };
				if (a_env.ring3[0] && a_env.ring3[2]) {
					const auto f = a_env.ring3[0]->world.translate, b = a_env.ring3[2]->world.translate;
					float sl[3]{ b.x - f.x, b.y - f.y, b.z - f.z };
					const float x[3]{ sl[1] * -1.0f - sl[2] * 0.0f, sl[2] * 0.0f - sl[0] * -1.0f, sl[0] * 0.0f - sl[1] * 0.0f };   // slit x (0, 0, -1)
					const float l = std::sqrt(x[0] * x[0] + x[1] * x[1] + x[2] * x[2]);
					if (l > 1e-4f) for (int k = 0; k < 3; ++k) across[k] = x[k] / l;
				}
				for (const auto& d : g_seepDrops) {
					// the entrance's inside, coated (as far as her skin's water reaches it), and the drop at its bottom edge
					MilkDrop(a_who, mid, 0.55f + 0.2f * std::cbrt(d.ml), 0.5f * amount * (d.gob ? 1.6f : 1.0f), 0.0f, false);
					const float p[3]{ bottom[0] + down[0] * 0.3f, bottom[1] + down[1] * 0.3f, bottom[2] + down[2] * 0.3f };
					const float stays = d.trickle ? 0.25f : 1.0f;
					float inw[3]{ mid[0] - p[0], mid[1] - p[1], mid[2] - p[2] + 0.5f };
					const float il = std::sqrt(inw[0] * inw[0] + inw[1] * inw[1] + inw[2] * inw[2]);
					for (int k = 0; k < 3; ++k) inw[k] = il > 1e-4f ? inw[k] / il : (k == 2 ? 1.0f : 0.0f);
					MilkDrop(a_who, p, (d.gob ? 0.8f : 0.45f) + 0.2f * std::cbrt(d.ml), 0.3f * amount * (d.gob ? 1.6f : 1.0f), d.ml * stays * 450.0f * amount, d.gob, inw, 4.0f);
					if (d.trickle) {
						float at[3], n[3];
						if (NearestCap(a_caps, p, true, at, n)) {
							const float sgn = ClimaxRand() < 0.5f ? 1.0f : -1.0f;
							const float side[3]{ across[0] * sgn, across[1] * sgn, across[2] * sgn };
							W.trickles.Start(p, side, d.ml * 0.75f);
						}
					}
				}
			}
			if (W.trickles.Count() > 0) {
				W.trickles.Step(a_dt, [&](const float p[3], float at[3], float n[3]) { return NearestCap(a_caps, p, true, at, n); }, g_trickleLay);
				for (const auto& l : g_trickleLay) {
					float at[3], n[3];
					if (!NearestCap(a_caps, l.to, true, at, n)) {
						continue;
					}
					const float inw[3]{ -n[0], -n[1], -n[2] };
					ws::MilkSplash sp;
					for (int c = 0; c < 3; ++c) { sp.at[c] = l.from[c]; sp.to[c] = l.to[c]; sp.dir[c] = inw[c]; }
					sp.line = !l.end;
					sp.chain = !l.end;
					sp.radius = l.r * 1.7f;
					sp.film = 0.6f * amount;
					sp.dropChance = 0.0f;
					sp.depth = 5.0f;
					if (l.end && l.ml > 0.0f) {
						MilkDrop(a_who, l.to, std::max(0.35f, l.r * 2.0f), 0.6f * amount, l.ml * 450.0f * amount, false, inw);
					} else {
						LayOn(a_who, sp);
					}
				}
			}
			// her vagina: open round him; after him open, closing over ~8 s, a little while it is full; in a wave it clenches, then pushes
			{
				float aim = 0.0f;
				if (a_env.inserted) aim = 0.9f;
				else if (W.seep.SinceOut() >= 0.0f && (W.seep.Inside() > 0.0f || W.seep.SinceOut() < 30.0f)) {
					aim = 0.15f * std::min(1.0f, W.seep.Inside() / 2.0f) + 0.55f * std::exp(-W.seep.SinceOut() / 8.0f);
				}
				W.gapeNow += (aim - W.gapeNow) * std::min(1.0f, a_dt * (aim > W.gapeNow ? 6.0f : 0.8f));
				float wave = 0.0f;
				if (W.seep.SinceOut() >= 0.0f && W.seep.WaveAge() < 1.6f) {
					const float u = W.seep.WaveAge() / 1.6f;
					wave = (u < 0.45f ? -std::sin(3.14159265f * u / 0.45f) * 0.8f : std::sin(3.14159265f * (u - 0.45f) / 0.55f) * 0.5f) * W.seep.WaveStrength();
				}
				// (in a scene OStim's animation holds her open round him: only after him do we move it)
				W.gape.store(a_env.inserted || !a_env.on ? 0.0f : W.gapeNow);
				W.push.store(wave);
			}
			// the strands: white ones while it seeps (not while he is in her), hanging from her vagina's bottom edge
			const float flow = a_env.inserted ? 0.0f : W.seep.Flow();
			io_in.milk = std::clamp(flow / 0.03f, 0.0f, 1.0f);
			io_in.milkRate = 1.0f;
			io_in.milkKick = a_env.inserted ? 0.0f : W.seep.Kick();
			if (ring && !a_env.inserted && (W.seep.Inside() > 0.0f || flow > 0.0f)) {
				for (int k = 0; k < 3; ++k) io_in.anchor[k] = bottom[k] + (bottom[k] - mid[k]) * 0.6f;
			}
			if (!ring) {
				io_in.milk = 0.0f;   // (no entrance known: no white strands)
				io_in.milkKick = 0.0f;
			}
		}

		// whether something of a woman's fluids is still to step or to show (the main thread keeps her water while it is)
		bool WomanBusy(const Woman& W)
		{
			return W.spurts.Busy() || W.spurts.OnFloor() > 0 || W.squirts.Busy() || W.squirts.OnFloor() > 0 || W.seep.Busy() || W.seep.Flow() > 0.0f ||
			       W.trickles.Count() > 0 || W.white.Hanging() + W.white.Falling() > 0 || W.milkAge.load() < 300.0f;
		}
	}

	std::atomic<int> g_climaxDebug{ 0 };

	void ResetAll()
	{
		g_resetGen.fetch_add(1);
	}

	void ClimaxDebug(int a_mode)
	{
		g_climaxDebug.store(a_mode);
	}

	void ClimaxSet(const ClimaxEnv& a_env, int a_who)
	{
		if (a_who < 0 || a_who >= kWho) {
			return;
		}
		auto&            W = g_women[a_who];
		std::scoped_lock l(g_climaxLock);
		if (a_env.owner != W.owner) {
			// (12-20) another woman now has this actor slot (or none): what was hers goes (it must not land on the next one's skin)
			W.owner = a_env.owner;
			W.climaxSeen = false;
			W.clearReq.fetch_add(1);
		}
		// (12-20 review) the ids' first reading is the render thread's (DrawStrands, under this lock with the env it steps), so a
		// new owner's start never meets the last owner's env
		if (W.climaxSeen && (a_env.spurtId != W.spurtSeen || a_env.seepId != W.seepSeen)) {
			W.milkAge.store(0.0f);   // (it is coming: her skin's draws go on, dry or not, so that the render thread steps it)
		}
		W.envOld = std::move(W.env);
		W.env = a_env;
	}

	void ClimaxOpening(float& a_gape, float& a_push, int a_who)
	{
		a_gape = 0.0f;
		a_push = 0.0f;
		if (a_who < 0 || a_who >= kWho) {
			return;
		}
		a_gape = g_women[a_who].gape.load();
		a_push = g_women[a_who].push.load();
	}

	float ClimaxFull(int a_who)
	{
		if (a_who < 0 || a_who >= kWho) {
			return 0.0f;
		}
		const auto&      W = g_women[a_who];
		std::scoped_lock l(g_climaxLock);
		if (W.env.inserted || !W.env.on || (W.seep.Inside() <= 0.02f && W.seep.Flow() <= 0.0f)) {
			return 0.0f;
		}
		return std::clamp(0.35f + W.seep.Inside() / 4.0f, 0.0f, 1.0f) * std::clamp(W.env.amount, 0.0f, 1.0f);
	}

	float ClimaxInside(int a_who)
	{
		return a_who >= 0 && a_who < kWho ? g_women[a_who].seep.Inside() : 0.0f;
	}

	int ClimaxWave(float& o_strength, int a_who)
	{
		o_strength = 1.0f;
		if (a_who < 0 || a_who >= kWho) {
			return 0;
		}
		o_strength = g_women[a_who].waveStr.load();
		return g_women[a_who].waveSeq.load();
	}

	bool MilkOn(int a_who)
	{
		return a_who >= 0 && a_who < kWho && (g_women[a_who].milkAge.load() < 300.0f || g_women[a_who].seep.Busy());
	}

	bool ClimaxBusy(int a_who)
	{
		if (a_who < 0 || a_who >= kWho || !g_women[a_who].busy.load()) {
			return false;
		}
		// (12-20 review) her fluids step only while a tracked skin is drawn: when none was for a while (off screen, a man's first
		// person view), her clock stood still - she is let go after 20 s of that
		const long long at = g_women[a_who].busyAt.load();
		const long long now = std::chrono::steady_clock::now().time_since_epoch().count();
		return now - at < std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::seconds(20)).count();
	}

	void SquirtTakePartnerWater(float (*o)[26], int a_slots)
	{
		std::scoped_lock l(g_climaxLock);
		for (int i = 0; i < a_slots && i < 32; ++i) {
			for (int z = 0; z < 26; ++z) {
				o[i][z] += g_partnerWater[i][z];
				g_partnerWater[i][z] = 0.0f;
			}
		}
	}

	void SquirtTakePlayerWater(float o[26])
	{
		std::scoped_lock l(g_climaxLock);
		for (int z = 0; z < 26; ++z) {
			o[z] += g_partnerWater[kPlayerSlot][z];
			g_partnerWater[kPlayerSlot][z] = 0.0f;
		}
	}

	std::string ClimaxStatus()
	{
		std::string s = std::format("climax: on partners {} (on their skin {}), splashes {}, bodies {} drawn x{} (shader {}, over the lit scene {} x{} (skin mark cleared x{}){}, origin {})",
			g_squirtOnPartner, g_squirtOnHisSkin, g_milkSplashes, g_chainLast, g_chainDraws, g_chainShader.vs ? "ok" : "none", g_chainFwdShader.ps ? "ok" : "none",
			g_chainFwdDraws, g_maskDraws, g_chainFwdMiss >= 30 ? " gave up" : "", g_strandHaveOrigin ? "yes" : "no");
		for (int w = 0; w < kWho; ++w) {
			const auto& W = g_women[w];
			if (w > 0 && !W.active && !W.busy.load()) {
				continue;
			}
			s += std::format("; [{}{}] squirts fired {} flying {} floor {} on her {}; spurts flying {} floor {} landed {}, in her {:.2f} ml (out {:.2f}, flow {:.3f}), runs {}, white strands {}, open {:.2f}{}",
				w, w == 0 ? " the player" : "", W.squirtFired, W.squirts.Flying(), W.squirts.OnFloor(), W.squirtOnHer, W.spurts.Flying(), W.spurts.OnFloor(), W.spurts.Landed(),
				W.seep.Inside(), W.seep.Out(), W.seep.Flow(), W.trickles.Count(), W.white.Hanging() + W.white.Falling(), W.gapeNow, W.busy.load() ? ", busy" : "");
		}
		return s;
	}

	void StrandSet(const StrandEnv& a_env)
	{
		std::scoped_lock l(g_strandLock);
		g_strandEnv = a_env;
	}

	namespace
	{
		// (test 96 probe) what a shader resource view holds, for the log
		std::string DescSrv(ID3D11ShaderResourceView* a_v)
		{
			if (!a_v) {
				return "none";
			}
			ComPtr<ID3D11Resource> r;
			a_v->GetResource(&r);
			if (!r) {
				return "no resource";
			}
			D3D11_RESOURCE_DIMENSION dim{};
			r->GetType(&dim);
			if (dim == D3D11_RESOURCE_DIMENSION_BUFFER) {
				ComPtr<ID3D11Buffer> b;
				if (SUCCEEDED(r.As(&b))) {
					D3D11_BUFFER_DESC bd{};
					b->GetDesc(&bd);
					return std::format("buffer {} B stride {}", bd.ByteWidth, bd.StructureByteStride);
				}
			}
			if (dim == D3D11_RESOURCE_DIMENSION_TEXTURE2D) {
				ComPtr<ID3D11Texture2D> t;
				if (SUCCEEDED(r.As(&t))) {
					D3D11_TEXTURE2D_DESC td{};
					t->GetDesc(&td);
					return std::format("tex {}x{} fmt {} arr {} mips {} ms {}", td.Width, td.Height, static_cast<int>(td.Format), td.ArraySize, td.MipLevels, td.SampleDesc.Count);
				}
			}
			return std::format("dim {}", static_cast<int>(dim));
		}

		// (test 96 probe) the pixel shader's slots that hold the game's shadow and lights (Community Shaders), to the log
		void ProbeLog(ID3D11DeviceContext* a_ctx, const char* a_where)
		{
			static constexpr UINT kSlots[]{ 14, 17, 35, 36, 37, 98 };
			std::string s = std::format("probe ({}):", a_where);
			for (UINT slot : kSlots) {
				ID3D11ShaderResourceView* v = nullptr;
				a_ctx->PSGetShaderResources(slot, 1, &v);
				s += std::format("  t{} {}", slot, DescSrv(v));
				if (v) {
					v->Release();
				}
			}
			ID3D11Buffer* b3 = nullptr;
			a_ctx->PSGetConstantBuffers(3, 1, &b3);
			if (b3) {
				D3D11_BUFFER_DESC bd{};
				b3->GetDesc(&bd);
				s += std::format("  b3 {} B", bd.ByteWidth);
				b3->Release();
			} else {
				s += "  b3 none";
			}
			s += std::format("  | kept: {}", g_probeHave);
			Log("{}", s);
		}

		// (test 96 probe) keeps the game's shadow mask (a copy), its list of lights and this draw's own lights, from her skin draw
		void ProbeCapture(ID3D11DeviceContext* a_ctx)
		{
			std::uint32_t have = 0;
			ID3D11ShaderResourceView* s14 = nullptr;
			a_ctx->PSGetShaderResources(14, 1, &s14);
			if (s14) {
				ComPtr<ID3D11Resource>  r;
				ComPtr<ID3D11Texture2D> t;
				s14->GetResource(&r);
				if (r && SUCCEEDED(r.As(&t))) {
					D3D11_TEXTURE2D_DESC td{};
					t->GetDesc(&td);
					D3D11_TEXTURE2D_DESC was{};
					if (g_probeShadowTex) {
						g_probeShadowTex->GetDesc(&was);
					}
					if (!g_probeShadowTex || was.Width != td.Width || was.Height != td.Height || was.Format != td.Format || was.ArraySize != td.ArraySize ||
						was.MipLevels != td.MipLevels) {
						g_probeShadowTex.Reset();
						g_probeShadowSrv.Reset();
						g_probeShadowFrame = ~0u;
						if (td.SampleDesc.Count == 1) {
							D3D11_TEXTURE2D_DESC c = td;
							c.Usage = D3D11_USAGE_DEFAULT;
							c.BindFlags = D3D11_BIND_SHADER_RESOURCE;
							c.CPUAccessFlags = 0;
							c.MiscFlags = 0;
							if (SUCCEEDED(g_gfx.dev->CreateTexture2D(&c, nullptr, &g_probeShadowTex))) {
								D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
								s14->GetDesc(&sd);
								if (FAILED(g_gfx.dev->CreateShaderResourceView(g_probeShadowTex.Get(), &sd, &g_probeShadowSrv))) {
									g_probeShadowTex.Reset();
								}
							}
						}
					}
					if (g_probeShadowSrv) {
						// (12-10 review) the mask is the whole screen's and the same all frame: CopyLight runs up to 4 times a frame
						// (beads, falls, white liquid, strands), so copy it once
						std::uint32_t frame = ~0u;
						if (auto gs = RE::BSGraphics::State::GetSingleton()) {
							frame = gs->GetFrameCount();
						}
						if (frame == ~0u || frame != g_probeShadowFrame || g_probeShadowFrom != r.Get()) {
							a_ctx->CopyResource(g_probeShadowTex.Get(), t.Get());
							g_probeShadowFrame = frame;
							g_probeShadowFrom = r.Get();
						}
						have |= 1;
					}
				}
				s14->Release();
			}
			ID3D11ShaderResourceView* s35 = nullptr;
			a_ctx->PSGetShaderResources(35, 1, &s35);
			g_probeLights.Reset();
			if (s35) {
				ComPtr<ID3D11Resource> r;
				ComPtr<ID3D11Buffer>   b;
				s35->GetResource(&r);
				if (r && SUCCEEDED(r.As(&b))) {
					D3D11_BUFFER_DESC bd{};
					b->GetDesc(&bd);
					if (bd.StructureByteStride == (IsVR() ? 96u : 80u)) {   // (Light Limit Fix's Light)
						g_probeLights = s35;
						have |= 2;
					}
				}
				s35->Release();
			}
			// (test 100) its clusters: t36 the indices (uint), t37 per cluster an offset and a count (LightGrid, 16 bytes)
			g_probeList.Reset();
			g_probeGrid.Reset();
			{
				ID3D11ShaderResourceView* s36 = nullptr;
				ID3D11ShaderResourceView* s37 = nullptr;
				a_ctx->PSGetShaderResources(36, 1, &s36);
				a_ctx->PSGetShaderResources(37, 1, &s37);
				auto strideOf = [](ID3D11ShaderResourceView* v) -> UINT {
					if (!v) {
						return 0;
					}
					ComPtr<ID3D11Resource> r;
					ComPtr<ID3D11Buffer>   b;
					v->GetResource(&r);
					if (!r || FAILED(r.As(&b))) {
						return 0;
					}
					D3D11_BUFFER_DESC bd{};
					b->GetDesc(&bd);
					return bd.StructureByteStride;
				};
				if ((have & 2) && strideOf(s36) == 4 && strideOf(s37) == 16) {
					g_probeList = s36;
					g_probeGrid = s37;
					have |= 8;
				}
				if (s36) {
					s36->Release();
				}
				if (s37) {
					s37->Release();
				}
			}
			ID3D11Buffer* b3 = nullptr;
			a_ctx->PSGetConstantBuffers(3, 1, &b3);
			if (b3) {
				D3D11_BUFFER_DESC bd{};
				b3->GetDesc(&bd);
				if (IsVR() ? bd.ByteWidth == 32 + 15 * 96 : bd.ByteWidth >= 16 + 15 * 80) {   // (VR port) Open Shaders' own layout
					if (!g_probeB3 || g_probeB3Size != bd.ByteWidth) {
						g_probeB3.Reset();
						D3D11_BUFFER_DESC c{};
						c.ByteWidth = bd.ByteWidth;
						c.Usage = D3D11_USAGE_DEFAULT;
						c.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
						g_gfx.dev->CreateBuffer(&c, nullptr, &g_probeB3);
						g_probeB3Size = g_probeB3 ? bd.ByteWidth : 0;
					}
					if (g_probeB3) {
						a_ctx->CopyResource(g_probeB3.Get(), b3);
						have |= 4;
					}
				}
				b3->Release();
			}
			g_probeHave = have;
			if (auto gs = RE::BSGraphics::State::GetSingleton()) {
				const std::uint32_t frame = gs->GetFrameCount();
				if (frame - g_probeLogSkin >= 600) {
					g_probeLogSkin = frame;
					ProbeLog(a_ctx, "her skin draw");
				}
			}
		}

		// a copy of the skin draw's light (b2, still bound in her skin's draw) for the blended pass later this frame
		bool CopyLight(ID3D11DeviceContext* a_ctx)
		{
			ProbeCapture(a_ctx);
			ID3D11Buffer* b2 = nullptr;
			a_ctx->PSGetConstantBuffers(2, 1, &b2);
			if (!b2) {
				return false;
			}
			D3D11_BUFFER_DESC bd{};
			b2->GetDesc(&bd);
			if (!g_strandB2 || g_strandB2Size != bd.ByteWidth) {
				g_strandB2.Reset();
				D3D11_BUFFER_DESC c{};
				c.ByteWidth = bd.ByteWidth;
				c.Usage = D3D11_USAGE_DEFAULT;
				c.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
				g_gfx.dev->CreateBuffer(&c, nullptr, &g_strandB2);
				g_strandB2Size = g_strandB2 ? bd.ByteWidth : 0;
			}
			if (g_strandB2) {
				a_ctx->CopyResource(g_strandB2.Get(), b2);
			}
			b2->Release();
			return g_strandB2 != nullptr;
		}
	}

	void DrawStrands(ID3D11DeviceContext* a_ctx)
	{
		if (!a_ctx || !g_strandShader.vs || !g_strandShader.ps || !g_strandCB || g_ready.load(std::memory_order_acquire) == 1) {
			return;
		}
		auto gs = RE::BSGraphics::State::GetSingleton();
		if (!gs) {
			return;
		}
		const std::uint32_t frame = gs->GetFrameCount();
		if (frame == g_strandFrame || !InMainDeferred(a_ctx)) {
			return;
		}
		g_strandFrame = frame;
		{
			static std::uint32_t resetSeen = 0;
			if (const auto rg = g_resetGen.load(); rg != resetSeen) {
				resetSeen = rg;
				g_strands.Clear();
				for (auto& w : g_women) {
					w.Clear();
				}
				g_strandHaveOrigin = false;
			}
		}
		StrandEnv env;
		{
			std::scoped_lock l(g_strandLock);
			env = g_strandEnv;
		}
		// (12-20) each woman's climax fluids: the player (0) and her female partners (1 ..)
		static std::array<ClimaxEnv, kWho> cenvs;
		bool                               cact[kWho]{};
		{
			std::scoped_lock l(g_climaxLock);
			for (int w = 0; w < kWho; ++w) {
				auto& W = g_women[w];
				cenvs[w] = W.env;
				cact[w] = W.owner != 0 || w == 0;
				// (12-20 review) a new owner: clear, and read her ids from the env copied with it (the same lock as ClimaxSet)
				if (const auto cr = W.clearReq.load(); cr != W.clearSeen) {
					W.clearSeen = cr;
					W.Clear();
				}
				if (!W.climaxSeen) {
					W.climaxSeen = true;   // (a load does not fire old ones)
					W.spurtSeen = W.env.spurtId;
					W.seepSeen = W.env.seepId;
					W.seepTotalSeen = W.env.seepTotal;
					W.squirtSeenInit = true;
					W.squirtSeen = W.env.squirtId;
				}
			}
		}
		for (int w = 0; w < kWho; ++w) {
			g_women[w].active = cact[w];
		}
		const ClimaxEnv& cenv = cenvs[0];
		// the frame's time (the game's: a paused game holds the strands still)
		static auto last = std::chrono::steady_clock::now();
		const auto  now = std::chrono::steady_clock::now();
		float       dt = std::min(std::chrono::duration<float>(now - last).count(), 0.1f);
		last = now;
		auto ui = RE::UI::GetSingleton();
		dt *= (ui && ui->GameIsPaused()) ? 0.0f : std::clamp(RE::BSTimer::QGlobalTimeMultiplier(), 0.0f, 4.0f);
		wet::Strands::Input in;
		bool                have = false;
		if (env.bone.node) {
			// the anchor: the bind point carried by its bone (world = the bone's world x skin-to-bone x the bind point)
			const auto p = env.bone.node->world * (env.bone.skinToBone * RE::NiPoint3(env.point[0], env.point[1], env.point[2]));
			if (!g_strandHaveOrigin || std::fabs(p.x - g_strandOrigin[0]) > 1500.0f || std::fabs(p.y - g_strandOrigin[1]) > 1500.0f || std::fabs(p.z - g_strandOrigin[2]) > 1500.0f) {
				const float o[3]{ std::round(p.x), std::round(p.y), std::round(p.z) };
				if (g_strandHaveOrigin) {
					g_strands.Shift(g_strandOrigin[0] - o[0], g_strandOrigin[1] - o[1], g_strandOrigin[2] - o[2]);
				}
				std::memcpy(g_strandOrigin, o, sizeof(o));
				g_strandHaveOrigin = true;
				for (auto& w : g_women) {
					w.spurts.Clear();   // (the white liquid in the air does not follow a jump of the origin)
					w.squirts.Clear();
					w.trickles.Clear();
					w.white.Clear();
				}
			}
			in.anchor[0] = p.x - g_strandOrigin[0];
			in.anchor[1] = p.y - g_strandOrigin[1];
			in.anchor[2] = p.z - g_strandOrigin[2];
			in.floorZ = env.floorZ - g_strandOrigin[2];
			{
				// the slit's directions now: its bind direction turned by the bone
				const auto al = env.bone.node->world.rotate * (env.bone.skinToBone.rotate * RE::NiPoint3(env.slit[0], env.slit[1], env.slit[2]));
				const float l = al.Length();
				if (l > 1e-4f) {
					const RE::NiPoint3 a1 = al * (1.0f / l);
					RE::NiPoint3       ac = a1.Cross(RE::NiPoint3(0.0f, 0.0f, 1.0f));
					const float        lc = ac.Length();
					ac = lc > 1e-4f ? ac * (1.0f / lc) : RE::NiPoint3(1.0f, 0.0f, 0.0f);
					in.slitAlong[0] = a1.x; in.slitAlong[1] = a1.y; in.slitAlong[2] = a1.z;
					in.slitAcross[0] = ac.x; in.slitAcross[1] = ac.y; in.slitAcross[2] = ac.z;
				}
			}
			have = true;
		}
		for (int w = 0; w < kWho && !g_strandHaveOrigin; ++w) {
			const auto& ce = cenvs[w];
			if (cact[w] && ce.bodyCount > 0 && ce.body[0].a) {
				// (no strand anchor, but a woman's body: the white liquid needs an origin)
				const auto p = ce.body[0].a->world.translate;
				g_strandOrigin[0] = std::round(p.x); g_strandOrigin[1] = std::round(p.y); g_strandOrigin[2] = std::round(p.z);
				g_strandHaveOrigin = true;
			}
		}
		in.slick = env.slick;
		in.rate = env.rate;
		in.creep = env.creep;
		in.on = env.on && have;
		if (g_strandHaveOrigin) {
			for (int l = 0; l < env.limbCount && in.legCount < static_cast<int>(in.legs.size()); ++l) {
				const auto& lb = env.limbs[l];
				if (!lb.a || !lb.b) {
					continue;
				}
				const auto pa = lb.a->world.translate, pb = lb.b->world.translate;
				auto&      c = in.legs[in.legCount++];
				c.a[0] = pa.x - g_strandOrigin[0];
				c.a[1] = pa.y - g_strandOrigin[1];
				c.a[2] = pa.z - g_strandOrigin[2];
				c.b[0] = pa.x + (pb.x - pa.x) * lb.extend - g_strandOrigin[0];
				c.b[1] = pa.y + (pb.y - pa.y) * lb.extend - g_strandOrigin[1];
				c.b[2] = pa.z + (pb.z - pa.z) * lb.extend - g_strandOrigin[2];
				c.r = lb.r;
			}
		}
		static std::array<std::vector<LocalCap>, kWho> wcaps;
		static std::vector<LocalCap>                   others;
		std::vector<LocalCap>&                         caps = wcaps[0];
		for (int w = 0; w < kWho; ++w) {
			wcaps[w].clear();
			if (g_strandHaveOrigin && cact[w]) {
				ClimaxCaps(cenvs[w], w, wcaps[w]);
			}
		}
		if (g_strandHaveOrigin) {
			for (int w = 0; w < kWho; ++w) {
				auto& W = g_women[w];
				if (!cact[w]) {
					W.busy.store(false);
					continue;
				}
				others.clear();
				for (int o = 0; o < kWho; ++o) {
					if (o != w) others.insert(others.end(), wcaps[o].begin(), wcaps[o].end());
				}
				const ClimaxEnv& ce = cenvs[w];
				if (w == 0) {
					StepClimax(W, 0, ce, in, dt, wcaps[0], others);
					in.on = in.on || (ce.on && in.milk > 0.0f);
				} else {
					// her white strands: their own (the player's slick strands are hers alone)
					wet::Strands::Input win;
					win.slick = 0.0f;
					win.floorZ = ce.floorZ - g_strandOrigin[2];
					for (const auto& c : wcaps[w]) {
						if (c.leg && win.legCount < static_cast<int>(win.legs.size())) {
							auto& lc = win.legs[win.legCount++];
							std::memcpy(lc.a, c.a, sizeof(lc.a));
							std::memcpy(lc.b, c.b, sizeof(lc.b));
							lc.r = c.r;
						}
					}
					StepClimax(W, w, ce, win, dt, wcaps[w], others);
					win.on = ce.on && win.milk > 0.0f;
					const bool stepped = win.milk > 0.0f || W.white.Hanging() + W.white.Falling() > 0;
					if (stepped) {
						W.white.Step(win, dt);
					}
					static const std::vector<wet::Strands::Landing> kNone;
					for (const auto& l : stepped ? W.white.Landed() : kNone) {   // (12-20 review: each landing once, on the step that made it)
						float at[3]{}, nn[3]{};
						const bool  onLeg = NearestCap(wcaps[w], l.p, true, at, nn);
						const float inw[3]{ -nn[0], -nn[1], -nn[2] };
						MilkDrop(w, l.p, std::max(0.3f, l.r * 1.8f), 0.4f * std::clamp(ce.amount, 0.0f, 3.0f),
							4.19f * std::pow(l.r / std::max(g_who[w].water[0].texelWorld, 0.02f), 3.0f) * 1.5f + 60.0f, true, onLeg ? inw : nullptr);
					}
				}
				W.busy.store(WomanBusy(W));
				W.busyAt.store(std::chrono::steady_clock::now().time_since_epoch().count());
			}
		}
		if (have || g_strands.Hanging() + g_strands.Falling() > 0 || in.milk > 0.0f) {
			g_strands.Step(in, dt);
		}
		// a white drop that fell on her leg: the white liquid on her skin there
		for (const auto& l : g_strands.Landed()) {
			float at[3]{}, nn[3]{};
			const bool  onLeg = NearestCap(caps, l.p, true, at, nn);
			const float inw[3]{ -nn[0], -nn[1], -nn[2] };
			MilkDrop(0, l.p, std::max(0.3f, l.r * 1.8f), 0.4f * std::clamp(cenv.amount, 0.0f, 3.0f), 4.19f * std::pow(l.r / std::max(g_who[0].water[0].texelWorld, 0.02f), 3.0f) * 1.5f + 60.0f, true,
				onLeg ? inw : nullptr);
		}
		g_women[0].busy.store(WomanBusy(g_women[0]) || g_strands.Hanging() + g_strands.Falling() > 0);
		// the white liquid in the air (white strands and drops, the spurts): smooth bodies into the G-buffer
		if (g_strandHaveOrigin && g_chainShader.vs && g_chainCB) {
			g_strands.FillChains(g_chains, true);
			for (int w = 0; w < kWho; ++w) {
				auto& W = g_women[w];
				if (!cact[w]) {
					continue;
				}
				W.spurts.FillChains(g_chainsMore);
				g_chains.insert(g_chains.end(), g_chainsMore.begin(), g_chainsMore.end());
				W.squirts.FillChains(g_chainsMore);
				g_chains.insert(g_chains.end(), g_chainsMore.begin(), g_chainsMore.end());
				if (w > 0) {
					W.white.FillChains(g_chainsMore, true);
					g_chains.insert(g_chains.end(), g_chainsMore.begin(), g_chainsMore.end());
				}
			}
			others.clear();
			for (int w = 0; w < kWho; ++w) {
				others.insert(others.end(), wcaps[w].begin(), wcaps[w].end());
			}
			for (auto& c : g_chains) {
				c.pad[0] = SunAt(others, cenv, c.center);   // (every woman's body shades it; the sun as the player's env has it)
			}
			g_chainLast = static_cast<int>(g_chains.size());
			if (!g_chains.empty()) {
				// (his spurts and her squirt; 12-20: per woman, and her partners' white strands. One buffer: drawn at once)
				constexpr UINT kChains = wet::Strands::kMax * kWho + wet::Spurts::kMaxChains * 2 * kWho;
				if (!g_chainBuf) {
					D3D11_BUFFER_DESC bd{};
					bd.ByteWidth = sizeof(wet::StrandChain) * kChains;
					bd.Usage = D3D11_USAGE_DYNAMIC;
					bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
					bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
					bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
					bd.StructureByteStride = sizeof(wet::StrandChain);
					if (SUCCEEDED(g_gfx.dev->CreateBuffer(&bd, nullptr, &g_chainBuf))) {
						D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
						sd.Format = DXGI_FORMAT_UNKNOWN;
						sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
						sd.Buffer.NumElements = kChains;
						g_gfx.dev->CreateShaderResourceView(g_chainBuf.Get(), &sd, &g_chainSrv);
					}
				}
				const UINT nc = std::min<UINT>(static_cast<UINT>(g_chains.size()), kChains);
				D3D11_MAPPED_SUBRESOURCE mc{};
				const float clook[4]{ g_fallGlint, 1.0f, 1.0f, 1.0f };
				// (z: how much of the lit scene round it lights it, over the lit scene)
				const float clook2[4]{ 1.0f, g_climaxDebug.load() > 0 ? 1.0f : 0.0f, 1.3f, 0.0f };
				if (g_chainPendFrame != 0) {
					g_chainFwdMiss = g_chainFwdOk == g_chainPendFrame ? 0 : g_chainFwdMiss + 1;   // (30 in a row: back into the G-buffer)
				}
				const bool fwd = g_swStrandFwd.load() && g_chainFwdShader.ps && g_strandFwdShader.ps && g_strandFwdSeen != 0 && frame - g_strandFwdSeen <= 3 &&
				                 g_chainFwdMiss < 30 && g_climaxDebug.load() < 2;   // (climaxDebug 2: the G-buffer, to compare)
				if (g_chainSrv && SUCCEEDED(a_ctx->Map(g_chainBuf.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mc))) {
					std::memcpy(mc.pData, g_chains.data(), nc * sizeof(wet::StrandChain));
					a_ctx->Unmap(g_chainBuf.Get(), 0);
					if (fwd && UploadFallCB(a_ctx, g_chainCB.Get(), g_strandOrigin, dt, clook, clook2) && CopyLight(a_ctx)) {
						{
							ID3D11RenderTargetView* gb[8]{};
							a_ctx->OMGetRenderTargets(8, gb, nullptr);
							if (gb[6] && gb[0]) {
								g_maskRTV = gb[6];
								g_maskFrame = frame;
							}
							for (auto* r : gb) {
								if (r) {
									r->Release();
								}
							}
						}
						if (auto ss = RE::BSGraphics::RendererShadowState::GetSingleton()) {
							const auto cam = CamOf(ss);
							std::memcpy(g_strandPendCam, &cam.viewProjMat, sizeof(g_strandPendCam));
							g_chainPending = true;
							g_chainPendN = nc;
							g_chainPendFrame = frame;
							++g_chainDraws;
						}
					} else if (UploadFallCB(a_ctx, g_chainCB.Get(), g_strandOrigin, dt, clook, clook2)) {
						SavedDepth cdepth = OwnDepth(a_ctx);
						IntoGBuffer(a_ctx, g_chainShader, g_chainCB.Get(), [&]() {
							ID3D11ShaderResourceView* psOld = nullptr;
							a_ctx->PSGetShaderResources(0, 1, &psOld);
							ID3D11ShaderResourceView* srv = g_chainSrv.Get();
							a_ctx->VSSetShaderResources(0, 1, &srv);
							a_ctx->PSSetShaderResources(0, 1, &srv);
							DrawFallCB(a_ctx, g_chainCB.Get(), 6 * nc);
							a_ctx->PSSetShaderResources(0, 1, &psOld);
							if (psOld) {
								psOld->Release();
							}
						});
						RestoreDepth(a_ctx, cdepth);
						++g_chainDraws;
					}
				}
			}
		}
		g_strands.Fill(g_strandDraw, false, true);   // (the clear slick as before; the white ones were drawn above)
		if (have) {
			const auto p = env.bone.node->world * (env.bone.skinToBone * RE::NiPoint3(env.point[0], env.point[1], env.point[2]));
			g_strandDbgAnchor[0] = p.x;
			g_strandDbgAnchor[1] = p.y;
			g_strandDbgAnchor[2] = p.z;
		}
		if (g_strandDraw.empty() || !g_strandHaveOrigin) {
			return;
		}
		// the first drop: where it is and where it lands on the screen (as the vertex shader puts it: relative to the camera's posAdjust)
		g_strandDbgHaveDrop = false;
		for (const auto& d : g_strandDraw) {
			if (d.kind < 0.5f) {
				continue;
			}
			g_strandDbgDrop[0] = d.b[0] + g_strandOrigin[0];
			g_strandDbgDrop[1] = d.b[1] + g_strandOrigin[1];
			g_strandDbgDrop[2] = d.b[2] + g_strandOrigin[2];
			if (auto ss = RE::BSGraphics::RendererShadowState::GetSingleton()) {
				const auto  cam = CamOf(ss);
				const auto  pa = PosAdjustOf(ss);
				float       m[16];
				std::memcpy(m, &cam.viewProjMat, sizeof(m));
				const float v[4]{ g_strandDbgDrop[0] - pa.x, g_strandDbgDrop[1] - pa.y, g_strandDbgDrop[2] - pa.z, 1.0f };
				float       c[4]{};
				for (int r = 0; r < 4; ++r) {
					for (int k = 0; k < 4; ++k) {
						c[r] += v[k] * m[k * 4 + r];   // (row vector x matrix, as the game keeps it)
					}
				}
				const float w = std::fabs(c[3]) > 1e-6f ? c[3] : 1e-6f;
				g_strandDbgNdc[0] = c[0] / w;
				g_strandDbgNdc[1] = c[1] / w;
				g_strandDbgNdc[2] = c[2] / w;
				g_strandDbgNdc[3] = c[3];
			}
			g_strandDbgHaveDrop = true;
			break;
		}
		{
			ID3D11DepthStencilState* ds = nullptr;
			UINT                     ref = 0;
			a_ctx->OMGetDepthStencilState(&ds, &ref);
			g_strandDbgHaveDepth = ds != nullptr;
			if (ds) {
				ds->GetDesc(&g_strandDbgDepth);
				ds->Release();
			}
		}
		// the test control file's strandBig: thicker, to find them
		if (env.big > 1.0f) {
			for (auto& d : g_strandDraw) {
				if (d.kind < 0.5f) {
					d.ra *= env.big;
				}
				d.rb *= env.big;
			}
		}
		constexpr UINT kSlots = wet::Strands::kMaxDraw;
		if (!g_strandBuf) {
			D3D11_BUFFER_DESC bd{};
			bd.ByteWidth = sizeof(wet::StrandDraw) * kSlots;
			bd.Usage = D3D11_USAGE_DYNAMIC;
			bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
			bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
			bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
			bd.StructureByteStride = sizeof(wet::StrandDraw);
			if (SUCCEEDED(g_gfx.dev->CreateBuffer(&bd, nullptr, &g_strandBuf))) {
				D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
				sd.Format = DXGI_FORMAT_UNKNOWN;
				sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
				sd.Buffer.NumElements = kSlots;
				g_gfx.dev->CreateShaderResourceView(g_strandBuf.Get(), &sd, &g_strandSrv);
			}
		}
		if (!g_strandSrv) {
			return;
		}
		const UINT n = std::min<UINT>(static_cast<UINT>(g_strandDraw.size()), kSlots);
		D3D11_MAPPED_SUBRESOURCE m{};
		if (FAILED(a_ctx->Map(g_strandBuf.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
			return;
		}
		std::memcpy(m.pData, g_strandDraw.data(), n * sizeof(wet::StrandDraw));
		a_ctx->Unmap(g_strandBuf.Get(), 0);
		const float look[4]{ g_fallGlint, 0.35f, 1.0f, 1.0f };
		const float look2[4]{ 0.05f, g_swStrandFwdDbg.load() ? 1.0f : 0.0f, g_swStrandRefract.load(), g_swStrandShine.load() };
		if (!UploadFallCB(a_ctx, g_strandCB.Get(), g_strandOrigin, dt, look, look2)) {
			return;
		}
		// over the lit scene (DrawStrandsBlended, later this frame), when its hook has been seen lately: this skin draw's light (b2)
		// is copied for it
		if (g_strandPendFrame != 0) {
			g_strandFwdMiss = g_strandFwdOk == g_strandPendFrame ? 0 : g_strandFwdMiss + 1;   // (30 in a row: back into the G-buffer)
		}
		if (g_swStrandFwd.load() && g_strandFwdShader.ps && g_strandFwdSeen != 0 && frame - g_strandFwdSeen <= 3 && g_strandFwdMiss < 30) {
			if (CopyLight(a_ctx)) {
				if (auto ss = RE::BSGraphics::RendererShadowState::GetSingleton()) {
					const auto cam = CamOf(ss);
					std::memcpy(g_strandPendCam, &cam.viewProjMat, sizeof(g_strandPendCam));
					g_strandPending = true;
					g_strandPendN = n;
					g_strandPendFrame = frame;
					++g_strandDraws;
					return;
				}
			}
		}
		SavedDepth depth;
		if (g_swStrandDepth.load()) {
			depth = OwnDepth(a_ctx);
		}
		IntoGBuffer(a_ctx, g_strandShader, g_strandCB.Get(), [&]() {
			ID3D11ShaderResourceView* srv = g_strandSrv.Get();
			a_ctx->VSSetShaderResources(0, 1, &srv);
			DrawFallCB(a_ctx, g_strandCB.Get(), 6 * n);
		});
		RestoreDepth(a_ctx, depth);
		++g_strandDraws;
	}

	void DrawStrandsBlended(ID3D11DeviceContext* a_ctx)
	{
		auto gs = RE::BSGraphics::State::GetSingleton();
		auto ss = RE::BSGraphics::RendererShadowState::GetSingleton();
		auto renderer = RE::BSGraphics::Renderer::GetSingleton();
		if (!a_ctx || !gs || !ss || !renderer || !g_strandFwdShader.ps || g_ready.load(std::memory_order_acquire) == 1) {
			return;
		}
		++g_strandFwdCalls;
		const std::uint32_t frame = gs->GetFrameCount();
		g_strandFwdSeen = frame ? frame : 1;   // the hook is alive: DrawStrands leaves the draw to this
		if (frame - g_probeLogBlend >= 600) {   // (test 96 probe) what is bound here, before ours
			g_probeLogBlend = frame;
			ProbeLog(a_ctx, "the pass over the lit scene");
		}
		// what DrawStrands left for this frame: the strands of slick, the white liquid's bodies (an older frame's is dropped)
		if (g_strandPending && g_strandPendFrame != frame) {
			g_strandPending = false;
		}
		if (g_chainPending && g_chainPendFrame != frame) {
			g_chainPending = false;
		}
		if (g_beadPending && g_beadPendFrame != frame) {
			g_beadPending = false;
		}
		if (g_fallPending && g_fallPendFrame != frame) {
			g_fallPending = false;
		}
		if (!g_strandPending && !g_chainPending && !g_beadPending && !g_fallPending) {
			return;
		}
		// another pass (a reflection, a cubemap) is passed over: the world's own comes too
		const auto cam = CamOf(ss);
		const bool camStrand = (g_strandPending || g_chainPending) && std::memcmp(g_strandPendCam, &cam.viewProjMat, sizeof(g_strandPendCam)) == 0;
		const bool camBead = g_beadPending && std::memcmp(g_beadPendCam, &cam.viewProjMat, sizeof(g_beadPendCam)) == 0;
		const bool camFall = g_fallPending && std::memcmp(g_fallPendCam, &cam.viewProjMat, sizeof(g_fallPendCam)) == 0;
		if (!camStrand && !camBead && !camFall) {
			return;
		}
		const bool strands = camStrand && g_strandPending && g_strandSrv && g_strandPendN > 0;
		const bool chains = camStrand && g_chainPending && g_chainSrv && g_chainCB && g_chainFwdShader.ps && g_chainPendN > 0;
		const bool beads = camBead && g_beadFwdShader.vs && g_beadFwdShader.ps && g_fallCB;
		const bool falls = camFall && g_fallFwdShader.vs && g_fallFwdShader.ps && g_fallCB;
		if (camStrand) {
			g_strandPending = false;
			g_chainPending = false;
		}
		if (camBead) {
			g_beadPending = false;
		}
		if (camFall) {
			g_fallPending = false;
		}
		auto& mainRT = renderer->GetRuntimeData().renderTargets[RE::RENDER_TARGETS::kMAIN];
		auto& depth = renderer->GetDepthStencilData().depthStencils[RE::RENDER_TARGETS_DEPTHSTENCIL::kMAIN];
		auto  rtvMain = reinterpret_cast<ID3D11RenderTargetView*>(mainRT.RTV);
		auto  dsvRO = reinterpret_cast<ID3D11DepthStencilView*>(depth.readOnlyViews[0]);
		if (!rtvMain || !dsvRO || (!strands && !chains && !beads && !falls)) {
			g_strandFwdDiag = !rtvMain ? "no main target" : (!dsvRO ? "no read-only depth" : "nothing to draw");
			return;
		}
		// a copy of the lit scene for the strands to bend (test 40; without it they are drawn in a plain colour, so they show), and for
		// the white liquid to take the light round it from
		auto mainTex = reinterpret_cast<ID3D11Texture2D*>(mainRT.texture);
		if (mainTex) {
			D3D11_TEXTURE2D_DESC td{};
			mainTex->GetDesc(&td);
			if (!g_sceneCopy || td.Width != g_sceneCopyDesc.Width || td.Height != g_sceneCopyDesc.Height || td.Format != g_sceneCopyDesc.Format ||
				td.MipLevels != g_sceneCopyDesc.MipLevels || td.ArraySize != g_sceneCopyDesc.ArraySize || td.SampleDesc.Count != g_sceneCopyDesc.SampleDesc.Count) {
				g_sceneCopy.Reset();
				g_sceneCopySrv.Reset();
				g_sceneCopyDesc = td;
				D3D11_TEXTURE2D_DESC c = td;
				c.Usage = D3D11_USAGE_DEFAULT;
				c.BindFlags = D3D11_BIND_SHADER_RESOURCE;
				c.CPUAccessFlags = 0;
				c.MiscFlags = 0;
				if (td.SampleDesc.Count == 1 && SUCCEEDED(g_gfx.dev->CreateTexture2D(&c, nullptr, &g_sceneCopy))) {
					D3D11_RENDER_TARGET_VIEW_DESC rd{};
					rtvMain->GetDesc(&rd);
					D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
					sd.Format = rd.Format;   // (the texture may be typeless; the view says how it is read)
					sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
					sd.Texture2D.MostDetailedMip = 0;
					sd.Texture2D.MipLevels = 1;
					if (FAILED(g_gfx.dev->CreateShaderResourceView(g_sceneCopy.Get(), &sd, &g_sceneCopySrv))) {
						g_sceneCopy.Reset();
					}
				}
				g_sceneCopyDiag = g_sceneCopySrv ? std::format("scene copy {} x {} format {}", td.Width, td.Height, static_cast<int>(td.Format)) :
				                                   std::format("no scene copy ({} x {} format {} samples {})", td.Width, td.Height, static_cast<int>(td.Format), td.SampleDesc.Count);
			}
			if (g_sceneCopy) {
				a_ctx->CopyResource(g_sceneCopy.Get(), mainTex);
			}
		} else {
			g_sceneCopyDiag = "no main texture";
		}
		ID3D11RenderTargetView*   rtv[8]{};
		ID3D11DepthStencilView*   dsv = nullptr;
		ID3D11InputLayout*        il = nullptr;
		D3D11_PRIMITIVE_TOPOLOGY  topo{};
		ID3D11VertexShader*       vs = nullptr;
		ID3D11PixelShader*        ps = nullptr;
		ID3D11GeometryShader*     gsh = nullptr;
		ID3D11HullShader*         hs = nullptr;
		ID3D11DomainShader*       dsh = nullptr;
		ID3D11ShaderResourceView* vsSrv = nullptr;
		ID3D11ShaderResourceView* psSrv0 = nullptr;
		ID3D11ShaderResourceView* psSrv1 = nullptr;
		ID3D11Buffer*             vsCb = nullptr;
		ID3D11Buffer*             psCb = nullptr;
		ID3D11Buffer*             psCb2 = nullptr;
		ID3D11RasterizerState*    rs = nullptr;
		ID3D11BlendState*         blend = nullptr;
		float                     blendFactor[4]{};
		UINT                      sampleMask = 0;
		ID3D11DepthStencilState*  dss = nullptr;
		UINT                      stencilRef = 0;
		a_ctx->PSGetShaderResources(0, 1, &psSrv0);
		a_ctx->PSGetShaderResources(1, 1, &psSrv1);
		a_ctx->OMGetRenderTargets(8, rtv, &dsv);
		a_ctx->IAGetInputLayout(&il);
		a_ctx->IAGetPrimitiveTopology(&topo);
		a_ctx->VSGetShader(&vs, nullptr, nullptr);
		a_ctx->PSGetShader(&ps, nullptr, nullptr);
		a_ctx->GSGetShader(&gsh, nullptr, nullptr);
		a_ctx->HSGetShader(&hs, nullptr, nullptr);
		a_ctx->DSGetShader(&dsh, nullptr, nullptr);
		a_ctx->VSGetShaderResources(0, 1, &vsSrv);
		ID3D11ShaderResourceView* vsSrv13[3]{};   // (the beads read t0..t3)
		a_ctx->VSGetShaderResources(1, 3, vsSrv13);
		a_ctx->VSGetConstantBuffers(10, 1, &vsCb);
		a_ctx->PSGetConstantBuffers(10, 1, &psCb);
		a_ctx->PSGetConstantBuffers(2, 1, &psCb2);
		a_ctx->RSGetState(&rs);
		a_ctx->OMGetBlendState(&blend, blendFactor, &sampleMask);
		a_ctx->OMGetDepthStencilState(&dss, &stencilRef);

		a_ctx->OMSetRenderTargets(1, &rtvMain, dsvRO);
		a_ctx->IASetInputLayout(nullptr);
		a_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		a_ctx->GSSetShader(nullptr, nullptr, 0);
		a_ctx->HSSetShader(nullptr, nullptr, 0);
		a_ctx->DSSetShader(nullptr, nullptr, 0);
		a_ctx->PSSetConstantBuffers(2, 1, g_strandB2.GetAddressOf());
		{
			ID3D11ShaderResourceView* scene = g_sceneCopySrv.Get();
			a_ctx->PSSetShaderResources(1, 1, &scene);
		}
		a_ctx->RSSetState(g_fallRS.Get());
		a_ctx->OMSetBlendState(g_strandBlend.Get(), nullptr, 0xffffffff);
		a_ctx->OMSetDepthStencilState(g_strandFwdDS.Get(), 0);
		if (beads) {
			// (test 85) the beads on the skin first, on the lit skin: opaque, their own depth tested against the scene's
			a_ctx->VSSetShader(g_beadFwdShader.vs.Get(), nullptr, 0);
			a_ctx->PSSetShader(g_beadFwdShader.ps.Get(), nullptr, 0);
			// (test 96 probe) the game's shadow and lights kept from her skin draw (t4, t5, b3; b3 put back below)
			ID3D11Buffer* oldB3 = nullptr;
			a_ctx->PSGetConstantBuffers(3, 1, &oldB3);
			// (12-10 review) the game's own PS t4..t6 (its environment map and mask among them), put back after the beads
			ID3D11ShaderResourceView* oldPs46[3]{};
			a_ctx->PSGetShaderResources(4, 3, oldPs46);
			ID3D11ShaderResourceView* oldVs47[4]{};   // (12-10 review) VSBead reads t4 (the shadow mask) and t7 (the cloth's cover)
			a_ctx->VSGetShaderResources(4, 4, oldVs47);
			// (test 100) mark the lights in use this frame (CSLightUsed: every cluster's list), so the beads skip the stale ones
			g_probeHave &= ~16u;
			if (g_realLight >= 1.5f && (g_probeHave & 8) && g_lightUsedCS && g_probeLights && g_probeList && g_probeGrid) {
				UINT nLights = 0, nGrid = 0;
				auto countOf = [](ID3D11ShaderResourceView* v, UINT stride) -> UINT {
					ComPtr<ID3D11Resource> r;
					ComPtr<ID3D11Buffer>   b;
					v->GetResource(&r);
					if (!r || FAILED(r.As(&b))) {
						return 0;
					}
					D3D11_BUFFER_DESC bd{};
					b->GetDesc(&bd);
					return bd.ByteWidth / stride;
				};
				nLights = countOf(g_probeLights.Get(), IsVR() ? 96 : 80);
				nGrid = countOf(g_probeGrid.Get(), 16);
				if (nLights > 0 && nLights != g_lightUsedN) {
					g_lightUsedBuf.Reset();
					g_lightUsedUav.Reset();
					g_lightUsedSrv.Reset();
					g_lightUsedN = 0;
					D3D11_BUFFER_DESC c{};
					c.ByteWidth = (1 + 2 * nLights) * 4;   // (12-10 review) [0] how many in use, [1..n] which, [n+1..2n] the marks
					c.Usage = D3D11_USAGE_DEFAULT;
					c.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
					c.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
					c.StructureByteStride = 4;
					if (SUCCEEDED(g_gfx.dev->CreateBuffer(&c, nullptr, &g_lightUsedBuf)) &&
						SUCCEEDED(g_gfx.dev->CreateUnorderedAccessView(g_lightUsedBuf.Get(), nullptr, &g_lightUsedUav)) &&
						SUCCEEDED(g_gfx.dev->CreateShaderResourceView(g_lightUsedBuf.Get(), nullptr, &g_lightUsedSrv))) {
						g_lightUsedN = nLights;
					} else {
						g_lightUsedBuf.Reset();
						g_lightUsedUav.Reset();
						g_lightUsedSrv.Reset();
					}
				}
				if (g_lightUsedN > 0 && nGrid > 0) {
					ID3D11ComputeShader*       oldCs = nullptr;
					ID3D11ShaderResourceView*  oldCsSrv[2]{};
					ID3D11UnorderedAccessView* oldCsUav = nullptr;
					a_ctx->CSGetShader(&oldCs, nullptr, nullptr);
					a_ctx->CSGetShaderResources(0, 2, oldCsSrv);
					a_ctx->CSGetUnorderedAccessViews(0, 1, &oldCsUav);
					const UINT zero[4]{};
					a_ctx->ClearUnorderedAccessViewUint(g_lightUsedUav.Get(), zero);
					ID3D11ShaderResourceView* in[2]{ g_probeList.Get(), g_probeGrid.Get() };
					a_ctx->CSSetShaderResources(0, 2, in);
					a_ctx->CSSetUnorderedAccessViews(0, 1, g_lightUsedUav.GetAddressOf(), nullptr);
					a_ctx->CSSetShader(g_lightUsedCS.Get(), nullptr, 0);
					a_ctx->Dispatch((nGrid + 63) / 64, 1, 1);
					ID3D11UnorderedAccessView* noUav = nullptr;
					a_ctx->CSSetUnorderedAccessViews(0, 1, &noUav, nullptr);
					a_ctx->CSSetShader(oldCs, nullptr, 0);
					a_ctx->CSSetShaderResources(0, 2, oldCsSrv);
					a_ctx->CSSetUnorderedAccessViews(0, 1, &oldCsUav, nullptr);
					for (auto* v : oldCsSrv) {
						if (v) {
							v->Release();
						}
					}
					if (oldCs) {
						oldCs->Release();
					}
					if (oldCsUav) {
						oldCsUav->Release();
					}
					g_probeHave |= 16;
				}
				if (auto gs = RE::BSGraphics::State::GetSingleton()) {
					const std::uint32_t frame = gs->GetFrameCount();
					if (frame - g_lightUsedLog >= 600) {
						g_lightUsedLog = frame;
						Log("beads: the lights in use marked over {} clusters of {} lights ({})", nGrid, nLights, (g_probeHave & 16) ? "read" : "not read");
					}
				}
			}
			{
				ID3D11ShaderResourceView* probe[3]{ (g_probeHave & 1) ? g_probeShadowSrv.Get() : nullptr, (g_probeHave & 2) ? g_probeLights.Get() : nullptr,
					(g_probeHave & 16) ? g_lightUsedSrv.Get() : nullptr };
				a_ctx->PSSetShaderResources(4, 3, probe);
				a_ctx->VSSetShaderResources(4, 1, probe);   // (12-10 review) the sun's shadow read once a bead
				if (g_probeHave & 4) {
					a_ctx->PSSetConstantBuffers(3, 1, g_probeB3.GetAddressOf());
				}
			}
			a_ctx->VSSetConstantBuffers(10, 1, g_fallCB.GetAddressOf());
			a_ctx->PSSetConstantBuffers(10, 1, g_fallCB.GetAddressOf());
			const float look[4]{ g_fallGlint, 0.35f, g_beadMirror, 1.0f };   // (z: the beads' mirror, test 90 N1)
			for (auto& W : g_who) {
				if (!W.rig || W.steps == 0 || !W.beads) {
					continue;
				}
				const float look2[4]{ 0.05f, 0.0f, std::clamp(W.beadBend, 0.0f, 4.0f), 0.0f };
				for (int ai = 0; ai < kAtlases; ++ai) {
					if (!W.rig->has[ai] || (ai == 2 && !W.headOn)) {
						continue;
					}
					auto& wa = W.water[ai];
					ID3D11ShaderResourceView* srv[4]{ wa.DropsSrv(), wa.PosSrv(), wa.NrmSrv(), wa.VelSrv() };
					if (!srv[0] || !srv[1] || !srv[2] || !srv[3]) {
						continue;
					}
					const float bead[4]{ wa.texelWorld, static_cast<float>(wa.Size()), W.beadMin, std::clamp(W.beadHeight, 0.15f, 1.0f) };
					if (!UploadFallCB(a_ctx, g_fallCB.Get(), W.origin, W.stepDt, look, look2, bead, W.skin)) {
						continue;
					}
					a_ctx->VSSetShaderResources(0, 4, srv);
					ID3D11ShaderResourceView* du = wa.DuSrv();
					a_ctx->VSSetShaderResources(7, 1, &du);
					DrawFallCB(a_ctx, g_fallCB.Get(), 6 * ws::Fluid::kDrops);
					++g_beadDraws;
					++g_beadFwdDraws;
				}
			}
			ID3D11ShaderResourceView* none[4]{};
			a_ctx->VSSetShaderResources(0, 4, none);
			a_ctx->PSSetShaderResources(4, 3, oldPs46);
			for (auto* v : oldPs46) {
				if (v) {
					v->Release();
				}
			}
			a_ctx->VSSetShaderResources(4, 4, oldVs47);
			for (auto* v : oldVs47) {
				if (v) {
					v->Release();
				}
			}
			a_ctx->PSSetConstantBuffers(3, 1, &oldB3);
			if (oldB3) {
				oldB3->Release();
			}
		}
		if (falls) {
			// (after test 86) the falling drops: clear, the lit scene read through them; tested against the scene's depth
			a_ctx->VSSetShader(g_fallFwdShader.vs.Get(), nullptr, 0);
			a_ctx->PSSetShader(g_fallFwdShader.ps.Get(), nullptr, 0);
			a_ctx->VSSetConstantBuffers(10, 1, g_fallCB.GetAddressOf());
			a_ctx->PSSetConstantBuffers(10, 1, g_fallCB.GetAddressOf());
			const float look[4]{ g_fallGlint, 0.35f, 1.0f, g_fallSize };
			const float look2[4]{ 0.05f, g_swStrandFwdDbg.load() ? 1.0f : 0.0f, 1.0f, 1.0f };
			for (auto& W : g_who) {
				if (!W.rig || W.steps == 0 || !UploadFallCB(a_ctx, g_fallCB.Get(), W.origin, W.stepDt, look, look2)) {
					continue;
				}
				for (int ai = 0; ai < kAtlases; ++ai) {
					if (!W.rig->has[ai] || (ai == 2 && !W.headOn)) {
						continue;
					}
					ID3D11ShaderResourceView* fallSrv = W.water[ai].Falls();
					if (!fallSrv) {
						continue;
					}
					a_ctx->VSSetShaderResources(0, 1, &fallSrv);
					DrawFallCB(a_ctx, g_fallCB.Get(), 6 * ws::Fluid::kFalls);
				}
				++g_fallFwdDraws;
			}
			ID3D11ShaderResourceView* none1[1]{};
			a_ctx->VSSetShaderResources(0, 1, none1);
		}
		if (chains) {
			// the white liquid first: opaque, so the clear strands in front of it bend it
			a_ctx->VSSetShader(g_chainFwdShader.vs.Get(), nullptr, 0);
			a_ctx->PSSetShader(g_chainFwdShader.ps.Get(), nullptr, 0);
			a_ctx->VSSetConstantBuffers(10, 1, g_chainCB.GetAddressOf());
			a_ctx->PSSetConstantBuffers(10, 1, g_chainCB.GetAddressOf());
			a_ctx->VSSetShaderResources(0, 1, g_chainSrv.GetAddressOf());
			a_ctx->PSSetShaderResources(0, 1, g_chainSrv.GetAddressOf());
			const bool mask = g_maskRTV && g_chainBlend && g_maskFrame == frame;
			if (mask) {
				ID3D11RenderTargetView* two[2]{ rtvMain, g_maskRTV.Get() };
				a_ctx->OMSetRenderTargets(2, two, dsvRO);
				a_ctx->OMSetBlendState(g_chainBlend.Get(), nullptr, 0xffffffff);
				++g_maskDraws;
			}
			DrawFallCB(a_ctx, g_chainCB.Get(), 6 * g_chainPendN);
			if (mask) {
				a_ctx->OMSetRenderTargets(1, &rtvMain, dsvRO);
				a_ctx->OMSetBlendState(g_strandBlend.Get(), nullptr, 0xffffffff);
			}
			++g_chainFwdDraws;
			g_chainFwdOk = frame;
		}
		if (strands) {
			a_ctx->VSSetShader(g_strandFwdShader.vs.Get(), nullptr, 0);
			a_ctx->PSSetShader(g_strandFwdShader.ps.Get(), nullptr, 0);
			a_ctx->VSSetConstantBuffers(10, 1, g_strandCB.GetAddressOf());
			a_ctx->PSSetConstantBuffers(10, 1, g_strandCB.GetAddressOf());
			a_ctx->VSSetShaderResources(0, 1, g_strandSrv.GetAddressOf());
			DrawFallCB(a_ctx, g_strandCB.Get(), 6 * g_strandPendN);
			++g_strandFwdDraws;
			g_strandFwdOk = frame;
		}
		g_strandFwdDiag = std::format("drawn over the lit scene{}{}{}{}, {}{}", strands ? " (strands)" : "", chains ? " (white liquid)" : "", beads ? " (beads)" : "", falls ? " (falls)" : "", g_sceneCopyDiag,
			g_swStrandFwdDbg.load() ? ", in a plain colour (test)" : "");
		a_ctx->PSSetShaderResources(0, 1, &psSrv0);
		a_ctx->PSSetShaderResources(1, 1, &psSrv1);

		a_ctx->OMSetRenderTargets(8, rtv, dsv);
		a_ctx->OMSetDepthStencilState(dss, stencilRef);
		a_ctx->OMSetBlendState(blend, blendFactor, sampleMask);
		a_ctx->RSSetState(rs);
		a_ctx->PSSetConstantBuffers(2, 1, &psCb2);
		a_ctx->PSSetConstantBuffers(10, 1, &psCb);
		a_ctx->VSSetConstantBuffers(10, 1, &vsCb);
		a_ctx->VSSetShaderResources(0, 1, &vsSrv);
		a_ctx->VSSetShaderResources(1, 3, vsSrv13);
		a_ctx->DSSetShader(dsh, nullptr, 0);
		a_ctx->HSSetShader(hs, nullptr, 0);
		a_ctx->GSSetShader(gsh, nullptr, 0);
		a_ctx->PSSetShader(ps, nullptr, 0);
		a_ctx->VSSetShader(vs, nullptr, 0);
		a_ctx->IASetPrimitiveTopology(topo);
		a_ctx->IASetInputLayout(il);
		for (IUnknown* p : std::initializer_list<IUnknown*>{ rtv[0], rtv[1], rtv[2], rtv[3], rtv[4], rtv[5], rtv[6], rtv[7], dsv, il, vs, ps, gsh, hs, dsh, vsSrv, vsSrv13[0], vsSrv13[1],
				 vsSrv13[2], psSrv0, psSrv1, vsCb, psCb, psCb2, rs, blend, dss }) {
			if (p) {
				p->Release();
			}
		}
	}

	void SetFallFwd(int a_on) { g_swFallFwd.store(a_on); }
	void SetFluidDiag(int a_on) { g_swFluidDiag.store(a_on); }
	void SetFluidStats(int a_on) { g_swFluidStats.store(a_on); }

	void SetTestSwitches(int a_strandFwd, int a_fallDepth, int a_strandDepth, int a_strandFwdDbg, float a_strandRefract, float a_strandShine)
	{
		g_swStrandFwd.store(a_strandFwd);
		g_swFallDepth.store(a_fallDepth);
		g_swStrandDepth.store(a_strandDepth);
		g_swStrandFwdDbg.store(a_strandFwdDbg);
		g_swStrandRefract.store(a_strandRefract);
		g_swStrandShine.store(a_strandShine);
	}

	std::string StrandStatus()
	{
		std::string s = std::format("strands: {} hanging, {} falling, {} snapped so far, drawn {} times{}", g_strands.Hanging(), g_strands.Falling(), g_strands.Snapped(), g_strandDraws,
			g_strandShader.vs ? "" : " (no drawing)");
		if (g_strandDraws > 0) {
			s += std::format("\n    strand draw: anchor {:.0f} {:.0f} {:.0f}", g_strandDbgAnchor[0], g_strandDbgAnchor[1], g_strandDbgAnchor[2]);
			if (g_strandDbgHaveDrop) {
				s += std::format(", first drop {:.0f} {:.0f} {:.0f} -> screen {:.2f} {:.2f} depth {:.4f} w {:.1f}", g_strandDbgDrop[0], g_strandDbgDrop[1], g_strandDbgDrop[2],
					g_strandDbgNdc[0], g_strandDbgNdc[1], g_strandDbgNdc[2], g_strandDbgNdc[3]);
			}
			if (g_strandDbgHaveDepth) {
				s += std::format(", depth test {} func {} write {}", g_strandDbgDepth.DepthEnable ? "on" : "off", static_cast<int>(g_strandDbgDepth.DepthFunc),
					g_strandDbgDepth.DepthWriteMask == D3D11_DEPTH_WRITE_MASK_ALL ? "on" : "off");
			} else {
				s += ", depth state: none bound";
			}
			s += std::format("  | blended: {} (hook called {}, drawn {}, {}), own depth test: strands {} falls {}, bend {:.2f} shine {:.2f}", !g_strandFwdShader.ps ? "no shader" : (g_swStrandFwd.load() ? (g_strandFwdMiss >= 30 ? "gave up" : "on") : "off"),
				g_strandFwdCalls, g_strandFwdDraws, g_strandFwdDiag, g_swStrandDepth.load() ? "on" : "off", g_swFallDepth.load() ? "on" : "off", g_swStrandRefract.load(),
				g_swStrandShine.load());
		}
		return s;
	}

	void SteamSet(const SteamEnv& a_env)
	{
		std::scoped_lock l(g_steamLock);
		g_steamEnv = a_env;
	}

	void SteamPuff(const float a_at[3], const float a_dir[3], float a_strength)
	{
		std::scoped_lock l(g_steamLock);
		if (g_steamQueue.size() < 64) {
			SteamCmd c;
			std::memcpy(c.at, a_at, sizeof(c.at));
			std::memcpy(c.dir, a_dir, sizeof(c.dir));
			c.strength = a_strength;
			g_steamQueue.push_back(c);
		}
	}

	void SteamClump(const float a_at[3], const float a_out[3], float a_strength)
	{
		std::scoped_lock l(g_steamLock);
		if (g_steamQueue.size() < 64) {
			SteamCmd c;
			c.clump = true;
			std::memcpy(c.at, a_at, sizeof(c.at));
			std::memcpy(c.dir, a_out, sizeof(c.dir));
			c.strength = a_strength;
			g_steamQueue.push_back(c);
		}
	}

	std::string SteamStatus()
	{
		if (!g_steamShader.vs) {
			return g_ready.load() == 2 ? "steam: no drawing" : "steam: not started";
		}
		std::string s = std::format("steam: {} particles, {} puffs, {} lumps, drawn {} times", g_steamAlive, g_steamPuffs, g_steamClumps, g_steamDraws);
		{
			std::scoped_lock l(g_steamDiagLock);
			s += std::format("  | on screen {}  gpu ({} draws): rasterised {}, pixel shader {}, passed depth {}  | {}", g_steamOnScreen, g_steamMeasured,
				g_steamPrims, g_steamPs, g_steamPassed, g_steamDiag);
			s += std::format("\n    steam blended: {} (hook called {}, drawn {}, other passes {}; the light copy {} bytes; depth A {:.5f} B {:.3f}, 100 ahead: w {:.1f} depth {:.5f})  | {}", !g_steamFwdShader.ps ? "no shader" : (g_steamFwdMiss >= 30 ? "gave up (not drawn 30 frames in a row), the stipple instead" : "ready"),
				g_steamFwdCalls, g_steamFwdDraws, g_steamFwdOther, g_steamB2Size, g_steamDepthAB[0], g_steamDepthAB[1], g_steamDepthAB[2], g_steamDepthAB[3], g_steamFwdDiag);
			s += "\n    steam shadow: " + g_steamShadowDiag;
			if (!g_steamWhere.empty()) {
				s += "\n    steam where: " + g_steamWhere;
			}
			g_steamPrims = g_steamPs = g_steamPassed = g_steamMeasured = 0;
		}
		g_steamDraws = 0;
		g_steamFwdCalls = g_steamFwdDraws = g_steamFwdOther = 0;
		return s;
	}

	void DrawSteam(ID3D11DeviceContext* a_ctx)
	{
		if (!g_steamShader.vs || !g_steamShader.ps || !g_steamSrv || !g_steamCB || !a_ctx || g_ready.load(std::memory_order_acquire) != 2) {
			return;
		}
		auto gs = RE::BSGraphics::State::GetSingleton();
		auto ss = RE::BSGraphics::RendererShadowState::GetSingleton();
		if (!gs || !ss) {
			return;
		}
		const std::uint32_t frame = gs->GetFrameCount();
		if (frame == g_steamFrame) {
			return;
		}
		{
			ID3D11RenderTargetView* rtv[8]{};
			ID3D11DepthStencilView* dsv = nullptr;
			a_ctx->OMGetRenderTargets(8, rtv, &dsv);
			const bool deferred = dsv && rtv[0] && rtv[1] && rtv[2] && rtv[3] && rtv[4] && rtv[5];
			for (auto q : rtv) {
				if (q) {
					q->Release();
				}
			}
			if (dsv) {
				dsv->Release();
			}
			if (!deferred) {
				return;
			}
		}
		g_steamFrame = frame;

		// once a frame: what came out since, then the step (in the game's time: it stops with the game, slows with slow motion)
		SteamEnv              env;
		std::vector<SteamCmd> cmds;
		{
			std::scoped_lock l(g_steamLock);
			env = g_steamEnv;
			cmds.swap(g_steamQueue);
		}
		const auto now = std::chrono::steady_clock::now();
		float      dt = g_steamLast.time_since_epoch().count() ? std::chrono::duration<float>(now - g_steamLast).count() : 0.0f;
		g_steamLast = now;
		auto ui = RE::UI::GetSingleton();
		dt = (ui && ui->GameIsPaused()) ? 0.0f : std::min(dt, 0.1f) * std::clamp(RE::BSTimer::QGlobalTimeMultiplier(), 0.0f, 4.0f);
		if (!env.on) {
			g_steam.Clear();
			g_steamAlive = 0;
			return;
		}
		for (const auto& c : cmds) {
			if (c.clump) {
				g_steam.Clump(c.at, c.dir, c.strength, g_steamLook);
				++g_steamClumps;
			} else {
				g_steam.Puff(c.at, c.dir, c.strength, g_steamLook);
				++g_steamPuffs;
			}
		}
		const auto&                       parts = g_steam.Particles();
		std::vector<std::array<float, 3>> before(parts.size());
		for (std::size_t i = 0; i < parts.size(); ++i) {
			before[i] = { parts[i].pos[0], parts[i].pos[1], parts[i].pos[2] };
		}
		g_steam.Step(dt, env.wind, g_steamLook);
		const auto pa = PosAdjustOf(ss);
		const auto ppa = PrevPosAdjustOf(ss);
		g_steamGpu.resize(parts.size());
		int alive = 0;
		for (std::size_t i = 0; i < parts.size(); ++i) {
			const auto& p = parts[i];
			SteamGPU&   g = g_steamGpu[i];
			const bool  show = p.life > 0 && p.age >= 0 && p.alpha > 0.002f;
			alive += p.life > 0 ? 1 : 0;
			g.cur[0] = p.pos[0] - pa.x;
			g.cur[1] = p.pos[1] - pa.y;
			g.cur[2] = p.pos[2] - pa.z;
			g.prev[0] = before[i][0] - ppa.x;
			g.prev[1] = before[i][1] - ppa.y;
			g.prev[2] = before[i][2] - ppa.z;
			g.size = p.size;
			g.alpha = show ? std::clamp(p.alpha, 0.0f, 1.0f) : 0.0f;
			g.seed = p.seed;
			g.kind = p.kind;
			g.pad[0] = p.stretch;
			g.pad[1] = p.fade;
		}
		g_steamAlive = alive;
		if (alive == 0) {
			return;
		}
		g_gfx.Upload(g_steamBuf.Get(), g_steamGpu.data(), g_steamGpu.size() * sizeof(SteamGPU));

		SteamCB cb{};
		g_steamTime = std::fmod(g_steamTime + dt, 4096.0f);
		cb.look3[0] = std::fmod(pa.x, 4096.0f);
		cb.look3[1] = std::fmod(pa.y, 4096.0f);
		cb.look3[2] = std::fmod(pa.z, 4096.0f);
		cb.look3[3] = g_steamTime;
		const auto cam = CamOf(ss);
		std::memcpy(cb.viewProj, &cam.viewProjMat, sizeof(cb.viewProj));
		std::memcpy(cb.viewProjUnj, &cam.viewProjMatrixUnjittered, sizeof(cb.viewProjUnj));
		std::memcpy(cb.prevViewProjUnj, &cam.previousViewProjMatrixUnjittered, sizeof(cb.prevViewProjUnj));
		std::memcpy(cb.view, &cam.viewMat, sizeof(cb.view));
		// the game keeps these for a row vector (v M); WetSteam.hlsl multiplies M v, so they go in transposed (test 17: as they came,
		// every particle fell behind the near plane and none was drawn). The control file's steamMat 1 gives them as they come (a check)
		if (env.mat < 0.5f) {
			for (float* m : { cb.viewProj, cb.viewProjUnj, cb.prevViewProjUnj, cb.view }) {
				for (int r = 0; r < 4; ++r) {
					for (int c = r + 1; c < 4; ++c) {
						std::swap(m[r * 4 + c], m[c * 4 + r]);
					}
				}
			}
		}
		{
			// how many live particles land on the screen (as the vertex shader projects them: mul(row_major M, v))
			int n = 0;
			for (const auto& g : g_steamGpu) {
				if (g.alpha <= 0.002f) {
					continue;
				}
				float c[4];
				for (int r = 0; r < 4; ++r) {
					c[r] = cb.viewProj[r * 4 + 0] * g.cur[0] + cb.viewProj[r * 4 + 1] * g.cur[1] + cb.viewProj[r * 4 + 2] * g.cur[2] + cb.viewProj[r * 4 + 3];
				}
				if (c[3] > 1e-3f && std::abs(c[0]) <= c[3] * 1.1f && std::abs(c[1]) <= c[3] * 1.1f && c[2] >= 0.0f && c[2] <= c[3]) {
					++n;
				}
			}
			g_steamOnScreen = n;
			// where things land (test 16: no particle on the screen from behind her): the body's origin and one live particle,
			// projected both ways (M v as the shaders do, and v M), and where the particles are from the body
			auto clip = [&](const float v[3], bool rowVec) {
				std::array<float, 4> c{};
				for (int r = 0; r < 4; ++r) {
					c[r] = rowVec ? cb.viewProj[0 * 4 + r] * v[0] + cb.viewProj[1 * 4 + r] * v[1] + cb.viewProj[2 * 4 + r] * v[2] + cb.viewProj[3 * 4 + r] :
					                cb.viewProj[r * 4 + 0] * v[0] + cb.viewProj[r * 4 + 1] * v[1] + cb.viewProj[r * 4 + 2] * v[2] + cb.viewProj[r * 4 + 3];
				}
				return c;
			};
			auto ndc = [](const std::array<float, 4>& c) {
				return std::abs(c[3]) > 1e-6f ? std::format("({:.2f} {:.2f} {:.3f} w {:.0f})", c[0] / c[3], c[1] / c[3], c[2] / c[3], c[3]) : std::string("(w 0)");
			};
			const float body[3]{ g_who[0].origin[0] - pa.x, g_who[0].origin[1] - pa.y, g_who[0].origin[2] + 90.0f - pa.z };
			std::string s = std::format("cam {:.0f} {:.0f} {:.0f}  body from cam {:.0f} {:.0f} {:.0f} -> Mv {} vM {}", pa.x, pa.y, pa.z, body[0], body[1], body[2],
				ndc(clip(body, false)), ndc(clip(body, true)));
			float sum[3]{}, most = 0.0f;
			int   live = 0;
			const SteamGPU* one = nullptr;
			for (std::size_t i = 0; i < parts.size(); ++i) {
				if (g_steamGpu[i].alpha <= 0.002f) {
					continue;
				}
				++live;
				float d2 = 0.0f;
				for (int k = 0; k < 3; ++k) {
					const float d = parts[i].pos[k] - (g_who[0].origin[k] + (k == 2 ? 90.0f : 0.0f));
					sum[k] += d;
					d2 += d * d;
				}
				most = std::max(most, std::sqrt(d2));
				if (!one) {
					one = &g_steamGpu[i];
				}
			}
			if (one) {
				s += std::format("  | {} shown: from the body mean {:.0f} {:.0f} {:.0f}, farthest {:.0f}  one: from cam {:.0f} {:.0f} {:.0f} size {:.1f} stretch {:.1f} -> Mv {} vM {}", live,
					sum[0] / live, sum[1] / live, sum[2] / live, most, one->cur[0], one->cur[1], one->cur[2], one->size, one->pad[0], ndc(clip(one->cur, false)),
					ndc(clip(one->cur, true)));
			}
			s += std::format("  | view row0 {:.2f} {:.2f} {:.2f} {:.1f}  row3 {:.2f} {:.2f} {:.2f} {:.2f}", cb.view[0], cb.view[1], cb.view[2], cb.view[3], cb.view[12], cb.view[13],
				cb.view[14], cb.view[15]);
			std::scoped_lock l(g_steamDiagLock);
			g_steamWhere = std::move(s);
		}
		// in the shade only the surroundings' light is left on it (a little of the sun stays: the sky around a shadow still lights it).
		// The shader reads Community Shaders' shadow map per pixel when it can (trees too); otherwise it takes the rays' share.
		constexpr float kShadowFloor = 0.12f;
		cb.look5[0] = pa.x;
		cb.look5[1] = pa.y;
		cb.look5[2] = pa.z;
		cb.look5[3] = (env.outdoors > 0.5f && env.shadowMap > 0.5f && g_steamShadowOk) ? 1.0f : 0.0f;
		cb.look6[0] = kShadowFloor + (1.0f - kShadowFloor) * std::clamp(env.sun, 0.0f, 1.0f);
		cb.look6[1] = kShadowFloor;
		g_steamShadowUsed = cb.look5[3] > 0.5f;
		cb.look[0] = env.light;
		cb.look[1] = env.albedo;
		cb.look[2] = std::clamp(env.density, 0.0f, 3.0f);
		cb.look[3] = static_cast<float>(++g_steamCount % 4096);
		cb.look2[0] = env.back;
		cb.look2[1] = std::clamp(env.size, 0.3f, 3.0f);
		cb.look2[2] = env.debug;
		cb.look2[3] = env.mode >= 0.5f ? 1.5f : 0.0f;   // the blended drawing's blobs are bigger (and thinner: WetSteam.hlsl)
		{
			// the blended drawing's depth: depth = A + B / view depth, so view depth = B / (depth - A). Found from the matrix the
			// steam is drawn with (as the shader multiplies, M v): two points straight ahead of the camera (test 18: the unjittered
			// projection read as it is gave no steam at all)
			auto depthAt = [&](float t, float& w) {
				const float v[3]{ cam.viewForward.x * t, cam.viewForward.y * t, cam.viewForward.z * t };
				float c[4];
				for (int r = 0; r < 4; ++r) {
					c[r] = cb.viewProj[r * 4 + 0] * v[0] + cb.viewProj[r * 4 + 1] * v[1] + cb.viewProj[r * 4 + 2] * v[2] + cb.viewProj[r * 4 + 3];
				}
				w = c[3];
				return std::abs(c[3]) > 1e-6f ? c[2] / c[3] : 0.0f;
			};
			float       w1 = 0.0f, w2 = 0.0f;
			const float d1 = depthAt(100.0f, w1), d2 = depthAt(1000.0f, w2);
			const float inv = (std::abs(w1) > 1e-3f && std::abs(w2) > 1e-3f) ? (1.0f / w1 - 1.0f / w2) : 0.0f;
			const float B = std::abs(inv) > 1e-9f ? (d1 - d2) / inv : 0.0f;
			cb.look4[0] = d1 - (std::abs(w1) > 1e-3f ? B / w1 : 0.0f);
			cb.look4[1] = B;
			g_steamDepthAB[0] = cb.look4[0];
			g_steamDepthAB[1] = cb.look4[1];
			g_steamDepthAB[2] = w1;
			g_steamDepthAB[3] = d1;
			cb.look4[2] = std::clamp(env.soft, 0.5f, 40.0f);
			cb.look4[3] = std::clamp(env.ambient, 0.0f, 4.0f);
		}
		D3D11_MAPPED_SUBRESOURCE m{};
		g_lastSteam = cb;
		g_lastSteamPa = pa;
		g_lastSteamPpa = ppa;
		if (FAILED(a_ctx->Map(g_steamCB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
			return;
		}
		std::memcpy(m.pData, &cb, sizeof(cb));
		a_ctx->Unmap(g_steamCB.Get(), 0);

		// the blended drawing, when its hook has been seen in the last frames: this skin draw's light (b2) is copied for it, and
		// the draw is left to it (DrawSteamBlended, later this frame)
		if (g_steamPendFrame != 0) {
			g_steamFwdMiss = g_steamFwdOk == g_steamPendFrame ? 0 : g_steamFwdMiss + 1;   // (30 in a row: the stipple again)
		}
		if (env.mode >= 0.5f && g_steamFwdShader.ps && g_steamFwdSeen != 0 && frame - g_steamFwdSeen <= 3 && g_steamFwdMiss < 30) {
			ID3D11Buffer* b2 = nullptr;
			a_ctx->PSGetConstantBuffers(2, 1, &b2);
			if (b2) {
				D3D11_BUFFER_DESC bd{};
				b2->GetDesc(&bd);
				if (!g_steamB2 || g_steamB2Size != bd.ByteWidth) {
					g_steamB2.Reset();
					D3D11_BUFFER_DESC c{};
					c.ByteWidth = bd.ByteWidth;
					c.Usage = D3D11_USAGE_DEFAULT;
					c.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
					g_gfx.dev->CreateBuffer(&c, nullptr, &g_steamB2);
					g_steamB2Size = g_steamB2 ? bd.ByteWidth : 0;
				}
				if (g_steamB2) {
					a_ctx->CopyResource(g_steamB2.Get(), b2);
				}
				b2->Release();
			}
			if (g_steamB2) {
				std::memcpy(g_steamPendCam, &cam.viewProjMat, sizeof(g_steamPendCam));
				g_steamPending = true;
				g_steamPendFrame = frame;
				return;
			}
		}

		// what this draw changes, put back as it was (as in DrawFalls)
		ID3D11InputLayout*        il = nullptr;
		D3D11_PRIMITIVE_TOPOLOGY  topo{};
		ID3D11VertexShader*       vs = nullptr;
		ID3D11PixelShader*        ps = nullptr;
		ID3D11GeometryShader*     gsh = nullptr;
		ID3D11HullShader*         hs = nullptr;
		ID3D11DomainShader*       dsh = nullptr;
		ID3D11ShaderResourceView* vsSrv = nullptr;
		ID3D11Buffer*             vsCb = nullptr;
		ID3D11Buffer*             psCb = nullptr;
		ID3D11RasterizerState*    rs = nullptr;
		ID3D11BlendState*         blend = nullptr;
		float                     blendFactor[4]{};
		UINT                      sampleMask = 0;
		ID3D11DepthStencilState*  dss = nullptr;
		UINT                      stencilRef = 0;
		a_ctx->IAGetInputLayout(&il);
		a_ctx->IAGetPrimitiveTopology(&topo);
		a_ctx->VSGetShader(&vs, nullptr, nullptr);
		a_ctx->PSGetShader(&ps, nullptr, nullptr);
		a_ctx->GSGetShader(&gsh, nullptr, nullptr);
		a_ctx->HSGetShader(&hs, nullptr, nullptr);
		a_ctx->DSGetShader(&dsh, nullptr, nullptr);
		a_ctx->VSGetShaderResources(0, 1, &vsSrv);
		a_ctx->VSGetConstantBuffers(10, 1, &vsCb);
		a_ctx->PSGetConstantBuffers(10, 1, &psCb);
		a_ctx->RSGetState(&rs);
		a_ctx->OMGetBlendState(&blend, blendFactor, &sampleMask);
		a_ctx->OMGetDepthStencilState(&dss, &stencilRef);

		// the depth test and write on, with the bound depth function (the game's: less-equal; kept, should it be reversed), and no
		// stencil test: the bound state is the previous draw's (the skin's own is bound after this), and could reject every pixel
		D3D11_DEPTH_STENCIL_DESC bound{};
		if (dss) {
			dss->GetDesc(&bound);
		}
		D3D11_COMPARISON_FUNC func = bound.DepthFunc;
		if (!dss || !bound.DepthEnable || func == D3D11_COMPARISON_NEVER || func == D3D11_COMPARISON_ALWAYS || func == D3D11_COMPARISON_EQUAL ||
			func == D3D11_COMPARISON_NOT_EQUAL || func < D3D11_COMPARISON_NEVER || func > D3D11_COMPARISON_ALWAYS) {
			func = D3D11_COMPARISON_LESS_EQUAL;
		}
		auto& own = g_steamDS[static_cast<int>(func)];
		if (!own) {
			D3D11_DEPTH_STENCIL_DESC d{};
			d.DepthEnable = TRUE;
			d.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
			d.DepthFunc = func;
			d.StencilEnable = FALSE;
			ComPtr<ID3D11Device> dev;
			a_ctx->GetDevice(&dev);
			if (dev) {
				dev->CreateDepthStencilState(&d, &own);
			}
		}
		{
			D3D11_VIEWPORT vp{};
			UINT           nvp = 1;
			a_ctx->RSGetViewports(&nvp, &vp);
			std::scoped_lock l(g_steamDiagLock);
			g_steamDiag = std::format("bound depth {} write {} func {} stencil {} (ref {}, read {:02x} write {:02x}, func {}/{})  viewport {:.0f}x{:.0f}  own state {}",
				bound.DepthEnable ? "on" : "off", static_cast<int>(bound.DepthWriteMask), static_cast<int>(bound.DepthFunc), bound.StencilEnable ? "on" : "off",
				stencilRef, bound.StencilReadMask, bound.StencilWriteMask, static_cast<int>(bound.FrontFace.StencilFunc), static_cast<int>(bound.BackFace.StencilFunc),
				vp.Width, vp.Height, own ? "yes" : "no");
		}

		// GPU queries around the draw, read a few frames later (never waited for)
		ComPtr<ID3D11Device> qdev;
		a_ctx->GetDevice(&qdev);
		for (auto& q : g_steamQ) {
			if (!q.pending) {
				continue;
			}
			D3D11_QUERY_DATA_PIPELINE_STATISTICS st{};
			UINT64                               passed = 0;
			if (a_ctx->GetData(q.stats.Get(), &st, sizeof(st), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK &&
				a_ctx->GetData(q.occl.Get(), &passed, sizeof(passed), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK) {
				q.pending = false;
				std::scoped_lock l(g_steamDiagLock);
				g_steamPrims += st.CPrimitives;
				g_steamPs += st.PSInvocations;
				g_steamPassed += passed;
				++g_steamMeasured;
			}
		}
		SteamQuery* q = &g_steamQ[g_steamQNext];
		if (q->pending) {
			q = nullptr;   // all in flight: this draw goes unmeasured
		} else {
			if (!q->stats && qdev) {
				D3D11_QUERY_DESC qd{ D3D11_QUERY_PIPELINE_STATISTICS, 0 };
				qdev->CreateQuery(&qd, &q->stats);
				qd.Query = D3D11_QUERY_OCCLUSION;
				qdev->CreateQuery(&qd, &q->occl);
			}
			if (!q->stats || !q->occl) {
				q = nullptr;
			}
		}

		a_ctx->IASetInputLayout(nullptr);
		a_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		a_ctx->GSSetShader(nullptr, nullptr, 0);
		a_ctx->HSSetShader(nullptr, nullptr, 0);
		a_ctx->DSSetShader(nullptr, nullptr, 0);
		if (own) {
			a_ctx->OMSetDepthStencilState(own.Get(), 0);
		}
		a_ctx->VSSetShader(g_steamShader.vs.Get(), nullptr, 0);
		a_ctx->PSSetShader(g_steamShader.ps.Get(), nullptr, 0);
		a_ctx->VSSetConstantBuffers(10, 1, g_steamCB.GetAddressOf());
		a_ctx->PSSetConstantBuffers(10, 1, g_steamCB.GetAddressOf());   // (b2, the skin draw's direct light, stays as the game set it)
		if (g_fallRS) {
			a_ctx->RSSetState(g_fallRS.Get());
		}
		a_ctx->OMSetBlendState(nullptr, nullptr, 0xffffffff);   // every pixel written is opaque (the stipple makes the haze)
		a_ctx->VSSetShaderResources(0, 1, g_steamSrv.GetAddressOf());
		if (q) {
			a_ctx->Begin(q->stats.Get());
			a_ctx->Begin(q->occl.Get());
		}
		DrawSteamCB(a_ctx, g_steamCB.Get(), 6 * static_cast<UINT>(g_steamGpu.size()));
		if (q) {
			a_ctx->End(q->occl.Get());
			a_ctx->End(q->stats.Get());
			q->pending = true;
			g_steamQNext = (g_steamQNext + 1) % 4;
		}
		++g_steamDraws;

		a_ctx->OMSetDepthStencilState(dss, stencilRef);
		a_ctx->OMSetBlendState(blend, blendFactor, sampleMask);
		a_ctx->RSSetState(rs);
		a_ctx->PSSetConstantBuffers(10, 1, &psCb);
		a_ctx->VSSetConstantBuffers(10, 1, &vsCb);
		a_ctx->VSSetShaderResources(0, 1, &vsSrv);
		a_ctx->DSSetShader(dsh, nullptr, 0);
		a_ctx->HSSetShader(hs, nullptr, 0);
		a_ctx->GSSetShader(gsh, nullptr, 0);
		a_ctx->PSSetShader(ps, nullptr, 0);
		a_ctx->VSSetShader(vs, nullptr, 0);
		a_ctx->IASetPrimitiveTopology(topo);
		a_ctx->IASetInputLayout(il);
		for (IUnknown* r : std::initializer_list<IUnknown*>{ il, vs, ps, gsh, hs, dsh, vsSrv, vsCb, psCb, rs, blend, dss }) {
			if (r) {
				r->Release();
			}
		}
	}

	// Is this Community Shaders' variance shadow map? A two-channel float 2D texture with at least two mips (one per cascade).
	bool SteamShadowMapShape(ID3D11ShaderResourceView* a_v, std::string& a_note)
	{
		if (!a_v) {
			a_note = "none";
			return false;
		}
		D3D11_SHADER_RESOURCE_VIEW_DESC d{};
		a_v->GetDesc(&d);
		ID3D11Resource* r = nullptr;
		a_v->GetResource(&r);
		ComPtr<ID3D11Texture2D> t;
		bool                    ok = false;
		if (r && SUCCEEDED(r->QueryInterface(IID_PPV_ARGS(&t)))) {
			D3D11_TEXTURE2D_DESC td{};
			t->GetDesc(&td);
			const bool two = d.Format == DXGI_FORMAT_R32G32_FLOAT || d.Format == DXGI_FORMAT_R16G16_FLOAT || d.Format == DXGI_FORMAT_R16G16_UNORM;
			UINT       mips = 0;
			if (d.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2D) {
				mips = d.Texture2D.MipLevels == static_cast<UINT>(-1) ? td.MipLevels - d.Texture2D.MostDetailedMip : d.Texture2D.MipLevels;
				ok = two && mips >= 2 && d.Texture2D.MostDetailedMip == 0;
			}
			a_note = std::format("{}x{} format {} mips {} view {}", td.Width, td.Height, static_cast<int>(d.Format), mips, static_cast<int>(d.ViewDimension));
		} else {
			a_note = "not a 2D texture";
		}
		if (r) {
			r->Release();
		}
		return ok;
	}

	// .. and its cascades' data? A structured buffer of 272-byte elements (two projections, two inverses, the split distances).
	bool SteamShadowDataShape(ID3D11ShaderResourceView* a_v, std::string& a_note)
	{
		if (!a_v) {
			a_note = "none";
			return false;
		}
		D3D11_SHADER_RESOURCE_VIEW_DESC d{};
		a_v->GetDesc(&d);
		ID3D11Resource* r = nullptr;
		a_v->GetResource(&r);
		ComPtr<ID3D11Buffer> b;
		bool                 ok = false;
		if (r && SUCCEEDED(r->QueryInterface(IID_PPV_ARGS(&b)))) {
			D3D11_BUFFER_DESC bd{};
			b->GetDesc(&bd);
			ok = (bd.MiscFlags & D3D11_RESOURCE_MISC_BUFFER_STRUCTURED) && bd.StructureByteStride == 272;
			a_note = std::format("buffer {} bytes, element {}", bd.ByteWidth, bd.StructureByteStride);
		} else {
			a_note = "not a buffer";
		}
		if (r) {
			r->Release();
		}
		return ok;
	}

	void DrawSteamBlended(ID3D11DeviceContext* a_ctx)
	{
		auto gs = RE::BSGraphics::State::GetSingleton();
		auto ss = RE::BSGraphics::RendererShadowState::GetSingleton();
		auto renderer = RE::BSGraphics::Renderer::GetSingleton();
		if (!a_ctx || !gs || !ss || !renderer || !g_steamFwdShader.ps) {
			return;
		}
		++g_steamFwdCalls;
		const std::uint32_t frame = gs->GetFrameCount();
		g_steamFwdSeen = frame ? frame : 1;   // the hook is alive: DrawSteam leaves the draw to this
		if (!g_steamPending) {
			return;
		}
		if (g_steamPendFrame != frame) {
			g_steamPending = false;   // stale (a frame with no such pass after the skin)
			return;
		}
		// only the world's own pass (the camera the particles were placed for; not a reflection or a cubemap)
		const auto cam = CamOf(ss);
		if (std::memcmp(g_steamPendCam, &cam.viewProjMat, sizeof(g_steamPendCam)) != 0) {
			++g_steamFwdOther;
			return;
		}
		g_steamPending = false;
		auto& mainRT = renderer->GetRuntimeData().renderTargets[RE::RENDER_TARGETS::kMAIN];
		auto& depth = renderer->GetDepthStencilData().depthStencils[RE::RENDER_TARGETS_DEPTHSTENCIL::kMAIN];
		auto  rtvMain = reinterpret_cast<ID3D11RenderTargetView*>(mainRT.RTV);
		auto  dsvRO = reinterpret_cast<ID3D11DepthStencilView*>(depth.readOnlyViews[0]);
		auto  depthSrv = reinterpret_cast<ID3D11ShaderResourceView*>(depth.depthSRV);
		if (!rtvMain || !depthSrv) {
			std::scoped_lock l(g_steamDiagLock);
			g_steamFwdDiag = "no main target or depth";
			return;
		}

		// what this draw changes, put back as it was
		ID3D11RenderTargetView*   rtv[8]{};
		ID3D11DepthStencilView*   dsv = nullptr;
		ID3D11InputLayout*        il = nullptr;
		D3D11_PRIMITIVE_TOPOLOGY  topo{};
		ID3D11VertexShader*       vs = nullptr;
		ID3D11PixelShader*        ps = nullptr;
		ID3D11GeometryShader*     gsh = nullptr;
		ID3D11HullShader*         hs = nullptr;
		ID3D11DomainShader*       dsh = nullptr;
		ID3D11ShaderResourceView* vsSrv = nullptr;
		ID3D11ShaderResourceView* psSrv = nullptr;
		ID3D11Buffer*             vsCb = nullptr;
		ID3D11Buffer*             psCb = nullptr;
		ID3D11Buffer*             psCb2 = nullptr;
		ID3D11RasterizerState*    rs = nullptr;
		ID3D11BlendState*         blend = nullptr;
		float                     blendFactor[4]{};
		UINT                      sampleMask = 0;
		ID3D11DepthStencilState*  dss = nullptr;
		UINT                      stencilRef = 0;
		a_ctx->OMGetRenderTargets(8, rtv, &dsv);
		a_ctx->IAGetInputLayout(&il);
		a_ctx->IAGetPrimitiveTopology(&topo);
		a_ctx->VSGetShader(&vs, nullptr, nullptr);
		a_ctx->PSGetShader(&ps, nullptr, nullptr);
		a_ctx->GSGetShader(&gsh, nullptr, nullptr);
		a_ctx->HSGetShader(&hs, nullptr, nullptr);
		a_ctx->DSGetShader(&dsh, nullptr, nullptr);
		a_ctx->VSGetShaderResources(0, 1, &vsSrv);
		a_ctx->PSGetShaderResources(1, 1, &psSrv);
		a_ctx->VSGetConstantBuffers(10, 1, &vsCb);
		a_ctx->PSGetConstantBuffers(10, 1, &psCb);
		a_ctx->PSGetConstantBuffers(2, 1, &psCb2);
		a_ctx->RSGetState(&rs);
		a_ctx->OMGetBlendState(&blend, blendFactor, &sampleMask);
		a_ctx->OMGetDepthStencilState(&dss, &stencilRef);
		{
			ID3D11Resource* r0 = nullptr;
			if (rtv[0]) {
				rtv[0]->GetResource(&r0);
			}
			int bound = 0;
			for (auto q : rtv) {
				bound += q ? 1 : 0;
			}
			std::scoped_lock l(g_steamDiagLock);
			g_steamFwdDiag = std::format("bound {} targets, the first {}, depth {}; read-only depth {}", bound,
				!r0 ? "none" : (r0 == reinterpret_cast<ID3D11Resource*>(mainRT.texture) ? "the main one" : "another"), dsv ? "bound" : "none",
				dsvRO ? "yes" : "no (tested in the shader)");
			if (r0) {
				r0->Release();
			}
		}

		// the main colour target, the depth read-only (tested by the hardware, and read by the shader for the soft edge)
		a_ctx->OMSetRenderTargets(1, &rtvMain, dsvRO);
		a_ctx->IASetInputLayout(nullptr);
		a_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		a_ctx->GSSetShader(nullptr, nullptr, 0);
		a_ctx->HSSetShader(nullptr, nullptr, 0);
		a_ctx->DSSetShader(nullptr, nullptr, 0);
		a_ctx->VSSetShader(g_steamFwdShader.vs.Get(), nullptr, 0);
		a_ctx->PSSetShader(g_steamFwdShader.ps.Get(), nullptr, 0);
		a_ctx->VSSetConstantBuffers(10, 1, g_steamCB.GetAddressOf());
		a_ctx->PSSetConstantBuffers(10, 1, g_steamCB.GetAddressOf());
		a_ctx->PSSetConstantBuffers(2, 1, g_steamB2.GetAddressOf());
		a_ctx->VSSetShaderResources(0, 1, g_steamSrv.GetAddressOf());
		a_ctx->PSSetShaderResources(1, 1, &depthSrv);
		// Community Shaders' sun shadow: as bound for the pixel stage, else as bound for its compute passes (volumetric fog)
		ID3D11ShaderResourceView* psShadow[2]{};
		ID3D11ShaderResourceView* csShadow[2]{};
		a_ctx->PSGetShaderResources(18, 1, &psShadow[0]);
		a_ctx->PSGetShaderResources(98, 1, &psShadow[1]);
		{
			std::string m0, m1;
			const char* where = "pixel stage";
			ID3D11ShaderResourceView* use[2]{ psShadow[0], psShadow[1] };
			bool ok = SteamShadowMapShape(use[0], m0) & SteamShadowDataShape(use[1], m1);
			std::string first = std::format("pixel stage: map {}, data {}", m0, m1);
			if (!ok) {
				a_ctx->CSGetShaderResources(18, 1, &csShadow[0]);
				a_ctx->CSGetShaderResources(98, 1, &csShadow[1]);
				use[0] = csShadow[0];
				use[1] = csShadow[1];
				where = "compute stage";
				ok = SteamShadowMapShape(use[0], m0) & SteamShadowDataShape(use[1], m1);
			}
			g_steamShadowOk = ok;
			if (ok) {
				a_ctx->PSSetShaderResources(18, 1, &use[0]);
				a_ctx->PSSetShaderResources(98, 1, &use[1]);
			}
			std::scoped_lock l(g_steamDiagLock);
			g_steamShadowDiag = ok ? std::format("found at the {} (map {}, data {}){}", where, m0, m1, g_steamShadowUsed ? ", read" : ", not read")
			                       : std::format("not found ({}; compute stage: map {}, data {})", first, m0, m1);
		}
		a_ctx->RSSetState(g_steamRS.Get());
		a_ctx->OMSetBlendState(g_steamBlend.Get(), nullptr, 0xffffffff);
		a_ctx->OMSetDepthStencilState(g_steamFwdDS.Get(), 0);
		// GPU queries around this draw too (test 22: "drawn" was counted, but nobody could see it; does anything reach the screen?)
		{
			for (auto& pq : g_steamQ) {
				if (!pq.pending) {
					continue;
				}
				D3D11_QUERY_DATA_PIPELINE_STATISTICS st{};
				UINT64                               passed = 0;
				if (a_ctx->GetData(pq.stats.Get(), &st, sizeof(st), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK &&
					a_ctx->GetData(pq.occl.Get(), &passed, sizeof(passed), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK) {
					pq.pending = false;
					std::scoped_lock l(g_steamDiagLock);
					g_steamPrims += st.CPrimitives;
					g_steamPs += st.PSInvocations;
					g_steamPassed += passed;
					++g_steamMeasured;
				}
			}
		}
		SteamQuery* fq = &g_steamQ[g_steamQNext];
		if (fq->pending) {
			fq = nullptr;
		} else if (!fq->stats || !fq->occl) {
			D3D11_QUERY_DESC qd{ D3D11_QUERY_PIPELINE_STATISTICS, 0 };
			g_gfx.dev->CreateQuery(&qd, &fq->stats);
			qd.Query = D3D11_QUERY_OCCLUSION;
			g_gfx.dev->CreateQuery(&qd, &fq->occl);
			if (!fq->stats || !fq->occl) {
				fq = nullptr;
			}
		}
		if (fq) {
			a_ctx->Begin(fq->stats.Get());
			a_ctx->Begin(fq->occl.Get());
		}
		DrawSteamCB(a_ctx, g_steamCB.Get(), 6 * static_cast<UINT>(g_steamGpu.size()));
		if (fq) {
			a_ctx->End(fq->occl.Get());
			a_ctx->End(fq->stats.Get());
			fq->pending = true;
			g_steamQNext = (g_steamQNext + 1) % 4;
		}
		++g_steamFwdDraws;
		++g_steamDraws;
		g_steamFwdOk = frame;

		ID3D11ShaderResourceView* none = nullptr;
		a_ctx->PSSetShaderResources(1, 1, &none);   // (the depth, before its writable view goes back)
		a_ctx->OMSetRenderTargets(8, rtv, dsv);
		a_ctx->PSSetShaderResources(1, 1, &psSrv);
		a_ctx->PSSetShaderResources(18, 1, &psShadow[0]);
		a_ctx->PSSetShaderResources(98, 1, &psShadow[1]);
		for (auto* v : { psShadow[0], psShadow[1], csShadow[0], csShadow[1] }) {
			if (v) {
				v->Release();
			}
		}
		a_ctx->OMSetDepthStencilState(dss, stencilRef);
		a_ctx->OMSetBlendState(blend, blendFactor, sampleMask);
		a_ctx->RSSetState(rs);
		a_ctx->PSSetConstantBuffers(2, 1, &psCb2);
		a_ctx->PSSetConstantBuffers(10, 1, &psCb);
		a_ctx->VSSetConstantBuffers(10, 1, &vsCb);
		a_ctx->VSSetShaderResources(0, 1, &vsSrv);
		a_ctx->DSSetShader(dsh, nullptr, 0);
		a_ctx->HSSetShader(hs, nullptr, 0);
		a_ctx->GSSetShader(gsh, nullptr, 0);
		a_ctx->PSSetShader(ps, nullptr, 0);
		a_ctx->VSSetShader(vs, nullptr, 0);
		a_ctx->IASetPrimitiveTopology(topo);
		a_ctx->IASetInputLayout(il);
		for (IUnknown* r : std::initializer_list<IUnknown*>{ dsv, il, vs, ps, gsh, hs, dsh, vsSrv, psSrv, vsCb, psCb, psCb2, rs, blend, dss }) {
			if (r) {
				r->Release();
			}
		}
		for (auto q : rtv) {
			if (q) {
				q->Release();
			}
		}
	}

	void SetMilkLook(float a_shade, float a_contact)
	{
		g_milkShade.store(std::clamp(a_shade, 0.0f, 1.0f));
		g_milkContact.store(std::clamp(a_contact, 0.0f, 3.0f));
	}

	ID3D11ShaderResourceView* LoadWfrSmooth(ID3D11Device* a_dev, const char* a_path, int a_kind)
	{
		if (!a_dev || !a_path) {
			return nullptr;
		}
		RE::BSResourceNiBinaryStream file(a_path);
		if (!file.good() || !file.stream || file.stream->totalSize < 128 || file.stream->totalSize > (64u << 20)) {
			return nullptr;
		}
		std::vector<char> bytes(file.stream->totalSize);
		if (!file.read(bytes.data(), static_cast<std::uint32_t>(bytes.size()))) {
			return nullptr;
		}
		DirectX::ScratchImage img;
		if (FAILED(DirectX::LoadFromDDSMemory(reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size(), DirectX::DDS_FLAGS_NONE, nullptr, img))) {
			return nullptr;
		}
		const auto              t0 = std::chrono::steady_clock::now();
		DirectX::ScratchImage   soft;
		std::string             note;
		ID3D11ShaderResourceView* srv = nullptr;
		if (wetwfr::Smooth(img, a_kind, soft, note)) {
			DirectX::CreateShaderResourceView(a_dev, soft.GetImages(), soft.GetImageCount(), soft.GetMetadata(), &srv);
		}
		if (!srv) {
			// (as before test 73: the file as it is)
			DirectX::CreateShaderResourceView(a_dev, img.GetImages(), img.GetImageCount(), img.GetMetadata(), &srv);
			note += srv ? " - kept as it is" : " - not usable";
		}
		Log("WFR pattern {}: {} ({:.0f} ms)", a_path, note, std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count());
		return srv;
	}

	void DropLook(float& a_lens, float& a_normalShare)
	{
		a_lens = g_lens;
		a_normalShare = g_dropNormal;
	}

	bool Bind(ID3D11DeviceContext* a_ctx, const RE::BSGeometry* a_geo, float a_row[4], float* a_milk)
	{
		if (a_milk) {
			*a_milk = 0.0f;
			a_milk[2] = g_milkShade.load();     // (test 73) the white liquid lit as its own surface
			a_milk[3] = g_milkContact.load();   // .. and the shade round a thick lump
		}
		if (!a_geo) {
			return false;
		}
		for (int w = 0; w < kWho; ++w) {   // (stage A0: the player first, then her partners)
			const auto& W = g_who[w];
			if (!W.rig || W.steps == 0) {
				continue;
			}
			for (const auto& part : W.rig->parts) {
				if (part.geo.get() != a_geo) {
					continue;
				}
				const int a = part.atlas - 1;
				if (a < 0 || a >= kAtlases || !W.rig->has[a] || (a == 2 && !W.headOn)) {
					return false;
				}
				ID3D11ShaderResourceView* h = const_cast<ws::Fluid&>(W.water[a]).Height();
				if (!h) {
					return false;
				}
				a_ctx->PSSetShaderResources(SlotHeight(), 1, &h);
				if (a_milk && MilkOn(w)) {   // (the white liquid: 12-20, on her partners too)
					if (ID3D11ShaderResourceView* mh = const_cast<ws::Fluid&>(W.water[a]).Milk()) {
						a_ctx->PSSetShaderResources(SlotMilk(), 1, &mh);
						*a_milk = 1.0f;
					}
				}
				a_row[0] = static_cast<float>(part.atlas);
				a_row[1] = 1.0f / static_cast<float>(W.water[a].Size());
				a_row[2] = g_bump;
				a_row[3] = g_filmNormal;
				return true;
			}
		}
		return false;
	}
}
