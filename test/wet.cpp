// runs the texture-mode wet look (WetBake.hlsl) on the software GPU: dry, damp and soaked cloth, skin, face and hair
#include "../soaked/src/TexBake.h"
#include <cstdio>
#include <fstream>
#include <iterator>
using namespace TexBake;
static void Bmp(const char* n, int w, int h, const std::vector<std::uint32_t>& px)
{
	std::ofstream f(n, std::ios::binary);
	std::uint32_t hd[13]{ 54u + w * h * 4, 0, 54, 40, (std::uint32_t)w, (std::uint32_t)-h, 1 | 32 << 16, 0 };
	f.write("BM", 2); f.write((char*)hd, 52);
	f.write((const char*)px.data(), px.size() * 4);
}
static const float kLook[44] = {
		0.85f, 180.0f, 1.0f, 1.0f, 0.07f, 0.0f, 0.55f, 0.35f,
		0.75f, 0.12f, 0.72f, 1.0f, 0.6f, 0.0f, 0.0f, 0.75f,
		3.0f, 0.5f, 1.6f, 0.5f, 0.9f, 0.0f, 0.0f, 11.0f,
		0.35f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.7f, 0.15f,   
		1.0f, 0.15f, 1.3f, 1.0f,  
		0.0f, 0.0f, 0.6f, 1.0f,   
		1.0f,                     
		1.0f,                     
		0.6f,                     
		1.0f                      };
struct Inc : ID3DInclude {
	HRESULT __stdcall Open(D3D_INCLUDE_TYPE, LPCSTR n, LPCVOID, LPCVOID* d, UINT* c) override { std::ifstream f(std::string("soaked/shaders/") + n, std::ios::binary); if (!f) return E_FAIL; std::string s((std::istreambuf_iterator<char>(f)), {}); auto p = new char[s.size()]; memcpy(p, s.data(), s.size()); *d = p; *c = (UINT)s.size(); return S_OK; }
	HRESULT __stdcall Close(LPCVOID d) override { delete[] (const char*)d; return S_OK; }
};
int main()
{
	ComPtr<ID3D11Device> dev; ComPtr<ID3D11DeviceContext> c; D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
	if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev, nullptr, &c))) return 1;
	std::ifstream f("soaked/shaders/WetAndSweat/WetBake.hlsl", std::ios::binary); std::string text((std::istreambuf_iterator<char>(f)), {});
	int fail = 0;
	auto comp = [&](const char* e, std::vector<const char*> defs) { std::vector<D3D_SHADER_MACRO> m; for (auto d : defs) m.push_back({ d, "1" }); m.push_back({}); Inc inc; ComPtr<ID3DBlob> o, er; ComPtr<ID3D11ComputeShader> cs;
		if (FAILED(D3DCompile(text.data(), text.size(), "WetBake.hlsl", m.data(), &inc, e, "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &o, &er))) { printf("error %s: %s\n", e, er ? (char*)er->GetBufferPointer() : ""); ++fail; } else dev->CreateComputeShader(o->GetBufferPointer(), o->GetBufferSize(), nullptr, &cs); return cs; };
	ComPtr<ID3D11ComputeShader> wet[4] = { comp("CSWet", { "BAKE_WET", "SKINNED" }), comp("CSWet", { "BAKE_WET", "SKINNED", "FACEGEN", "FACEGEN_RGB_TINT" }), comp("CSWet", { "BAKE_WET", "SKINNED", "FACEGEN" }), comp("CSWet", { "BAKE_WET", "SKINNED", "HAIR" }) };
	auto compose = comp("CSCompose", {}), mip = comp("CSMip", {});
	if (fail) return 1;
	Mesh m; const int A = 64, Z = 48;  // a tube around the torso and hips, z 50..115
	for (int j = 0; j <= Z; ++j) for (int i = 0; i <= A; ++i) {
		float a = i * 6.2831853f / A, z = 50 + 65.f * j / Z, r = 11 + 2.5f * cosf((z - 72) * .12f);
		m.pos.push_back({ r * 1.2f * sinf(a), -r * .8f * cosf(a), z });
		m.uv.push_back({ .05f + .9f * i / A, .95f - .9f * j / Z });
	}
	for (int j = 0; j < Z; ++j) for (int i = 0; i < A; ++i) { std::uint32_t q = j * (A + 1) + i; for (auto v : { q, q + 1, q + A + 1, q + 1, q + A + 2, q + A + 1 }) m.idx.push_back(v); }
	const int W = 512; Mesh nm = m; for (auto& p : nm.pos) { float l = sqrtf(p[0] * p[0] + p[1] * p[1]); p = { p[0] / l, p[1] / l, 0 }; }
	auto pos = Upload(dev.Get(), Rasterise(m, W, W)), nrm = Upload(dev.Get(), Rasterise(nm, W / 2, W / 2));
	auto tex = [&](std::uint32_t a, std::uint32_t b) { std::vector<std::uint32_t> s(W * W); for (int y = 0; y < W; ++y) for (int x = 0; x < W; ++x) s[y * W + x] = ((x / 8 + y / 8) & 1) ? a : b; D3D11_TEXTURE2D_DESC d{}; d.Width = d.Height = W; d.MipLevels = d.ArraySize = 1; d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1; d.BindFlags = 8; D3D11_SUBRESOURCE_DATA in{ s.data(), W * 4, 0 }; ComPtr<ID3D11Texture2D> t; ComPtr<ID3D11ShaderResourceView> v; dev->CreateTexture2D(&d, &in, &t); dev->CreateShaderResourceView(t.Get(), nullptr, &v); return v; };
	auto shirt = tex(0xFFD8E0E4, 0xFFC8D0D8), norm = tex(0x40FF8080, 0x30FF8080);
	auto sbuf = [&](const void* p, UINT st, UINT n) { D3D11_BUFFER_DESC d{ st * n, D3D11_USAGE_IMMUTABLE, 8, 0, 64, st }; D3D11_SUBRESOURCE_DATA in{ p, 0, 0 }; ComPtr<ID3D11Buffer> b; ComPtr<ID3D11ShaderResourceView> v; dev->CreateBuffer(&d, &in, &b); dev->CreateShaderResourceView(b.Get(), nullptr, &v); return v; };
	std::vector<float> body(64 * 45 * 112); for (int z = 0; z < 112; ++z) for (int y = 0; y < 45; ++y) for (int x = 0; x < 64; ++x) body[(z * 45 + y) * 64 + x] = x < 32 ? 0.05f : 0.3f;  // on the skin on one side, hanging loose on the other
	D3D11_TEXTURE3D_DESC vd{ 64, 45, 112, 1, DXGI_FORMAT_R32_FLOAT, D3D11_USAGE_IMMUTABLE, 8 }; D3D11_SUBRESOURCE_DATA vi{ body.data(), 256, 256 * 45 }; ComPtr<ID3D11Texture3D> vt; ComPtr<ID3D11ShaderResourceView> vol; dev->CreateTexture3D(&vd, &vi, &vt); dev->CreateShaderResourceView(vt.Get(), nullptr, &vol);
	D3D11_SAMPLER_DESC sd{}; sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR; sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP; sd.MaxLOD = 99; ComPtr<ID3D11SamplerState> sm; dev->CreateSamplerState(&sd, &sm);
	D3D11_BUFFER_DESC bd{ 48, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER }; ComPtr<ID3D11Buffer> cb; dev->CreateBuffer(&bd, nullptr, &cb);
	auto map = [&](ComPtr<ID3D11Texture2D>& t, ComPtr<ID3D11ShaderResourceView>& v, ComPtr<ID3D11UnorderedAccessView>& u) { D3D11_TEXTURE2D_DESC d{}; d.Width = d.Height = W; d.MipLevels = d.ArraySize = 1; d.Format = DXGI_FORMAT_R32G32B32A32_FLOAT; d.SampleDesc.Count = 1; d.BindFlags = 8 | 128; dev->CreateTexture2D(&d, nullptr, &t); dev->CreateShaderResourceView(t.Get(), nullptr, &v); dev->CreateUnorderedAccessView(t.Get(), nullptr, &u); };
	ComPtr<ID3D11Texture2D> t0, t1; ComPtr<ID3D11ShaderResourceView> v0, v1; ComPtr<ID3D11UnorderedAccessView> u0, u1; map(t0, v0, u0); map(t1, v1, u1);
	Target col, glo; col.Create(dev.Get(), shirt.Get(), 2048); glo.Create(dev.Get(), norm.Get(), 2048);
	auto read = [&](ID3D11Texture2D* t, int bytes) { D3D11_TEXTURE2D_DESC q{}; t->GetDesc(&q); q.Usage = D3D11_USAGE_STAGING; q.BindFlags = 0; q.CPUAccessFlags = D3D11_CPU_ACCESS_READ; ComPtr<ID3D11Texture2D> r; dev->CreateTexture2D(&q, nullptr, &r); c->CopyResource(r.Get(), t); D3D11_MAPPED_SUBRESOURCE ms{}; c->Map(r.Get(), 0, D3D11_MAP_READ, 0, &ms); std::vector<unsigned char> o(W * W * bytes); for (int y = 0; y < W; ++y) memcpy(&o[y * W * bytes], (char*)ms.pData + y * ms.RowPitch, W * bytes); return o; };
	ID3D11UnorderedAccessView* none[2]{}; std::vector<std::uint32_t> sheet(1024 * 1024, 0xFFFFFFFF);
	const char* names[4] = { "cloth", "skin", "face", "hair" }; const float amount[4] = { 0, .35f, .7f, 1 };
	for (int k = 0; k < 4; ++k) { float lastCoat = -1, lastSee = -1; for (int i = 0; i < 4; ++i) {
		float a = amount[i], rows[32][4]{}, zones[64][4]{}; for (auto& z : zones) z[0] = z[1] = z[2] = z[3] = a;
		rows[0][0] = k == 0 ? 2.f : k == 3 ? 3.f : 1.f; rows[0][1] = k ? 0.f : .75f; rows[0][2] = 1; rows[0][3] = 4646; rows[1][0] = 1; rows[1][3] = k ? 0.f : 1.f; if (!k) { rows[2][0] = .7f; rows[2][1] = .68f; rows[2][2] = .65f; rows[2][3] = 1; }
		const float tune[12] = { 1, 0, 1, 1, .4f, .8f, .35f, 1, 1.25f, 1, 1.5f, 1 }; memcpy(rows[3], tune, 48); memcpy(rows[6], kLook, 176); rows[18][0] = .75f; rows[18][1] = .55f; rows[18][2] = .45f; rows[18][3] = 1; rows[30][3] = 2;
		struct { float r[12]; std::uint32_t z, t, p[2]; } blob[1]{ { { .003f, 0, 0, 0, 0, .003f, 0, 0, 0, 0, .003f, -.25f }, 0, 0 } };
		auto sb = sbuf(blob, 64, 1), sz = sbuf(zones, 16, 64), sg = sbuf(rows, 16, 32); ID3D11ShaderResourceView* gs[4]{ sb.Get(), sz.Get(), sg.Get(), vol.Get() };
		struct { std::uint32_t w, h, mip, mode; float am, cut, div, gain, srgb, p[3]; } v{ (UINT)W, (UINT)W, 0, 0 };
		c->UpdateSubresource(cb.Get(), 0, nullptr, &v, 0, 0); c->CSSetConstantBuffers(1, 1, cb.GetAddressOf()); c->CSSetSamplers(0, 1, sm.GetAddressOf());
		ID3D11ShaderResourceView* in[4]{ shirt.Get(), pos.Get(), nrm.Get(), norm.Get() }; c->CSSetShaderResources(0, 4, in); c->CSSetShaderResources(46, 4, gs); ID3D11UnorderedAccessView* uo[2]{ u0.Get(), u1.Get() }; c->CSSetUnorderedAccessViews(0, 2, uo, nullptr); c->CSSetShader(wet[k].Get(), nullptr, 0); c->Dispatch(W / 8, W / 8, 1); c->CSSetUnorderedAccessViews(0, 2, none, nullptr);
		auto r0 = read(t0.Get(), 16), r1 = read(t1.Get(), 16); double ra = 0, se = 0, co = 0; int n = 0, bad = 0;
		for (int y = 40; y < W - 40; ++y) for (int x = 40; x < W - 40; ++x) { float* p = (float*)&r0[(y * W + x) * 16]; float* q = (float*)&r1[(y * W + x) * 16]; bad += !(p[0] >= 0 && p[3] >= 0 && p[3] <= 1 && q[0] >= 0 && q[0] <= 1); ra += (p[0] + p[1] + p[2]) / 3; se += p[3]; co += q[0]; ++n; }
		ra /= n; se /= n; co /= n; printf("%s wet %.2f: colour x%.3f, see-through %.3f, water layer %.3f, bad %d\n", names[k], a, ra, se, co, bad);
		if (bad || co < lastCoat - .02 || (i == 0 && (fabs(ra - 1) > .01 && k || co > .02 || se > .12)) || (i == 3 && co < .05) || (k == 0 && i == 3 && se < .1)) ++fail; lastCoat = (float)co; lastSee = (float)se;
		if (k) continue;
		for (int mode = 1; mode <= 2; ++mode) { auto& t = mode == 1 ? col : glo; v = { (UINT)W, (UINT)W, 0, (UINT)mode, mode == 1 ? 1.f : 0.f, .5f, 1 + 1.2f * a, .75f }; c->UpdateSubresource(cb.Get(), 0, nullptr, &v, 0, 0); ID3D11ShaderResourceView* ci[3]{ mode == 1 ? shirt.Get() : norm.Get(), v0.Get(), v1.Get() }; c->CSSetShaderResources(0, 3, ci); c->CSSetUnorderedAccessViews(0, 1, t.mipOut[0].GetAddressOf(), nullptr); c->CSSetShader(compose.Get(), nullptr, 0); c->Dispatch(W / 8, W / 8, 1); c->CSSetUnorderedAccessViews(0, 2, none, nullptr); }
		auto o = read(col.tex.Get(), 4), g = read(glo.tex.Get(), 4);
		for (int y = 0; y < 512; ++y) for (int x = 0; x < 256; ++x) { float sx = (x - 128) / 120.f; if (fabsf(sx) >= 1) continue; float an = 3.14159265f + asinf(sx), uu = .05f + .9f * an / 6.2831853f, vv = .05f + .9f * y / 512; auto* p = &o[(int(vv * W) * W + int(uu * W)) * 4]; float al = p[3] / 255.f; int skin[3]{ 225, 170, 145 }; std::uint32_t cc = 0xFF000000; for (int j = 0; j < 3; ++j) cc |= std::uint32_t(p[j] * al + skin[j] * (1 - al)) << (16 - 8 * j); sheet[y * 1024 + i * 256 + x] = cc; int gg = g[(int(vv * W) * W + int(uu * W)) * 4 + 3]; sheet[(y + 512) * 1024 + i * 256 + x] = 0xFF000000 | gg * 0x10101; }
	} }
	Bmp("wet.bmp", 1024, 1024, sheet); printf("failures: %d\n", fail); return fail;
}
