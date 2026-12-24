// Kagura Style Armor Break (KSAB) - shader source injection, the hooks (1.3.0).
// Copyright (C) 2026 miyata0105
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Community Shaders (and its forks: Bottled Shaders, other builds - all ship as CommunityShaders.dll) compile the game's
// shaders from Data\Shaders\*.hlsl with D3DCOMPILER_47.dll, which they import by name. KSAB replaces three entries of
// CommunityShaders.dll's import table, and only for Lighting.hlsl / Utility.hlsl puts the tear code into the source
// (ShaderInjectCore.h) before Community Shaders hands it on:
//   - D3DPreprocess (Community Shaders 2.0: reads the file, preprocesses it, keys its caches on the result, compiles that)
//   - D3DCompileFromFile (1.9.x and Bottled Shaders: compile straight from the file; 2.0 when preprocessing failed)
//   - D3DCompile: a Lighting.hlsl / Utility.hlsl source not preprocessed yet is injected too (another mod's
//     D3DCompileFromFile hook outside this one - Wet and Sweat's, made the same way - read the file, put its part in and
//     hands it on here), and if an injected source does not compile, the original source is compiled instead, so a
//     Community Shaders version that the tear code does not fit loses the holes, not the shader.
// With another mod hooking the same entries the same way (each calls what was there before it), both mods' code goes in,
// whichever hooked last.
// A source that already has the tear code (the patched files of KSAB 1.2.x, a local build) is left alone, and nothing is
// injected without Data\Shaders\KSAB\Tear.hlsli (the include would fail) or with bShaderInject=0.
// Community Shaders keeps compiled shaders on disk and reuses them while the .hlsl file is older than the cache, without
// compiling again: after installing or removing KSAB its shader cache has to be cleared (as with the patched files).
#pragma once

#include "ShaderInjectCore.h"

#include <Windows.h>
#include <d3dcommon.h>

#include <atomic>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <iterator>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace KSABInject::Hook
{
	using LogFn = void (*)(const std::string&);

	using PreprocessFn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, ID3DBlob**, ID3DBlob**);
	using CompileFn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR, UINT, UINT,
		ID3DBlob**, ID3DBlob**);
	using CompileFromFileFn = HRESULT(WINAPI*)(LPCWSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**,
		ID3DBlob**);

	inline LogFn             g_log = nullptr;
	inline bool              g_enabled = true;
	inline std::atomic<bool> g_installed{ false };
	inline PreprocessFn      g_preprocess = nullptr;
	inline CompileFn         g_compile = nullptr;
	inline CompileFromFileFn g_compileFromFile = nullptr;

	// counts since the start, [0] Lighting, [1] Utility
	inline std::atomic<std::uint32_t> g_injected[2]{};
	inline std::atomic<std::uint32_t> g_leftAlone[2]{};
	inline std::atomic<std::uint32_t> g_fellBack[2]{};

	inline std::mutex            g_onceLock;
	inline std::set<std::string> g_once;

	inline void LogOnce(const std::string& a_key, const std::string& a_line)
	{
		if (!g_log)
			return;
		{
			std::scoped_lock l(g_onceLock);
			if (!g_once.insert(a_key).second)
				return;
		}
		g_log(a_line);
	}

	inline const char* FileName(File a_f) { return a_f == File::Lighting ? "Lighting.hlsl" : "Utility.hlsl"; }

	// UTF-8 text of a path, for the log (never throws, unlike path::string() with characters outside the code page)
	inline std::string U8(const std::filesystem::path& a_p)
	{
		const std::wstring& w = a_p.native();
		const int           n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
		std::string         s(n > 0 ? n : 0, '\0');
		if (n > 0)
			WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
		return s;
	}

	// a source name as Community Shaders passes it: UTF-8 (2.0 converts its path so) when it is valid UTF-8, else the code page
	inline std::filesystem::path PathFromName(const char* a_name)
	{
		const int    len = static_cast<int>(std::strlen(a_name));
		int          n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, a_name, len, nullptr, 0);
		UINT         cp = n > 0 ? CP_UTF8 : CP_ACP;
		if (n <= 0)
			n = MultiByteToWideChar(CP_ACP, 0, a_name, len, nullptr, 0);
		std::wstring w(n > 0 ? n : 0, L'\0');
		if (n > 0)
			MultiByteToWideChar(cp, cp == CP_UTF8 ? MB_ERR_INVALID_CHARS : 0, a_name, len, w.data(), n);
		return std::filesystem::path(w);
	}

	inline std::string FirstLine(ID3DBlob* a_blob)
	{
		if (!a_blob || !a_blob->GetBufferPointer())
			return {};
		std::string s(static_cast<const char*>(a_blob->GetBufferPointer()), a_blob->GetBufferSize());
		auto        nl = s.find_first_of("\r\n");
		if (nl != std::string::npos)
			s.resize(nl);
		while (!s.empty() && s.back() == '\0')
			s.pop_back();
		return s.size() > 300 ? s.substr(0, 300) : s;
	}

	inline void Release(ID3DBlob** a_blob)
	{
		if (a_blob && *a_blob) {
			(*a_blob)->Release();
			*a_blob = nullptr;
		}
	}

	// Data\Shaders\KSAB\Tear.hlsli next to the shader being compiled (checked once per folder)
	inline bool HasTearInclude(const std::filesystem::path& a_shader)
	{
		static std::mutex                                 lock;
		static std::vector<std::pair<std::wstring, bool>> seen;
		const auto                                        dir = a_shader.parent_path().wstring();
		std::scoped_lock                                  l(lock);
		for (auto& [d, ok] : seen)
			if (d == dir)
				return ok;
		std::error_code ec;
		const bool      ok = std::filesystem::exists(a_shader.parent_path() / L"KSAB" / L"Tear.hlsli", ec);
		seen.emplace_back(dir, ok);
		return ok;
	}

	// the injected source, or nothing (then the original goes on unchanged)
	inline std::optional<std::string> Prepare(File a_file, std::string_view a_src, const std::filesystem::path& a_path)
	{
		const int i = a_file == File::Lighting ? 0 : 1;
		if (!g_enabled)
			return std::nullopt;
		if (!HasTearInclude(a_path)) {
			LogOnce("notear", "shader injection: " + U8(a_path.parent_path() / L"KSAB" / L"Tear.hlsli") +
			                      " not found - nothing injected, no holes");
			++g_leftAlone[i];
			return std::nullopt;
		}
		auto r = Inject(a_file, a_src);
		if (r.alreadyPatched) {
			LogOnce(std::string("already") + FileName(a_file),
				std::string("shader injection: ") + FileName(a_file) +
					" already has the tear code (patched files of KSAB 1.2.x or a local build) - used as it is");
			++g_leftAlone[i];
			return std::nullopt;
		}
		if (!r.injected) {
			LogOnce(std::string("fail") + FileName(a_file) + r.note,
				std::string("shader injection: this ") + FileName(a_file) + " does not fit (" + r.note +
					") - left as it is, no holes from it. Choose \"No holes\" in the installer or set bShaderInject=0 to silence this");
			++g_leftAlone[i];
			return std::nullopt;
		}
		if (r.tolerant)
			LogOnce(std::string("tol") + FileName(a_file), std::string("shader injection: ") + FileName(a_file) +
			                                                   " needed the whitespace-tolerant anchors (a Community Shaders version KSAB was not made for)");
		++g_injected[i];
		return std::move(r.text);
	}

	// ---------------------------------------------------------------- Community Shaders 2.0: D3DPreprocess, then D3DCompile
	// What the last injected preprocess on this thread needs to redo it without the tear code, if its compile fails.
	struct Redo
	{
		bool                                             valid = false;
		File                                             file{};
		std::string                                      name;
		std::string                                      original;      // the file as Community Shaders read it
		std::vector<std::pair<std::string, std::string>> defines;       // copied: the caller's array is gone by then
		std::vector<bool>                                hasDefinition;
		ID3DInclude*                                     include = nullptr;  // Community Shaders' handler, alive until its compile
		std::size_t                                      resultHash = 0;     // the injected preprocessed text handed back
	};
	inline thread_local Redo t_redo;

	inline std::string_view BlobText(ID3DBlob* a_blob)
	{
		std::string_view s(static_cast<const char*>(a_blob->GetBufferPointer()), a_blob->GetBufferSize());
		while (!s.empty() && s.back() == '\0')
			s.remove_suffix(1);
		return s;
	}

	inline HRESULT WINAPI HookPreprocess(LPCVOID a_src, SIZE_T a_size, LPCSTR a_name, const D3D_SHADER_MACRO* a_defines, ID3DInclude* a_include,
		ID3DBlob** a_out, ID3DBlob** a_errors)
	{
		std::optional<File> file = a_src && a_name ? Classify(a_name) : std::nullopt;
		if (file) {
			t_redo.valid = false;
			const std::string_view src(static_cast<const char*>(a_src), a_size);
			if (auto injected = Prepare(*file, src, PathFromName(a_name))) {
				const HRESULT hr = g_preprocess(injected->data(), injected->size(), a_name, a_defines, a_include, a_out, a_errors);
				if (SUCCEEDED(hr) && a_out && *a_out) {
					auto& r = t_redo;
					r.file = *file;
					r.name = a_name;
					r.original.assign(src);
					r.defines.clear();
					r.hasDefinition.clear();
					for (auto d = a_defines; d && d->Name; ++d) {
						r.defines.emplace_back(d->Name, d->Definition ? d->Definition : "");
						r.hasDefinition.push_back(d->Definition != nullptr);
					}
					r.include = a_include;
					r.resultHash = std::hash<std::string_view>{}(BlobText(*a_out));
					r.valid = true;
					return hr;
				}
				const int i = *file == File::Lighting ? 0 : 1;
				--g_injected[i];
				++g_fellBack[i];
				LogOnce(std::string("ppfail") + FileName(*file), std::string("shader injection: preprocessing the injected ") + FileName(*file) +
				                                                     " failed (" + FirstLine(a_errors ? *a_errors : nullptr) +
				                                                     ") - the original is used, no holes from it");
				Release(a_out);
				Release(a_errors);
			}
		}
		return g_preprocess(a_src, a_size, a_name, a_defines, a_include, a_out, a_errors);
	}

	// a source as read from the file, not preprocessed yet: it still has #include lines (a preprocessed one has none)
	inline bool NotPreprocessed(std::string_view a_src)
	{
		for (std::size_t p = 0; p < a_src.size();) {
			std::size_t e = a_src.find('\n', p);
			if (e == std::string_view::npos)
				e = a_src.size();
			std::size_t q = p;
			while (q < e && (a_src[q] == ' ' || a_src[q] == '\t'))
				++q;
			if (q < e && a_src[q] == '#') {
				++q;
				while (q < e && (a_src[q] == ' ' || a_src[q] == '\t'))
					++q;
				if (a_src.substr(q, 7) == "include")
					return true;
			}
			p = e + 1;
		}
		return false;
	}

	inline HRESULT WINAPI HookCompile(LPCVOID a_src, SIZE_T a_size, LPCSTR a_name, const D3D_SHADER_MACRO* a_defines, ID3DInclude* a_include,
		LPCSTR a_entry, LPCSTR a_target, UINT a_flags1, UINT a_flags2, ID3DBlob** a_code, ID3DBlob** a_errors)
	{
		// 1.3.0: a Lighting.hlsl / Utility.hlsl source that is not preprocessed yet comes here when another mod's
		// D3DCompileFromFile hook outside this one (Wet and Sweat's, made the same way) read the file, put its own part in
		// and hands it on: put the tear code in too, so both mods' code is there whichever hooked last. If that does not
		// compile, the source is compiled as it came (with the other mod's part, without the holes).
		if (std::optional<File> file = a_src && a_name ? Classify(a_name) : std::nullopt) {
			std::string_view src(static_cast<const char*>(a_src), a_size);
			while (!src.empty() && src.back() == '\0')
				src.remove_suffix(1);
			if (NotPreprocessed(src)) {
				if (auto injected = Prepare(*file, src, PathFromName(a_name))) {
					const HRESULT hr = g_compile(injected->data(), injected->size(), a_name, a_defines, a_include, a_entry, a_target, a_flags1,
						a_flags2, a_code, a_errors);
					if (SUCCEEDED(hr))
						return hr;
					const int i = *file == File::Lighting ? 0 : 1;
					--g_injected[i];
					++g_fellBack[i];
					LogOnce(std::string("csfail") + FileName(*file), std::string("shader injection: the injected ") + FileName(*file) +
					                                                     " does not compile (" + FirstLine(a_errors ? *a_errors : nullptr) +
					                                                     ") - compiling it without the holes instead");
					Release(a_code);
					Release(a_errors);
				}
				return g_compile(a_src, a_size, a_name, a_defines, a_include, a_entry, a_target, a_flags1, a_flags2, a_code, a_errors);
			}
		}
		HRESULT hr = g_compile(a_src, a_size, a_name, a_defines, a_include, a_entry, a_target, a_flags1, a_flags2, a_code, a_errors);
		if (SUCCEEDED(hr) || !a_src || !a_name || !t_redo.valid || t_redo.name != a_name)
			return hr;
		std::string_view src(static_cast<const char*>(a_src), a_size);
		while (!src.empty() && src.back() == '\0')
			src.remove_suffix(1);
		if (std::hash<std::string_view>{}(src) != t_redo.resultHash)
			return hr;  // not the text KSAB injected
		auto& r = t_redo;
		r.valid = false;
		const int i = r.file == File::Lighting ? 0 : 1;
		LogOnce(std::string("cfail") + FileName(r.file), std::string("shader injection: the injected ") + FileName(r.file) + " does not compile (" +
		                                                     FirstLine(a_errors ? *a_errors : nullptr) +
		                                                     ") - compiling the original instead, no holes from it");
		std::vector<D3D_SHADER_MACRO> defs;
		for (std::size_t k = 0; k < r.defines.size(); ++k)
			defs.push_back({ r.defines[k].first.c_str(), r.hasDefinition[k] ? r.defines[k].second.c_str() : nullptr });
		defs.push_back({ nullptr, nullptr });
		ID3DBlob* pre = nullptr;
		ID3DBlob* preErr = nullptr;
		if (SUCCEEDED(g_preprocess(r.original.data(), r.original.size(), a_name, defs.data(), r.include, &pre, &preErr)) && pre) {
			Release(a_code);
			Release(a_errors);
			const auto text = BlobText(pre);
			hr = g_compile(text.data(), text.size(), a_name, nullptr, nullptr, a_entry, a_target, a_flags1, a_flags2, a_code, a_errors);
			--g_injected[i];
			++g_fellBack[i];
		}
		Release(&pre);
		Release(&preErr);
		return hr;
	}

	// ---------------------------------------------------------------- Community Shaders 1.9.x, Bottled Shaders: D3DCompileFromFile
	inline std::string Narrow(LPCWSTR a_w)
	{
		const int n = WideCharToMultiByte(CP_ACP, 0, a_w, -1, nullptr, 0, nullptr, nullptr);
		std::string s(n > 0 ? n - 1 : 0, '\0');
		if (n > 1)
			WideCharToMultiByte(CP_ACP, 0, a_w, -1, s.data(), n, nullptr, nullptr);
		return s;
	}

	inline HRESULT WINAPI HookCompileFromFile(LPCWSTR a_file, const D3D_SHADER_MACRO* a_defines, ID3DInclude* a_include, LPCSTR a_entry,
		LPCSTR a_target, UINT a_flags1, UINT a_flags2, ID3DBlob** a_code, ID3DBlob** a_errors)
	{
		if (a_file) {
			const std::filesystem::path path(a_file);
			if (auto file = Classify(U8(path.filename()))) {
				std::ifstream     in(path, std::ios::binary);
				const std::string src((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
				if (!src.empty()) {
					if (auto injected = Prepare(*file, src, path)) {
						const std::string name = Narrow(a_file);
						const HRESULT     hr = g_compile(injected->data(), injected->size(), name.c_str(), a_defines, a_include, a_entry, a_target,
								a_flags1, a_flags2, a_code, a_errors);
						if (SUCCEEDED(hr))
							return hr;
						const int i = *file == File::Lighting ? 0 : 1;
						--g_injected[i];
						++g_fellBack[i];
						LogOnce(std::string("cffail") + FileName(*file), std::string("shader injection: the injected ") + FileName(*file) +
						                                                     " does not compile (" + FirstLine(a_errors ? *a_errors : nullptr) +
						                                                     ") - compiling the original instead, no holes from it");
						Release(a_code);
						Release(a_errors);
					}
				}
			}
		}
		return g_compileFromFile(a_file, a_defines, a_include, a_entry, a_target, a_flags1, a_flags2, a_code, a_errors);
	}

	// ---------------------------------------------------------------- import table
	// Points one import of a_module to a_hook. a_store receives the previous target before the entry is changed.
	inline bool PatchImport(HMODULE a_module, const char* a_dll, const char* a_func, void* a_hook, void** a_store)
	{
		auto       base = reinterpret_cast<std::uint8_t*>(a_module);
		const auto dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
		if (dos->e_magic != IMAGE_DOS_SIGNATURE)
			return false;
		const auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
		const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
		if (!dir.VirtualAddress)
			return false;
		HMODULE    target = GetModuleHandleA(a_dll);
		void*      exported = target ? reinterpret_cast<void*>(GetProcAddress(target, a_func)) : nullptr;
		for (auto imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); imp->Name; ++imp) {
			if (_stricmp(reinterpret_cast<const char*>(base + imp->Name), a_dll) != 0)
				continue;
			auto thunk = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->FirstThunk);
			auto names = imp->OriginalFirstThunk ? reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->OriginalFirstThunk) : nullptr;
			for (; thunk->u1.Function; ++thunk, names = names ? names + 1 : nullptr) {
				bool match = false;
				if (names && !IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) {
					auto byName = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData);
					match = std::strcmp(reinterpret_cast<const char*>(byName->Name), a_func) == 0;
				} else {
					match = exported && reinterpret_cast<void*>(thunk->u1.Function) == exported;
				}
				if (!match)
					continue;
				DWORD old = 0;
				if (!VirtualProtect(&thunk->u1.Function, sizeof(thunk->u1.Function), PAGE_READWRITE, &old))
					return false;
				*a_store = reinterpret_cast<void*>(thunk->u1.Function);
				thunk->u1.Function = reinterpret_cast<ULONG_PTR>(a_hook);
				VirtualProtect(&thunk->u1.Function, sizeof(thunk->u1.Function), old, &old);
				return true;
			}
		}
		return false;
	}

	// Call at plugin load and again at kPostLoad (Community Shaders may load after KSAB). True once hooked.
	inline bool Install(bool a_enabled, LogFn a_log, bool a_lastTry)
	{
		if (g_installed)
			return true;
		g_log = a_log;
		g_enabled = a_enabled;
		if (!a_enabled) {
			if (a_lastTry && g_log)
				g_log("shader injection: off (bShaderInject=0) - holes only with patched Lighting.hlsl / Utility.hlsl files");
			return false;
		}
		HMODULE cs = GetModuleHandleW(L"CommunityShaders.dll");
		if (!cs) {
			if (a_lastTry && g_log)
				g_log("shader injection: CommunityShaders.dll is not loaded (no Community Shaders / Bottled Shaders) - see \"holes:\" below for the texture mode");
			return false;
		}
		constexpr const char* dll = "D3DCOMPILER_47.dll";
		g_installed = true;
		// D3DCompile first: both paths compile the injected text with it. Without it nothing else is hooked.
		const bool c = PatchImport(cs, dll, "D3DCompile", reinterpret_cast<void*>(&HookCompile), reinterpret_cast<void**>(&g_compile));
		if (!c) {
			g_enabled = false;
			if (g_log)
				g_log("shader injection: CommunityShaders.dll does not import D3DCompile - nothing injected, no holes");
			return true;
		}
		const bool pp = PatchImport(cs, dll, "D3DPreprocess", reinterpret_cast<void*>(&HookPreprocess), reinterpret_cast<void**>(&g_preprocess));
		const bool cf = PatchImport(cs, dll, "D3DCompileFromFile", reinterpret_cast<void*>(&HookCompileFromFile),
			reinterpret_cast<void**>(&g_compileFromFile));
		if (g_log) {
			g_log(std::format("shader injection: hooked CommunityShaders.dll (D3DPreprocess {}, D3DCompileFromFile {}, D3DCompile {})",
				pp ? "yes" : "no", cf ? "yes" : "no", c ? "yes" : "no"));
			if (!pp && !cf)
				g_log("shader injection: neither D3DPreprocess nor D3DCompileFromFile is imported - this Community Shaders build compiles "
					  "another way, no holes");
		}
		return true;
	}

	inline std::string Summary()
	{
		return std::format(
			"shader injection so far: Lighting.hlsl {} injected / {} left alone / {} fell back, Utility.hlsl {} / {} / {}{}",
			g_injected[0].load(), g_leftAlone[0].load(), g_fellBack[0].load(), g_injected[1].load(), g_leftAlone[1].load(),
			g_fellBack[1].load(),
			g_installed && g_enabled && g_injected[0] + g_injected[1] + g_leftAlone[0] + g_leftAlone[1] + g_fellBack[0] + g_fellBack[1] == 0 ?
				" (none compiled yet: Community Shaders took them from its shader cache. If there are no holes, clear that cache)" :
				"");
	}
}
