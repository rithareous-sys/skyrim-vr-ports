// Kagura Style Armor Break (KSAB) - desk test of the 1.3.0 shader injection hooks, not part of the mod.
// Copyright (C) 2026 miyata0105
// SPDX-License-Identifier: GPL-3.0-or-later
//
// usage: hook_test <folder with CommunityShaders.dll (fake_cs)> <Shaders folder>
// Loads the stand-in CommunityShaders.dll, installs KSAB's hooks (src/ShaderInject.h) and compiles Lighting.hlsl and
// Utility.hlsl both ways. Prints, per compile, whether it succeeded and whether the result has KSAB's tear constant buffer
// (D3DReflect), and the hook's log lines.
#include "ShaderInject.h"

#include <d3dcompiler.h>

#include <cstdio>
#include <iostream>

namespace
{
	void PrintLog(const std::string& a_line) { std::cout << "  [log] " << a_line << '\n'; }

	using CompileExport = HRESULT (*)(const wchar_t*, const char* const*, const char*, ID3DBlob**, ID3DBlob**);

	// "yes" if the compiled shader reads a constant buffer with KKTearParams in it
	const char* HasTear(ID3DBlob* a_code)
	{
		ID3D11ShaderReflection* refl = nullptr;
		if (FAILED(D3DReflect(a_code->GetBufferPointer(), a_code->GetBufferSize(), IID_ID3D11ShaderReflection, reinterpret_cast<void**>(&refl))))
			return "?";
		D3D11_SHADER_DESC desc{};
		refl->GetDesc(&desc);
		bool found = false;
		for (UINT i = 0; i < desc.ConstantBuffers && !found; ++i) {
			auto*                    cb = refl->GetConstantBufferByIndex(i);
			D3D11_SHADER_BUFFER_DESC cbd{};
			cb->GetDesc(&cbd);
			for (UINT v = 0; v < cbd.Variables; ++v) {
				D3D11_SHADER_VARIABLE_DESC vd{};
				cb->GetVariableByIndex(v)->GetDesc(&vd);
				if (std::string(vd.Name) == "KKTearParams")
					found = true;
			}
		}
		refl->Release();
		return found ? "yes" : "no";
	}
}

int wmain(int argc, wchar_t** argv)
{
	if (argc != 3) {
		std::cerr << "usage: hook_test <folder with CommunityShaders.dll> <Shaders folder>\n";
		return 3;
	}
	const std::filesystem::path dllDir = argv[1], shaders = argv[2];
	HMODULE                     cs = LoadLibraryW((dllDir / L"CommunityShaders.dll").c_str());
	if (!cs) {
		std::cerr << "cannot load CommunityShaders.dll\n";
		return 3;
	}
	KSABInject::Hook::Install(true, PrintLog, true);
	auto oldWay = reinterpret_cast<CompileExport>(GetProcAddress(cs, "CompileOld"));
	auto newWay = reinterpret_cast<CompileExport>(GetProcAddress(cs, "CompileNew"));

	struct Case
	{
		const wchar_t*           file;
		const char*              target;
		std::vector<const char*> defines;
		const char*              label;
	};
	const Case cases[] = {
		{ L"Lighting.hlsl", "ps_5_0", { "PSHADER", "SKINNED", "SPECULAR", nullptr }, "Lighting PS skinned armour" },
		{ L"Lighting.hlsl", "ps_5_0", { "PSHADER", "FACEGEN", "SKINNED", "MODELSPACENORMALS", nullptr }, "Lighting PS FaceGen" },
		{ L"Lighting.hlsl", "vs_5_0", { "VSHADER", "SKINNED", nullptr }, "Lighting VS skinned" },
		{ L"Utility.hlsl", "ps_5_0", { "PSHADER", "RENDER_DEPTH", "SKINNED", nullptr }, "Utility PS depth" },
		{ L"Utility.hlsl", "vs_5_0", { "VSHADER", "RENDER_SHADOWMAP", "SKINNED", nullptr }, "Utility VS shadow map" },
	};
	int failures = 0;
	for (auto way : { 0, 1 }) {
		for (auto& c : cases) {
			ID3DBlob* code = nullptr;
			ID3DBlob* errors = nullptr;
			const HRESULT hr = (way ? newWay : oldWay)((shaders / c.file).c_str(), c.defines.data(), c.target, &code, &errors);
			std::cout << (way ? "2.0 way (D3DPreprocess)    " : "1.9 way (D3DCompileFromFile) ") << c.label << ": "
					  << (SUCCEEDED(hr) && code ? "compiled" : "FAILED") << ", tear buffer " << (code ? HasTear(code) : "-") << '\n';
			if (FAILED(hr) || !code) {
				++failures;
				if (errors)
					std::cout << "    " << KSABInject::Hook::FirstLine(errors) << '\n';
			}
			if (code)
				code->Release();
			if (errors)
				errors->Release();
		}
	}
	std::cout << KSABInject::Hook::Summary() << '\n';
	return failures ? 1 : 0;
}
