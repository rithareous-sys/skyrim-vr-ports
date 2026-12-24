Scriptname WetAndSweat Hidden
{Soaked Through - Wet Sweat and See-Through (working name Wet and Sweat) - read how wet, sweaty and see-through people are (native, SoakedThrough.dll). An actor Soaked Through does not track
(the player and up to 32 nearby people) reads 0. The values are refreshed about twice a second.
Mod events (RegisterForModEvent; the sender is the actor):
  "WetSweat_SeeThrough"  strArg "on" / "off", numArg the see-through (0..1)
  "WetSweat_Squirt"      numArg how much (about 0..2)
  "WetSweat_SplashedOn"  strArg the squirting actor's FormID (hex), numArg how much water

API version 2: making things happen (below; they act at the actor's next step, if Soaked Through tracks it, and return False
when refused). The same as mod events, without depending on this script: akActor.SendModEvent(name, strArg, numArg)
  "SoakedThrough_Soak"            strArg part, or "part;skin" / "part;cloth"   numArg 0..1 water
  "SoakedThrough_Dry"             strArg part                                  numArg 0..1 taken off (0 = all)
  "SoakedThrough_Sweat"           strArg seconds (default 30)                  numArg 0..1 as exertion (0 = stop)
  "SoakedThrough_SweatBurst"                                                   numArg 0..1 (0 = 1)
  "SoakedThrough_Heat"                                                         numArg -1..1 added to the body heat
  "SoakedThrough_Squirt"          (explicit add-on; API 3: partners too)             numArg 0..1 how aroused (0 = 0.8)
  "SoakedThrough_Slick"                                                        numArg 0..1 (0 = 0.5)
  "SoakedThrough_Cum"             strArg "outside" / "inside" / "mouth", or "...;giver's FormID in hex"   numArg ml (0 = as a climax)
                                  (explicit add-on; the player receives, API 3: her female partners too)
  "SoakedThrough_Suspend"                                                      numArg seconds (0 = resume, below 0 until resumed)
  "SoakedThrough_Resume"
  "SoakedThrough_BlockSeeThrough"                                              numArg 1 block / 0 as usual
Parts: "all", "head", "hair", "face", "neck", "chest" ("breasts"), "belly", "top" (chest and belly), "back", "armpits", "torso",
"hips", "butt", "crotch", "bottom" (hips, butt and crotch), "arms", "hands", "legs", "thighs", "calves", "feet", or one side
("ChestL", "ThighR", ...); several with commas ("chest,belly").}

; 2 for this version (1: reading only; 0: SoakedThrough.dll is not loaded - the call fails and Papyrus returns 0)
Int Function GetApiVersion() Global Native

; 0..1 how see-through the clothes are now. aiPart: 0 the most see-through part, 1 the breasts and belly, 2 the hips, buttocks
; and crotch. (NPCs: 0 for now)
Float Function GetSeeThrough(Actor akActor, Int aiPart = 0) Global Native

; 0..1 water on the skin (the wettest part)
Float Function GetWetness(Actor akActor) Global Native

; 0..1 water in the clothes (the wettest part)
Float Function GetClothWetness(Actor akActor) Global Native

; 0..1 sweat (the sweatiest part)
Float Function GetSweat(Actor akActor) Global Native

; 0..1 body heat
Float Function GetHeat(Actor akActor) Global Native

; ---- API version 2 (12-19): making things happen

; Water on the body: afAmount 0..1; asPart (see above); aiWhere 0 skin and cloth (as rain: the cloth over a part takes its share),
; 1 skin only, 2 cloth only. "all" with aiWhere 0 falls from above, as rain.
Bool Function Soak(Actor akActor, Float afAmount = 0.5, String asPart = "all", Int aiWhere = 0) Global Native

; Dry: afAmount 0..1 of the water and sweat taken off (1 = all)
Bool Function Dry(Actor akActor, Float afAmount = 1.0, String asPart = "all") Global Native

; Sweat as if working this hard (afStrength 0..1, as exertion) for afSeconds (0 stops this mod's sweat); a sauna, training
Bool Function AddSweat(Actor akActor, Float afStrength = 1.0, Float afSeconds = 30.0) Global Native

; A sudden sweat all over (0..1)
Bool Function SweatBurst(Actor akActor, Float afAmount = 1.0) Global Native

; Body heat, added (-1..1): the flush, and more sweat while it is high
Bool Function AddHeat(Actor akActor, Float afAmount = 0.3) Global Native

; (explicit add-on) she squirts as she comes; afArousal 0..1 (harder and more when higher). The player; from API version 3
; her female partners in the player's scene too, while "Climax fluids on partners too" is on.
Bool Function Squirt(Actor akActor, Float afArousal = 0.8) Global Native

; A rush of slick at the vulva (0..1)
Bool Function AddSlick(Actor akActor, Float afAmount = 0.5) Global Native

; (explicit add-on) a man's climax: aiWhere 0 on her (outside), 1 inside her, 2 in her mouth. akTarget: the player; from API
; version 3 her female partners too, as Squirt (outside one needs akFrom's penis).
; akFrom: his penis is used when he is near her and Soaked Through tracks him (None: in front of her). afMl 0 = as a climax.
Bool Function Cum(Actor akTarget, Actor akFrom = None, Float afMl = 0.0, Int aiWhere = 0) Global Native

; This actor shows nothing of this mod for afSeconds (below 0: until Resume): dry, no see-through, no drops. Its wetness goes on
; underneath and shows again after.
Bool Function Suspend(Actor akActor, Float afSeconds = -1.0) Global Native
Bool Function Resume(Actor akActor) Global Native

; No see-through on this actor while abBlock (the wetness still shows)
Bool Function BlockSeeThrough(Actor akActor, Bool abBlock = True) Global Native

