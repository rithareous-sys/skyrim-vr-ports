# PoseMod (v1.10.0)

**Controls (1.10):** both grips = pose (animation drives your avatar). Both triggers = projection (a copy of your body in front of you). Independent: use either, or both together. A combo only counts if its two buttons are pressed within 0.25 s of each other (`ComboWindow`). Hold to keep it on.

**Poser Hotkeys Plus (1.8):** pushing your movement stick cancels a Poser Hotkeys pose on you (calls its own PoseStop). `[PoserHotkeys]` in the INI.

Formerly **GripAnimControlVR** (renamed in 1.6.0). If you have the old mod installed, disable or remove it in MO2: both
would react to the same buttons. Settings moved from `GripAnimControlVR.ini` to `PoseMod.ini`.

Hold **both grip buttons** and the game's own animations drive your character instead of your controllers and headset, the way VRIK Actions does during control loss:

- **Arms and hands** follow the animation.
- **Body** bending, leaning, posture and rotation follow the animation.
- **Head:** the character's head follows the animation, and your view is pulled to it.

Let go of either grip and you get control back.

**Selfie view (1.3):** while holding both grips, also hold **both triggers**. A **copy** of your body stands in front of you, facing you, and copies your pose every frame like a reflection. Your own body stays with you, still driven by the animation, and your view stays in its head. Needs HIGGS. Let go of a trigger to go back. While both grips are held, the game doesn't see your trigger presses, so you won't fire or cast. Your other mods still see them, though.

## Requirements
- Skyrim VR + SKSEVR
- VRIK
- HIGGS (optional). Used to stop it switching on while you're holding an object or two-handing a weapon.

## Install
Install `PoseMod-buildN.zip` with MO2 as a new mod. It holds `SKSE\Plugins\PoseMod.dll` and `.ini`.

## Notes
- Your view moving with the animated head can cause motion sickness. Set `LockHmdToBody=0` and `Head=0` in the INI to keep your view your own while the body still animates.
- If VRIK Actions is also running, both work together: this mod restores only its own changes.

## Test plan (please report results by test number)
| # | Test | What to report |
|---|------|----------------|
| G1 | Load a save. Open `PoseMod.log`. | Does it say "Connected to VRIK build ..." (and HIGGS)? |
| G2 | Stand still, hold both grips for half a second. | Do your arms drop into the idle pose? Does the body stop leaning with you? |
| G3 | Keep holding and walk or run with the thumbstick. | Do the arms swing and the body move with the walk/run animation? Does your view follow the head? |
| G4 | Release one grip. | Do arms, body and view come back to normal straight away? Anything stuck? |
| G5 | Two-hand your crossbow (HIGGS), then squeeze the other grip. | It should NOT switch on. |
| G6 | Sit in a chair or use a crafting station, then hold both grips. | How do sitting/crafting animations look? |
| S1 | Hold both grips, then both triggers. | Does your body appear in front of you, facing you? Head visible? About the right distance? |
| S2 | Keep holding and walk with the thumbstick, or step around your room. | Does the body stay in front of you and play the walk animation? |
| S3 | Release one trigger, keeping both grips held. | Does the body come back to you, still animated? Then release a grip: is everything back to normal? |
| S4 | Do S1 with your crossbow drawn and a torch in your left hand. | Did the crossbow fire? Did the torch drop or bolts unequip? |
| R1 | Hold both grips, then both triggers. Wave your hands, nod, lean. | Does the body in front copy you? Head visible? Any flicker or stretched limbs? |
| R2 | Keep holding and walk toward it with the thumbstick. | Does it get closer like a mirror? |
| R3 | Release one trigger, keeping both grips held; then release a grip. | Does the body go back to animation, then back to normal? |
| C1 | Hold both grips (no triggers). Look down at your arms and crouch or sneak. | Do the arms follow the animation instead of your controllers? Does your view stay at the head's height? |
| C2 | Hold both grips, then both triggers. | Is there a copy in front of you AND your own body still on you? Does the copy have a head? |
| C3 | Walk with the thumbstick while holding all four. | Does the copy walk with you, matching your pose? Any flicker? |
| C4 | Change armor or draw a weapon while the copy is shown. | Does the copy update (it is rebuilt when your gear changes)? Any crash? |
