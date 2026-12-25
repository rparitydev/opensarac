# 3 Submarine (SARAC): classes, controls, motion, collision

OpenSARAC: `src/game/sub.*`, `src/game/world*.cpp`. Units: see [00_README](00_README.md#conventions) (cm, 20-ms tick,
angle 4096 = 360°).

## 3.1 Ship classes (`TRN\PLAYER.GX$`)

Blocks start with `SARAC <model.ob>`, then `key value…` per line (parser `FUN_004b4700`, entries of 0xA70 bytes).
Values of the original installation:

| Name | Price | Cargo type | Min. rank | MaxSpeed km/h | MaxVertSpeed | Pitch ° | Roll ° | RollPitchRate | YawRate | Noise % | HitPointsFactor | Energy/min | O₂/min | DockingOn | DockingCoord |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| Barracuda (trade) | 100000 | 1 | 0 | 80 | 50 | ±45 | ±45 | 150 | 150 | 100 | 150 | 3.5 | 3.5 | −335 335 120 0 | (0,−37,805) |
| Barracuda (standard) | 100000 | 1 | 0 | 82 | 50 | ±45 | ±45 | 150 | 150 | 100 | 140 | 3.4 | 3.4 | same | same |
| Barracuda (combat) | 100000 | 1 | 0 | 84 | 50 | ±45 | ±45 | 150 | 150 | 100 | 130 | 3.6 | 3.6 | same | same |
| Mako (trade) | 150000 | 0 | 4 | 85 | 75 | ±55 | ±55 | 200 | 200 | 60 | 120 | 2.6 | 2.6 | −110 110 160 0 | (0,−40,883) |
| Mako (standard) | 150000 | 0 | 4 | 87 | 75 | ±55 | ±55 | 200 | 200 | 60 | 110 | 2.5 | 2.5 | same | same |
| Mako (combat) | 150000 | 0 | 4 | 89 | 75 | ±55 | ±55 | 200 | 200 | 60 | 100 | 2.7 | 2.7 | same | same |
| Kraken (trade) | 300000 | 3 | 8 | 75 | 30 | ±35 | ±35 | 100 | 100 | 150 | 210 | 4.1 | 4.2 | −100 100 270 0 | (0,−44,1090) |
| Kraken (standard) | 300000 | 3 | 8 | 77 | 30 | ±35 | ±35 | 100 | 100 | 150 | 200 | 4.0 | 4.0 | same | same |
| Kraken (combat) | 300000 | 3 | 8 | 79 | 30 | ±35 | ±35 | 100 | 100 | 150 | 190 | 4.2 | 4.2 | same | same |
| Hammerhead (trade) | 1000000 | 3 | 11 | 91 | 75 | ±55 | ±55 | 200 | 200 | 60 | 180 | 3.8 | 3.8 | −100 100 250 0 | (0,−108,1300) |
| Hammerhead (standard) | 1000000 | 3 | 11 | 93 | 75 | ±55 | ±55 | 200 | 200 | 60 | 170 | 3.7 | 3.7 | same | same |
| Hammerhead (combat) | 1000000 | 3 | 11 | 95 | 75 | ±55 | ±55 | 200 | 200 | 60 | 160 | 3.9 | 3.9 | same | same |
| Megalodon (trade) | 750000 | 0 | 12 | 96 | 90 | ±65 | ±65 | 250 | 250 | 40 | 240 | 2.3 | 2.3 | 220 −220 150 150 | (0,24,670) |
| Megalodon (standard) | 750000 | 0 | 12 | 98 | 90 | ±65 | ±65 | 250 | 250 | 40 | 230 | 2.2 | 2.2 | same | same |
| Megalodon (combat) | 750000 | 0 | 12 | 100 | 90 | ±65 | ±65 | 250 | 250 | 40 | 220 | 2.4 | 2.4 | same | same |

`SensitivityPercent` is 100 everywhere. Further keys per class: `Type`, `Durability`/`Manoeuvreability` (display text
only), `EnginesForward`/`EnginesBackward` (2 nozzle points each, engine bubbles), `LightCone mask file (x,y,z)
(dx,dy,dz)` (up to 5, chapter 18), dialog files (`CargoDialog`, `TransferDialog`, `ShopDialog`, `ShopPirateDialog`,
`RepairDialog`, `RepairPirateDialog`, `RefOwnerDialog`, `RefCustomerDialog`, `RefManPlantOwnerDialog`),
`DamageBmpName`, armour symbols `Light/Medium/HardArmor_f/k/r/l/t/b` (slots 5..10), `ActiveAccelDucts`/
`ActiveStealthDucts` (duct symbol when installed). From class+200 lies the angle table of the docking device
(`DockingOn`).

Cargo type (CargoType) → slot table: 0 → 42 slots (12 bays), 1 → 54 (24 bays, 4 columns × 6), 2/3 → 66 (36 bays);
details in chapter 6.

### Class → player (`FUN_004b6480`)
| Value | Player | Formula |
|---|---|---|
| MaxSpeed (km/h) | `Vmax0` | `v·1000/36` cm/s (integer); backwards `Vrev0 = Vmax0/7` |
| MaxVertSpeed | `Vvert` | `v·1000/36` cm/s |
| PitchAngle/RollAngle (°) | limits | `deg·0x1000/45` (0x1000 = 45°) |
| RollPitchRate | `rpr` (double) | `(v<<5)/100` (150 → 48) |
| YawRate | `yawRate` | raw |
| DockingCoord.z | docking reach | bow test point with the device extended |

## 3.2 Tick and order
Physics per 20-ms tick (`FUN_004b66a0`):
1. Life support/cargo tick (chapter 5), status values.
2. Speed: `FUN_004bc190` (Vmax) + `FUN_004bc3f0`/`FUN_004bc490` (speed).
3. Vertical drives → pitch/roll/rise (`FUN_004bca30`).
4. Yaw (`FUN_004bda90`).
5. New matrix (see 3.7), integration, collision (terrain, objects), pressure damage, mine contact.

Every timer is decreased by 20 ms per tick.

## 3.3 Driving keys (key table 0x5B50C8)
Handlers receive the hold time in ms (chapter 17). "rep." = repeated while held, "1×" = once per press.

| Key | Command (text id) | Effect |
|---|---|---|
| Num+ (rep.) | 402 increase thrust | thrust `t += max(1, ms/20)`, ≤ 100; starts the engine |
| Num− (rep.) | 403 decrease thrust | thrust towards 0 (`−max(1, ms/20)`, not below 0, from the reverse range up to 0) |
| Num* (rep.) | 404 increase reverse thrust | `t −= max(1, ms/20)`, ≥ −10 |
| Num4 / Num6 (rep.) | 405/406 yaw left/right | yaw timer left/right = ms |
| Num2 / Num8 (rep.) | 407/408 pitch up/down | pitch timer (+0x2B8 / +0x2B4), flag +0x2D8/+0x2D4 |
| Num3 / Num1 (rep.) | 409/410 roll right/left | flags +0x2E0 / +0x2DC |
| Num9 / Num7 (rep.) | 411/412 rise/sink | flags +0x2EC / +0x2F0 |
| Num5 (1×) | 413 level out | return pitch + roll to 0 (+0x304/+0x300) |
| E (1×) | 414 start/stop engine | off → thrust 0 |
| Num0 (1×) | 415 quick stop | quick-stop flag, thrust −10; as soon as v ≤ 0 → engine off, thrust 0 |
| Q | silent running (+0x270) | see chapter 17 |

The engine is **off** at the start of a session (`+0x19C = 0`).

## 3.4 Speed (longitudinal motion)
- Maximum speeds per tick (`FUN_004bc190`):
  `Vmax = ftol(Vmax0 · Relax · ½(eff1 + eff2) + 0.1)`, `Vrev = ftol(Vrev0 · Relax · ½(eff1+eff2) + 0.1)`.
  `eff1/eff2` = efficiencies of the engines (slots 1/2), `Relax` = product of the speed factors of every installed cargo
  device (armour plates 0.9825932/0.9684465/0.9531843, accelerating ducts 1.2, stealth ducts 0.9; chapter 4).
  Afterburner artefact active → both ×1.5. (Winch: multiplayer.)
- Target speed from the thrust t (%) (`FUN_004bc370`): `f = t/100` (for t < 1: `f = t/10`);
  `f > 0.216 → target = ∛f · Vmax`; `0 ≤ f ≤ 0.216 → target = f · Vmax · 2.7778`; `f < 0 → target = f · Vrev`.
- Speed v (internally cm/s·1000, `FUN_004bc490`):
  - `|v − target·1000| < 3000` → v = target.
  - otherwise force `F = Vmax³/100`; thrust force `S = F·t` (·8 against the direction of travel);
    drag `W`: `v > 600·Vmax → (v/1000)³`; `v ≥ 0 → Vmax²·v·0.00036`; `v < 0 → (10·F/Vrev)·v/1000`;
    `Δ = (S − W)·1e−6`, magnitude at least 3000, not beyond the target; `v += Δ`.
  - Displayed speed `speed = ftol(v/1000 ± 0.4)` (cm/s).

## 3.5 Vertical drives: pitch, roll, rise (`FUN_004bca30`)
Four drives E0..E3 (front left, front right, rear left, rear right), neutral value `N = 0x1900`. Sums (stored at the end
of every tick, used in the next): front = E0+E1, rear = E2+E3, left = E0+E2, right = E1+E3, total = ΣE.

- Efficiencies: e11..e14 = ballast tanks (slots 11..14); pitch `e = min(½(e11+e12), ½(e13+e14))`, roll
  `e = min(½(e11+e13), ½(e12+e14))`. Step `s = ftol(e · rpr + 0.1)`.
- **Held** (timer > 0): difference ±s per drive in the direction of rotation; limit (pitch/roll angle) reached →
  timer 0.
- **Released**: the difference returns with `2s`; below a remainder of `4·2s` → average the pairs, flag off. The
  **attitude stays**, only the rotation rate goes to 0. After rolling, levelling out is set automatically.
- **Level out** (Num5, +0x300/+0x304): step `5s` towards 0; |angle| < 0x80 → angle 0, average the drives.
- **Rise/sink**: `e = ¼·Σ e11..e14`; held ∓`ftol(2·e·rpr + 0.1)` on all four (up to sum 0 or 8·N); released
  ±`ftol(8·e·rpr + 0.1)` back to N. Peculiarity: when sinking is released it only locks in once the sum lies ≥ 4s
  *below* neutral → a short overshoot into rising (asm 0x4bd8d4).
- **Sinking without buoyancy** (+0x2E8): held `ftol(E·rpr + 0.1)` (E = 1 in dormant mode, at e ≤ 1/32 or without
  energy) while sum/4 − N < N/2, released `ftol(4·e·rpr+0.1)` back. Triggered in dormant mode, at `¼·Σe ≤ 1/32` or at
  energy 0, while the ground clearance is > 300 cm (`max(ground + 1 − y) < −300`); without energy also text 200
  (once), autopilot and engine off, pitch/roll levelled out.
- Integration: `pitch += (rear − front) >> 8`, `roll += (left − right) >> 9` (each clamped to the limits);
  `vertical = ((4·N − total) · Vvert / 512) / 50` (cm/s, positive = rising).

## 3.6 Yaw (`FUN_004bda90`)
- Timer right/left > 20 → target ±0x100 (timer −20); 1..20 → proportional `ms·256/20`, then 0.
- The input ramps ±8 per tick towards the target.
- `k = ½(eff3 + eff4)` (thrusters, slots 3/4), at least 0.3. At rest: `v = ftol(input·k + 0.1)`; moving:
  `v = ftol(((speed/2000)·eff15 + k)·input + 0.1)` with the integer `speed/2000` (double rate from 72 km/h; eff15 =
  rudder). Hindrance by nets (+0x454) only from other players' nets (multiplayer).
- `yaw += yawRate · (v >> 5) / 100`, modulo 0x1000.

## 3.7 Attitude matrix (A20, confirmed from the asm)
Rebuilt every tick from side (1024,0,0), up (0,1024,0), front (0,0,1024):
1. Pitch (`pitch >> 3`, 4096 = 360°): front = up·sin + front·cos, normalised; up = n(front × side).
2. Roll (`roll >> 3`): up = side·sin + up·cos, normalised; side = n(up × front).
3. Yaw (`yaw`): front/side rotated in x/z (`>> 10`), normalised; up = n(front × side), front = n(side × up).
Vectors of length 1024; sin/cos from the quarter-wave table 0x5C7B04 = `trunc(1024·cos)` (chapter 0).

## 3.8 Integration
`vel = (front · speed) >> 10`; `vel.y += vertical`; `pos += vel · 20 / 1000` (integer, truncated). The position wraps
around the world (`FUN_0051e840`, torus, chapter 18).

## 3.9 Surface, depth, pressure
- Depth = sea level (terrain+0x5C) − y + 30000, at least 500; below 500, y is set to sea level + 29500 (the surface
  limits rising).
- Damage rate `Rate(t)`: depth < 1000 → `t·10`; < 5000 → `t`; without the depth-hull artefact: > 450000 → `t·10`,
  > 400000 → `t`, > 390000 → `t/10`; otherwise 0.
- Per tick: accumulator += Rate(20); > 6000 → 6 damage (type 6, zone 0), warning sound, accumulator −= 6000. So at the
  surface 6 damage every 0.6 s, just below it every 6 s; in trenches every 60 s (> 390000) up to every 0.6 s
  (> 450000).
- Between sessions (session start at sea after loading): damage = Rate(depth, ms since the end of the session) on
  zone 0; at depth > 390000 depth-hull artefacts use up their remaining time first (minus dampers); hull < 1 →
  capsule.

## 3.10 Collision
### Test points (`FUN_0054a240`, confirmed)
Object box of the model (maxX, minX, maxY, minY, maxZ, minZ over every model point). P0..P7 = centre + side·{maxX,
minX} + up·{maxY, minY} + front·{maxZ, minZ}, P8 = bow (front·maxZ, with the docking device extended
front·DockingCoord.z), P9 = centre; with the docking device an 11th point. Even points (rear corners) → factor /50,
otherwise /200.

### Terrain
`lift = max(h(p) + 1 − p.y)` over every test point with `h(p) ≥ p.y`; `pos.y += lift`. Ground contact at
`¼·Σ efficiency of the vertical drives > 0.03125` → damage `(|vel · ground normal| − 750)/200` (type 10, zone 4), then
a 1000 ms lock. Ground normal per `FUN_0054a040` (chapter 18).

### Objects
Per test point the objects of its grid cell; skipped: the own object, non-solid objects, objects with a Manhattan
distance > (radius + player radius)·2 (except the main refinery object). Test: the point in object coordinates inside
the model box and, if present, inside one box of the box list +0xD0 (tag 0x88 in the model; every city building,
teleporter, outpost, refinery, MAAT, transporter – the list boxes cover only 15–76 % of the model box, A195). Solid
objects: animals, dynamic/static/refinery objects, debris, police boats, players, capsule, transporters, big ground
objects; not solid: simple terrain objects (plants, goods), mines, weapons, nets, light cones.
Reaction (asm `FUN_004b66a0` 0x4b7a4b..0x4b8e1d): speed and velocity = 0 (thrust stays); the position is **not** reset
but pushed away from the hit point: `pos −= ((side·x + up·y + front·z) / k / 2) >> 10` with the box values (x, y, z)
of point k = 0..7, for P8/P9 `front·maxZ + up·maxY` (without side); rows ·1024, divisions towards 0. `k` =
player+0x228 = `√(Σ of the six squared box values) / 400` (`FUN_004b5bf0`, class 0: 3), i.e. about ⅙ of the point
offset per tick. This frees the SARAC even when it starts inside a box (casting off at Gabriel: the rear corners lie in
the model box but outside the list boxes of the city building). Only an index > 9 restores the old position. Main
refinery object: in addition the strut test `FUN_00512ed0` → a horizontal push of 128 cm away from the centre (A192:
four vertical struts from the platform floor to the ground, ±5.1 m around the centre). Damage `(v − 750)/200` (zone 1,
points 1,3,5,7,8,9) or `/50` (zone 2, points 0,2,4,6), type 10. If the hit object is an attacking animal, its attack
damage follows (chapter 8).

## 3.11 Docking device (key D)
- Conditions: not destroyed, not in the capsule; at the earliest 2000 ms after it was last switched off.
- Effect: move groups 1..4 of the SARAC model move to the angles of `DockingOn a b c d` (the list ends at 0; parts 1/2
  rotate about y, part 3 moves in z) in 3000 ms (outside views) or at once; bow test point = DockingCoord.z.
- Needed for docking at **refineries**; cities and outposts do not check it.

## 3.12 Destruction
Hull (slot 20): `100 − damage %`; < 1 → destroyed (+0x190 = 1), controls locked → escape capsule (chapter 5).
