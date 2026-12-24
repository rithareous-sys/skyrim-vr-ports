ScriptName SKI_ConfigBase extends SKI_QuestBase Hidden
{ Header only (not compiled): the parts of SkyUI 5's SKI_ConfigBase that the MCM scripts use. }

; Declared as full properties (not auto) so the compiler calls the property (propset/propget) instead of
; writing the parent script's hidden ::ModName_var / ::Pages_var, which this script does not own.
string property ModName
	string Function Get()
		return ""
	EndFunction
	Function Set(string a_value)
	EndFunction
EndProperty

string[] property Pages
	string[] Function Get()
		return None
	EndFunction
	Function Set(string[] a_value)
	EndFunction
EndProperty

int Function GetVersion()
	return 1
EndFunction

Function ForcePageReset() native
Function SetTitleText(string a_text) native
Function SetInfoText(string a_text) native
Function SetCursorPosition(int a_position) native
Function SetCursorFillMode(int a_fillMode) native

int Function AddEmptyOption() native
int Function AddHeaderOption(string a_text, int a_flags = 0) native
int Function AddTextOption(string a_text, string a_value, int a_flags = 0) native
int Function AddToggleOption(string a_text, bool a_checked, int a_flags = 0) native
int Function AddSliderOption(string a_text, float a_value, string a_formatString = "{0}", int a_flags = 0) native
int Function AddMenuOption(string a_text, string a_value, int a_flags = 0) native

Function SetTextOptionValue(int a_option, string a_value, bool a_noUpdate = false) native
Function SetToggleOptionValue(int a_option, bool a_checked, bool a_noUpdate = false) native
Function SetSliderOptionValue(int a_option, float a_value, string a_formatString = "{0}", bool a_noUpdate = false) native
Function SetMenuOptionValue(int a_option, string a_value, bool a_noUpdate = false) native

Function SetSliderDialogStartValue(float a_value) native
Function SetSliderDialogDefaultValue(float a_value) native
Function SetSliderDialogRange(float a_minValue, float a_maxValue) native
Function SetSliderDialogInterval(float a_value) native

Function SetMenuDialogOptions(string[] a_options) native
Function SetMenuDialogStartIndex(int a_value) native
Function SetMenuDialogDefaultIndex(int a_value) native

bool Function ShowMessage(string a_message, bool a_withCancel = true, string a_acceptLabel = "$Accept", string a_cancelLabel = "$Cancel") native

Event OnConfigInit()
EndEvent
Event OnConfigOpen()
EndEvent
Event OnVersionUpdate(int a_version)
EndEvent
Event OnPageReset(string a_page)
EndEvent
Event OnOptionHighlight(int a_option)
EndEvent
Event OnOptionSelect(int a_option)
EndEvent
Event OnOptionDefault(int a_option)
EndEvent
Event OnOptionSliderOpen(int a_option)
EndEvent
Event OnOptionSliderAccept(int a_option, float a_value)
EndEvent
Event OnOptionMenuOpen(int a_option)
EndEvent
Event OnOptionMenuAccept(int a_option, int a_index)
EndEvent
