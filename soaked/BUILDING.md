# Building Soaked Through 0.2.0

## Requirements
- Windows 10/11 x64
- Visual Studio 2022 (or Build Tools 2022) with "Desktop development with C++" (MSVC v143, Windows SDK), CMake 3.21+, Ninja
- [vcpkg](https://github.com/microsoft/vcpkg) (set `VCPKG_ROOT`), triplet `x64-windows-static-md`
- git
- Python 3.10+ (only for the helper scripts in `tools/`)
- For the Papyrus script: the Creation Kit's `PapyrusCompiler.exe` and its `TESV_Papyrus_Flags.flg`

## 1. CommonLibSSE-NG
The plugin links [CommonLibSSE-NG](https://github.com/alandtse/CommonLibVR) **v9.3.0** (commit
`f82241e5daabfaadace7706bea14a202a7916e9c`), GPL-3.0-or-later with the Modding and Linking exceptions. It is not
included. Put it in `extern/CommonLibSSE-NG`:

```
git clone https://github.com/alandtse/CommonLibVR.git extern/CommonLibSSE-NG
git -C extern/CommonLibSSE-NG checkout v9.3.0
git -C extern/CommonLibSSE-NG submodule update --init --recursive
```

or pass `-DST_COMMONLIB_DIR=<path>` to CMake.

## 2. Configure and build the DLL
From a "x64 Native Tools Command Prompt for VS 2022" in this folder:

```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release ^
  -DCMAKE_TOOLCHAIN_FILE=%VCPKG_ROOT%/scripts/buildsystems/vcpkg.cmake -DVCPKG_TARGET_TRIPLET=x64-windows-static-md ^
  -DCOMMONLIB_PREBUILT=OFF
cmake --build build --target SoakedThrough
```

- vcpkg installs the dependencies in `vcpkg.json` (baseline `99a97de2cb371449d4fb9dc970f2ac562d689ec2`): spdlog, fmt,
  DirectXTK, DirectXMath, DirectXTex (dx11) and the others CommonLibSSE-NG needs.
- Output: `build/SoakedThrough.dll` (Skyrim SE / AE through Address Library; tested on 1.6.1170 only).

## 3. Layout of the sources
- `src/` the plugin: `main.cpp` (state, hooks, settings, the per-draw data), `FluidGame.*` (the water on the skin on the
  GPU, the falling drops, the strands), `WetInject*.h` (the code added to Community Shaders' Lighting.hlsl / Utility.hlsl
  while they compile), `Inside.*` (Pseudo X-Ray, explicit add-on only), `Settings.*` (WetAndSweat.ini and the menu page).
- `shared/core/` the wetness model (`WetState`), steam, strands, spurts and seep; `shared/classify/` how thin an item is.
- `sim/src/` the water simulation's host code (`Fluid`, `Seams`), shared with the author's stand-alone test tool.
- `shaders/WetAndSweat/` the shader files shipped as `Shaders/WetAndSweat/` (compiled by Community Shaders or, for
  WetFluid / WetFall / WetSteam, by the plugin at run time).
- `api/WetAndSweatAPI.h` the C++ API for other SKSE plugins; `papyrus/WetAndSweat.psc` the Papyrus API.
- `tools/make_womb.py`, `tools/make_womb_tex.py` make the explicit add-on's `meshes/WetAndSweat/Womb.nif` and its textures
  from scratch.

## 4. The explicit add-on
The add-on is files only: `SKSE/Plugins/SoakedThrough_Explicit.ini` (its presence turns the explicit parts on,
`wetset::ExplicitInstalled`), `meshes/WetAndSweat/Womb.nif` and `textures/WetAndSweat/*.dds`.

## 5. Papyrus
```
PapyrusCompiler.exe papyrus/WetAndSweat.psc -f=TESV_Papyrus_Flags.flg -i=papyrus -o=out/Scripts
python tools/scrub_pex.py out/Scripts/WetAndSweat.pex out/Scripts/WetAndSweat.pex
```
(the script only declares native functions; `scrub_pex.py` removes the compiling user's and machine's names).
