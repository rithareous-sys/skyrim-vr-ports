# NeckPivotVR

Skyrim VR SKSE plugin. When you look down, your view moves forward over your body the way it does
in real life, instead of your whole VRIK body sliding forward with the headset.

VRIK 0.8.5 places your body from a point fixed in the headset's frame
(`eye + rotation * (0, -headInFrontDistance, -headAboveDistance) * 2/3 * scale`). That point turns
with your head, but it sits higher than a real neck pivot. Each frame, before VRIK runs (HIGGS
pre-VRIK callback), this plugin sets those two VRIK values so the point behaves as if your head
pivoted `NeckPivotBelow` / `NeckPivotBehind` deeper. Looking straight ahead the values are exactly
your own. Your own values are restored whenever a menu where VRIK might save its INI opens.

Requires VRIK and HIGGS. Settings: `neckpivot/dist/NeckPivotVR.ini`.

| # | Test | What to report |
|---|------|----------------|
| N1 | Load a save, open `NeckPivotVR.log`. | `Connected to VRIK`, `Connected to HIGGS`, `Your VRIK values: ...`, `Headset node name: 'HmdNode'` |
| N2 | Look straight ahead, then slowly look down at your chest/feet. | Does your view now move forward over your body? Too much / too little? |
| N3 | Look down at your feet and walk. | Any jitter, or the body sliding? |
| N4 | Open the VRIK MCM, change nothing, close it. Check `vrik.ini`. | headInFrontDistance / headAboveDistance still your own values |
| N5 | Pose mod: hold both grips, look down, let go. | Any jump? |
