// paints tears into a texture on the software GPU and saves the result, plus a front view of the garment with it
#include "../ksab/src/TexBake.h"
#include <cstdio>
#include <fstream>
using namespace TexBake;
struct CB { float p[4]{ 0, .08f, .08f, .85f }, seed[4]{ 14.6f, 11.5f, 8.4f, .06f }, style[4]{ .35f, .6f, .55f, .3f }, br[4]{ 6, 8, 98, 8 }, bu[4]{ 6, -8, 70, 9 }, cr[4]{ 0, 5, 66, 7 }, th[4]{ 8, 3, 55, 9 }, sc[4]{ 1, .35f, .7f, .03f }, bl[4]{}; };
static void Bmp(const char* n, int w, int h, const std::vector<std::uint32_t>& px)
{
	std::ofstream f(n, std::ios::binary);
	std::uint32_t hd[13]{ 54u + w * h * 4, 0, 54, 40, (std::uint32_t)w, (std::uint32_t)-h, 1 | 32 << 16, 0 };
	f.write("BM", 2); f.write((char*)hd, 52);
	f.write((const char*)px.data(), px.size() * 4);
}
int main()
{
	ComPtr<ID3D11Device> dev; ComPtr<ID3D11DeviceContext> ctx;
	D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
	if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx))) return puts("no device"), 1;
	Shaders sh;
	if (!sh.Create(dev.Get(), std::filesystem::absolute("ksab/shaders/KSAB/TearBake.hlsl"))) return printf("shader: %s\n", sh.error.c_str()), 1;
	Mesh m; const int A = 64, Z = 48;  // a tube around the torso and hips, z 50..115
	for (int j = 0; j <= Z; ++j) for (int i = 0; i <= A; ++i) {
		float a = i * 6.2831853f / A, z = 50 + 65.f * j / Z, r = 11 + 2.5f * cosf((z - 72) * .12f);
		m.pos.push_back({ r * 1.2f * sinf(a), -r * .8f * cosf(a), z });
		m.uv.push_back({ .05f + .9f * i / A, .95f - .9f * j / Z });
	}
	for (int j = 0; j < Z; ++j) for (int i = 0; i < A; ++i) { std::uint32_t q = j * (A + 1) + i; for (auto v : { q, q + 1, q + A + 1, q + 1, q + A + 2, q + A + 1 }) m.idx.push_back(v); }
	const int S = 1024; std::vector<std::uint32_t> src(S * S);
	for (int y = 0; y < S; ++y) for (int x = 0; x < S; ++x) src[y * S + x] = ((x / 8 + y / 8) & 1) ? 0x80A05030 : 0x80904020;  // alpha 0.5: must be ignored
	D3D11_TEXTURE2D_DESC d{}; d.Width = d.Height = S; d.MipLevels = d.ArraySize = 1; d.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB; d.SampleDesc.Count = 1; d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	D3D11_SUBRESOURCE_DATA in{ src.data(), S * 4, 0 }; ComPtr<ID3D11Texture2D> st; ComPtr<ID3D11ShaderResourceView> sv;
	dev->CreateTexture2D(&d, &in, &st); dev->CreateShaderResourceView(st.Get(), nullptr, &sv);
	auto map = Rasterise(m, S / 2, S / 2); auto pos = Upload(dev.Get(), map);
	Target t; if (!pos || !t.Create(dev.Get(), sv.Get(), 2048)) return puts("target"), 1;
	int fail = 0;
	{  // against the mod's own table (no region bias, torn share by threshold), over 24 seeds
		const float want[3][2]{ { .15f, 26.9f }, { .35f, 55.3f }, { .6f, 79.1f } };
		for (auto& w : want) { double sum = 0; for (int k = 0; k < 24; ++k) { CB cb; cb.p[0] = w[0]; cb.style[0] = 0; cb.sc[0] = 0; cb.seed[0] = 7.31f * k; cb.seed[1] = 5.77f * k; cb.seed[2] = 41.9f + 4.19f * k;
			Run(ctx.Get(), sh, t, sv.Get(), pos.Get(), &cb, false);
			D3D11_TEXTURE2D_DESC q{}; t.tex->GetDesc(&q); q.Usage = D3D11_USAGE_STAGING; q.BindFlags = 0; q.CPUAccessFlags = D3D11_CPU_ACCESS_READ; ComPtr<ID3D11Texture2D> rr; dev->CreateTexture2D(&q, nullptr, &rr); ctx->CopyResource(rr.Get(), t.tex.Get()); D3D11_MAPPED_SUBRESOURCE ms{}; ctx->Map(rr.Get(), 0, D3D11_MAP_READ, 0, &ms);
			int g = 0, a = 0; for (int y = 60; y < S - 60; y += 3) for (int x = 60; x < S - 60; x += 3) { ++a; g += ((unsigned char*)ms.pData)[y * ms.RowPitch + x * 4 + 3] < 128; } sum += 100. * g / a; }
			printf("table: threshold %.2f torn %.1f%%, the mod says %.1f%%\n", w[0], sum / 24, w[1]); if (fabs(sum / 24 - w[1]) > 7) ++fail; }
	}
	double last = -1; std::vector<std::uint32_t> sheet(S * S, 0xFFFFFFFF); int n = 0;
	auto look = [&](UINT mip) { D3D11_TEXTURE2D_DESC q{}; t.tex->GetDesc(&q); q.Usage = D3D11_USAGE_STAGING; q.BindFlags = 0; q.CPUAccessFlags = D3D11_CPU_ACCESS_READ; ComPtr<ID3D11Texture2D> r; dev->CreateTexture2D(&q, nullptr, &r); ctx->CopyResource(r.Get(), t.tex.Get()); D3D11_MAPPED_SUBRESOURCE ms{}; ctx->Map(r.Get(), mip, D3D11_MAP_READ, 0, &ms); int w = S >> mip; std::vector<std::uint32_t> o(w * w); for (int y = 0; y < w; ++y) memcpy(&o[y * w], (char*)ms.pData + y * ms.RowPitch, w * 4); return o; };
	for (float thr : { 0.f, .15f, .35f, .6f }) {
		CB cb; cb.p[0] = thr;
		if (!Run(ctx.Get(), sh, t, sv.Get(), pos.Get(), &cb, false)) return puts("run"), 1;
		auto o = look(0); int gone = 0, all = 0, worst = 0;
		for (int y = 60; y < S - 60; ++y) for (int x = 60; x < S - 60; ++x) { ++all; gone += (o[y * S + x] >> 24) < 128; if (thr == 0) for (int c = 0; c < 24; c += 8) worst = std::max(worst, abs((int)(o[y * S + x] >> c & 255) - (int)(src[y * S + x] >> c & 255))); }
		auto o3 = look(3); int g3 = 0, a3 = 0; for (int y = 8; y < 120; ++y) for (int x = 8; x < 120; ++x) { ++a3; g3 += (o3[y * 128 + x] >> 24) < 128; }
		double cov = 100. * gone / all;
		printf("threshold %.2f: %.1f%% gone (mip 3: %.1f%%), colour error untorn %d\n", thr, cov, 100. * g3 / a3, worst);
		if (cov < last || (thr == 0 && (gone || worst > 1)) || (thr > .3 && cov < 5)) ++fail;
		last = cov;
		for (int y = 0; y < 512; ++y) for (int x = 0; x < 512; ++x) {  // front half of the tube
			float sx = (x - 256) / 128.f; std::uint32_t c = 0xFFB0C8F0;  // "skin" behind (b, g, r)
			if (fabsf(sx) < 1) { float a = 3.14159265f + asinf(sx); float u = .05f + .9f * a / 6.2831853f, v = .05f + .9f * y / 512; auto p = o[int(v * S) * S + int(u * S)]; if ((p >> 24) >= 128) c = 0xFF000000 | (p & 255) << 16 | (p & 0xFF00) | (p >> 16 & 255); } else c = 0xFFFFFFFF;
			sheet[(y + (n / 2) * 512) * S + x + (n % 2) * 512] = c;
		}
		++n;
	}
	ComPtr<ID3D11ComputeShader> left; ctx->CSGetShader(&left, nullptr, nullptr); if (left) ++fail;
	Bmp("bake.bmp", S, S, sheet);
	printf("failures: %d\n", fail); return fail;
}
