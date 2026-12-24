// SPDX-License-Identifier: GPL-3.0-or-later
// Wet and Sweat, game plugin: the "WFR Sweaty Wet Skin" patterns made smooth when they are read (test 73, research
// wet_look_diagnosis.md plan C). Their _s maps are DXT3 at 4K and nearly flat: most texels 8/255 and the rest a few steps
// (10, 13, 16, 19, 21, 24 ...) in the 4 x 4 blocks of the compression. The skin shader (WetShading.hlsli WetSkin) stretches
// 0.025 .. 0.095 to 0 .. 1, so those steps came out as a hard, nearly two-tone camouflage of shine and no shine (the user's
// 12-05 screenshot). Here: the red channel at 1024 (box average), blurred (three box passes, about 11 texels), 16 bits with
// mips. The values stay what they were on average (a blur keeps the mean: the skin is as glossy overall as before, the hands'
// dark map stays dark), only their steps and blocks become large, gentle patches. The shader is not changed.
// No game code here (FluidGame.cpp reads the file; a desk test can build this on its own).
#pragma once

#include <DirectXTex.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>
#include <string>
#include <vector>

namespace wetwfr
{
	// a_kind: 0 the body's sweat pattern (t58), 1 the body's drops pattern (t59), 2 the hands' (both slots)
	inline bool Smooth(const DirectX::ScratchImage& a_src, int a_kind, DirectX::ScratchImage& o_out, std::string& o_note)
	{
		const DirectX::Image* src = a_src.GetImage(0, 0, 0);
		if (!src || src->width < 16 || src->height < 16) {
			o_note = "no image";
			return false;
		}
		// to 8 bit RGBA (the files are DXT3; anything else is converted)
		DirectX::ScratchImage rgba;
		HRESULT hr;
		if (DirectX::IsCompressed(src->format)) {
			hr = DirectX::Decompress(*src, DXGI_FORMAT_R8G8B8A8_UNORM, rgba);
		} else if (src->format != DXGI_FORMAT_R8G8B8A8_UNORM) {
			hr = DirectX::Convert(*src, DXGI_FORMAT_R8G8B8A8_UNORM, DirectX::TEX_FILTER_DEFAULT, DirectX::TEX_THRESHOLD_DEFAULT, rgba);
		} else {
			hr = rgba.InitializeFromImage(*src);
		}
		const DirectX::Image* im = SUCCEEDED(hr) ? rgba.GetImage(0, 0, 0) : nullptr;
		if (!im) {
			o_note = std::format("could not decode (0x{:08X})", static_cast<std::uint32_t>(hr));
			return false;
		}
		const std::size_t W = im->width, H = im->height;
		const std::size_t w = std::min<std::size_t>(W, 1024), h = std::min<std::size_t>(H, 1024);

		// 1. the red channel at w x h, each texel the average of the source texels under it
		std::vector<float> a(w * h), b(w * h);
		for (std::size_t y = 0; y < h; ++y) {
			const std::size_t y0 = y * H / h, y1 = std::max(y0 + 1, (y + 1) * H / h);
			for (std::size_t x = 0; x < w; ++x) {
				const std::size_t x0 = x * W / w, x1 = std::max(x0 + 1, (x + 1) * W / w);
				std::uint32_t sum = 0;
				for (std::size_t yy = y0; yy < y1; ++yy) {
					const std::uint8_t* row = im->pixels + yy * im->rowPitch;
					for (std::size_t xx = x0; xx < x1; ++xx) {
						sum += row[xx * 4];
					}
				}
				a[y * w + x] = static_cast<float>(sum) / (255.0f * static_cast<float>((y1 - y0) * (x1 - x0)));
			}
		}

		// 2. blurred: three box passes each way (radius 5 at 1024: about a Gaussian of 5.5 texels, gone in about 11)
		const int r = std::max(1, static_cast<int>(5 * w / 1024));
		auto boxPass = [&](const std::vector<float>& in, std::vector<float>& out, bool horizontal) {
			const int n = static_cast<int>(horizontal ? w : h), lines = static_cast<int>(horizontal ? h : w);
			for (int l = 0; l < lines; ++l) {
				auto at = [&](int i) -> float {
					i = std::clamp(i, 0, n - 1);
					return horizontal ? in[static_cast<std::size_t>(l) * w + i] : in[static_cast<std::size_t>(i) * w + l];
				};
				float s = 0;
				for (int i = -r; i <= r; ++i) {
					s += at(i);
				}
				for (int i = 0; i < n; ++i) {
					const float v = s / static_cast<float>(2 * r + 1);
					if (horizontal) {
						out[static_cast<std::size_t>(l) * w + i] = v;
					} else {
						out[static_cast<std::size_t>(i) * w + l] = v;
					}
					s += at(i + r + 1) - at(i - r);
				}
			}
		};
		for (int pass = 0; pass < 3; ++pass) {
			boxPass(a, b, true);
			boxPass(b, a, false);
		}

		// 3. (for the log) its range, 2nd .. 99.5th percentile
		std::vector<float> sorted(a);
		std::sort(sorted.begin(), sorted.end());
		const float lo = sorted[sorted.size() * 2 / 100];
		const float hi = sorted[std::min(sorted.size() - 1, sorted.size() * 995 / 1000)];
		// what the shader stretches back (WetShading.hlsli WetSkin: wS = (v - 0.025) / 0.07, wD = (v - 0.025) / 0.08). The top is
		// held below the point where WetSkin adds glossy specks (wS 0.7 .. 1, wD 0.6 .. 1): the sweat's broad patches keep a
		// gentle share of them, the drops' none (the user, 11-26: large soft patches and runs only, no dots)
		const float top = a_kind == 0 ? 0.85f : (a_kind == 1 ? 0.55f : 0.65f);
		const float span = a_kind == 1 ? 0.08f : 0.07f;

		// 4. 16 bits (8 would bring the steps back: the range is only 18 of 255), with mips (the skin reads it through SampleGrad)
		DirectX::ScratchImage flat;
		if (FAILED(flat.Initialize2D(DXGI_FORMAT_R16_UNORM, w, h, 1, 1))) {
			o_note = "no memory";
			return false;
		}
		const DirectX::Image* fi = flat.GetImage(0, 0, 0);
		for (std::size_t y = 0; y < h; ++y) {
			auto* row = reinterpret_cast<std::uint16_t*>(fi->pixels + y * fi->rowPitch);
			for (std::size_t x = 0; x < w; ++x) {
				const float raw = std::clamp(a[y * w + x], 0.0f, 0.025f + span * top);
				row[x] = static_cast<std::uint16_t>(std::lround(raw * 65535.0f));
			}
		}
		hr = DirectX::GenerateMipMaps(*fi, DirectX::TEX_FILTER_BOX, 0, o_out);
		if (FAILED(hr)) {
			o_note = std::format("no mips (0x{:08X})", static_cast<std::uint32_t>(hr));
			return false;
		}
		o_note = std::format("smoothed {}x{} -> {}x{} R16 ({} mips), range {:.4f} .. {:.4f}, blur {} x3, top {:.2f}", W, H, w, h,
			o_out.GetMetadata().mipLevels, lo, hi, r, top);
		return true;
	}
}
