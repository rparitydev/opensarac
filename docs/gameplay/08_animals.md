# 8 Animals: file, distribution, paths, hits, attacks, carcasses

OpenSARAC: `src/game/animals.*`, `world_animals.cpp`.

## 8.1 File `OBJECT\ANIMALS\ANIMALS.TX$`
Blocks `Animal … EndAnimal`, `GroupAnimals … EndAnimal … EndGroupAnimals`, `Movement … EndMovement`
(`FullAnimal`/`FullGroupAnimals` = with their own movement).

| Key | Meaning | Default |
|---|---|---|
| NameObject | model | |
| DivideSpeed / MultiplySpeed | path speed | 1 / 1 |
| TrupIndex | catalogue id of the carcass (meat) | −1 |
| AttackDistance | attack distance (·100 cm) | 20000 |
| MaxDamageLevel | hit points (·10000) | 0 (= invulnerable) |
| DamagePts | attack damage | 0 |
| MinMaxDepth a b | depth range (·100) | −1 |
| MinMaxDistToCity a b | distance to cities (·100) | −1 |
| DeltaHeightOverTerrain a [b] | height above the ground (m) | 0 |
| Attack / AttackOnlyOnce / AttackSecondary | flags | 0 |
| TimeForSecondaryAttack | s (·1000) | 0 |
| Probability | weight | 50 |
| ZigZag / Fluctuation / YFluctuation a b | extra paths (double) | 0 |
| MaxAttackDamagePerc | attacks only below this damage % | 101 |

Group: `Count min-max`, `DistDir`, `DistRight`, `DistUp`, `FaceOrientation`.
Movement: `Angle a`, `MovementX b A1 w1` / `MovementXFull b A1 w1 A2 w2`, `MovementYFull`, `MovementZ`/`MovementZFull`.
Original: 6 single animals (Kealnock, Manta, Ihtiandr, Zaba, Turtill, Vangenic), 6 schools (Ribbon, Fish2, Karas,
Meduza, Fish1, Saarnet), 28 movements. Game mode 4 (free for all) uses `animalsd.txt`.

## 8.2 Distribution (deterministic, `srand(1)`)
- 32 × 32 squares of 2^17 cm (index `(x >> 17) + 15 + (x ≥ 0)`); order: outer loop x from +x, inner loop z from +z;
  centre `0x1F0000 − i·0x20000`.
- Square depth: minimum/maximum over the 32×32 cells of `sea level − corner height + 30000`.
- Candidates: `MinDepth·100 ≤ minimum` and `MaxDepth·100 ≥ maximum`; MinMaxDistToCity met (smallest gap distance
  square–city rectangle or the larger edge distance per axis, minimum over the cities).
- 25 attempts per square, at most 30 animals: movement = rand(0, n−1), a used one → the next free one below, otherwise
  above, none → square done. Path base = centre + movement base. Refused if inside the city rectangle extended by
  110000, or if for a refinery (D = 10000) or an outpost (D = 20000) an amplitude on both axes is larger than
  `|distance| − D`. Species = the first cumulative Probability ≥ rand(1, sum). Height above the ground
  `rand(b, min(a, minimum/100 − 100))` m.
- Random: MSVC `rand()` (`(seed·214013 + 2531011) >> 16 & 0x7FFF`), `rand(a,b) = a + rand() % (b − a + 1)`.

## 8.3 Path (t = game clock in ms)
`w = value/16384 · MultiplySpeed · π/512 / DivideSpeed`.
`X = A1·cos(w1 t) + A2·sin(w2 t)`, `Z = A3·cos(w3 t) + A4·sin(w4 t)`, `Y` likewise; ZigZag replaces A2/w2 and A3/w3,
YFluctuation the first Y term; rotation by `Angle·π/512`; Fluctuation adds a circle (radius, w = value/16384·π/512).
Direction = derivative, normalised to 1024. Height `y = base Y + Y path + ground(x, z) + 100·height`.

## 8.4 Processing (3 × 3 squares around the player)
Distance < 100000 → active; < 25000 → full (display, direction tracking); otherwise simplified; ≥ 100000 → state 0,
idle.

## 8.5 Schools
One object with the count `rand(min, max)`; offsets per member `rand(−D/2, D/2)` for DistDir/DistUp/DistRight; position
per member = group position + direction·v0 + up·v1 + side·v2 (>> 10) + `DistUp · cos1024(((t/DistUp) − 28k)·8 & 0x3FF)
>> 11`. FaceOrientation: every member looks horizontally away from the camera (shared rows). Schools are invulnerable;
the info shows "fish", amount, total weight.

## 8.6 Hits
- Type 0xE/0xF (net) and 10 (collision) are ignored; otherwise `damage += amount·10000`; ≥ max → dead; ≥ max + 30 →
  shredded.
- Death → points AnimalKill[TrupIndex − 60] (chapter 11).
- Mines/depth charges do not hit animals (radii 0); torpedo: a direct hit in full, otherwise area damage.
- Simple animals flee after a hit (state 8): path time `t0 + 3e` up to e = 20000, then `t0 + 60000 + (e − 20000)/2`,
  back to normal after e > 100000. Attacking animals do not react.
- Bleeding: a direct hit starts a blood trail at the nearest model point (delay per weapon, torpedo 0, depth charge
  2000 ms), `blood.bi` every rand(300,400) ms, until 900000 ms or death.

## 8.7 Attacks (only species with `Attack`)
States:
- **0 path** → attack if: damage % < MaxAttackDamagePerc, the player is not stealthed, not in the capsule, 3D distance
  < AttackDistance, the player not < 20000 at a refinery or < 25000 at an outpost. Remembers the return point and the
  start time.
- **1 attack**: course to the player, turning at most 0.0062831852 rad per tick (otherwise a rotation in the plane);
  speed 400 cm/s if the angle ≤ acos(0.78539815) ≈ 38.2°, otherwise 200; y ≥ ground + 100. End: player destroyed/
  stealthed, damage limit, near the base, t − start ≥ 150000, return point ≥ 20000 away, or contact.
- Contact (object collision of the player with the attacking animal): player damage type 0xC = DamagePts (zone from the
  hit face), end of the attack.
- **5 turning** to the return point (rotation 100/1000 turns per s in 1/1024), **2 way back** at 400 cm/s,
  **3 aligning** to the path direction, **4 catching up** (path time runs at double speed) → 0.
- Secondary attack (AttackSecondary): t − end > TimeForSecondaryAttack, t − start ≤ 120000, the player closer than
  AttackDistance to the animal and the return point.

## 8.8 Carcasses
- Dead animals with TrupIndex > 0: not shredded → carcass parts; shredded → a blood cloud.
- Number of parts `srand((id·64 + cell) & 0x7FFF)`, `rand(n3, n4)` from the catalogue header line (Turtill meat
  "Meat 3 1 6 8" → 6..8). Per part: a random point in the animal box; direction rand(0,0x3FF), speed rand(500,1000),
  rotation axis rand(0,5).
- Tick: rotation 0x50 per tick, speed −5 down to 0, falling speed −5 down to −500; landed → timer 5000 ms (meat
  60..69), then a terrain object (can be picked up with the tractor beam). Meat parts trail blood clouds (`blood.bi`,
  every rand(1500 − t/10, 2000 − t/10) ms).
- When the cell leaves the visible area, the parts disappear.

## 8.9 Small fish (`TRN\SM_FISH.GX$`)
`<id> <name> <amount> <p1> <p2> <p3> <p4>` (`~` = space) → goods container 1×1, symbol `object\ico\rybka`; ids 80–85 =
TrupIndex of the schools. Not catchable in single player.
