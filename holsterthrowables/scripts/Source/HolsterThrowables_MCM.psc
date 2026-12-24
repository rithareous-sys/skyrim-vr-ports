ScriptName HolsterThrowables_MCM extends SKI_ConfigBase
{ MCM for Holster Throwables. Every value lives in HolsterThrowables.dll (saved to Data/SKSE/Plugins/HolsterThrowables.ini). }

; One row per option on the current page.
int[] _ids
string[] _keys
int[] _kinds        ; 0 toggle, 1 slider, 2 menu, 3 button, 4 info, 5 holster slot menu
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
	ModName = "Holster Throwables"
	HTSetPages()
EndEvent

Event OnVersionUpdate(int a_version)
	HTSetPages()
EndEvent

Event OnConfigOpen()
	HTSetPages()
EndEvent

Function HTSetPages()
	Pages = new string[3]
	Pages[0] = "Holsters"
	Pages[1] = "Throwables"
	Pages[2] = "Ordinator perks"
EndFunction

; ---------------------------------------------------------------- pages

Event OnPageReset(string a_page)
	_ids = new int[64]
	_keys = new string[64]
	_kinds = new int[64]
	_mins = new float[64]
	_maxs = new float[64]
	_steps = new float[64]
	_fmts = new string[64]
	_infos = new string[64]
	_count = 0
	SetCursorFillMode(2) ; TOP_TO_BOTTOM

	if a_page == "" || a_page == "Holsters"
		string slotInfo = "Which VRIK holster this item is drawn from with your left grip, even with a crossbow out.\nLearned spot: wherever you last drew it from VRIK, or marked it below.\nNo holster: only VRIK's own draw (crossbow put away) or the inventory."
		string tierInfo = "Which tier to draw from this holster. Best you carry: the strongest one in your inventory."
		AddHeaderOption("Molotov")
		HTSlot("MolotovSlot", "Holster", slotInfo)
		HTMenu("MolotovHolsterTier", "Tier", tierInfo)
		HTButton("MarkMolotov", "Mark with your left hand", "Close the menu, then hold your left hand where the molotov holster should be. After 5 ticks it becomes the holster (Learned spot).")
		AddHeaderOption("Caltrops")
		HTSlot("CaltropSlot", "Holster", slotInfo)
		HTMenu("CaltropHolsterTier", "Tier", tierInfo)
		HTButton("MarkCaltrop", "Mark with your left hand", "Close the menu, then hold your left hand where the caltrops holster should be. After 5 ticks it becomes the holster (Learned spot).")
		AddHeaderOption("Sentry")
		HTSlot("SentrySlot", "Holster", slotInfo)
		HTMenu("SentryHolsterTier", "Tier", tierInfo)
		HTButton("MarkSentry", "Mark with your left hand", "Close the menu, then hold your left hand where the sentry holster should be. After 5 ticks it becomes the holster (Learned spot).")
		SetCursorPosition(1)
		AddHeaderOption("Drawing")
		HTToggle("HolsterGrip", "Left grip draws from holsters", "Press the left grip at a holster to draw that item into your left hand (HIGGS-held, not equipped).")
		HTSlider("HolsterRadius", "Holster reach", 5.0, 60.0, 1.0, "{0}", "How close your hand has to be to a holster, in game units (about 1.4 cm each).")
		HTToggle("LearnHolsterFromVrik", "Learn spots from VRIK draws", "When you draw an item from a VRIK holster with the crossbow put away, that spot becomes its Learned spot.")
		HTToggle("SheathOnRelease", "Let go at the holster to put it back", "Letting go of a drawn item at its holster puts it back in your inventory instead of dropping it.")
		HTToggle("LeftHandedMode", "Left-handed mode", "Swap the hands: the right hand draws and throws.")
		AddHeaderOption("Haptics")
		HTToggle("Haptics", "Controller rumble", "A light tick when your hand is over a holster, and when you draw or put back.")
		HTSlider("HapticStrength", "Rumble strength", 0.0, 1.0, 0.01, "{2}", "How strong the ticks are.")
	elseif a_page == "Throwables"
		AddHeaderOption("Molotov")
		HTSlider("MolotovBurstDamage", "Burst damage", 0.0, 300.0, 1.0, "{0}", "Fire damage of the burst, for an Iron molotov (higher tiers multiply it).")
		HTSlider("MolotovBurnDamage", "Burning damage per second", 0.0, 100.0, 1.0, "{0}", "While standing in the burning pool.")
		HTSlider("MolotovRadius", "Burst radius", 40.0, 600.0, 10.0, "{0}", "In game units.")
		HTSlider("MolotovDuration", "Fire lasts", 1.0, 60.0, 1.0, "{0} s", "How long the pool burns (higher tiers burn longer).")
		HTSlider("MolotovBreakSpeed", "Speed to shatter", 50.0, 1500.0, 10.0, "{0}", "How hard you have to throw it for it to break on impact.")
		HTToggle("MolotovLit", "Burning rag while held", "A small flame on the rag while it is in your hand.")
		AddHeaderOption("Who gets hurt")
		HTToggle("HurtPlayer", "You", "Your own fire, caltrops and bolts can hurt you.")
		HTToggle("HurtAllies", "Followers and summons", "Off: they are spared.")
		SetCursorPosition(1)
		AddHeaderOption("Caltrops")
		HTSlider("CaltropCount", "Caltrops per pouch", 1.0, 40.0, 1.0, "{0}", "How many scatter on the ground.")
		HTSlider("CaltropDamage", "Damage per step", 0.0, 200.0, 1.0, "{0}", "For Iron caltrops (higher tiers multiply it).")
		HTSlider("CaltropSlow", "Slow", 0.0, 95.0, 5.0, "{0}%", "How much slower a victim moves for a few seconds.")
		HTSlider("CaltropRadius", "Spread", 30.0, 400.0, 10.0, "{0}", "In game units.")
		HTSlider("CaltropDuration", "Last", 5.0, 600.0, 5.0, "{0} s", "Before they vanish.")
		AddHeaderOption("Sentry")
		HTSlider("SentryDamage", "Bolt damage", 0.0, 300.0, 1.0, "{0}", "For an Iron sentry, plus the per-level part below.")
		HTSlider("SentryDamagePerLevel", "Bolt damage per your level", 0.0, 10.0, 0.1, "{1}", "Added to each bolt.")
		HTSlider("SentryInterval", "Seconds between bolts", 0.3, 10.0, 0.1, "{1} s", "Higher tiers fire faster.")
		HTSlider("SentryBolts", "Bolts", 1.0, 200.0, 1.0, "{0}", "Then it is spent.")
		HTSlider("SentryDuration", "Lasts", 5.0, 600.0, 5.0, "{0} s", "Then it is spent.")
		HTSlider("SentryRange", "Range", 200.0, 5000.0, 100.0, "{0}", "In game units.")
	elseif a_page == "Ordinator perks"
		AddHeaderOption("Ordinator: Lockpicking bear trap perks")
		AddTextOption(HolsterThrowables_Native.Status(), "")
		HTToggle("OrdinatorPerks", "Throwables use the bear trap perks", "With Bear Traps, your molotovs, caltrops and sentry bolts also hit like a share of a bear trap: Ordinator's trap damage, Lockjaw, Bushwhack and Dragon's Teeth apply as they do to your traps.")
		HTSlider("TeethMolotov", "Molotov burst: share of a trap", 0.0, 3.0, 0.05, "{2}", "1.00 = a full bear trap's teeth on everyone in the burst.")
		HTSlider("TeethCaltrops", "Caltrop step: share of a trap", 0.0, 3.0, 0.05, "{2}", "Each time a victim steps on them.")
		HTSlider("TeethSentry", "Sentry bolt: share of a trap", 0.0, 3.0, 0.05, "{2}", "On each bolt that hits.")
		SetCursorPosition(1)
		AddHeaderOption("Dragon's Teeth")
		HTMenu("DragonsTeeth", "Effect added", "Last bear trap placed: the effect you picked for the last bear trap you put down. Or always one effect.")
		HTMenu("DragonsTeethDefault", "Until you place a trap", "With 'Last bear trap placed', before you have placed one.")
		AddHeaderOption("Other")
		HTToggle("Logging", "Detailed log", "Writes draws, throws and hits to My Games/Skyrim VR/SKSE/HolsterThrowables.log.")
		HTButton("Reset", "Reset all settings to defaults", "Every setting goes back to its default. Learned holster spots are kept.")
	endif
EndEvent

; ---------------------------------------------------------------- option helpers

Function HTReg(int aiId, string asKey, int aiKind, float afMin, float afMax, float afStep, string asFmt, string asInfo)
	if _count >= 64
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

Function HTToggle(string asKey, string asLabel, string asInfo)
	HTReg(AddToggleOption(asLabel, HolsterThrowables_Native.GetValue(asKey) != 0.0), asKey, 0, 0.0, 1.0, 1.0, "", asInfo)
EndFunction

Function HTSlider(string asKey, string asLabel, float afMin, float afMax, float afStep, string asFmt, string asInfo)
	HTReg(AddSliderOption(asLabel, HolsterThrowables_Native.GetValue(asKey), asFmt), asKey, 1, afMin, afMax, afStep, asFmt, asInfo)
EndFunction

Function HTMenu(string asKey, string asLabel, string asInfo)
	string[] opts = HTMenuOpts(asKey)
	HTReg(AddMenuOption(asLabel, opts[HTMenuIndex(asKey, HolsterThrowables_Native.GetValue(asKey))]), asKey, 2, 0.0, 0.0, 0.0, "", asInfo)
EndFunction

Function HTSlot(string asKey, string asLabel, string asInfo)
	string[] opts = HTMenuOpts(asKey)
	HTReg(AddMenuOption(asLabel, opts[HTMenuIndex(asKey, HolsterThrowables_Native.GetValue(asKey))]), asKey, 5, 0.0, 0.0, 0.0, "", asInfo)
EndFunction

Function HTButton(string asKey, string asLabel, string asInfo)
	HTReg(AddTextOption(asLabel, "Go"), asKey, 3, 0.0, 0.0, 0.0, "", asInfo)
EndFunction

string[] Function HTMenuOpts(string asKey)
	string[] o
	if asKey == "MolotovSlot" || asKey == "CaltropSlot" || asKey == "SentrySlot"
		o = new string[16]
		o[0] = "Learned spot"
		o[1] = "1: Left Hip"
		o[2] = "2: Right Hip"
		o[3] = "3: Left Thigh"
		o[4] = "4: Right Thigh"
		o[5] = "5: Left Calf"
		o[6] = "6: Right Calf"
		o[7] = "7: Left Upper Arm"
		o[8] = "8: Right Upper Arm"
		o[9] = "9: Left Forearm"
		o[10] = "10: Right Forearm"
		o[11] = "11: Left Shoulder"
		o[12] = "12: Right Shoulder"
		o[13] = "13: Stomach"
		o[14] = "14: Chest"
		o[15] = "No holster"
	elseif asKey == "DragonsTeeth"
		o = new string[8]
		o[0] = "Last bear trap placed"
		o[1] = "None"
		o[2] = "Poison"
		o[3] = "Drain Magicka"
		o[4] = "Drain Stamina"
		o[5] = "Slow"
		o[6] = "Banish"
		o[7] = "Turn Undead"
	elseif asKey == "DragonsTeethDefault"
		o = new string[7]
		o[0] = "None"
		o[1] = "Poison"
		o[2] = "Drain Magicka"
		o[3] = "Drain Stamina"
		o[4] = "Slow"
		o[5] = "Banish"
		o[6] = "Turn Undead"
	else
		o = new string[6]
		o[0] = "Best you carry"
		o[1] = "Iron"
		o[2] = "Steel"
		o[3] = "Dwarven"
		o[4] = "Orichalcum"
		o[5] = "Ebony"
	endif
	return o
EndFunction

int Function HTMenuIndex(string asKey, float afValue)
	int i = afValue as int
	string[] opts = HTMenuOpts(asKey)
	if i < 0 || i >= opts.Length
		i = 0
	endif
	return i
EndFunction

int Function HTFind(int aiOption)
	int i = 0
	while i < _count
		if _ids[i] == aiOption
			return i
		endif
		i += 1
	endwhile
	return -1
EndFunction

Function HTShow(int aiOption, int i)
	float v = HolsterThrowables_Native.GetValue(_keys[i])
	if _kinds[i] == 0
		SetToggleOptionValue(aiOption, v != 0.0)
	elseif _kinds[i] == 1
		SetSliderOptionValue(aiOption, v, _fmts[i])
	elseif _kinds[i] == 2 || _kinds[i] == 5
		string[] opts = HTMenuOpts(_keys[i])
		SetMenuOptionValue(aiOption, opts[HTMenuIndex(_keys[i], v)])
	endif
EndFunction

Function HTMark(int aiKind, string asName)
	if ShowMessage("Close the menu, then hold your left hand where the " + asName + " holster should be.\nThe controller ticks once a second; after 5 it becomes the holster.")
		HolsterThrowables_Native.MarkSpot(aiKind, 5)
		ForcePageReset()
	endif
EndFunction

; ---------------------------------------------------------------- events

Event OnOptionHighlight(int a_option)
	int i = HTFind(a_option)
	if i < 0
		return
	endif
	if _kinds[i] == 5
		int slot = HolsterThrowables_Native.GetValue(_keys[i]) as int
		string extra = HolsterThrowables_Native.SlotInfo(slot)
		if extra != ""
			SetInfoText(_infos[i] + "\n" + extra)
			return
		endif
	endif
	SetInfoText(_infos[i])
EndEvent

Event OnOptionSelect(int a_option)
	int i = HTFind(a_option)
	if i < 0
		return
	endif
	string k = _keys[i]
	if _kinds[i] == 0
		float v = 1.0
		if HolsterThrowables_Native.GetValue(k) != 0.0
			v = 0.0
		endif
		HolsterThrowables_Native.SetValue(k, v)
		HTShow(a_option, i)
		if k == "OrdinatorPerks"
			ForcePageReset()
		endif
	elseif _kinds[i] == 3
		if k == "MarkMolotov"
			HTMark(0, "molotov")
		elseif k == "MarkCaltrop"
			HTMark(1, "caltrops")
		elseif k == "MarkSentry"
			HTMark(2, "sentry")
		elseif k == "Reset"
			if ShowMessage("Reset every Holster Throwables setting to its default? Learned holster spots are kept.")
				HolsterThrowables_Native.ResetAll()
				ForcePageReset()
			endif
		endif
	endif
EndEvent

Event OnOptionDefault(int a_option)
	int i = HTFind(a_option)
	if i < 0 || _kinds[i] == 3 || _kinds[i] == 4
		return
	endif
	HolsterThrowables_Native.SetValue(_keys[i], HolsterThrowables_Native.GetDefault(_keys[i]))
	HTShow(a_option, i)
EndEvent

Event OnOptionSliderOpen(int a_option)
	int i = HTFind(a_option)
	if i < 0
		return
	endif
	SetSliderDialogStartValue(HolsterThrowables_Native.GetValue(_keys[i]))
	SetSliderDialogDefaultValue(HolsterThrowables_Native.GetDefault(_keys[i]))
	SetSliderDialogRange(_mins[i], _maxs[i])
	SetSliderDialogInterval(_steps[i])
EndEvent

Event OnOptionSliderAccept(int a_option, float a_value)
	int i = HTFind(a_option)
	if i < 0
		return
	endif
	HolsterThrowables_Native.SetValue(_keys[i], a_value)
	HTShow(a_option, i)
EndEvent

Event OnOptionMenuOpen(int a_option)
	int i = HTFind(a_option)
	if i < 0
		return
	endif
	SetMenuDialogOptions(HTMenuOpts(_keys[i]))
	SetMenuDialogStartIndex(HTMenuIndex(_keys[i], HolsterThrowables_Native.GetValue(_keys[i])))
	SetMenuDialogDefaultIndex(HTMenuIndex(_keys[i], HolsterThrowables_Native.GetDefault(_keys[i])))
EndEvent

Event OnOptionMenuAccept(int a_option, int a_index)
	int i = HTFind(a_option)
	if i < 0
		return
	endif
	HolsterThrowables_Native.SetValue(_keys[i], a_index as float)
	HTShow(a_option, i)
EndEvent
