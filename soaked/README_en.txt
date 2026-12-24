Soaked Through - Wet Sweat and See-Through 1.2

Soaked Through - Wet Sweat and See-Through
Get wet in rain and water, sweat when you exert yourself - and watch thin clothes turn see-through as they soak.
by miyata0105

Disclaimer: shared as is
This mod is something I made for my own game and am simply sharing. I cannot provide support, fix bugs, take feature requests, or guarantee that it works in your setup. Use it at your own risk, and keep backups of your saves.

AI-generated content
This mod was made with generative AI (Anthropic's Claude). Under my direction and testing in my own game, the AI wrote the SKSE plugin's C++ code, the HLSL shaders and shader patches, the Papyrus script and the build / packaging scripts, as well as this description, the documentation and the English / Japanese translations. The few meshes and textures in the files were made by scripts the AI wrote or reworked from the game's own (see THIRD_PARTY_NOTICES.txt); no image-generating AI was used.

What it does
Get wet, get sweaty - and your clothes turn see-through. Walk into water or stand in the rain and you get wet, up to the waterline and from the top down. Run, fight, carry heavy armor or just stay in a hot place and you start to sweat - on the forehead, the neck, the chest, the back - more and more the harder you work.
Thin clothes turn see-through as they get wet - dynamically, only where they are wet. A shirt soaked by the rain or clinging with sweat shows the skin under it, spot by spot, and dries opaque again. Thick cloth, leather and metal stay as they are; light thin fabrics show the most.

Features

- Includes Arousal Heat: the features of my earlier mod Arousal Heat are now built into Soaked Through.
- Wet and sweat, part by part: about 26 body parts each have their own water and sweat. Rain falls on what faces up, water reaches the waterline, sweat starts where people really sweat. Everything dries over time - cloth slower than skin.
- Cover keeps the rain off: under eaves, bridges and other roofs you stay dry - the plugin looks how much open sky is above the head, the chest and the hips. NPCs too.
- Cloth that clings: rain and sweat make thin cloth stick to the skin in soft round patches, and wet see-through cloth shows a faint warm skin tone (setting). Underwear stays far less see-through.
- See-through clothes: how thin each item is is guessed from its words (silk, linen, dress, sheer, lace, robe, shirt, swim...) and its type (heavy armor never). Keywords (WET_Sheer, WET_Opaque, WET_Thin50 ... with Keyword Item Distributor) and hand-written tables (WetAndSweat_Items*.ini) override the guess. Items with SLO's SLA_ArmorTransparent count as thin. Even dry, very thin clothes can show a little (setting). A settings page, See-through check, shows every worn item of yours and of the women nearby with its value and the reason, part by part; there you can set an item's see-through (auto, never or a value) and whether it counts as underwear (saved to WetAndSweat_Items_User.ini).
- Wet skin, wet cloth, wet hair: wet skin gets a water layer's shine, wet cloth darkens and clings, wet hair darkens and its strands clump.
- Drops on the skin (GPU): water beads up, runs down the body following gravity and your movement, leaves thin trails, joins other drops and drips off the chin, the fingers and the hem - drops fall and hop on the ground.
- Steam, breath and heat haze: a hot body breathes visible puffs, warm wet skin steams in the cold, and the air shimmers around a hot body. The chest rises and falls with heavy breathing.
- NPCs too: nearby people get wet and sweat (up to 32, distance set). Women nearby in thin clothes go see-through as well. OStim scene partners also get drops on their skin.
- OStim (optional): a scene heats you and your partners up with the excitement, and a climax is a flush of sweat.
- SkyrimNet (optional): a decorator tells how wet and sweaty people are, and events for noticeable changes (soaked by the rain, drenched in sweat, clothes gone see-through).
- Settings: a page in SKSE Menu Framework (or WetAndSweat.ini), quality presets, English and Japanese.

Optional file: Explicit add-on
Adult content. The main file has no sexual content beyond the see-through clothes. The optional file Soaked Through - Explicit add-on adds, in OStim scenes:

- Arousal wetness at the genitals, strands that hang and snap, saliva in oral scenes, and the wetness passing on to a partner.
- Squirting at her climax.
- A man's climax, his or yours: the white liquid on the skin, inside (it runs out afterwards) or in the mouth of the woman nearest his tip. Women in your scene squirt at their climax too (setting "Climax fluids on partners too").
- With Pseudo X-Ray: the white liquid inside shows in its windows.

Install it after the main file (it only adds files; the main DLL turns these parts on when it finds them). Uninstall it to turn them off.

Requirements

- Skyrim AE (1.6.x), tested on 1.6.1170 only. SE 1.5.97 and VR have not been tested.
- SKSE64, Address Library for SKSE Plugins
- Community Shaders, or a fork of it: Open Shaders or Bottled Shaders. The look is added to their Lighting and Utility shaders while they compile; no shader file is replaced. Tested in game with a Community Shaders 1.9.0 build, Open Shaders 2.27.0 and Bottled Shaders 2.0.19. Community Shaders 1.9.1 and 2.0 pass a compile check but have not been tested in game.

Optional:

- SKSE Menu Framework (the settings page; without it, edit Data\SKSE\Plugins\WetAndSweat.ini)
- OStim Standalone (scene sweat; needed for the explicit add-on)
- SLO Aroused NG (arousal: heat, breathing and, with the add-on, the wetness; OSL Aroused is not read yet)
- WFR - Sweaty Wet Skin's textures (its sweat patterns on the skin, when installed; setting "WFR sweat patterns")
- Keyword Item Distributor (keywords that set how thin an item is)
- SkyrimNet
- Pseudo X-Ray (explicit add-on only)

Installation
Install with a mod manager. The first start after installing or updating takes longer: Community Shaders (or Open / Bottled Shaders) compiles its shaders again.

Compatibility

- It does what WFR's wet skin, OSweat and DripSim do; use it instead of them (WFR's textures can stay installed for their sweat patterns).
- Arousal Heat: if it is installed, Soaked Through leaves the breathing and the heat haze to it.
- Kagura Style Armor Break: both can be installed; each adds its own part to the shaders.
- Open Shaders: its Wetness Effects put raindrops of its own on characters ("Enable Character Wet Drops", on by default). With Soaked Through you get both kinds of drops; turn that option off in the Community Shaders menu (Wetness Effects) if you want ours only.
- Bottled Shaders turns all of its features off when Horizon Fix (HorizonFix.dll) is installed, and then Soaked Through has no look either. Use Bottled Shaders without Horizon Fix.

For mod authors: making things happen
Other mods can wet, dry, make sweat or heat, and (with the Explicit add-on) start the climax fluids, or pause this mod on someone. Three ways, all the same commands:

- Papyrus: WetAndSweat.Soak(akActor, 0.6, "chest"), Dry, AddSweat, SweatBurst, AddHeat, Squirt, AddSlick, Cum, Suspend / Resume, BlockSeeThrough (Source\Scripts\WetAndSweat.psc has them all; GetApiVersion() is 2 from this version).
- Mod events, with no dependency: akActor.SendModEvent("SoakedThrough_Soak", "chest", 0.6) (the names and arguments are in the same file).
- SKSE plugins: WetAndSweat::Soak(actor, 0.6f, "chest") and the rest, in api\WetAndSweatAPI.h of the source.

They act on the player and the people Soaked Through follows (up to 32 nearby). Squirt and Cum need the Explicit add-on. They work on the player and, from API version 3, on her female partners in her scene.

Source and license
GPL-3.0-or-later. The source is in the Miscellaneous files. Parts of the way a body's vertices are read follow DripSim by AntiArc (GPL-3.0). Notices in THIRD_PARTY_NOTICES.txt.
