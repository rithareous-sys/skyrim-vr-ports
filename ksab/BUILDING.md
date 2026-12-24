# Building Kagura Style Armor Break 1.4.1

## Requirements
- Windows 10/11 x64
- Visual Studio 2022 (or Build Tools 2022) with "Desktop development with C++" (MSVC v143, Windows SDK), CMake 3.21+, Ninja
  (both come with Visual Studio)
- [vcpkg](https://github.com/microsoft/vcpkg) (set `VCPKG_ROOT`), triplet `x64-windows-static-md`
- git
- Python 3.10+ (only for the shader patches and the helper scripts)
- For the Papyrus scripts: the Creation Kit's `PapyrusCompiler.exe` and its `TESV_Papyrus_Flags.flg`

## 1. CommonLibSSE-NG
The plugin links [CommonLibSSE-NG](https://github.com/alandtse/CommonLibVR) **v9.3.0** (commit
`f82241e5daabfaadace7706bea14a202a7916e9c`), GPL-3.0-or-later with the Modding and Linking exceptions. It is not
included. Put it in `extern/CommonLibSSE-NG`:

```
git clone https://github.com/alandtse/CommonLibVR.git extern/CommonLibSSE-NG
git -C extern/CommonLibSSE-NG checkout v9.3.0
git -C extern/CommonLibSSE-NG submodule update --init --recursive
```

(or, with this folder as a git repository, `git submodule update --init --recursive` using `.gitmodules`), or pass
`-DKSAB_COMMONLIB_DIR=<path>` to CMake.

## 2. Configure and build the DLL
From a "x64 Native Tools Command Prompt for VS 2022" in this folder:

```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release ^
  -DCMAKE_TOOLCHAIN_FILE=%VCPKG_ROOT%/scripts/buildsystems/vcpkg.cmake -DVCPKG_TARGET_TRIPLET=x64-windows-static-md ^
  -DCOMMONLIB_PREBUILT=OFF
cmake --build build --target KSAB
```

- vcpkg installs the dependencies listed in `vcpkg.json` (baseline `99a97de2cb371449d4fb9dc970f2ac562d689ec2`): spdlog,
  fmt, DirectXTK, DirectXMath and the others CommonLibSSE-NG needs.
- CommonLibSSE-NG fetches its instruction-length decoder (hde64 from MinHook v1.3.4) with CMake FetchContent while
  configuring.
- The first build compiles CommonLibSSE-NG and takes a while.
- Output: `build/KSAB.dll`. It is built for Skyrim SE / AE through Address Library (tested on 1.6.1170 only).

The release DLL was built with MSVC 19.44.35229 (VS 2022 17.14), Ninja, Release, CommonLibSSE-NG v9.3.0 with its default options
(SE, AE and VR runtimes enabled), and the vcpkg packages spdlog 1.17.0, fmt 12.1.0, directxtk 2026-03-31.

## 3. Shaders
Since 1.3.0 the only shader file shipped is `shaders/KSAB/Tear.hlsli` (as `Shaders/KSAB/Tear.hlsli`); the plugin adds the
rest while Community Shaders compiles (`src/ShaderInject.h`). Desk tests of that, with the MSVC tools in the path:

```
cl /std:c++20 /EHsc /O2 /utf-8 /I src tools/inject_test.cpp
inject_test <a Lighting.hlsl or Utility.hlsl> <out file>
cl /std:c++20 /EHsc /O2 /utf-8 /LD tools/hook_test/fake_cs.cpp d3dcompiler.lib /Fe:cs/CommunityShaders.dll
cl /std:c++20 /EHsc /O2 /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /I src tools/hook_test/hook_test.cpp d3dcompiler.lib dxguid.lib
hook_test cs <a Shaders folder with KSAB/Tear.hlsli>
```

The patch scripts make the same changes as files (what 1.2.x shipped), for comparison or by hand:
take `Shaders/Lighting.hlsl` and `Shaders/Utility.hlsl` from Community Shaders **2.0.0** or **1.9.1**
(https://github.com/community-shaders/skyrim-community-shaders, tag `v2.0.0` or `v1.9.1`, `package/Shaders/`) or from the
Bottled Shaders **2.0.7** download (Nexus Mods 192816; source https://github.com/InTheBottle/Bottled-Shaders), then:

```
python shaders/patch_lighting.py <CS>/Lighting.hlsl out/Shaders/Lighting.hlsl
python shaders/patch_utility.py  <CS>/Utility.hlsl  out/Shaders/Utility.hlsl
copy shaders\KSAB\Tear.hlsli out\Shaders\KSAB\Tear.hlsli
```

The scripts stop with a message if an anchor is not found exactly once (another version). Every KSAB part is left out
of Bottled Shaders' `FUR_SHELLS` permutations, which use the same constant buffer slot (b13).

## 4. Papyrus
```
PapyrusCompiler.exe papyrus/KSAB.psc -f=TESV_Papyrus_Flags.flg -i=papyrus -o=out/Scripts
python tools/scrub_pex.py out/Scripts/KSAB.pex out/Scripts/KSAB.pex
```
(the script only declares native functions and needs no other sources; `scrub_pex.py` is optional).

## 5. Plugin
`esp/KSAB.esp` is the plugin as released. It was made in the Creation Kit / xEdit and edited by the scripts in `tools/`
(`add_underbody_variants.py`: the under-body without hands / feet; `add_underbody_races.py`: elf and elder races;
`remove_records.py`: an unused ArtObject). `python tools/dump_esp.py esp/KSAB.esp` prints its records.

## 6. Install layout
```
SKSE/Plugins/KSAB.dll
SKSE/Plugins/KSAB.ini        (ini/KSAB_en.ini or ini/KSAB_ja.ini, renamed)
KSAB.esp
Scripts/KSAB.pex
Shaders/Lighting.hlsl, Shaders/Utility.hlsl, Shaders/KSAB/Tear.hlsli
```
