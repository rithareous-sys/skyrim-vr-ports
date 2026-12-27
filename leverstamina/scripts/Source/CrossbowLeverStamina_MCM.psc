ScriptName CrossbowLeverStamina_MCM extends SKI_ConfigBase
{ MCM for Crossbow Lever Stamina. Every value lives in CrossbowLeverStamina.dll (saved to Data/SKSE/Plugins/CrossbowLeverStamina.ini). }

; One row per option on the page.
int[] _ids
string[] _keys
int[] _kinds        ; 0 toggle, 1 slider, 3 button
float[] _mins
float[] _maxs
float[] _steps
string[] _fmts
string[] _infos
int _count

int Function GetVersion()
	return 1
EndFunction

Event OnConfigInit()
	ModName = "Crossbow Lever Stamina"
	CLSSetPages()
EndEvent

Event OnVersionUpdate(int a_version)
	CLSSetPages()
EndEvent

Event OnConfigOpen()
	CLSSetPages()
EndEvent

Function CLSSetPages()
	Pages = new string[1]
	Pages[0] = "Lever Stamina"
EndFunction

; ---------------------------------------------------------------- page

Event OnPageReset(string a_page)
	_ids = new int[32]
	_keys = new string[32]
	_kinds = new int[32]
	_mins = new float[32]
	_maxs = new float[32]
	_steps = new float[32]
	_fmts = new string[32]
	_infos = new string[32]
	_count = 0
	SetCursorFillMode(2) ; TOP_TO_BOTTOM

	AddHeaderOption("Lever pull")
	CLSToggle("Enabled", "Pulling the lever costs stamina", "Pulling the crossbow's cocking lever (Immersive Crossbow Reload) costs stamina. Firing costs none.")
	CLSSlider("StaminaPerPull", "Stamina per pull", 0.0, 100.0, 1.0, "{0}", "What a normal-speed pull costs.")
	CLSSlider("QuickPullTime", "Quick pull: faster than", 0.05, 1.5, 0.05, "{2} s", "A pull faster than this costs the full extra below. Timed from the lever leaving its rest position to it being fully back.")
	CLSSlider("MaxQuickExtra", "Extra for a quick pull", 0.0, 100.0, 5.0, "+{0}%", "+100% doubles the cost.")
	CLSSlider("NormalPullTime", "No extra from", 0.05, 3.0, 0.05, "{2} s", "Pulls this slow or slower cost no extra; between this and the quick time the extra shrinks smoothly. Same as the quick time: a hard step (only quick pulls pay extra).")
	AddTextOption("Cost: quick pull", CLSCost(CrossbowLeverStamina_Native.GetValue("QuickPullTime") - 0.01))
	AddTextOption("Cost: normal pull", CLSCost(CrossbowLeverStamina_Native.GetValue("NormalPullTime") + 0.01))
	AddHeaderOption("Guiding the lever (ICR 1.0.6)")
	CLSToggle("Guide", "Hand must guide the lever back", "The lever only follows your hand: flicking won't throw it back. If your hand gets too far from the handle you lose the grip and it springs back; let go of the trigger and grab it again.")
	CLSSlider("MinPullTime", "Lever's top speed", 0.05, 0.5, 0.01, "{2} s", "The fastest the lever can travel all the way back. Faster than this, your hand outruns it and slips.")
	CLSSlider("SlipDistance", "Grip slips at", 3.0, 20.0, 1.0, "{0} units", "How far your real hand can get from the handle before you lose the grip (1 unit is about 1.4 cm).")
	CLSToggle("SnapHand", "Hand snaps to the lever", "While you hold the lever, your hand is drawn on the handle.")
	CLSToggle("TensionSound", "Tension sound while pulling", "The bow-string draw sound plays while you pull, rising as the lever comes back.")

	SetCursorPosition(1)
	AddHeaderOption("Status")
	AddTextOption("Last pull", CrossbowLeverStamina_Native.LastPull())
	AddTextOption(CrossbowLeverStamina_Native.ICRStatus(), "")
	AddHeaderOption("Other crossbow stamina costs")
	CLSToggle("RemoveOtherCosts", "Take them out", "Firing and drawing a crossbow cost no stamina from other mods: Blade and Blunt's crossbow drain (15 per shot with its perks) is taken out. NPCs keep theirs.")
	AddTextOption(CrossbowLeverStamina_Native.OtherStatus(), "")
	AddHeaderOption("Other")
	CLSToggle("ShowPulls", "Show each pull's time and cost", "A notification after each pull (and when your grip slips), handy for setting the times.")
	CLSToggle("LeftHandedMode", "Left-handed mode", "Your right hand pulls the lever.")
	CLSToggle("Logging", "Detailed log", "Writes lever tracking to My Games/Skyrim VR/SKSE/CrossbowLeverStamina.log.")
	CLSButton("Reset", "Reset all settings to defaults", "Every setting goes back to its default.")
	AddHeaderOption("Other ICR versions only")
	AddTextOption(CrossbowLeverStamina_Native.LeverStatus(), "")
	CLSSlider("FullPull", "Fully back at", 50.0, 100.0, 5.0, "{0}%", "Without ICR 1.0.6: how far along its travel the lever counts as fully back.")
	CLSToggle("RequireGrab", "Only while my hand holds the lever", "Without ICR 1.0.6: only lever movement while your off hand holds ICR's grab-lever button counts.")
EndEvent

string Function CLSCost(float afSeconds)
	float c = CrossbowLeverStamina_Native.CostAt(afSeconds)
	return "" + ((c + 0.5) as int) + " stamina"
EndFunction

; ---------------------------------------------------------------- option helpers

Function CLSReg(int aiId, string asKey, int aiKind, float afMin, float afMax, float afStep, string asFmt, string asInfo)
	if _count >= 32
		return
	endif
	_ids[_count] = aiId
	_keys[_count] = asKey
	_kinds[_count] = aiKind
	_mins[_count] = afMin
	_maxs[_count] = afMax
	_steps[_count] = afStep
	_fmts[_count] = asFmt
	_infos[_count] = asInfo
	_count += 1
EndFunction

Function CLSToggle(string asKey, string asLabel, string asInfo)
	CLSReg(AddToggleOption(asLabel, CrossbowLeverStamina_Native.GetValue(asKey) != 0.0), asKey, 0, 0.0, 1.0, 1.0, "", asInfo)
EndFunction

Function CLSSlider(string asKey, string asLabel, float afMin, float afMax, float afStep, string asFmt, string asInfo)
	CLSReg(AddSliderOption(asLabel, CrossbowLeverStamina_Native.GetValue(asKey), asFmt), asKey, 1, afMin, afMax, afStep, asFmt, asInfo)
EndFunction

Function CLSButton(string asKey, string asLabel, string asInfo)
	CLSReg(AddTextOption(asLabel, "Go"), asKey, 3, 0.0, 0.0, 0.0, "", asInfo)
EndFunction

int Function CLSFind(int aiOption)
	int i = 0
	while i < _count
		if _ids[i] == aiOption
			return i
		endif
		i += 1
	endwhile
	return -1
EndFunction

Function CLSShow(int aiOption, int i)
	float v = CrossbowLeverStamina_Native.GetValue(_keys[i])
	if _kinds[i] == 0
		SetToggleOptionValue(aiOption, v != 0.0)
	elseif _kinds[i] == 1
		SetSliderOptionValue(aiOption, v, _fmts[i])
	endif
EndFunction

; ---------------------------------------------------------------- events

Event OnOptionHighlight(int a_option)
	int i = CLSFind(a_option)
	if i >= 0
		SetInfoText(_infos[i])
	endif
EndEvent

Event OnOptionSelect(int a_option)
	int i = CLSFind(a_option)
	if i < 0
		return
	endif
	string k = _keys[i]
	if _kinds[i] == 0
		float v = 1.0
		if CrossbowLeverStamina_Native.GetValue(k) != 0.0
			v = 0.0
		endif
		CrossbowLeverStamina_Native.SetValue(k, v)
		CLSShow(a_option, i)
		if k == "RemoveOtherCosts"
			ForcePageReset()
		endif
	elseif _kinds[i] == 3
		if k == "Reset"
			if ShowMessage("Reset every Crossbow Lever Stamina setting to its default?")
				CrossbowLeverStamina_Native.ResetAll()
				ForcePageReset()
			endif
		endif
	endif
EndEvent

Event OnOptionDefault(int a_option)
	int i = CLSFind(a_option)
	if i < 0 || _kinds[i] == 3
		return
	endif
	CrossbowLeverStamina_Native.SetValue(_keys[i], CrossbowLeverStamina_Native.GetDefault(_keys[i]))
	ForcePageReset()
EndEvent

Event OnOptionSliderOpen(int a_option)
	int i = CLSFind(a_option)
	if i < 0
		return
	endif
	SetSliderDialogStartValue(CrossbowLeverStamina_Native.GetValue(_keys[i]))
	SetSliderDialogDefaultValue(CrossbowLeverStamina_Native.GetDefault(_keys[i]))
	SetSliderDialogRange(_mins[i], _maxs[i])
	SetSliderDialogInterval(_steps[i])
EndEvent

Event OnOptionSliderAccept(int a_option, float a_value)
	int i = CLSFind(a_option)
	if i < 0
		return
	endif
	CrossbowLeverStamina_Native.SetValue(_keys[i], a_value)
	ForcePageReset() ; the cost previews follow the sliders
EndEvent
