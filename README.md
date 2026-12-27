# Crossbow Lever Stamina (Skyrim VR)

SKSE plugin + MCM for Immersive Crossbow Reload VR: pulling the crossbow's cocking lever costs stamina instead of firing.
A quick (flicked) pull costs up to +50% more than a guided one; the times that count as normal and quick are set in the MCM.
Other crossbow stamina costs (Blade and Blunt's drain on every shot) are taken out in memory at load.

Source in `leverstamina/`. Built by `.github/workflows/leverstamina.yml`; the finished mod folder goes to the `lever-stamina-build` branch.

## 1.1.0
With Immersive Crossbow Reload 1.0.6 (verified byte for byte at startup), the lever has to be guided all the way back:
the plugin redirects the one store where ICR moves the lever to follow the hand (RVA 0x10A22), capping its speed and
releasing the grip if the real hand gets too far from the handle. The hand is drawn on the handle while held, and the
vanilla bow-string tension loop (Skyrim.esm 0x3D9AF) plays during the pull. Default cost 30, doubled under 0.25 s.
