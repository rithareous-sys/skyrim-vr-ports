ScriptName HolsterThrowables_Native Hidden
{ Functions of HolsterThrowables.dll. Settings live in Data/SKSE/Plugins/HolsterThrowables.ini, outside the save. }

float Function GetValue(string asKey) global native
float Function GetDefault(string asKey) global native
Function SetValue(string asKey, float afValue) global native
Function ResetAll() global native
; aiKind 0 molotov, 1 caltrops, 2 sentry: after the menu closes and aiSeconds pass, the left hand's spot becomes that holster
Function MarkSpot(int aiKind, int aiSeconds) global native
string Function Status() global native
string Function SlotInfo(int aiSlot) global native
