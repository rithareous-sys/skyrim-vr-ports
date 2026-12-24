# Kagura Style Armor Break 1.4.1 - source code

Complete corresponding source of the Kagura Style Armor Break (KSAB) 1.4.1 release: the SKSE plugin `KSAB.dll`, the
Papyrus scripts, the Community Shaders / Bottled Shaders patch scripts with the tear shader include, the plugin `KSAB.esp` and the INI
files.

Copyright (C) 2026 miyata0105

This program is free software: you can redistribute it and/or modify it under the terms of the GNU General
Public License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any
later version. This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even
the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See `LICENSE.txt` (GPL-3.0) and
`THIRD_PARTY_NOTICES.txt`.

## Disclaimer (shared as is)
This mod is something I made for my own game and am simply sharing. I cannot provide support, fix bugs, take feature
requests, or guarantee that it works in your setup. Use it at your own risk, and keep backups of your saves.

## AI-generated content
This mod was made with generative AI (Anthropic's Claude). Under my direction and testing in my own game, the AI wrote:
the SKSE plugin's C++ code, the Papyrus scripts, the HLSL shader patches, the plugin (.esp) records and the build /
packaging scripts, as well as the description, the documentation, the INI comments and the English / Japanese
translations. No AI-generated images, textures, meshes or voices are included.

## Requirements to play
Skyrim SE / AE (tested on 1.6.1170), SKSE64, Address Library for SKSE Plugins, a female body replacer (tested with
CBBE 3BA, GT Softbody, CBBE and UBE 2.0; other bodies should work but are untested); for the torn holes Community
Shaders with its requirement SSE Engine Fixes (Part 1 and Part 2), or Bottled Shaders (tested: Community Shaders 2.0.0 and
1.9.1, Bottled Shaders 2.0.7).

## Layout
| Path | What |
|---|---|
| `CMakeLists.txt`, `vcpkg.json`, `.gitmodules` | build of `KSAB.dll` (see `BUILDING.md`) |
| `src/main.cpp` | the plugin: tearing state, armour break, under-body, mending, integrations, settings menu |
| `src/Cutin.h` | the slow-motion cut-in (free-camera hooks, bounce, face shot) |
| `src/MenuApi.h` | minimal by-name binding to SKSE Menu Framework 3 |
| `src/PCH.h` | precompiled header |
| `src/ShaderInjectCore.h` | 1.3.0: the tear code and its anchors, put into a Lighting.hlsl / Utility.hlsl text (no game code) |
| `src/ShaderInject.h` | 1.3.0: the hooks on Community Shaders' import table that apply it while it compiles |
| `tools/inject_test.cpp` | desk test: what the injection makes of a given Lighting.hlsl / Utility.hlsl |
| `tools/hook_test/` | desk test: a stand-in `CommunityShaders.dll` compiling the 1.9.x and the 2.0 way, with the hooks installed |
| `papyrus/KSAB.psc` | native function declarations |
| `shaders/KSAB/Tear.hlsli` | the torn-panel field, rim colours and blush, included by the injected code (the only shader file shipped) |
| `shaders/patch_lighting.py`, `shaders/patch_utility.py` | the same changes as files (what 1.2.x shipped; the reference the injection is checked against) |
| `esp/KSAB.esp` | the plugin (ESL; edit with xEdit or the Creation Kit) |
| `tools/add_underbody_variants.py`, `tools/add_underbody_races.py`, `tools/remove_records.py`, `tools/dump_esp.py` | the scripted edits made to the plugin, and a reader |
| `tools/scrub_pex.py` | removes the compiler's user / machine names from a `.pex` header |
| `ini/KSAB_en.ini`, `ini/KSAB_ja.ini` | the default settings (English / Japanese comments) |

## What 1.4.1 changes
- The shadow pass's `KKModelPos` moved from `TEXCOORD7` to `TEXCOORD9`: Bottled Shaders 2.0.19 and Open Shaders 2.27 use
  `TEXCOORD7` in their shadow shaders (`CasterClipZW`, `TransmitOnly`), and the injected Utility.hlsl failed with X4503.
- Open Shaders 2.27: its forms of the rim anchor (Lighting.hlsl) and the vertex position anchor (`OffsetClipDepth`,
  Utility.hlsl) are known now (1.4.0 put nothing into Open Shaders 2.27), and its point light shadow geometry shader
  (`ParaboloidPoint`) carries `KKModelPos` (an optional anchor: left out where it is not there).
- `shaders/patch_utility.py` and `shaders/patch_lighting.py` make the same changes.
- Checked by compiling every affected permutation with fxc; not yet verified in game.

## What 1.4.0 changes
- Holes: `CoverageFor(amount)` = `fBaseCoverage` + (`fMaxCoverage` - `fBaseCoverage`) x amount, used for the outfit in
  health mode, the underwear, the start of a tear-off and each piece in durability mode. `fBaseCoverage` (default 0) is a
  share of the cloth that is always gone, also at full health / durability and after mending; it never exceeds
  `fMaxCoverage` (0 to 0.79). The tear amount itself (reactions, `GetTearAmount`) does not count it.
- Per slot: `sTearSlots` (`all`, a list, or `all,-46,-47`) picks the pieces that get holes (`CollectArmourGeometry`),
  `sBreakSlots` the ones that tear off, as before. A piece on several slots counts when any of them is on. Durability
  wears down pieces that can tear off or have holes on (on a head hit still helmets only). The settings menu has a table
  of slots 30 to 61 and saves `sTearSlots`, `sBreakSlots` and `bBreakHelmet`; head and hair tear off as off / helmets
  only / everything.
- Holes that are always there with nothing torn ("base only"): the under-body is put on without moving anything off
  slots 50 / 51 / 61 (a piece on 61 means no base holes for that actor), and the base holes wait for its 3D.
- `SetUnderBodySoft` no longer takes off an item that also uses another slot besides 55, or has no name.
- `HidesHair(armo)` (the piece covers slot 31): a torn-off cloth hood showed no hair, because only helmets counted when
  showing the hair again and when hiding it after mending. Anything covering the hair slot counts now.

## What 1.3.0 changes
- No patched `Lighting.hlsl` / `Utility.hlsl` per Community Shaders version any more. `KSAB.dll` replaces three imports of
  `CommunityShaders.dll` (the name of Community Shaders and of its forks) from `D3DCOMPILER_47.dll`: `D3DPreprocess` (how
  Community Shaders 2.0 compiles: read, preprocess, key its caches on the result, compile that), `D3DCompileFromFile` (1.9.x,
  Bottled Shaders) and `D3DCompile`. For `Lighting.hlsl` / `Utility.hlsl` only, the source gets the same four blocks as the
  patch scripts write, at the same anchors (`src/ShaderInjectCore.h`), before Community Shaders goes on with it.
- Byte for byte the scripts' output: checked on Community Shaders 1.9.1 and 2.0.0, Bottled Shaders 2.0.2 and 2.0.7 and a
  Community Shaders 1.9.0 build (`tools/inject_test.cpp` against the scripts). Line endings are normalised as Python's text
  mode does. Only when an exact anchor is missing, a match that ignores differences in spaces, tabs and line breaks is tried.
- Never half patched: one anchor missing (or found twice) and the file is left as it is. A source that already has the tear
  code (the files of 1.2.x, a build patched under the mod's earlier name) is left alone. Nothing is injected without
  `Shaders/KSAB/Tear.hlsli` or with `bShaderInject=0`.
- A shader is never left broken: if the injected source does not compile (or preprocess), the original is compiled instead
  and `KSAB.log` says so; the holes are then off for that file.
- Community Shaders' disk cache is checked against the `.hlsl` file's date, which KSAB does not change: the shader cache
  has to be cleared after installing or removing KSAB. `KSAB.log` counts the injected compiles.
- The installer has "Automatic" (only `Shaders/KSAB/Tear.hlsli`) and "No holes".
- Another mod hooking the same three imports the same way (Wet and Sweat does) is fine in either order: each hook calls
  what was there before it, and the `D3DCompile` hook also injects a `Lighting.hlsl` / `Utility.hlsl` source that is not
  preprocessed yet (it still has `#include` lines), which is what the other mod's `D3DCompileFromFile` hook hands on when
  it is the outer one. A file already carrying KSAB's code is left alone, so nothing goes in twice.

## What 1.2.4 changes
- Shader options only: Community Shaders 2.0.0 (first, recommended), 1.9.1 as "old version", and Bottled Shaders 2.0.7
  instead of 2.0.2. The patch scripts take all of them unchanged (each anchor found exactly once); the patched files compile
  like the originals with fxc, and Bottled's `FUR_SHELLS` permutations compile to the same bytecode as without KSAB.
- Community Shaders 2.0.0 and Bottled 2.0.7 also use slot b13 in the grass vertex shader (`RunGrass.hlsl`), Bottled 2.0.7
  also in a compute shader (besides its Fur Shells); KSAB binds only the pixel-shader b13.
- The plugin is unchanged: `KSAB.dll` is the 1.2.3 build (its version resource says 1.2.3.0), so `CMakeLists.txt` and
  `vcpkg.json` still say 1.2.3.

## What 1.2.3 fixes
- RaceMenu's body overlays (tattoos, body paint, dirt, water drops of mods that draw on them) are drawn by skee as shapes of
  their own under "NPC Root [Root]", sharing the skin of the first skin shape of the item on the body slot (32). With an
  outfit that carries only part of the skin (neck, arms) they showed only there, never on the under-body (slots 50 / 51 /
  61) through the holes or once the outfit was torn off. While the under-body has its 3D, the "Body [Ovl#]" / "Body
  [SOvl#]" shapes now take the under-body's body shape (skin instance and vertex layout, as skee's RelinkOverlay does);
  what skee had set is put back when the under-body comes off, loses its 3D or the session is forgotten
  (`LinkBodyOverlays` / `UnlinkBodyOverlays`). A shape skee links anew (an outfit put on) is linked again on the next
  update; what was let go is released 2 seconds later. Without RaceMenu there are no such shapes and nothing happens.
- Not covered: an outfit with no skin shape at all (skee removes the body overlays then), hand and feet overlays, the
  first-person body.

## What 1.2.2 fixes
- The under-body items (under-body, its soft variant, the genital carrier: all non-playable and weightless) are no longer
  removed from the inventory when taken off, only unequipped. Removing them fired other mods' `OnItemRemoved`; in one
  setup another mod answered with a message box, which paused the game, so the under-body's 3D was never attached,
  and the no-3D timer in `Update` put it on again every 4 seconds without end.
- The no-3D timer does not run while the game is paused (`UI::GameIsPaused`), and putting the under-body on again
  because it has no 3D is tried 3 times, then waits 60 seconds (`g_ubRetry`).
- High heels: footwear found once with a heel height is remembered by FormID (`g_heelArmo`, `IsKnownHeels`), so it is
  still recognised while its 3D is missing (after loading, re-equipping, an NPC loading in). `BreakOne` does not tear off
  a feet-slot (37) item whose 3D is not attached yet; it is left for the next try. `NoteHeels` checks the worn footwear
  while the under-body is worn.
- High heels without feet of their own: the under-body's feet part (slot 51) is culled while footwear with a heel height
  is worn (`UncullUnderBody`), so its flat feet no longer poke out of closed heel boots.

## What 1.2.1 fixes
- The outfit's skin parts (`FaceGenRGBTint` shapes) hidden over the under-body were not shown again when the session was
  forgotten (`kPreLoadGame` / `kNewGame`): a save wearing the same outfit keeps the 3D, so after loading it the neck,
  chest and arms were missing and the hands floated. The hidden shapes are now remembered per actor and shown again by
  `ForgetSession`, by `SetUnderBody(false)` also when the under-body was already taken off by something else, and by a
  sweep in `Update` for any actor whose under-body is gone or has no 3D.
- They are hidden only once the under-body has its 3D (not as soon as it is worn by the inventory), so a slow equip
  (a cut-in's slow motion) no longer leaves the skin hidden with nothing under it.
- The blood hidden on the body not shown is shown again when the session is forgotten.
- Health fraction: divided by the permanent value plus the temporary modifier (survival mods lower the maximum with a
  negative temporary modifier; clothes tore at full health).
- High heels: a skin shape on the feet partition (37) of a worn item is no longer hidden, and while one shows, the
  under-body's feet part (biped slot 51) is culled instead (`OutfitFeetShown`, `UncullUnderBody`). Footwear with a
  heel height is never torn off (`HasHeelHeight` in `BreakOne`): `HH_OFFSET` or `SDTA` extra data anywhere in its
  attached 3D (in game the attached root did not carry it; it sat deeper).
- Races: `AddRaceSkinUnderBody` (was `AddUbeUnderBody`) copies the skin's body / hands / feet addons for UBE's races and
  for every non-child race with the `ActorTypeNPC` keyword that is playable or has `IsBeastRace`, and that KSAB's own
  body addon does not fit (directly or through its armour race): Argonians, Khajiit, their vampires and playable race
  mods (creature races of mods are left out). `PickUnderBody` also accepts the armour race.

## What 1.2.0 adds (short)
- Durability mode (`iDamageMode=1`): durability per actor and base armour, saved in the SKSE co-save (record `DURA`).
  The hit position is the target's last hit data (`MiddleHighProcessData::lastHitData`, used only when it matches the
  hit event's attacker and weapon); the nearest bone segment gives the body part, and the outermost worn piece over it
  wears down. The holes are the same shader with a threshold per piece (the tear buffer was already per geometry).
  Mending: sleep / wait (game hours), a grindstone or armour workbench (`TESFurnitureEvent`), putting a piece on again.
- UBE 2.0: when `UBE_AllRace.esp` is loaded, the under-body gets addons made at run time from the UBE races' skin addons
  (KSAB's slots, UBE's models and textures); without UBE nothing changes and the plugin has no UBE master.
- Bottled Shaders (2.0.2; 2.0.7 since KSAB 1.2.4): the patch scripts take its files too; every KSAB part is left out of its `FUR_SHELLS`
  permutations, and the DLL empties b13 before each draw's original setup and leaves a draw alone when another mod binds
  b13 during it (Bottled's Fur Shells), instead of overwriting it.

## Names
Files, the Papyrus script `KSAB`, the mod events `KSAB_EquipmentBroken` / `KSAB_Mended` and the SkyrimNet decorator
`ksab_tear` use the KSAB names. Shader identifiers and the plugin's EditorIDs keep the short prefixes they had during
development.
