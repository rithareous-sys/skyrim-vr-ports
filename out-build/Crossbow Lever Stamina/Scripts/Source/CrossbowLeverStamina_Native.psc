ScriptName CrossbowLeverStamina_Native Hidden
{ Functions of CrossbowLeverStamina.dll. Settings live in Data/SKSE/Plugins/CrossbowLeverStamina.ini, outside the save. }

float Function GetValue(string asKey) global native
float Function GetDefault(string asKey) global native
Function SetValue(string asKey, float afValue) global native
Function ResetAll() global native
; stamina a pull taking afSeconds costs with the current settings
float Function CostAt(float afSeconds) global native
string Function LastPull() global native
string Function OtherStatus() global native
string Function ICRStatus() global native
string Function LeverStatus() global native
