# 9 Harvesting: resources on the ground, tractor beam, "harvest all", regrowth

OpenSARAC: `world_harvest.cpp` (`toggleBeam`, `harvest`, `harvestAllStart/Next`, `updateHarvestAll`, `updateFlyer`,
`updateBeam`).

## 9.1 Resources and decoration in the terrain
- Placement from the catalogue (`TRN\SARAC0x.GL$`, `docs/formats/catalog.md`): per goods a header line (class, model,
  numbers) and zone/height lines; objects are created per terrain cell when it first becomes visible
  (`FUN_00548ce0`, type numbers 0..255 per count) and inserted at the head of the cell list.
- Object classes (`FUN_00544520`): 0 decoration (grass, corals), 1 Vegetable, 2 Mineral, 3 Metal (flat ground plates
  `Plane`, ids 20–26, **not** harvestable, they mark ore deposits), 4 MetStone (ore, ids 50–56 ↔ Metal 20–26), 5 Meat,
  6 Tool, 7 Crawling, 8 SmallFish, 9 RefinedMaterial, 10 RefinedFood.
- Regrowth: when a cell leaves the visible area, its objects and every change record are deleted (`FUN_00549060`); on
  the next visit the cell is filled again with the same random sequence – harvested goods are back. Objects dropped on
  purpose (carcass parts, salvage objects) count as change records and disappear as well.

## 9.2 Tractor beam (key T)
- Switch (`FUN_00534ba0`): capsule/silent running → nothing; on (without "harvest all") → off; otherwise height above
  the ground > 4000 → 116/117; no energy → 118/119; otherwise end "harvest all" silently, beam point (0, 0, 4900)
  relative, mouse there (640×480: (320, 208)), beam on. BEEP on a state change.
- The beam goes off: height > 4000, energy 0, destruction, session start.
- Beam point from the mouse (cockpit/cabin view 2/4 only): sideways `u = (x·4000 + W/2)/(W−1) − 2000`, ahead
  `f = ((H − y − 1)·6000 + H/2)/(H−1) + 1500` cm along the horizontal direction of travel, height = ground.
- **Snapping** (every frame, without "harvest all"): a new catchable object at the beam point → BEEP, the point snaps to
  the object; otherwise platforms in the order box place (refinery), torpedo place, outpost platform (BEEP on a new
  choice). A mouse movement ≥ 6 px or a target > 800 from the snap point releases the snap.
- **Graphics**: four corners `P ± (100·S + 200·F) >> 10`, `P ± (200·S − 100·F) >> 10` (F = horizontal direction of
  travel, S = (F.z, 0, −F.x)) at ground height; 4 beams (0,200,0) from (screen centre x, centre y + 15) to the corners,
  frame in (200,250,200) when a target is locked, otherwise (0,200,0). A corner behind the camera → nothing.

## 9.3 Catching (fire key with the beam on)
- "Harvest all" running → message 576 (3000 ms).
- An object already flying → nothing. Otherwise BEEP; catchable are terrain objects of classes 1, 2, 4–10 with
  `|dx|+|dy|+|dz| < 2·radius` at the beam point; each is tested with the stowing check (chapter 6.9; no room → 203/204);
  the first that fits leaves the terrain and **flies** to the SARAC.
- If a special device is active (refinery box, control box, torpedo tower), it is fired at the chosen platform instead
  of catching (chapters 13/14); a wrong combination → 336/337.
- **Flight**: target T = SARAC + 200·front − 200·up; per tick `P += (T − P)·20 >> 9`; |P − T| < 200 → stow (success
  without a message); no room any more → 203/204 and dropped as a salvage object 100 cm below the SARAC; otherwise
  ground correction.
- Caught goods: fill = the constructor value of the catalogue line; if the goods fit into an existing container of the
  same kind, they are merged (A04).

## 9.4 "Harvest all" (key, `FUN_00535610`)
- Running → off silently (beam off). Otherwise silently nothing with the capsule, autopilot, destroyed, an open screen,
  a flying object; speed/vertical speed ≠ 0 → 140/141; height > 4000 → 116/117; energy 0 → 118/119.
- List: 5×5 cells around the player (x outer, z inner); ground objects of classes 1, 2, 4–10 inside the beam field
  (ahead 1500 − r .. 7500 + r, sideways ±(2000 + r)) inserted **at the head** of the list → harvesting starts from the
  last searched cell (largest x, then z), within a cell in creation order. Empty → 142 "nothing to harvest".
- Per tick: continue only without capsule/autopilot/destruction, at rest and with energy; something flying or a target
  in phase 1/2 → wait; otherwise the next fitting list object (does not fit → flag).
  - Phase 1: the beam point moves to the object, step `Δ·40000/1000 >> 10` in x/z; distance < 300 → BEEP, phase 2.
  - Phase 2: hold for 1000 ms, then phase 3: if it fits → flight as in 9.3.
- End: beam off; message 205 "There is no more room" / 204 if something did not fit.

## 9.5 Socrates mode "harvest" (price list)
- Chromatograph (slot 28) ≥ 100 % damaged → box with texts 160/162/213.
- Without a home city → text 398 "No home prices to report".
- Otherwise the head "%s city prices" (168, home city), columns 169 "we sell" (buy price of the city) and 170 "we buy"
  (sell price), unit 345 "per 100 kg" (price/(capacity/100)); groups plant, mineral, fish, animal, resource, ore
  (texts 99–103); at sea without the foreign-city surcharge. The price list is updated every 30 s.
- Circular list: per group a blank line + head + goods. Keys `[`/`]` (texts 452/453, first press at once, then every
  201 ms), with Shift group back/forward (454/455).
- The selection controls the resource marker in the sonar (chapter 16.5).
- Layout: font 4; lines = the largest n with (F+2)·n + F + 10 < H − F; title (10,5) in (0,200,0); separator y = F+6;
  entries from y = F+10, step F+2, x = 10; group heads (200,0,0); cursor bar (0,200,0) x 8..W−8 with text (8,8,8).

## 9.6 Winch and kingpin (key K)
- On: only in the cockpit view, not in the capsule/silent running; winch (device 0x1D) with efficiency < 0.01 → text
  572 (3000 ms); otherwise docking device on, harvest all/beam off, winch mode on; BEEP. Off only without an extended
  kingpin. Also switched off by silent running, the beam, harvest all, the docking device.
- Aiming: mouse in the display `ax = (mouse x·1024 + W/2)/(W − 1) − 0x200`, `ay = ((H − y − 1)·1024 + H/2)/(H − 1) −
  0x200`, or Alt + arrows by `ms/4` each, limited to ±0x200 (= ±45°). Direction: d = −up, r = side, f = front;
  `d = n(d·cos ay + f·sin ay)`, `f = n(d × r)`, `r = n(r·cos ax − d·sin ax)`, `d = n(r × f)` (angles in 1/4096).
- Launch (left click in the display or the fire key): kingpin `kingpin.ob`, range 3000, top speed 1000, distance 200,
  sound TORPEDO. Per tick speed ±5 up to ±1000, distance += speed·20/1000, position = player − up·distance >> 10;
  distance < 200 → hauled in; ground, range or an object while extending → back. Cable = model movement 1 (y =
  distance − maxY − 200). Towing other SARACs only in multiplayer.
- Display: winch camera at the player position, looking along d, up f, focal length `2·480·w/640`, dark value `0xE0 −
  0x60·main − 0x20·sides − 0x40·marker` (each /100), green cross (0,200,0). The docking camera (with the docking device
  extended) takes precedence: position player + (front·500 − up·0x38) >> 10, dark value `0xE0 − 0x80·main −
  0x20·(S1 + S2) − 0x20·marker`.
