# 5 Life support, light, artefacts, escape capsule

OpenSARAC: `src/game/lifesupport.*`, `ship.*`, `world_life.cpp`.

## 5.1 Containers
- Oxygen balloons (slot flag 8) and energy cells (flag 4) only work when **installed** (state 2, level 1).
  Barracuda: oxygen slots 16/17, energy 18/19.
- Capacity: oxygen large 150 / small 20, energy large 80 / small 20 (units).
- Shapes: large 2×1, small 1×1.
- Rates of the class: `OxygenUnitsPerMinute`, `PowerUnitsThrustMaxPerMinute` (chapter 3).

## 5.2 Consumption per 20-ms tick
Accumulators (double) for oxygen and energy; at ≥ 1 one unit is taken (accumulator −1).
- **Oxygen** from the first installed balloon with content: `acc += 20 / (60000 / rate)`. Without content the
  accumulator keeps running up to 1.0 (reserve = 1 unit, at 3.5/min ≈ 17 s).
- **Energy** (all values "per minute", per tick ·1/3000):
  - base load 0.1 (when not towed);
  - engine on: `|thrust| · rate / 100 + 0.1`;
  - light level 1: 0.1, level 2: 0.05;
  - per installed active artefact 3.0.
- **Leaks**: containers with damage d % > 80 lose `(d − 80)·d · 20/60000 · 0.01` units per tick.
- **Remaining time** (ms) = fill · ms per unit (including the leak share) + reserve; HUD `"%3d"` minutes; without an
  energy cell "999".
- **Action costs** (`DecreasePower`, sum over the stores, taken in order): blast wave emitter 15, jammer 2 when switched
  on + 2 per 10 s (text 198), radio/chat 5 (multiplayer), hits by others (multiplayer).

## 5.3 Consequences
- Oxygen remaining time 0 → destroyed → escape capsule (texts 201 + 202 "due to lack of oxygen").
- Energy 0 → text 200 "Your energy has run out" once (3 s), engine off, autopilot off, sinking (chapter 3.5). Lights
  need energy.

## 5.4 Light
- Key L (text 417 "vary light intensity"): level 1 → 2 → 3 → 1 (100 %, 50 %, off); start 1. Locked when destroyed, in
  the menu, in the capsule.
- Lamps (each only with energy): main lamps = mean of the efficiencies of slots 24/25 · 100 (levels 1..2), side lamps
  slots 22/23 (level 1), position light 100 (levels 1..3).
- Dark value of the view: cockpit `0xE0 − main·128/100 − (side1 + side2)·32/100 − position light·32/100` (full 0, half
  64, off 192, without energy 224); outside views with main·96 and position light·64. The dark value shifts the fog
  levels (chapter 18).
- Light cone objects per lamp from the class (`LightCone`, masks: bit 1 front, 2/4 sides, 8 bottom).

## 5.5 Artefacts (`ARTIFACT_DEVICE`)
Catalogue ids 160–177 (`TRN\SARAC03.GL$`); they lie on the ground like raw materials (zones (8 1) (2 1) (7 1), height
3500–6000) and are recovered with the tractor beam. Shape 1×1, installed in a weapon bay (mask 0x10). Caught artefacts
are installed first. Not tradeable in cities.

| Key | Name | Lifetime | Effect (single player) |
|---|---|---|---|
| SONAR_ARTIFACT | LEISE (quiet) | 60 min | flag "quiet" (like TARNUNG) |
| SIGHT_ARTIFACT | TARNUNG (stealth) | 60 min | after a shot a 60000 ms pause, otherwise −20 per tick; expired → flag "stealthed" |
| COPY_ARTIFACT | SONOPRO | 60 min | only against other players |
| AFTERBURNER_ARTIFACT | GESCHW (speed) | 60 min | maximum speeds ×1.5 |
| REPAIR_ARTIFACT | REPAR | 60 min | every device −Hmax·20/600000 per tick |
| DEEP_HULL_ARTIFACT | STABIL | 30 min | no depth damage (> 390000) |
| SHIELD_ARTIFACT | SCHILD (shield) | 15 min | player drawn with the shield bitmap; protection only against others |
| BLIND_ARTIFACT | ANTISON | 60 min | only against others |
| CHAFF_ARTIFACT | DUEPPEL (chaff) | 15 min | decoy against other players' torpedoes |
| ANTI_ARTIFACT_ARTIFACT | DAEMM (damper) | 30 min | damper: suppresses the effect of every artefact |
| DUMMY1–8 | FALSCH, OFUNKT, WERTLOS, SINNLOS, DUMMY, ATTRAP, NUTZLOS, OWERT | 60 min | none |

(The names are the in-game names of the German release.)
- Tick: active = installed and energy available → used time += 20 ms; beyond the lifetime → removed; otherwise the
  effect applies unless a damper is active.
- **LEISE + TARNUNG** together: the city police does not attack (chapter 12). Animals do not attack while "stealthed".
- Without an **alien decoder** (device 1×1, symbol `radiodes`) artefact names/descriptions appear in the alien font
  `FONTS\alienft.fn2`; readable with the decoder. No effect on the function.
- **Anti-artefact weapon** (3×1, weapon bay): ignition 2000 ms, THUMPER sound, destroys the own installed artefacts
  (text 591, 3000 ms); range 15000 (from 50 % damage `(125 − %)·200`); every SARAC within range (including the own)
  sprays sparks for 3000 ms.

## 5.6 Escape capsule
- Trigger: hull < 1 %, oxygen 0, or the key Alt+P "release rescue capsule" (text 446; not while docking, not in dormant
  mode, not in the capsule).
- Sequence: explosion (`object\expl\expl.bi`), wreck (debris, chapter 18), capsule object `object\escape\escape.ob` at
  the player position with a horizontal view, the camera follows; light mode 3; message 201 [+202] + 175 "get ready to
  return" + 176 "to" + home city. On death in the full game a **beacon** is dropped as well (chapter 11).
- After 20000 ms the way home: current city = home city, the session start leads to the **shipyard** (buying a new
  SARAC is mandatory, also of the same type; the cargo must fit – texts 349/350; devices new, tanks and armour move
  along).
- A save game whose life support has run out → capsule mode as well.
