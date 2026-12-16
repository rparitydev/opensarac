# 18 World and rendering: terrain, objects, fog, light, effects

OpenSARAC: `core/terrain`, `core/object`, `game/moves`, `game/debris`, `render/raster`, `game/world`. Byte-exact
formats: `docs/formats/` (terrain, ob_objects, images, sprites, all_container).

## 18.1 File system
Containers `DATA.ALL`, `DA01/DA02/DA91.ALL` (magic "All in one!\0", cipher type 4); load order and overriding see
`formats/all_container.md`. Extension `$` = encrypted text file (e.g. `.GX$`, `.OB$`). Images `CLZ`/`BLZ` (LZW16, RGB565
or 8 bit), `CCC` uncompressed; key colour 0 = transparent (`formats/images.md`).

## 18.2 Terrain `TRN\SARAC.TRN`
- 1024 × 1024 cells of 4096 cm, origin in the map centre, a torus (indices masked):
  `cx = ((x >> 12) + 512) & 1023`, `cz = (512 − (z >> 12) − 1) & 1023` (the row grows with decreasing z).
- Cell word: `a & 0xFFF` raw height → `raw·128` cm; `a >> 12` ground texture 0..11 (`SARAC.GT$`: MASK, SAND1, SAND2,
  FLOWER, SILT2, KELP, GROUND1, GROUND2, STONES, ROCK, BETON (cities), SILT1); `b` object/vegetation class (32 = none).
- **Sea level** = 2048 << 8 = 524288 cm; depth = sea level − y.
- **Height at (x, z)**: corners A (x0, top), B (x0+S, top), C (x0, bottom), D (x0+S, bottom). While level L (8, 4, 2) > 1
  and `|A − B − C + D| > S·L/32`: quarter the cell (edge midpoints = half sums, centre = quarter sum, integer),
  continue with the quarter holding the point. Then a triangle with the diagonal (x+S, top)–(x, bottom): `S − dt > dx`
  → `A + (C − A)·dt/S + (B − A)·dx/S`, otherwise `D + (B − D)·(S − dt)/S + (C − D)·(S − dx)/S` (dt = distance to the top
  edge; products `(a·b) >> log2 S`).
- **Normal**: the same triangle without quartering, `(A − B, S, C − A)` or `(C − D, S, D − B)`, normalised to 1024.
- Ground colours without textures: `TRN\SARAC.CL$` per texture "R, G, B" → RGB565.

## 18.3 Objects (`*.OB$`)
- Binary model: texture list, object tags, geometry blocks with points (numbered object-wide), facets (colour/bitmap/
  Gouraud/flicker facets), sub-objects (`formats/ob_objects.md`). Radius = the largest point distance from the origin;
  box = min/max of the points (basis of the collision, chapter 3).
- Texture coordinates: Fit4, explicit (tag 0x46), planar (4 cm per texel, stretch), box mapping (6 types).
- **Movement groups**: pivots (MovePoint), permanent (PermanentMove) and target movements (MovedThing); kinds 1/2/3
  rotation about x/y/z, 4/5/6 translation, 7 radial; flags 0x400 oscillating (sin), 0x800 per frame, 0x1000 ·1.5
  limited. Users: docking device (parts 1..4), net (rings 1..8, cable 9), package, torpedo platform (legs), locomotive,
  energy gun, animals (turtle, frog).
- **Deformations** (tag 0x8E, per frame, t = frame clock & 0xFFFF): formulas 1/2/3/5/6/7/9/10/11/0x14 in
  `formats/ob_objects.md` (animals SAARNET, KEALNOCK, ZABA, VANGENIC, RIBBON, MANTA, IHTIANDR).
- **Bitmap operations** per facet: 0 copy (with fog), 1 brighten `t > d → d = t − ((t − d) >> 2)` (laser), 2 darken
  `d > t → d = t + ((d − t) >> 2)` (bubbles), 3 light `d = (d·(128 − a) + 0xFFFF·a) >> 7`, a = texel & 0x1F (lamps,
  light cones). The shield artefact sets every bitmap facet of the own SARAC to 3.
- **Light facets**: facet colour & object mask (SARAC/transporter 0x1F, MAAT 0x11) ≠ 0 → the second fog step and no dark
  value.

## 18.4 Camera and projection
Focal length per display mode: 640×480 → 480/480, 800×600 → 600/600, 320×200 → 225/200. Centre x = width/2, centre
y = c (full size) or `(view height·c + 240)/480`; c = 180 in the cabin (F2), otherwise 200. Resolution stage (Ctrl F8):
1 full, 2 half height (lines doubled), 3 half size (2×2). Window size 1..5 (Ctrl Num ±). View directions and eye points
F2..F11: chapter 16.1 and the table below.

| View | Camera |
|---|---|
| F2 cockpit | eye point of the class, looking ahead, cabin picture + HUD |
| F5 | ahead without the cabin, headlight mask `LMASK0` |
| F6 / F8 | port / starboard, mask `LMASK1` (mirrored for F8) |
| F7 | astern |
| F9 / F10 | up / down |
| F11 | seraphim (free orbit high above the ship) |

## 18.5 Fog and visibility
- Fog colour RGB (0, 41, 55). 16 levels; per level L channel = `colour·w/64 + fog·(64 − w)/64` with
  R: 63 57 51 45 39 33 27 21 15 9 3 0 0 0 0 0; G: 63 58 53 48 43 38 33 28 23 18 13 8 3 0 0 0;
  B: 63 59 55 51 47 43 39 35 31 27 23 19 15 11 7 3 (red disappears first).
- Step: `p = depth/6000`, `step = ((100 − p)·900 + p·400)/100`; light facets `((100 − p)·2400 + p·1100)/100`; level =
  distance/step (+ dark value/16), from 16 = fog colour; visibility limit `(16 − dark/16)·step`. Near the surface
  ≈ 144 m, at 6 km ≈ 64 m. City view: steps 4000/6000, dark value 0.
- **Dark value** per view (H main lamps, S mean of the side lamps, P position light, each in %/100):
  F2/F5 with H > 0 and light effects `0x70 − 64H − 32S − 16P` + headlight mask `LMASK0`, otherwise `0xE0 − 128H − 64S −
  32P`; F6/F8 (L = side lamp of that side) `0x70 − 64L − 16P − 32H` + `LMASK1` or `0xE0 − 128L − 32P − 48H`; F7 `0xE0 −
  32S − 16P − 32H`; F9 `0xE0 − 32S − 8P − 48H`; F10 `0xE0 − 32S − 32P − 48H`. Light levels of the key L: chapter 5.
- Headlight mask: `TRN\LMASK0/1.BLZ` (320×240) scaled to half the view size, table = 255 − pixel, added to the level
  (byte >> 4).

## 18.6 Point lights (option "light effects")
At most 5, one entry per object. Sources: explosion sprites (r = 3·image radius, strength 0x80 up to half the frame
count, then linearly to 0) and lasers (r = 2·radius, 0x80). `shift = max(0, log2(r²) − 7)`, `rr = max(1, r² >> shift)`,
`k = (I << 16)/rr`; contribution at a pixel `d = (Δy² << s + Δx²) >> shift` (s = 2 at half height), `d < rr → (rr −
d)·k >> 16`. Level − Σ contributions (≥ 0). Polygons whose normal points away from the light (dot product < −0.293) stay
unlit. Evaluated at support points per span (every 0x20 pixels at 640), linear in between.

## 18.7 Effects
- **Sprites `.BI$`**: size + frame list. `expl.bi` (800 cm, 21 frames, brighten, light), `lowexpl.bi` (option
  "explosions" off), `blexpl.bi` (600, 10), `blood.bi` (500, 21, darken), `cloud.bi` (150, 5). Tick +20 ms, frame time per
  call (mostly 100 ms); light sprites set off the mine chain reaction (< 5000 cm) when they pass 400 ms. Explosions trail
  smoke (`cloud.bi` at position ± s/2, 250 ms, size s/3, rise 2500, every rand(140,200) ms); shredded animals blood
  (rand(100,160) ms).
- **Clouds**: rising speed +`max·20/(frames·frame ms)` per tick up to max, y += v·20/1000. Torpedo bubble trail every
  100 ms (200 ms, rise 500, size 70); engine bubbles at `EnginesForward/Backward` of the class (250 ms, rise 1000, size
  100) at a distance ≥ rand(60,100) or every 200 ms, only with the engine running.
- **Floating particles** (option "visual effects", only deeper than 100 m): 2222 groups of 9 points in a cube ±4096 cm
  around the camera, colour RGB(50,150,250) with fog, size 3 − (d >> 20) pixels, trembling `rand(−p,p)`, p = max(1,
  frame time >> 5).
- **Ground bubbles**: up to 4 bubble columns (`object\bubbles\bubl_b/bubl/bubl_e.ob`) 3000..6000 cm around the camera,
  not on city ground; > 5000 cm away → gone; the loop ends with probability frame time/3000; sound BUBBLE.
- **Debris** (police boat, own SARAC): the model split into parts ≥ 1000 (edge length); per part a lifetime 10000 ± 1000
  ms, a random rotation axis, start speed unit vector·1024, per tick position += v·20 >> 10, v.y −= 4 + (size >> 11),
  v.x/v.z by 5 towards 0; large parts smoke (A154).
- **Light cones** of the vehicles (`OBJECT\LIGHTS\*CONE*`, op 3) – carriers and visibility chapter 12.
- **Teleport cross-fade**: old picture → new in 16 steps, `(new·(16 − k) + old·k) >> 4` per RGB565 channel, ≥ 100 ms per
  step, sound TELEPORT.

## 18.8 Graphics options (`sarac.cfh`)
Detail, ground/object textures, light effects, visual effects, explosions, mapping (no effect), resolution (byte 1..3),
window size (byte, default 5). Without ground textures the ground colours from `SARAC.CL$`; without object textures the
facet colour. File layout chapter 21.
