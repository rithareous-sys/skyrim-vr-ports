// Kagura Style Armor Break (KSAB) - desk test of the 1.3.0 shader injection hooks, not part of the mod.
// Copyright (C) 2026 miyata0105
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A stand-in for Community Shaders, built as "CommunityShaders.dll" so that KSAB's hooks find it. It imports
// D3DPreprocess / D3DCompile / D3DCompileFromFile by name as Community Shaders does, and compiles a shader the two ways
// Community Shaders does (an include handler that reads from the shader's folder, as theirs):
//   CompileOld - 1.9.x and Bottled Shaders: D3DCompileFromFile
//   CompileNew - 2.0: read the file, D3DPreprocess, then D3DCompile the preprocessed text
#include <Windows.h>
#include <d3dcompiler.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace
{
	struct Include : ID3DInclude
	{
		std::filesystem::path          base;
		std::vector<std::vector<char>> buffers;
		explicit Include(std::filesystem::path a_base) :
			base(std::move(a_base)) {}
		HRESULT __stdcall Open(D3D_INCLUDE_TYPE, LPCSTR a_file, LPCVOID, LPCVOID* a_data, UINT* a_bytes) override
		{
			std::ifstream f(base / a_file, std::ios::binary);
			if (!f)
				return E_FAIL;
			buffers.emplace_back((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
			*a_data = buffers.back().data();
			*a_bytes = static_cast<UINT>(buffers.back().size());
			return S_OK;
		}
		HRESULT __stdcall Close(LPCVOID) override { return S_OK; }
	};

	std::vector<D3D_SHADER_MACRO> Macros(const char* const* a_defines)
	{
		std::vector<D3D_SHADER_MACRO> m;
		for (auto d = a_defines; d && *d; ++d)
			m.push_back({ *d, nullptr });
		m.push_back({ nullptr, nullptr });
		return m;
	}

	constexpr UINT kFlags = D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3;
}

extern "C" __declspec(dllexport) HRESULT CompileOld(const wchar_t* a_path, const char* const* a_defines, const char* a_target, ID3DBlob** a_code,
	ID3DBlob** a_errors)
{
	Include inc(std::filesystem::path(a_path).parent_path());
	auto    m = Macros(a_defines);
	return D3DCompileFromFile(a_path, m.data(), &inc, "main", a_target, kFlags, 0, a_code, a_errors);
}

extern "C" __declspec(dllexport) HRESULT CompileNew(const wchar_t* a_path, const char* const* a_defines, const char* a_target, ID3DBlob** a_code,
	ID3DBlob** a_errors)
{
	Include           inc(std::filesystem::path(a_path).parent_path());
	auto              m = Macros(a_defines);
	std::ifstream     f(a_path, std::ios::binary);
	const std::string src((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
	const std::string name = std::filesystem::path(a_path).string();
	ID3DBlob*         pre = nullptr;
	HRESULT           hr = D3DPreprocess(src.data(), src.size(), name.c_str(), m.data(), &inc, &pre, a_errors);
	if (FAILED(hr) || !pre)
		return FAILED(hr) ? hr : E_FAIL;
	std::string text(static_cast<const char*>(pre->GetBufferPointer()), pre->GetBufferSize());
	pre->Release();
	if (!text.empty() && text.back() == '\0')
		text.pop_back();
	return D3DCompile(text.data(), text.size(), name.c_str(), nullptr, nullptr, "main", a_target, kFlags, 0, a_code, a_errors);
}
