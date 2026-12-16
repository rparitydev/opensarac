# 7 Weapons: bays, reloading, torpedoes, mines, nets, emitters, targeting

OpenSARAC: `src/game/weapons.*`, `World::updateTorpedoes`, shared flight code `src/game/torpedo_sim.h`.

## 7.1 Bays and keys
- 4 weapon bays = bays 0..3 (chapter 6.2). Weapon in a bay = a weapon device on level 1 with anchor = bay slot,
  installed. Start: bay 1 active.

| Key | Text | Effect |
|---|---|---|
| 1..4 | 653–656 activate weapon slot i | another bay → active (if it holds a weapon); the same → reload |
| 0 | 448 switch to the selected weapon | next bay with a weapon (cyclic) |
| Space | 449 fire the selected weapon | tractor beam active → catch (chapter 9), otherwise launch |
| Alt+Space | 450 ignite weapon manually | ignites every weapon with the "manual ignition" upgrade |
| ` (DE: ^) | 563 fire the blast wave emitter | the burst emitter (7.8) fires independently of the selected weapon (installed, 2000 ms lock) |
| Del | 451 switch to the next target | target change (7.9) |

## 7.2 Reloading (`FUN_00417690`, `FUN_00417290`)
Candidates = magazines in the cargo bay that the launcher accepts and that differ from the loaded one in count,
upgrades or type; one per combination; chosen cyclically from the remembered index per bay. Swap: a new launcher object
with the magazine (takes over its upgrades and the launcher's damage); the old magazine lies where the new one was.
Accepted: light/shock type 0/2, heavy 4, harpoon 6, mine launchers 8/10/12, net 14. Magazines start full (12).

## 7.3 Launch
- Lock: ≥ 2000 ms since the last shot. Ammunition > 0 → launch, ammunition −1, flag "fired" (TARNUNG artefact).
- Efficiency e (damage of the launcher, chapter 4) and accuracy a: d ≤ 25 % → 1; ≤ 50 % → `1.5 − 0.02·d`; otherwise
  `1 − 0.01·d`; ≥ limit (80 %) → 0.
- Damage `ftol(e·D)`, range `ftol(a·R)`, vmax 6000 cm/s (upgrade 2: 9000).

| Launcher | D (stage 5) | R cm (stage 2) | Model |
|---|---|---|---|
| light | 30 (45) | 25000 (40000) | `object\weapon\torpedo\torpedo.ob` |
| shock | 10 (20) | 25000 (40000) | torpedo |
| heavy | 100 (130) | 35000 (50000) | `heavtorp\heavy.ob` |
| harpoon | 25 (40) | 15000 (25000) | `harpoon\harpoon.ob` |
| combat/floating mine | 30 (45) | – | objects 127 "Mine" / 132 "FloatingMine" |
| depth charge | 45 (60) | – | object 128 |
| net | 30 | 5000 | `net\packnet.ob` |

- Start position: bow point `player + (front·500 − up·100) >> 10`; start speed `max(vmax/2, player speed)`.
- Upgrade 4 (guidance system) → a guided torpedo with the locked target.

## 7.4 Torpedo tick (20 ms)
v += 10 per tick up to vmax (mean of old/new), step `v·20/1000`, distance += step; every 100 ms a bubble cloud
`object\cloud\cloud.bi`. End: ground, collision (object, animal), distance ≥ range. Direct hit → full damage on the
target; explosion: area damage on every other moving object by `distance − radius`: ≤ 0 full, ≤ 500 ¼, ≤ 1000 ⅛.
Sprite `lowexpl.bi`/`expl.bi` (type 0x13: `blexpl.bi`). A torpedo on the ground sets off lying mines < 500 cm.

## 7.5 Mines
- Start 1 m below the player, direction = horizontal view direction, speed = own speed. Upgrade 0 "smart" → friend id
  = home city; upgrade 1 → manual ignition. Timer 10000.
- Combat mine: timer −20; speed −10 per tick, sinking −5 per tick down to −500 cm/s; on the ground → lying; lying and
  timer ≤ 0 → terrain mine. A hit on a city/outpost building → explosion. Manual ignition holds the timer at 10000
  (it drifts until ignited).
- Floating mine: rises/sinks (±5 per tick, −500..110) to ≈ 10 m above the ground, then as above.
- Depth charge: armed after 8000 ms, sinks; armed → approach to moving objects (detection: SARAC 2000 + own radius) →
  explosion; damage full < 4000, ⅓ < 8000 (SARAC radii).
- **Lying mines** (terrain objects, list): contact when the mine lies inside the ship box or its distance to the box
  < 2000 (box intersection, A83). Explosion on every moving object (full < radius1, ⅓ < radius2, type 4; only if damage
  > 100), refineries, outposts. Friend check: id 0 → always; = own city → never; other → only at war/pirates/banned.
- Chain reaction: explosion sprites set off every lying mine < 5000 cm at their frame change around 400 ms (without the
  friend check).
- Police: mines/depth charges inside the city rectangle + 100000 set the attacker bit.

## 7.6 Nets
- Only if no own package/net exists. Package (range `ftol(a·5000)`, damage `ftol(e·30)`, vmax 2000): +40 per tick up
  to vmax, moves with the ship (position = bow point + front·distance). Hit → type 0xE (animals ignore it).
- Distance ≥ range → net (`net.ob`, vmax 1000, backwards): phase 0 unfold after 500 ms (rings 1..8 radial −60, −120,
  −180, −260, −340, −420, −500, −580 → 0 in 500/500/1000/1500/2000/2500/3000/3500 ms), phase 1 open for 4000 ms,
  phase 2 haul in (+40 up to 1000, until 300 cm), phase 3 fold (every 500 ms ring 8..3, at 3000 rings 2 and 1),
  phase 4 end. One hit per object, type 0xF. Catching small fish does not exist in single player.

## 7.7 Blast wave emitter / sonic resonator (2×1, weapon bay)
R = `ftol(a · 7500)`, D = `ftol(e · 20)` (accuracy: ≤ 25 % → `1 − 0.02d`, > 50 % → `0.5 − 0.005d`); costs 15 energy
units. Every moving object except the own SARAC by `distance − radii`: < R/3 → 3·D, < 2R/3 → 2·D, < R → D (type 5;
police → attacker bit; torpedoes/mines go off). Every object within the radius (including the own SARAC) smokes for
1000 ms (`cloud.bi`; cabin: a cloud in front of the camera front·rand(500,800) ± rand(−300,300); otherwise position
±r/2; a new cloud every rand(30,60) ms). Sound SONIC.

## 7.8 Burst emitter (1×1, decoy)
10 shots. Effectiveness c (damage ≥ limit 0, > 75 % 0.4, > 50 % 0.6, < 26 % 1.0, otherwise 0.8)·100. Creates a rising
burst object at SARAC + (0,300,0) (sprite 400 ms per frame, size 200, rise 500 → 1000 cm/s); guided torpedoes aimed at
the SARAC switch to the decoy with `rand % 100 < c`. Sound MINEDROP.

## 7.9 Targeting and guided torpedo
- Every frame: candidate = the nearest targetable object (animals, transport ship; not towers/capsule/flying objects)
  in front of the ship (`distance·900 ≤ direction·Δ`, ≈ 28°) up to 15000 cm (22500 with a steerable weapon and upgrade
  2). Skip list (8 entries): Del puts the candidate on it; out of sight → off the list; only skipped ones left → the
  nearest of them.
- Lock: an active weapon with a guidance system and the same candidate for 1000 ms → "target lock activated".
- Guided torpedo: held at the ship for 1000 ms, then +40 cm/s per tick up to vmax; course to the target with at most
  2/1024 of a circle per tick (≈ 35°/s): `w = n(target − position)`; if acos1024(w·d) < 2 → d = w, otherwise
  `d += (w − d)·sin1024(2)/|w − d|`, normalised; position += d·distance. Bubble trail every 100 ms.
- Target destroyed → the torpedoes lose the target.

## 7.10 Status display (weapon part)
Per bay the number, launcher symbol (21×60), ammunition; name of the active weapon (texts 532–539, "upgraded" 338 with
upgrades); an empty active weapon blinks if reloading is possible. Layout chapter 16.

## 7.11 Salvage objects (drops)
Beacon, refinery unit/tower/control box not yet set: per 20 ms speed −5 down to 0, drift (angle rand(0,0x3FF), speed
rand(0,1000)) −5, sinking −5 down to −500 cm/s; contact with a solid object → deleted; on the ground → terrain object
(can be picked up again with the tractor beam). Durability box/unit 250, tower 150.
