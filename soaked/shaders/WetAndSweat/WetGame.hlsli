// SPDX-License-Identifier: GPL-3.0-or-later
// Wet and Sweat — the glue between Community Shaders' Lighting / Utility and the shared look (WetShading.hlsli).
// The plugin binds three shader resources for the draws of a tracked actor's shapes (pixel shader):
//   t46 WetBlobs  the body zones as blobs, in bind-pose model space (the space of input.ModelPosition)
//   t47 WetZones  per zone: x skin water, y sweat, z cloth water, w the part of the cloth water that came from outside
//   t48 WetGame   [0] kind (1 skin, 2 cloth, 3 hair), thin, wet gloss, 4646
//                 [1] blob count, hard hint, skin: 1 = the WFR patterns (t58 / t59) are bound for this part, 1 = the body distance
//                     volume (t49) is valid
//                 [2] cloth: rgb = the average colour of this shape's cloth (linear), a = 1 when it is known
//                     skin: x = the water atlas of this part (0 none, 1 body and feet, 2 hands; its height is at t68),
//                     y = one texel of it in uv, z = how strongly the drops tilt the water layer,
//                     w = how far the G-buffer normal follows a film of water
//                     skin, [1]: y = how strongly a drop works as a lens, w = how far the G-buffer normal follows a drop
//                 [3] tuning A: x base roughness under a full water layer (multiplier, 1 = as WetSim), y base F0 floor under it
//                     (0 = as WetSim), z specular gain, w strength of the water layer under direct light (2 = as WetSim)
//                 [4] tuning B: x how much rain prefers faces that look up (0 = evenly), y how much the reflections of the
//                     water layer are held back on faces that look down / away from the sky, z how much the layer breaks up
//                     into runs and patches, w a soaked cloth's share of the water layer (1 = as WetSim)
//                 [5] tuning C: x strength of the water layer's reflections of the surroundings (2.5 = as WetSim), y how much of
//                     WetSim's smoothing of wet cloth is taken (1 = as WetSim), z how far the reflections follow the layer's
//                     smoothness, w see-through: 0 off, 1 on, 2 = only the colour pass drops, 3 = only the depth passes drop (checks)
//                 [6..16] WetLook (44 floats, the order of the struct)
//                 [17] x first blob of this actor in t46, y first zone in t47, z the actor (0 the player, 1.. nearby NPCs)
//                 [26] the white liquid on the skin: x 1 = its height is bound (t69), y its density, z how far the diffuse light
//                      (sun, other lights, ambient) takes its own surface where it is thick (0.4 = WetSim; more drew a dark outline
//                      on the side away from the light), w how dark the skin round a thick lump gets (1 = as made in CSCompose)
//                 [29] x how much the skin under a drop of the water is darkened (the setting fluidDarken, 0..1), y how much a drop
//                      shines (the setting fluidShine, 1 = as before test 89), z (12-09) how much darker a drop's rim is, on top of x
//                      (the setting fluidRim; 1 = as WetSim, 0 = as test 89), w (12-09) how far the small drops get the rim and the lens
//                      too (the setting fluidSmallLens; 1 = as WetSim, 0 = as test 89)
//                 [30] (12-09) x how much of the drops' shine goes to their mirror of the sky and surroundings (the setting
//                      fluidShineMirror; 1 = as test 89, 0 = only to the highlight), y the least roughness of a drop's layer (fluidDropRough;
//                      0 = as test 89), z a check view of the drops (fluidDropView: 1 how much layer, 2 how big on screen, 3 the lens)
//                 [31] (12-10 review, trials; 0 = as before) x the water layer's highlight by the corrected formula, at this
//                      strength (fluidLobeFix), y the drops' mirror of the sky only where the sky reaches (fluidSkyVis, 0..1),
//                      z wet cloth darker by the formula of wet fabric (clothWetPhys, 0..1), w unused
//   t49 WetBody   how far a point is from the actor's skin, in bind-pose space (a volume; see WetG_SkinDist)
// Every other draw gets an all-zero t48: nothing happens.
#ifndef WET_GAME_HLSLI
#define WET_GAME_HLSLI

// Lighting.hlsl: the wet look only in the shaders of actors' skinned shapes (skin, cloth, hair); every other shader is built
// without it, so Community Shaders compiles them as fast as before
// (12-17) The game builds a shape's pixel shader without SKINNED when the shape has no model-space normals (only the vertex shader
// skins), so most clothes never got the wet look: the plugin now keeps SKINNED in those pixel shaders (main.cpp, PixelTechHook).
// Community Shaders draws some PBR shapes (fuzz, glint ..) with the tree technique, TREE_ANIM: on a skinned PBR shape that is
// cloth, not a tree, so only a TREE_ANIM without TRUE_PBR is left out.
#if defined(SKINNED) && !defined(LANDSCAPE) && !defined(LODLANDSCAPE) && !defined(LODOBJECTS) && !defined(LODOBJECTSHD) && !defined(WORLD_MAP) && !(defined(TREE_ANIM) && !defined(TRUE_PBR)) && !defined(EYE)
#	define WET_LIGHTING
// .. and in each of those only its own part: the plugin tells skin, cloth and hair by the same shader type Community Shaders
// builds its shaders by (FaceGen / FaceGen RGB tint = skin, hair tint = hair, any other = cloth; main.cpp)
#	if defined(FACEGEN) || defined(FACEGEN_RGB_TINT)
#		define WET_KIND_SKIN
#	elif defined(HAIR)
#		define WET_KIND_HAIR
#	else
#		define WET_KIND_CLOTH
#	endif
#endif
// (no WET_KIND_*: every part, as one shader for all kinds)
#if !defined(WET_KIND_SKIN) && !defined(WET_KIND_CLOTH) && !defined(WET_KIND_HAIR)
#	define WET_ALL_KINDS
#endif
// the skin's own colour texture (Lighting.hlsl's t0), read again under a drop for its refraction; only in the skin's Lighting
// shaders (Utility has no such texture)
#if defined(WET_LIGHTING) && defined(WET_KIND_SKIN)
#	define WET_REFRACT_TEX TexColorSampler
#endif

// (12-19) the registers: these defaults, unless the plugin moved some (WetSlots.h; Open Shaders declares t47..t49, t58, t59, t69)
#ifndef WET_BLOBS_REG
#	define WET_BLOBS_REG t46
#endif
#ifndef WET_ZONES_REG
#	define WET_ZONES_REG t47
#endif
#ifndef WET_GAME_REG
#	define WET_GAME_REG t48
#endif
#ifndef WET_BODY_REG
#	define WET_BODY_REG t49
#endif
#ifndef WET_WFRA_REG
#	define WET_WFRA_REG t58
#endif
#ifndef WET_WFRB_REG
#	define WET_WFRB_REG t59
#endif
#ifndef WET_FLUIDH_REG
#	define WET_FLUIDH_REG t68
#endif
#ifndef WET_FLUIDM_REG
#	define WET_FLUIDM_REG t69
#endif
StructuredBuffer<float4> WetGame : register(WET_GAME_REG);
// [17] x: where this actor's blobs start in t46, y: where its zones start in t47 (the player 0; nearby NPCs after it)
#define WET_BLOB_BASE ((uint)WetGame[17].x)
#define WET_ZONE_BASE ((uint)WetGame[17].y)
#include "WetAndSweat/WetShading.hlsli"

// (VR port) a pixel's place counted from its own eye's left edge, so the see-through's stipple is the same in both eyes
float2 WetG_EyePx(float2 px)
{
#if defined(VR)
    float halfW = floor(SharedData::BufferDim.x * 0.5);
    px.x = px.x >= halfW ? px.x - halfW : px.x;
#endif
    return px;
}

// Distance to the nearest skin vertex of the actor, 0..1 = 0..5 game units, on a grid over the bind-pose body:
// origin (-40, -28, 0), cell 1.25, 64 x 45 x 112 cells (the plugin fills it; the same numbers are in its source).
Texture3D<float> WetBody : register(WET_BODY_REG);
// The sweat and the drops pattern of "WFR Sweaty Wet Skin" for this skin part (optional; bound only when the files exist).
Texture2D<float4> WetWfrA : register(WET_WFRA_REG);
Texture2D<float4> WetWfrB : register(WET_WFRB_REG);
// The water on the skin (L3: drops, trails, film), as a height in the part's own uv layout; WetSim's steps make it every frame.
// (t68: free in JiayeBuild 1.9.0 with every feature on. t60 is the terrain shadows' height map there: 528 shaders failed.)
Texture2D<float2> WetFluidH : register(WET_FLUIDH_REG);   // x = the water's height, y = how much cloth covers the skin here
Texture2D<float2> WetFluidM : register(WET_FLUIDM_REG);   // the white liquid: x its height, y the shade round a thick lump (climax fluids; bound
                                               // when row 26.x = 1)

// (test 73) what the material step found of the white liquid, for the lighting after it (static: one value per pixel, so the
// lighting's own blocks only ask for it; nothing to pass along)
static float3 wetG_milkN = float3(0, 0, 1);   // its surface (world)
static float wetG_milkW = 0;                  // how far the diffuse light takes that surface (opacity * row 26.z)
static float wetG_milkOp = 0;                 // how much of the skin it hides
static float wetG_milkShine = 0;              // its own highlight
static float wetG_milkNoV = 1;                // its surface towards the eye (the Fresnel of its reflections)
// (test 88, the user: 「黒っぽくなく、しかし水滴はあるていど見えるように」→ shown by light, not by dark) how much more a drop of
// the water shines than the plain water layer: its highlight, its mirror of the sky and of the surroundings (0 = as before)
static float wetG_coatPxA2 = 0;          // (12-10 review) the pixel's footprint over the layer's normal (alpha^2; Lighting.hlsl sets it)
static float wetG_dropShine = 0;
static float wetG_dropShineMirror = 0;   // (12-09) .. and the part of it in the mirror of the sky and surroundings (row 30.x)
static float3 wetG_dropDbg = 0;          // (12-09) row 30.z's check view: how much layer, how big on screen, how much lens
static float3 wetG_patch = 0;            // (12-17 trial) wet cloth in patches: x fold, y on the skin, z how much it applies; debug view 16
static float3 wetG_cling = 0;            // (12-17) wet cloth clinging: x how much this cloth clings, y .. here (on the skin), z the hard-surface share; debug view 15
// (12-17, test 125, the user: "deal with the colour being replaced") Lighting.hlsl replaces the colour after WetG_Material on some
// garments: multi-layer parallax blends in its inner layer (WetG_LayerColor), and an env-mapped one hands its colour to the
// reflections (vanilla Fresnel; WetG_EnvMask). These carry the wet look over to that later code.
static float4 wetG_layer = 0;            // xyz: how the wet look changed the colour (wet / dry, per channel), w: 1 = set
static float wetG_envKeep = 1;           // how much of the env map's mask stays on wet cloth
// (12-17, after test 126) a PBR garment with fuzz (Faultier's PBR: weight 1, a red fuzz texture) adds the fuzz colour to the ambient
// light and puts it in place of the highlight, apart from the base colour: wet fibres lie flat and the velvet's sheen goes
static float wetG_fuzzKeep = 1;          // how much of the fuzz stays on wet cloth (WetG_FuzzWeight)
static float4 wetG_dbg = 0;              // a debug view's colour (w = 1 when on): also over the replaced colour

// the normal the diffuse light (sun, other lights, ambient) takes: the skin's, or the white liquid's where it lies thick
float3 WetG_DiffuseN(float3 n)
{
	return wetG_milkW > 0.001 ? normalize(lerp(n, wetG_milkN, wetG_milkW)) : n;
}

// how much of the skin the white liquid hides (the skin's subsurface scattering goes there)
float WetG_MilkOpacity()
{
	return wetG_milkOp;
}

struct WetDraw
{
	bool on;
	float kind;
	float thin;
	float gloss;
	uint blobCount;
	float hard;
	float noSpecMask;
	float hasBody;
};

WetDraw WetG_Draw()
{
	WetDraw d;
	float4 a = WetGame[0];
	d.on = abs(a.w - 4646.0) < 0.5 && a.x > 0.5;
	d.kind = a.x;
	d.thin = a.y;
	d.gloss = a.z;
	float4 b = WetGame[1];
	d.blobCount = (uint)b.x;
	d.hard = b.y;
	d.noSpecMask = b.z;
	d.hasBody = b.w;
	return d;
}

WetLook WetG_Look()
{
	WetLook L;
	float4 v = WetGame[6];
	L.sweatGloss = v.x; L.sweatBeadScale = v.y; L.sweatAmount = v.z; L.waterAmount = v.w;
	v = WetGame[7];
	L.coatRough = v.x; L.skinDarken = v.y; L.clothDarken = v.z; L.clothSaturate = v.w;
	v = WetGame[8];
	L.seeWet = v.x; L.seeDry = v.y; L.seeMax = v.z; L.useWfr = v.w;
	v = WetGame[9];
	L.flush = v.x; L.heat = v.y; L.debugView = v.z; L.unevenness = v.w;
	v = WetGame[10];
	L.patchScale = v.x; L.poolAmount = v.y; L.wfrGain = v.z; L.streak = v.w;
	v = WetGame[11];
	L.edgeSoft = v.x; L.soakZ = v.y; L.soakAmount = v.z; L.soakBand = v.w;
	v = WetGame[12];
	L.wfrGainCloth = v.x; L.rainLo = v.y; L.rainHi = v.z; L.sweatLo = v.w;
	v = WetGame[13];
	L.sweatHi = v.x; L.clothSpots = v.y; L.spotSize = v.z; L.seeColored = v.w;
	v = WetGame[14];
	L.fill = v.x; L.underSpec = v.y; L.coatBoost = v.z; L.clothCling = v.w;
	v = WetGame[15];
	L.time = v.x; L.rainNow = v.y; L.clothDrops = v.z; L.dropLens = v.w;
	v = WetGame[16];
	L.seeSweat = v.x; L.hairWet = v.y; L.seeSkin = v.z; L.faceShine = v.w;
	L.skinTint = WetGame[18];   // the actor's skin colour (the plugin reads its body texture; a = 0 when not known)
	L.seeBlush = WetGame[30].w;   // (12-19) the skin's redness through see-through cloth
	return L;
}

// Where water gathers on the body: runs going down and broad patches, fixed to the body (bind-pose position, game units).
// 0 = between the runs (a thin film) .. 1 = in a run. No fine speckles.
float WetG_Runs(float3 posBind)
{
	float across = dot(posBind.xy, float2(0.83, 0.56));
	float runs = WetFbm2(float2(across * 0.85, posBind.z * 0.10) + 3.7);
	runs = smoothstep(0.32, 0.72, runs);
	float patches = WetFbm2(float2(across * 0.16 + posBind.z * 0.05, posBind.z * 0.13) + 11.3);
	patches = smoothstep(0.25, 0.75, patches);
	return saturate(runs * 0.6 + patches * 0.55);
}

// (2026-12-07) The face's T zone (forehead; the middle of the face: nose, upper lip, chin): 1 there, 0 elsewhere. Sweat on the
// face gathers there; the cheeks get less. Bind-pose position (game units; the actor faces +Y).
float WetG_FaceTZone(float3 posBind)
{
	float hz = posBind.z - 120.3;   // the head bone (GT Softbody / XPMSE skeleton, ZoneBlobs.h)
	float ax = abs(posBind.x);
	float front = smoothstep(1.0, 4.0, posBind.y);
	float forehead = smoothstep(3.5, 6.0, hz) * (1 - smoothstep(4.0, 6.5, ax));
	float centre = (1 - smoothstep(1.8, 3.0, ax)) * smoothstep(-10.5, -8.5, hz);
	return max(forehead, centre) * front;
}

// distance from a bind-pose point to the actor's skin (game units; 5 = far, or outside the grid)
float WetG_SkinDist(float3 posBind)
{
	float3 g = (posBind - float3(-40.0, -28.0, 0.0)) / 1.25 - 0.5;
	if (any(g < 0.0) || g.x > 62.99 || g.y > 43.99 || g.z > 110.99) return 5.0;
	int3 i = (int3)floor(g);
	float3 f = g - i;
	float d000 = WetBody.Load(int4(i, 0)), d100 = WetBody.Load(int4(i + int3(1, 0, 0), 0));
	float d010 = WetBody.Load(int4(i + int3(0, 1, 0), 0)), d110 = WetBody.Load(int4(i + int3(1, 1, 0), 0));
	float d001 = WetBody.Load(int4(i + int3(0, 0, 1), 0)), d101 = WetBody.Load(int4(i + int3(1, 0, 1), 0));
	float d011 = WetBody.Load(int4(i + int3(0, 1, 1), 0)), d111 = WetBody.Load(int4(i + int3(1, 1, 1), 0));
	float d = lerp(lerp(lerp(d000, d100, f.x), lerp(d010, d110, f.x), f.y), lerp(lerp(d001, d101, f.x), lerp(d011, d111, f.x), f.y), f.z);
	return d * 5.0;
}

// See-through of a cloth fragment: the chance it is dropped. In this game the depth pre-pass decides what shows (a fragment the
// pre-pass dropped shows the body even when the colour pass keeps it), so every pass must compute the very same number from what
// all of them have: the item's thinness, how wet the cloth is here, whether it lies on the skin, and the colour of the fabric as
// an average over the shape (the plugin reads it from the texture; the depth passes have no texture coordinates).
// depthPass: 0 = colour pass, 1 = depth / shadow pass (the check modes of tuning C.w switch one of them off)
float WetG_SeeBase(WetDraw d, WetLook L, float3 posBind, int depthPass, out float wetLocal)
{
	wetLocal = 0;
	float mode = WetGame[5].w;
	[branch] if (mode < 0.5 || d.hasBody < 0.5 || d.thin <= 0.001) return 0.0;
	if ((mode > 1.5 && mode < 2.5 && depthPass == 1) || (mode > 2.5 && depthPass == 0)) return 0.0;
	// (12-17, test 132: the check view 16 was not opaque) a check view (debug 1 .. 16) shows the cloth whole: the colour pass keeps
	// every fragment then (Lighting: wetDebug.a), so the depth and shadow passes must not drop any either, or the body shows through
	int dvSee = (int)(L.debugView + 0.5);
	if (depthPass == 1 && dvSee >= 1 && dvSee <= 16) return 0.0;
	WetZoneValues z = WetSampleZones(posBind, d.blobCount, L.edgeSoft);
	float soak = WetSoakLine(posBind.z, L);   // (the same waterline as the colour pass: both passes must drop the same pixels)
	z.cloth = max(z.cloth, soak);
	z.outer = max(z.outer, soak);
	WetApplyLimits(z, L);
	WetSurface s;
	s.albedo = 0.5; s.N = float3(0, 0, 1); s.roughness = 0.5; s.specular = 1; s.metal = 0; s.coat = 0; s.coatN = s.N; s.coatRough = 0.1;
	float4 noDrop;
	L.rainNow = 0;   // (only how wet it is here: no drops, and the contact does not change that)
	wetLocal = WetCloth(s, z, L, posBind, 0.0, 1.0, 0.5, 0.0, 0.0, false, noDrop);
	// the volume holds the distance to the nearest skin vertex, a little more than to the skin itself
	float dist = max(WetG_SkinDist(posBind) - 0.35, 0.0);
	float4 avg = WetGame[2];
	float fabric = avg.a > 0.5 ? WetFabricMask(avg.rgb, 0.0, 0.0, WetColoredShare(d.thin, L)) : 0.6;
	// (sweat under the cloth: it clings and shows the skin before the cloth itself looks wet)
	float see = WetSeeThroughSweat(d.thin, wetLocal, z.sweat, L, posBind, fabric) * WetContact(dist);
	// (12-17 trial, the user: "more realistic see-through") wet cloth lies on the skin in patches, nearly clear there; between them it
	// lifts in folds and stays pale. The same number in every pass (from the bind position only)
	// (12-18, the user: 「汗の透けと同じ量」) the sweat under it makes it lie on the skin in patches too, counted as in WetSeeSweat
	// (sweat x2, seeSweat, its patchiness). The colour pass takes the same number from wetLocal (out) for its folds
	// (12-18, the user after test 142: 「今より少しだけ出るように」) for the patches the sweat counts x2.5 instead of x2 (the
	// see-through itself keeps x2): they start at about sweat 0.4 where the sweat gathers, not 0.5
	{
		float sweatPatch = lerp(0.55, 1.0, smoothstep(0.25, 0.75, WetNoise3(WetTurn(posBind) * 0.22 + 7.3)));
		wetLocal = max(wetLocal, saturate(saturate(z.sweat * 2.5) * clamp(L.seeSweat, 0.0, 2.0) * sweatPatch));
	}
	float wetK = saturate(wetLocal * 1.1);
	float patchK = WetPatchK(wetK, d.thin);
	// (12-19 review) the patches' map (9 noises) only where they show: patchK 0 leaves the see-through as it is
	float fold = 0, on = 0;
	[branch] if (patchK > 0) {
		on = WetClingMap(posBind, wetK, dist, fold);
	}
	return lerp(see, WetSeePatched(see, L.seeMax, on), patchK);
}

// (test 82, 12-06) a value that is not a number (NaN or infinite): checked on its bits, which the compiler cannot fold away as
// it may an isnan() under its fast maths
bool WetG_Bad(float v) { return (asuint(v) & 0x7F800000u) == 0x7F800000u; }
bool WetG_Bad3(float3 v) { return WetG_Bad(v.x) || WetG_Bad(v.y) || WetG_Bad(v.z); }
bool WetG_Bad4(float4 v) { return WetG_Bad3(v.xyz) || WetG_Bad(v.w); }

// Changes the material of one fragment of a tracked actor. posBind: bind-pose model position. N: world normal (z up).
// glossMask: the specular mask the game read for this fragment (normal map alpha / specular map), metal: PBR metalness (0 when not PBR).
// coatAmount / coatRoughness: the water layer for the game's water film; reflectScale: how much of that layer's reflections of the
// surroundings stay (a face that looks down, or sits in a hollow, does not mirror the sky).
// Returns the debug colour in rgb and 1 in a when a debug view is on (the caller shows it instead of the lit colour).
float4 WetG_Material(WetDraw d, float3 posBind, float2 uv, float2 uvDx, float2 uvDy, SamplerState samp, float3 N, float3 Nsmooth, float3 T, float3 B, float3 V,
	float glossMask, float metal, bool pbr,
	inout float3 baseColor, inout float roughness, inout float3 F0, inout float glossiness, out float clothWet,
	out float coatAmount, out float coatRoughness, out float3 coatNormal, out float3 surfaceN, out float4 drop, out float3 dropN,
	out float reflectScale, out float see)
{
	clothWet = 0;
	see = 0;
	const float3 baseColor0 = baseColor, F00 = F0;   // (test 82: what is put back when the wet look made a value that is not a number)
	const float roughness0 = roughness, glossiness0 = glossiness;
	coatNormal = N;
	surfaceN = N;   // the G-buffer normal (the game's reflections of the surroundings, screen-space reflections, ambient light)
	drop = 0;       // xyz: where the water gets higher (world; points to the middle of a drop), w: how much of a drop is here
	dropN = N;      // the drop's own surface
	coatAmount = 0;
	coatRoughness = 1;
	reflectScale = 1;
	WetLook L = WetG_Look();
	float4 tuneA = WetGame[3];
	float4 tuneB = WetGame[4];
	float4 tuneC = WetGame[5];
	WetZoneValues z = WetSampleZones(posBind, d.blobCount, L.edgeSoft);
	WetZoneValues zRaw = z;

	// Rain falls from above: faces that look up are wetter than what hangs over (under the chin, under the breasts, inner arms).
	// Only the water that came from outside; sweat and what the cloth soaked up are where they are.
	float up = smoothstep(-0.35, 0.55, N.z);
	float rainFace = lerp(1.0, lerp(0.3, 1.0, up), saturate(tuneB.x));
	z.skin *= rainFace;
	z.outer *= rainFace;
	// walked into water: wet up to the line, a gradient across it (bind space: the feet at 0, as the plugin measures the line)
	float soak = WetSoakLine(posBind.z, L);
	z.skin = max(z.skin, soak);
	z.cloth = max(z.cloth, soak);
	z.outer = max(z.outer, soak);
	WetApplyLimits(z, L);

	WetSurface s;
	s.albedo = baseColor;
	s.N = N;
	s.roughness = roughness;
	s.specular = 1.0;
	s.metal = metal;
	s.coat = 0;
	s.coatN = N;
	s.coatRough = L.coatRough;

	float fabric = 0;
	float3 dbgMilk = 0;   // (debugView 13: the white liquid's height, its gloss, its slope)
	float runs = WetG_Runs(posBind);
#if defined(WET_KIND_SKIN) || defined(WET_ALL_KINDS)
	if (d.kind < 1.5) {
		// skin: T / B (from the caller's screen derivatives) tilt the layer over the beads of heavy sweat and water
		// the face and head (FaceGen; the body and hands are FaceGen RGB tint) go through the body's own code, without WFR's
		// maps (2026-12-07, the user: "as the body as far as it can", "no WFR texture on the face")
#if defined(FACEGEN) && !defined(FACEGEN_RGB_TINT)
		const bool face = true;
#else
		const bool face = false;
#endif
		bool hasWfr = !face && d.noSpecMask > 0.5 && L.useWfr > 0.5;
		float wfrS = 0, wfrD = 0, wfrK = 0;
		if (hasWfr) {
			wfrS = WetWfrA.SampleGrad(samp, uv, uvDx, uvDy).r;
			wfrD = WetWfrB.SampleGrad(samp, uv, uvDx, uvDy).r;
			// the neck: WFR fades out towards the head, so the body meets the face (no WFR) with the same sheen (the head's mesh
			// reaches down to about z 109, the body's up to about 113)
			// (12-16, test 123) a wider fade: from the base of the neck (z 98) and a little further to the sides (x 10..15)
			wfrK = 1 - smoothstep(98.0, 109.0, posBind.z) * (1 - smoothstep(10.0, 15.0, abs(posBind.x)));
		}
		// where the skin lies under cloth (from the water atlas, when this part has one): it is in the cloth's shade
		float4 water = WetGame[2];
		float2 fuv = frac(uv);
		float2 waterHere = 0;
		[branch] if (water.x > 0.5) waterHere = WetFluidH.SampleLevel(samp, fuv, 0);
		// the face's texture is about four times finer than the body's (the same width of skin takes about four times the UV): the
		// patches and beads are made at the body's size. Its sweat gathers in the T zone (the user, 2026-12-07; the cheeks get
		// less). faceShine: the user's setting for the shine on the face and head (0 none).
		WetZoneValues zs = z;
		float2 uvSkin = uv;
		if (face) {
			const float fs = saturate(L.faceShine);
			zs.skin *= fs;
			zs.sweat *= fs * lerp(0.55, 1.0, WetG_FaceTZone(posBind));
			zs.cloth *= fs;
			uvSkin = uv * 0.26;
		}
		WetSkin(s, zs, L, uvSkin, posBind, T, B, Nsmooth, 1.0, glossMask, waterHere.y, wfrS, wfrD, wfrK);   // Nsmooth: the skin without its pores (thick water lies level)
		// the white liquid (climax fluids, SPEC_CLIMAX_FLUIDS.md): its height from the water (t69 when row 26.x = 1), and inside her
		// vagina's entrance (rows 27, 28: its own mesh, outside the water atlas) made here from where the pixel is
		float milkH = 0;
		float2 mslope = 0;
		[branch] if (water.x > 0.5 && WetGame[26].x > 0.5) {
			float tx = water.y;
			float2 milkHere = WetFluidM.SampleLevel(samp, fuv, 0);
			milkH = milkHere.x;
			// (test 73) the skin right round a thick lump is in its shade (made in CSCompose: no extra work here)
			s.albedo *= 1.0 - saturate(milkHere.y * max(WetGame[26].w, 0.0));
			[branch] if (milkH > 0.002) {
				mslope = float2(WetFluidM.SampleLevel(samp, fuv + float2(tx, 0), 0).x - WetFluidM.SampleLevel(samp, fuv - float2(tx, 0), 0).x,
				                WetFluidM.SampleLevel(samp, fuv + float2(0, tx), 0).x - WetFluidM.SampleLevel(samp, fuv - float2(0, tx), 0).x) * 0.5;
			}
		}
		// the drops and trails of the water (as in WetSim's Character.hlsl): a full, smooth layer over each, tilted along its slope
		float fluidCoat = 0;
		[branch] if (water.x > 0.5) {
			float tx = water.y;
			float fluidH = waterHere.x;
			[branch] if (fluidH > 0.004) {
				float hx = WetFluidH.SampleLevel(samp, fuv + float2(tx, 0), 0).x - WetFluidH.SampleLevel(samp, fuv - float2(tx, 0), 0).x;
				float hy = WetFluidH.SampleLevel(samp, fuv + float2(0, tx), 0).x - WetFluidH.SampleLevel(samp, fuv - float2(0, tx), 0).x;
				float2 fslope = float2(hx, hy) * 0.5;
				// (test 73) a bead is clear water: a small sharp glint and the skin a little deeper in colour under it, never a white
				// dot. How big it is on screen: one texel of the water is texPx pixels, a bead about 6 * height texels across
				// (WetFluid dropHeight 0.3). One under about 2 pixels gets no mirror of the sky and no lens, and a softer glint
				// (a sub-pixel mirror flickers into a white speck under TAA).
				float texPx = tx / max(max(length(uvDx), length(uvDy)), 1e-8);
				float big = smoothstep(1.5, 4.0, texPx * fluidH * 6.0);
				// (12-09) row 29.w: the small drops too get the full layer, the rim and the lens, as in WetSim (only the mirror of the
				// sky stays off on them: it flickered into a white speck under TAA, test 73)
				const float smallLens = saturate(WetGame[29].w);
				float c = saturate(fluidH * 2.5) * lerp(lerp(0.45, 1.0, smallLens), 1.0, big);
				float milkCloud = saturate(milkH * 3.0);   // (the white liquid is cloudy: no clear-water rim or tint on it)
#ifdef WET_REFRACT_TEX
				// (2026-12-07, as WetSim's Character.hlsl, its slider "水滴の屈折") the skin seen through a drop is shifted a
				// little: the skin's texture read again a little off along the drop's slope, put on as a ratio to the texture here
				// (so the FaceGen tint, the detail and the wet look already on the colour stay). Row 17.w: the strength (0 off).
				const float refr = WetGame[17].w;
				[branch] if (refr > 0.001 && fluidH > 0.02 && milkCloud < 0.99) {
					float2 ruv = uv - fslope * refr * tx * 6.0;
					float3 texHere = WET_REFRACT_TEX.SampleGrad(samp, uv, uvDx, uvDy).rgb;
					float3 texThere = WET_REFRACT_TEX.SampleGrad(samp, ruv, uvDx, uvDy).rgb;
#	if defined(ENABLE_LL)
					const float refrGamma = 2.2;   // (linear lighting: the colour is the texture's to about this power)
#	else
					const float refrGamma = 1.0;
#	endif
					float3 ratio = pow(max(texThere, 0.004) / max(texHere, 0.004), refrGamma);
					s.albedo *= lerp(1.0.xxx, clamp(ratio, 0.25, 4.0), 1 - milkCloud);
				}
#endif
				float3 Nf = normalize(s.N - (T * fslope.x + B * fslope.y) * water.z);
				s.coat = max(s.coat, c);
				s.coatN = normalize(lerp(s.coatN, Nf, c));
				s.coatRough = lerp(s.coatRough, max(lerp(0.11, 0.035, big), max(WetGame[30].y, 0.0)), c);
				// (test 87) how much the skin under a drop is darkened and deepened: row 29.x, the setting fluidDarken (0 none,
				// 1 = as before test 87). Darker and more saturated skin under a drop read as a brown spot in warm candle light.
				const float dropDark = saturate(WetGame[29].x);
				// (12-09) the rim on its own (row 29.z, 1 = as WetSim): the edge of a drop is what shows it is a drop; the darker, deeper
				// colour all over it (x) is what read as a brown spot in candle light
				const float rimK = clamp(dropDark + max(WetGame[29].z, 0.0), 0.0, 4.0);
				s.albedo *= 1 - saturate(length(fslope) * 3.0) * 0.12 * c * (1 - milkCloud) * rimK;   // the edge of a bead bends the light away: a slightly darker rim
				float lumB = dot(s.albedo, float3(0.299, 0.587, 0.114));
				s.albedo = lerp(s.albedo, lerp(lumB.xxx, s.albedo, 1.12) * 0.95, c * (1 - milkCloud) * dropDark);   // .. and the skin under it a touch deeper
				fluidCoat = c;
				wetG_dropShine = c * (1 - milkCloud) * max(WetGame[29].y - 1.0, 0.0);
				wetG_dropShineMirror = wetG_dropShine * saturate(WetGame[30].x);
				drop = float4(T * fslope.x + B * fslope.y, c * lerp(big, 1.0, smallLens));
				wetG_dropDbg = float3(c, big, drop.w);
				dropN = Nf;
			}
		}
		[branch] if (WetGame[27].w > 0.001) {
			// the canal's walls up to the rim (from 01 deeper in to 03 the entrance, in the bind pose), thicker low down, a little spilled
			// over the rim's lower edge (further as she pushes), in streaks that creep out of her
			float4 cA = WetGame[27], cB = WetGame[28];
			float3 ax = cA.xyz - cB.xyz;
			float Lc = max(length(ax), 1e-3);
			float3 u = ax / Lc;
			float3 rel = posBind - cB.xyz;
			float along = dot(rel, u);
			float t = along / Lc;
			float3 radv = rel - u * along;
			float rad = length(radv);
			float3 e1 = normalize(cross(u, abs(u.z) < 0.9 ? float3(0, 0, 1) : float3(1, 0, 0)));
			float3 e2 = cross(u, e1);
			float ang = atan2(dot(radv, e2), dot(radv, e1));
			float push = saturate(cB.w);
			float low = saturate(0.55 - dot(radv / max(rad, 1e-4), float3(0, 0, 1)) * 0.45);
			float canal = smoothstep(-0.5, 0.2, t) * (1 - smoothstep(0.98, 1.04, t)) * (1 - smoothstep(0.55, 1.1, rad));
			float spill = smoothstep(0.9, 1.0, t) * (1 - smoothstep(1.02 + 0.08 * push, 1.12 + 0.12 * push, t)) * smoothstep(0.5, 0.85, low) * (1 - smoothstep(0.6, 1.3, rad));
			float flowT = WetGame[15].x * (0.25 + 0.7 * push);
			float streak = WetValueNoise(float2(ang * 1.7 + 3.1, t * 4.0 - flowT * 2.5));
			float blob = WetValueNoise(float2(ang * 3.3, t * 9.0 - flowT * 4.0));
			float h = cA.w * max(canal, spill) * lerp(0.35, 1.0, low) * saturate(0.25 + 1.1 * streak + 0.35 * blob);
			milkH = max(milkH, min(h * 1.8, 1.4));
		}
		float milkCoat = 0;
		[branch] if (milkH > 0.002) {
			// Test 45: the thin film left where the white had run off read as dark smudges indoors: it was a full, sharp water layer, its
			// normal tilted by the film's ragged edge, mirroring the dark room. A thin film is a faint gloss lying with the skin; only a
			// thick one is a smooth layer of its own with its own slope.
			float coat0 = s.coat;
			float mop = WetMilkSkin(s, milkH, max(WetGame[26].y, 0.0), length(mslope));
			float mThick = smoothstep(0.04, 0.35, milkH);
			float thinGloss = lerp(0.25, 1.0, mThick);
			s.coat = max(coat0, min(s.coat, thinGloss));
			milkCoat = saturate(milkH * 5.0) * thinGloss;   // it is wet and smooth: a sharp gloss (where it is thick)
			s.coat = max(s.coat, milkCoat);
			s.coatRough = lerp(s.coatRough, lerp(0.22, 0.075, mThick), milkCoat);
			mslope *= mThick;
			dbgMilk = float3(saturate(milkH * 3.0), milkCoat, saturate(length(mslope) * 20.0));
			float3 Nm = normalize(s.N - (T * mslope.x + B * mslope.y) * water.z * 2.5);
			s.coatN = normalize(lerp(s.coatN, Nm, milkCoat));
			// (as WetSim) a bumped surface may not turn away from the eye: the far side of a tall bead came out as a mirror at a
			// grazing angle, the skin under it replaced by the dark room (a grey or black hole in a white drop)
			s.coatN = normalize(s.coatN + V * max(0.0, 0.25 - dot(s.coatN, V)) * milkCoat);
			drop = float4(drop.xyz, drop.w * (1 - saturate(milkH * 3.0)));   // (cloudy: not a clear lens)
			// (test 73) it is lit as its own surface: the diffuse light takes its normal where it is thick (the sides of a rope and
			// a lump turn from the light, their tops to it: it reads as raised, not as a white film); its own highlight; no
			// subsurface glow of the skin where it hides the skin (WetG_DiffuseN / WetG_MilkOpacity in Lighting)
			wetG_milkN = Nm;
			wetG_milkW = saturate(mop * max(WetGame[26].z, 0.0));
			wetG_milkOp = mop;
			wetG_milkShine = milkCoat;
			wetG_milkNoV = saturate(dot(s.coatN, V));
		}
		// the arousal fluids (rows 19..24, WetSlickData): thick slick at the vulva, saliva at the mouth, streaks on a penis. A full,
		// glassy layer where it lies (not broken up into runs as a film of water is)
		float slickCoat = 0;
		[branch] if (WetGame[19].x + WetGame[19].y + WetGame[19].z > 0.002) {
			WetSlickData k;
			k.amount = WetGame[19];
			k.vulva = WetGame[20];
			k.vulvaDown = WetGame[21];
			k.mouth = WetGame[22];
			k.penA = WetGame[23];
			k.penB = WetGame[24];
			k.insert = WetGame[25];   // a penis in a vulva (the plugin measures it from the bones; w = 0: not known)
			float4 slickLens;
			slickCoat = saturate(WetSlickSkin(s, k, posBind, uv, T, B, slickLens) * 1.15);
			if (slickLens.w > drop.w) drop = slickLens;   // (a thick liquid works as a lens too)
		}
		coatNormal = s.coatN;
		// the layer is not even: it stays in runs and patches, thin between them
		float coat = max(max(saturate(s.coat) * lerp(1.0, lerp(0.2, 1.0, runs), saturate(tuneB.z)), fluidCoat), max(slickCoat, milkCoat));   // a drop (or slick, or the white liquid) is a full layer wherever it is
		// what is seen of a drop is its own surface: the whole lighting takes the water's normal there (a film: partly)
		surfaceN = normalize(lerp(N, coatNormal, saturate(max(fluidCoat * saturate(d.hasBody), saturate(water.w) * coat))));   // (skin: hasBody = the drops' share)
		coatAmount = coat;
		coatRoughness = s.coatRough;
		roughness = lerp(s.roughness, s.roughness * saturate(tuneA.x), coat);
		F0 = lerp(F0, max(F0, tuneA.y), coat) * lerp(1.0, clamp(s.specular, 0.05, 3.0), saturate(tuneA.z));   // (down to 0.05: under water the skin's own shine nearly goes)
		glossiness = lerp(glossiness, max(glossiness, 1.0), coat * 0.6);
	}
#endif
#if defined(WET_KIND_CLOTH) || defined(WET_ALL_KINDS)
	if (d.kind > 1.5 && d.kind < 2.5) {
		// a mask of exactly 1 is a normal map without an alpha channel: it says nothing about the material (not "shiny all over")
		float matMask = glossMask > 0.995 ? d.hard : glossMask;
		fabric = WetFabricMask(s.albedo, pbr ? 0.0 : matMask, s.metal, WetColoredShare(d.thin, L));
		float hardSurf = pbr ? saturate(s.metal * 1.5) : saturate(max(s.metal * 1.5, smoothstep(0.35, 0.8, matMask)) * d.gloss);
		float r0 = s.roughness;
		// 1 where the cloth lies on the skin .. 0 where it hangs loose (the body's distance volume; unknown = in between)
		float touch = d.hasBody > 0.5 ? saturate((WetContact(max(WetG_SkinDist(posBind) - 0.35, 0.0)) - 0.12) / 0.88) : 0.5;
		float4 clothDrop;
		const float3 albDry = s.albedo;
		clothWet = WetCloth(s, z, L, posBind, hardSurf, max(d.gloss, hardSurf), touch, 0.0, 0.0, false, clothDrop);
		[branch] if (WetGame[31].z > 0) {
			// (12-10 review, the trial clothWetPhys) darker by the physics of wet fabric (Lekner & Dorf): water in the weave keeps the
			// light inside longer, so each colour is taken up more, A (1 - R) / (1 - A R) with R about 0.6. A dyed cloth goes deeper and
			// richer, a pale one stays fairly light (it goes see-through instead). Hard parts (plates, buckles) hardly change
			float3 wetA = albDry * 0.4 / max(1.0 - albDry * 0.6, 1e-3);
			float3 phys = lerp(albDry, wetA, saturate(clothWet) * (1.0 - 0.65 * hardSurf));
			s.albedo = lerp(s.albedo, phys, saturate(WetGame[31].z));
		}
		// a drop of rain on the cloth: as on skin, the lens, the sky in it, and a part of the G-buffer normal
		drop = clothDrop;
		dropN = s.coatN;
		surfaceN = normalize(lerp(N, s.coatN, saturate(clothDrop.w) * 0.3));
		// wet cloth is darker and smoother; soaked cloth and water on hard parts (plates, buckles) carry a water layer, as in WetSim
		roughness = lerp(r0, min(s.roughness, r0), saturate(tuneC.y));
		coatAmount = saturate(s.coat) * lerp(saturate(tuneB.w), 1.0, hardSurf);
		coatRoughness = s.coatRough;
		coatNormal = s.coatN;
		// see-through: the same number as in the depth passes
		float seeWet;
		see = WetG_SeeBase(d, L, posBind, 0, seeWet);
		// (12-17 trial) the patches, as in WetG_SeeBase; their folds take the light (slope from the screen derivatives, along the
		// cloth's texture directions T, B), outside any branch
		float patchDist = max(WetG_SkinDist(posBind) - 0.35, 0.0);
		float patchWet = saturate(seeWet * 1.1);
		float patchK = WetPatchK(patchWet, d.thin) * (d.hasBody > 0.5 ? 1.0 : 0.0);
		// (12-19 review) the map only where the patches show: everything it feeds is weighed by patchK (the derivatives of foldH
		// stay outside the branch, and foldH is 0 where it is not taken)
		float fold = 0, on = 0;
		[branch] if (patchK > 0) {
			on = WetClingMap(posBind, patchWet, patchDist, fold);
		}
		float patchM = patchK * (1.0 - hardSurf);
		wetG_patch = float3(fold, on, patchK);
		float foldH = fold * 0.2 * patchM;   // (12-17: 0.34 in test 132, the folds too strong)
		float hx = ddx(foldH), hy = ddy(foldH);
		float3 pbx = ddx(posBind), pby = ddy(posBind);
		float seeT = lerp(see, see * on, patchK);
		float touchT = lerp(touch, on, patchK);
		// (12-17, the user: "wet cloth that clings to the body", the look only: the cloth's shape does not change) wet thin cloth
		// that lies on the skin follows the body: its folds and weave leave the highlight and the reflections (they follow the
		// smooth surface, Nsmooth), it carries a soft sheen wrapped over the body's curves, the skin behind it shows a little more,
		// and where it lifts off the body it is darker, with a soft crease along the line where it leaves the skin.
		// Strength: the setting clothCling (0 = none, as 0.1.0 .. 1 default). Not the see-through itself: the depth passes must drop
		// the same fragments, and they know nothing of this.
		// (12-17, the user after test 137: clinging a little later; it was 0.25 .. 0.85)
		float clingK = saturate(L.clothCling) * smoothstep(0.45, 0.95, clothWet) * (1.0 - hardSurf) * lerp(0.35, 1.0, saturate(d.thin));
		float clingOn = clingK * touch;
		wetG_cling = float3(clingK, clingOn, hardSurf);
		[branch] if (clingK > 0.001) {
			coatNormal = normalize(lerp(coatNormal, Nsmooth, clingOn * 0.85));
			surfaceN = normalize(lerp(surfaceN, Nsmooth, clingOn * 0.6));
			// the wrapped sheen: soft (water in the weave, not a glassy sheet), stronger on glossy fabric
			float wrap = clingOn * lerp(0.22, 0.4, saturate(d.gloss));
			coatRoughness = lerp(coatRoughness, min(coatRoughness, 0.16), saturate(wrap * 3.0));
			coatAmount = max(coatAmount, wrap);
			// lifted off the body: darker (the shade between it and the body, and the water hanging in it)
			float lifted = clingK * (1.0 - touch);
			float crease = clingK * 4.0 * touch * (1.0 - touch);   // where the cloth leaves the skin
			s.albedo *= 1.0 - 0.16 * lifted - 0.10 * crease;
			s.albedo = WetSeeSkinTint(s.albedo, max(seeT, clingOn * 0.3 * L.seeMax * saturate(d.thin) * lerp(1.0, on, patchK)), d.thin, touchT, L);
		} else
		// the fragments that stay take the skin colour behind wet thin cloth (light cloth most)
		s.albedo = WetSeeSkinTint(s.albedo, seeT, d.thin, touchT, L);
		[branch] if (patchM > 0.001) {
			float det = uvDx.x * uvDy.y - uvDx.y * uvDy.x;
			if (abs(det) > 1e-12) {
				float hu = (hx * uvDy.y - hy * uvDx.y) / det, hv = (hy * uvDx.x - hx * uvDy.x) / det;
				float3 Pu = (pbx * uvDy.y - pby * uvDx.y) / det, Pv = (pby * uvDx.x - pbx * uvDy.x) / det;
				float3 g = T * (hu / max(length(Pu), 1e-4)) + B * (hv / max(length(Pv), 1e-4));
				g *= min(1.0, 1.2 / max(length(g), 1e-4));
				surfaceN = normalize(surfaceN - g * 0.8);
				coatNormal = normalize(lerp(coatNormal, normalize(N - g), patchM * 0.8));
			}
			// on the skin: a thin sheet of water, smooth; the border of a patch a little darker (water held in the gap)
			float edge = saturate(4.0 * on * (1.0 - on)) * patchM;
			s.albedo *= 1.0 - 0.07 * edge;   // (12-17: 0.16 in test 132, black lines on dark cloth)
			coatAmount = max(coatAmount, 0.55 * on * patchM);
			coatRoughness = lerp(coatRoughness, 0.14, on * patchM);
		}
	}
#endif
#if defined(WET_KIND_HAIR) || defined(WET_ALL_KINDS)
	if (d.kind > 2.5) {
		// hair: no rain-facing factor (hair cards point every way); darker, clumped, and the host sharpens its highlight
		WetZoneValues zh = zRaw;
		WetApplyLimits(zh, L);
		clothWet = WetHair(s, zh, L, posBind);   // (the out value carries the hair's wetness to the host)
		roughness = s.roughness;
		glossiness = lerp(glossiness, max(glossiness, 90.0), clothWet * 0.7);
	}
#endif

	baseColor = s.albedo;
	// The water layer is shaded as WetSim shades it (WetG_CoatSpecular / WetG_CoatReflectance below): a lobe of its own whose
	// strength (coatAmount) and smoothness (coatRoughness) are apart, so a thin layer is a faint but sharp glint, not a wide haze.
	coatRoughness = clamp(coatRoughness, 0.03, 1.0);
	reflectScale = lerp(1.0, saturate(N.z * 0.7 + 0.45), saturate(tuneB.y));

	// (test 82, 12-06: black holes in the player's face during a scene in the rain) never hand the lighting a value that is not a
	// number: the fragment keeps the game's own material instead (and debug view 14 shows where it happened, in red)
	bool bad = WetG_Bad3(baseColor) || WetG_Bad3(F0) || WetG_Bad(roughness) || WetG_Bad(glossiness) || WetG_Bad3(coatNormal) || WetG_Bad3(surfaceN) ||
	           WetG_Bad4(drop) || WetG_Bad3(dropN) || WetG_Bad(coatAmount) || WetG_Bad(coatRoughness) || WetG_Bad(see) || WetG_Bad(clothWet) || WetG_Bad(reflectScale);
	if (bad) {
		baseColor = baseColor0; F0 = F00; roughness = roughness0; glossiness = glossiness0;
		coatNormal = N; surfaceN = N; drop = 0; dropN = N; coatAmount = 0; coatRoughness = 1; see = 0; clothWet = 0; reflectScale = 1;
		wetG_milkN = N; wetG_milkW = 0; wetG_milkOp = 0; wetG_milkShine = 0; wetG_milkNoV = 1; wetG_dropShine = 0; wetG_dropShineMirror = 0;
	}

	// (12-17) what the later code that replaces the colour of some garments needs (WetG_LayerColor, WetG_EnvMask)
	if (d.kind > 1.5 && d.kind < 2.5) {
		wetG_layer = float4(clamp(baseColor / max(baseColor0, 1e-3), 0.0, 2.0), 1);
		// wet fabric loses most of its satin's mirror: the water layer (coat) shines instead; plates and buckles keep theirs
		wetG_envKeep = 1.0 - 0.85 * saturate(clothWet) * (1.0 - wetG_cling.z);
		// the fuzz goes as the cloth darkens (the same setting, clothDarken: 0.55 by default leaves 45 % when soaked)
		wetG_fuzzKeep = 1.0 - saturate(L.clothDarken) * saturate(clothWet);
	}

	// (12-09) row 30.z: a check view of the drops on the skin (red = 1; dark blue where there is no drop)
	[branch] if (WetGame[30].z > 0.5 && d.kind < 1.5) {
		float dbgV = WetGame[30].z < 1.5 ? wetG_dropDbg.x : (WetGame[30].z < 2.5 ? wetG_dropDbg.y : wetG_dropDbg.z);
		return float4(wetG_dropDbg.x > 0.0 ? float3(dbgV, 0.15, 1.0 - dbgV) : float3(0.02, 0.02, 0.15), 1);
	}
	int dv = (int)(L.debugView + 0.5);
	if (dv == 0) return float4(0, 0, 0, 0);
	// 14: red where the wet look made a value that is not a number (put back), else the part's kind dimly (blue skin, green cloth, grey hair)
	if (dv == 14) return float4(bad ? float3(1, 0, 0) : (d.kind < 1.5 ? float3(0.05, 0.05, 0.25) : (d.kind < 2.5 ? float3(0.05, 0.25, 0.05) : float3(0.2, 0.2, 0.2))), 1);
	float3 c = 0;
	if (dv == 1) c = WetDebugColor(zRaw.zone);
	else if (dv == 2) c = float3(0.05, 0.1, 0.2) + float3(0.1, 0.5, 1.0) * z.skin;
	else if (dv == 3) c = float3(0.1, 0.05, 0.02) + float3(1.0, 0.7, 0.2) * zRaw.sweat;
	else if (dv == 4) c = float3(0.05, 0.05, 0.1) + float3(0.3, 0.6, 1.0) * (d.kind < 1.5 ? zRaw.cloth : clothWet);
	else if (dv == 5) c = d.kind < 1.5 ? float3(0.2, 0.2, 0.2) : lerp(float3(0.1, 0.1, 0.1), float3(1, 0.3, 0.6), see / max(L.seeMax, 0.01));
	else if (dv == 6) c = d.kind < 1.5 ? float3(0.2, 0.2, 0.2) : fabric.xxx;
	else if (dv == 11) c = d.kind < 1.5 ? float3(0.2, 0.2, 0.2) : float3(saturate(WetG_SkinDist(posBind) / 5.0), d.hasBody, 0.2);
	else if (dv == 7) c = float3(d.thin, d.gloss, d.kind < 1.5 ? 1.0 : 0.0);
	else if (dv == 8) c = runs.xxx;
	else if (dv == 9) c = float3(reflectScale, up, 0.1);
	else if (dv == 10) c = float3(coatAmount, saturate(1.0 - coatRoughness * 3.0) * coatAmount, 0.1);
	else if (dv == 12) c = (d.kind < 1.5 && WetGame[2].x > 0.5) ? float3(saturate(WetFluidH.SampleLevel(samp, frac(uv), 0).x * 3.0), 0.15, WetGame[2].x * 0.4) : float3(0.15, 0.15, 0.15);
	else if (dv == 15) c = d.kind > 1.5 && d.kind < 2.5 ? wetG_cling : float3(0.15, 0.15, 0.15);   // (12-17) cloth clinging: red how much, + green on the skin, blue the hard-surface share
	else if (dv == 16) c = d.kind > 1.5 && d.kind < 2.5 ? lerp(float3(0.35, 0.35, 0.35), float3(wetG_patch.x, wetG_patch.y, (1 - wetG_patch.y) * (1 - wetG_patch.x) * 0.8), wetG_patch.z) : float3(0.15, 0.15, 0.15);   // (12-17 trial) green on the skin, red fold, blue lifted, grey not wet enough
	else if (dv == 13) c = d.kind < 1.5 ? float3(0.05, 0.05, 0.08) + dbgMilk : float3(0.15, 0.15, 0.15);
	else return float4(0, 0, 0, 0);
	// (12-17, test 125: on soaked cloth a check colour was washed out by the water layer's shine and the reflections) a check view
	// shows its colour plainly: no water layer, a rough, non-mirror surface
	coatAmount = 0; roughness = 1; F0 = 0.02; glossiness = 1; reflectScale = 0; drop = 0;
	wetG_dbg = float4(c, 1);
	return float4(c, 1);
}

// ---------------------------------------------------------------- the water layer's own lobe (the formulas of WetSim's Character.hlsl)
float WetG_D(float NoH, float a) { float a2 = a * a; float d = NoH * NoH * (a2 - 1) + 1; return a2 / (3.14159 * d * d + 1e-6); }
float WetG_V(float NoV, float NoL, float a) { float k = a * 0.5; return 0.25 / ((NoV * (1 - k) + k) * (NoL * (1 - k) + k) + 1e-5); }
float WetG_F(float f0, float VoH) { return f0 + (1 - f0) * pow(1 - VoH, 5); }

// direct light: multiply by the light's colour (with its shadow). WetSim: coatSpec * cover * sweatGloss * 2.0
float WetG_CoatSpecular(float3 N, float3 V, float3 Ldir, float coat, float coatRough)
{
	float3 H = normalize(V + Ldir);
	float NoL = saturate(dot(N, Ldir));
	float NoV = saturate(dot(N, V)) + 1e-4;
	float a = coatRough * coatRough;
	float gain = WetGame[6].x * WetGame[14].z * WetGame[3].w;   // sweatGloss * the look's coatBoost (a setting) * the game's own factor
	// (test 73) + the white liquid's own highlight, as WetSim (coatSpec * milkShine * 2.4)
	[branch] if (WetGame[31].x > 0) {
		// (12-10 review, trial: fluidLobeFix) the formula above added 1e-6 under the lobe, which for a smooth layer is far more than the
		// lobe itself: a drop's layer (rough 0.035) peaked at about 1.5 where it should be some 200,000, so the smoother the water,
		// the dimmer its highlight. Here: no floor but the sun's disc and the water's own small ripples (alpha >= 0.02), and the
		// pixel's footprint added (Kaplanyan-Hoffman / Tokuyoshi), so a drop too small for its highlight spreads it, not flickers it
		float a2 = max(a * a, 0.0004) + wetG_coatPxA2;
		float NoH = saturate(dot(N, H));
		float dd = NoH * NoH * (a2 - 1) + 1;
		float D = a2 / (3.14159 * max(dd * dd, 1e-12));
		float k = sqrt(a2) * 0.5;
		float NoVc = max(NoV, 0.03);
		float Vt = 0.25 / ((NoVc * (1 - k) + k) * (NoL * (1 - k) + k) + 1e-5);
		return D * Vt * WetG_F(0.02, saturate(dot(V, H))) * NoL * (coat * gain * (1 + wetG_dropShine) + wetG_milkShine * 2.4) * WetGame[31].x;
	}
	return WetG_D(saturate(dot(N, H)), a) * WetG_V(NoV, NoL, a) * WetG_F(0.04, saturate(dot(V, H))) * NoL * (coat * gain * (1 + wetG_dropShine) + wetG_milkShine * 2.4);
}

// a drop mirrors the sky: the weight for the light of the surroundings from where its surface looks (brighter than the
// average around: a mirror shows the bright sky itself)
//   up: how far the drop's mirror image looks up (the z of the reflected view direction): the sky is above, so only that
//   part of the drop is bright; cloth: 1 = a drop on cloth (dimmer: a white dot on dark cloth is not a drop of water)
float WetG_DropSky(float NoV, float cover, float up, float cloth)
{
	// (test 73: x3 made a sweat bead a white dot; only beads 2 pixels and up get it at all now, cover = their size share)
	return WetG_F(0.04, saturate(NoV)) * saturate(cover) * WetGame[6].x * WetGame[14].z * 1.0 * smoothstep(0.05, 0.75, up) * lerp(1.0, 0.4, saturate(cloth)) * (1 + wetG_dropShineMirror);
}

// reflections of the surroundings: the weight of the layer's lobe. WetSim: Fc * cover * sweatGloss * 2.5 (times the sky it mirrors)
float WetG_CoatReflectance(float NoV, float coat)
{
	NoV = lerp(NoV, wetG_milkNoV, wetG_milkOp);   // (test 73) where the white liquid lies, the angle of its own surface
	// (test 105, the user 12-11: "the flowing water layer glows like an aura") at the body's outline the plain Fresnel went to a
	// near-full mirror of the bright sky (0.8 to 0.95 against 0.04 facing the camera): a glowing band round her. The angle is
	// taken no flatter than about 70 degrees (fluidCoatFix, row 31.w; 0 = as before)
	NoV = lerp(NoV, max(NoV, 0.35), saturate(WetGame[31].w));
	return WetG_F(0.04, saturate(NoV)) * coat * WetGame[6].x * WetGame[14].z * WetGame[5].x * (1 + wetG_dropShineMirror);
}

// how far the reflections' smoothness follows the layer (the G-buffer holds one roughness for the base and the layer together)
float WetG_CoatRoughShare(float coat)
{
	return saturate(coat * WetGame[5].z);
}

// (12-17) called by Lighting.hlsl where a multi-layer parallax garment blends in its inner layer: the wet look on that layer too
float3 WetG_LayerColor(float3 layerColor)
{
	if (wetG_dbg.w > 0.5) return wetG_dbg.rgb;
	return wetG_layer.w > 0.5 ? layerColor * wetG_layer.xyz : layerColor;
}

// (12-17) called by Lighting.hlsl on its env map's mask (before vanilla Fresnel hands the colour to the reflections)
float WetG_EnvMask(float envMask)
{
	return wetG_dbg.w > 0.5 ? 0.0 : envMask * wetG_envKeep;
}
float WetG_FuzzWeight(float fuzzWeight)
{
	return wetG_dbg.w > 0.5 ? 0.0 : fuzzWeight * wetG_fuzzKeep;
}

#endif
