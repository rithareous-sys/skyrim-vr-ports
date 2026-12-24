Scriptname KSAB Hidden
{Kagura Style Armor Break: read how undressed an actor is (for SkyrimNet and other mods). All functions are native (SKSE plugin KSAB.dll).

 Mod events (RegisterForModEvent):
   "KSAB_EquipmentBroken"  strArg = the torn-off item's name, numArg = its biped slot mask, sender = the actor
   "KSAB_Mended"           numArg = how many pieces came back, sender = the actor}

; 0..1: how far the worn clothes are torn (health mode: follows health loss, latched until mended; durability mode: the
; body piece's tearing, or the most torn piece's when no body piece is worn)
Float Function GetTearAmount(Actor akActor) global native

; biped slot mask of every piece torn off (bit 2 = slot 32 body, bit 19 = slot 49 waist, ...)
Int Function GetBrokenSlotMask(Actor akActor) global native

; 0..1: overall exposure (tearing plus torn-off pieces; the body piece counts most)
Float Function GetExposure(Actor akActor) global native

; true when the body piece (slot 32) has been torn off
Bool Function IsBodyExposed(Actor akActor) global native

; (1.2.0) 0..1: durability of that actor's piece in durability mode (1 = intact or never hit, 0 = torn off;
; -1 when akActor or akArmor is None). The values are kept in the save and also read in health mode
Float Function GetDurability(Actor akActor, Armor akArmor) global native

; (1.2.0) 0 = health mode (tearing follows health), 1 = durability mode (each piece has its own durability)
Int Function GetDamageMode() global native
