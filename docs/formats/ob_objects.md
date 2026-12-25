# 3D objects `*.OB$` (compiled from text `.ob`) — structure **confirmed**, semantics partly open

OpenSARAC: `src/core/object.*`; reference tools `tools/obparse.py` (parses all 380 OB$ exactly to the end of file),
preview `tools/render_ob.py`. Original: `FUN_004673d0` (entry: text `.ob` via `fopen`, otherwise `OB$` as a B_FILE
**without** whole-file encryption, `FUN_00492a10`), `FUN_00469de0` (object tags), `FUN_00469010` (geometry block),
`FUN_0046afd0` (vertices), `FUN_0046b4e0` (facet), text parser `FUN_004677b0` (keywords: Vertices, Facet, Bitmap,
GuroBitmap, FlickBitmap, SubObject, EndObject, Mapping …).

Basic types: `u8`, `i16`/`u16`/`i32` little-endian. **name** = `u8 n` + n bytes, `b[i] ^= (n+i)`.

## File
```
u8   nTextures
name texture[nTextures]      # relative to the object directory (without extension, e.g. "back", "front")
tags… up to tag 0x00
```
Object tags (`FUN_00469de0`):

| Tag | Payload | Meaning |
|---|---|---|
| 0x00 | – | end |
| 0x1A | – | sets field +0xF8 = 0 |
| 0x3C `<` | u8 group, u8 id, u8 flag, 3×i16 | MovePoint (pivot of a move group), see "Move groups" |
| 0x40 `@` | u8 | field +0x1C |
| 0x41 `A` | u8 | field +0x14 |
| 0x42 `B` | geometry block | main geometry |
| 0x43 `C` | u8 kind, u8 point, i16 duration, i16 speed | PermanentMove (`FUN_0049fca0`) |
| 0x44 `D` | u8 thing, u8 kind, u8 point | MovedThing (`FUN_0049fd40`) |
| 0x85 | name, u8 | sub-object slot/file (ObjectSlot/ObjectToSlot) |
| 0x89 | 3×i16 | point (CollisionPoint?) |
| 0x8A | i16 | point index (CollisionPointIndex?) |
| 0x8E | u8 kind, u8 group, 4×i16 | deformation (`FUN_004a0630`, A156) |
| 0x8F | u8 | MoveCombination on |
| 0x90 | – | MoveCombination off |

Bounding box (run time, not a file field): min/max over all vertices (`FUN_004b14a0`/`FUN_004b14c0`) → object
+0xB8..+0xCC (maxX, minX, maxY, minY, maxZ, minZ); basis of the collision test points
(`docs/gameplay/03_submarine.md`).

## Geometry block (`FUN_00469010`) – tags up to 0x00 (or 0x35/0x39)
Vertices are **numbered consecutively across the whole object** (global array, across sub-objects).

| Tag | Payload | Meaning |
|---|---|---|
| 0x1D | i16 n; n× (i16 x; if x==0x7FFF: i32 x,y,z else i16 y,z) | vertices |
| 0x22, 0x1E, 0x1F, 0x20, 0x21, 0x2D, 0x2E, 0x2F, 0x4C | facet | facet variants (Shadeless/Normal/Glass/Terrain …) |
| 0x25, 0x27, 0x28, 0x30, 0x4A | u8 texture, facet | bitmap facets (texture = index into the texture list) |
| 0x26, 0x4B | i16, i16, u8 texture, facet | bitmap with extra parameters (Flick/Guro) |
| 0x31 | u8, u8 texture, facet | CycledFlick |
| 0x33 | geometry block (recursive) | SubObject |
| 0x46 | u8 n; n× (u8 vertex, i16 u, i16 v) | explicit texture coordinates for the last facet |
| 0x88 | u8 tag, u8 n, n× i16 | **collision box** (confirmed, `Ob_ParseGeometry` case −0x78, 0x469be0): box over these points → list +0xD0; only what lies inside the model box **and** inside one list box is solid (`FUN_004b0fd0`, segment `FUN_004b1240`, debug `FUN_004b2160`); 67 models, 456 boxes, all at depth 0 (A195) |
| 0x36 | u16 (16-bit mode) | field +0x38 |
| 0x37 | u8, 3×i16 | |
| 0x1C | – | StoreFacet: last facet → model +0xD4 (docking gates; `FUN_00469090` case 1); inserted at the head of the list (`FUN_004256b0`) → gate k = k-th StoreFacet **from the back** (A196) |
| 0x1B | – | like 0x1C, list +0xD8 (meaning open) |
| 0x3A / 0x3B | u8 | MoveGroupOn / MoveGroupOff |
| 0x3C | u8,u8,u8,3×i16 | MovePoint (group, id, flag, position) |
| 0x3F | u8 (0..5) | mapping type for the following facets |
| 0x47, 0x48, 0x49, 0x4D | u8 | various flags |
| 0x84 / 0x86 / 0x87 | – | bitmap operation of the last facet of the block (bitmap facets only, type 3/4): +0x5C = 3 / 1 / 2, see "Bitmap operations" |
| 0x1B, 0x1C, 0x23, 0x24, 0x34, 0x38, 0x3D, 0x3E, 0x8D | – | flags/modes (0x3D/0x3E = MappingOn/Off) |

### Facet (`FUN_0046b4e0`)
```
u8  hasColor ; if hasColor: u16 color (RGB565)
u8  n
n × index   (u8, or i16 once ≥ 256 vertices have been loaded) — stored in reverse order
```
Normal from the first three vertices (cross product).

## Coordinates
Integers; a SARAC ship is about ±400 units wide, 1024 = unit vector for directions. Axes: y = up. Handedness/z
direction **unconfirmed** (the export mirrors z).

## Facet variants (binary tag ↔ text keyword, `Ob_ParseGeometry` / `FUN_004677b0`)
| Tag | Keyword | Fields | Occurrences (380 models) |
|---|---|---|---|
| 0x22 | Facet | – | 0 |
| 0x21 | ShadelessFacet / TerrainFacet | +0x18 = 2 (unshaded) | 145 in 15 models (cargo/combat SARACs …) |
| 0x1F | Glass | +0x38 = 1, +0x4C = 1, +0x18 = 2 | **0** |
| 0x20 | GlassFrame | like Glass + +0x3C = 1 | **0** |
| 0x4C | ExtObjectFacet | vtable `0x591EFC`, +0x4C = 1 | 0 |
| 0x1E | facet; only in blocks with tag 0x34 ("GURO", block +0x20) a Gouraud facet (`FUN_004496d0`, vtable `0x591E1C`, drawing `FUN_00449710`: back-face test `FUN_0044c180`, pixel = colour + intensity·0x841), otherwise like 0x22 (`Ob_ReadFacet`). No model contains 0x34 | – | 1094 in 105 (592 without a colour byte → not drawn, only their blocks: `FUN_004aef90`, A197) |
| 0x25 / 0x30 | bitmap variants | – | 16891 / 1019 |
| 0x26 | FlickBitmap (i16, i16, texture) | – | 232 in 49 |
| 0x31 | CycledFlick (u8, texture) | vtable `0x591E8C` | 62 in 17 |

No original model uses glass (it would be drawn through the translation table `FUN_0057475e`; not implemented).

**Lighting** (confirmed): `FUN_0044b470` L = max(0, normal·(−124, 187, −124)) >> 14 (0..15, light direction from
`FUN_004aee30`). Colour facets `FUN_0044ac40`: +0x18 = 2 → facet colour unchanged, otherwise `FUN_0049adb0`
colour·(L+16)/16 (up to almost 2×, clamped), with the normal n((p2 − p1) × (p0 − p1)) formed at load time
(`Ob_ReadFacet`), rotated with the object rows. Bitmap facets `FUN_00446e10`: texel + L·0x841 (`FUN_0057302f`, R/B +L,
G +2L) **only if +0x58 ≠ 0** – every bitmap facet of the data has +0x58 = 0 → plain texel (A199). OpenSARAC (A114):
|dot product| instead of the sign (normal direction not checked).

**FlickBitmap** 0x26/0x4B (`FUN_0046c3e0`/`FUN_0046c690`, confirmed): i16 count (+0x60), i16 frame duration ms (+0x64),
texture; frame k = texture name with the last digit counted up k times (before the dot; `:` → `0` and carry), e.g.
FISH1 `f0000..f0009`, 10 × 70 ms. Drawing `FUN_00449560`: frame = (time/duration) % count; duration < 0 from the first
draw, 0 = one frame per draw; +0x74 = 0 backwards.

**CycledFlick** 0x31 (u8, texture; vtable `0x591E8C`, `FUN_0044e160`/`FUN_0044e1d0`, constructor `FUN_0046c170`): plays
the frame sequence of the texture object (FLC-like deltas, chunk 7 = SS2); all 62 facets (17 models) refer to `empty` =
single image `EMPTY.CLZ` → fixed image (A115). Forward flag +0x74 = 1, only the gate routines set 0; duration < 0 per
facet from the first draw.

**Back-face culling**: the facet path (`FUN_00446d70` only checks whether a corner is visible (+0x1C), then
`FUN_00446e10`) has no back-face test **in the facet** – but `FUN_004aef90`/`FUN_004af160` only draw facets with
+0x30 ≠ 0: `FUN_004b0b20` = (y2 − y0)(x1 − x0) − (y1 − y0)(x2 − x0) ≥ 0 over the first three projected points (y down);
a point behind the camera → visible (with +0x44 ≠ 0 near-plane clip `FUN_004246a0`/`FUN_00424c00`/`FUN_00424af0` and
the winding of the clipped points, A198; OpenSARAC clips against the four side planes of the view frustum, image edges
± 10 px, no fixed near plane). Attached blocks (+0x44) are always drawn; `FUN_004b0db0` only sorts them before (back
side) or behind (front side) the facets of the block.

## Move groups (MoveGroups) – **confirmed, implemented** (A155)
Loader (`Ob_Load` binary / `FUN_004677b0`, `FUN_0046a430` text), run-time data per object (object +0xFC groups, +0x100
moves, +0x104 combinations), applied when drawing (`FUN_004af300`). OpenSARAC: `core/object` (loader), `game/moves`
(run time).
- **Groups:** 0x3A u8 g = MoveGroupOn (creates group g, `FUN_0049f220`), 0x3B u8 g = off (0 = all). Members are the
  points read while the group is on (`Ob_ReadVertices` 0x1D) **and** the points of the facets read meanwhile
  (`Ob_ReadFacet`, each point once) – the SARAC only marks facets. `FUN_0049f290`: pointer list +0x10 and base copy
  +0xC.
- **MovePoint** 0x3C (geometry or object level, text "MovePoint g id flag x y z"): u8 group, u8 id (+0xC), u8 flag
  (+0x28: moves with its group), 3×i16 position (+0x10.., current +0x1C..). Serves as the pivot.
- **PermanentMove** 0x43 (object level): u8 kind index, u8 point id, i16 duration, i16 speed → `FUN_0049fca0`:
  start = now, end = now + duration; group = the (first) group that carries the point.
- **MovedThing** 0x44: u8 thing id (+0x2C), u8 kind index, u8 point id → `FUN_0049fd40`; set via
  `FUN_004a0270(thing, target, speed, duration)` → `FUN_0049fdd0` (every move with this id; restarts unless already
  moving or > 1000 ms ago; duration ≠ 0: end = start + duration, Δ = target − current; otherwise speed 0 → at once,
  else end = start + |Δ|·4/speed).
- **MoveCombination** 0x8F u8 group id … 0x90 off: the moves defined in between are relative (+0x34 = 1,
  `FUN_00466fa0`); if one of them is active (`FUN_004a0140`), all are re-applied after resetting the group to the base
  (`FUN_0049f3e0`). Only `tower.ob` (combination 3: parts 2 pitch, 3 yaw = tower aiming).
- **Kind table** 0x5B6778 (18 entries, index from the file; read from the EXE at run time): 1, 1, 2, 3, 0x401–0x403,
  4, 5, 6, 0x404–0x406, 0xC01–0xC03, 7, 0x1406. Bits: & 0x3FF kind, 0x400 oscillating, 0x800 per frame, 0x1000 ·1.5
  clamped.
- **Progress** `FUN_0049fe90` (time = frame clock `DAT_00640e74`, ms; nothing before the start): MovedThing at its
  target and not marked → nothing; duration ≠ 0: (t − s)·Δ/duration + start value, otherwise ((t − s)·v >> 2) + start
  value, the target from the end on. PermanentMove oscillating: sin1024(((t − s) << 8) / (e − s), unsigned)·v >> 10
  (0x1000: ·3/2, clamped to ±|v|); endless (duration 0): value += v (0x800) or += v·frame time >> 4 (`DAT_00640e70`);
  otherwise (t − s)·v/(e − s) (`FUN_00575edd`), then v. An expired time-limited PermanentMove writes the current
  positions of its group as the new base and is removed.
- **Kinds** (absolute from the base: points with the flag and every group point; relative: only the points, from the
  current position; only the moved coordinates are written): 1/2/3 rotation about x/y/z through the pivot (e.g. kind
  2: x' = (x·c + z·s + px(1024 − c) − pz·s) >> 10, z' = (z·c − x·s + pz(1024 − c) + px·s) >> 10, sin/cos
  `FUN_0047b0e0`/`FUN_0047b060`), 4/5/6 translation x/y/z, 7 radial p + p·v/|p| (`FUN_00575e72`, points at the origin
  stay).
- **Users:** docking device (parts 1..4 after `DockingOn` of the class, `FUN_004bef40`), net (rings 1..8 radial,
  rope 9, `FUN_00523b00`/`FUN_00523c00`) and package (part 1 = −distance, `FUN_00523630`), torpedo platform/tower (legs
  4..7, `FUN_00514e50`/`FUN_00515130`: position on the highest ground of centre and corners (±334, ±334) + 600, leg k =
  ground_k − highest − 600 + 244; permanent rotation part 1 −16), permanent moves: locomotive PAROVOZ (0x1406 z,
  5000/7000 ms, ±4400), energy cannon GUN (endless y +10), turtle TURTILL, frog ZABA (oscillating). Winch/tow
  (`FUN_00525550`/`FUN_00529330`/`FUN_0052a140`) and other submarines (`FUN_00525f30`/`FUN_00526d70`) in multiplayer;
  `FUN_00513b80` (parts 2/4/6/8 of the crate slots) hits no existing parts. The police MAAT has parts 1..4 that nobody
  sets in single player.
- **Deformations** 0x8E (u8 kind, u8 group, 4×i16 A B C D; `FUN_004a0400`/`FUN_004a0630`, object +0x118) –
  **implemented** (A156): every frame after the moves a copy of the current points (`FUN_004a0540`), on it per element
  `FUN_004a06d0` for the points of its group (`FUN_004a0bb0`); the copy is drawn. t = frame clock & 0xFFFF, sin =
  `FUN_0047b0e0`, m(a, s) = a·s >> 10 (`FUN_00575f42`), d(a, b, c) = a·b/c (`FUN_00575edd`):
  1/2/3: x/y/z += m(A, sin(d(t, B, 1000))); 5: s = sin(t + z), x += s >> 6, y += s >> 5, z += s >> 6;
  6: x += sin(y + t) >> 6, u = x + 2t, y += sin(u) >> 6, z += (sin(y + t) >> 5) + (sin(u) >> 5);
  7: x += m(A, sin(d(z, C, 100) + d(t, B, 1000))), 11 likewise on x and y; 9: every coordinate =
  m(k, sin(d(t, B, 1000))/A + 1024);
  10: y += (sin(t/2)·A·|x| >> 20) − (sin(z + t/2)·B·|x| >> 20); 0x14: x += sin(t + 4z) >> 6, y += sin(z + t) >> 5.
  Users: SAARNET (11), KEALNOCK, ZABA, VANGENIC, RIBBON (7), MANTA (10), IHTIANDR (5).

## Debris (`FUN_00534540`, debris parts vtable 0x5959EC) – **implemented** (A154)
- Image tree: block 0 = the 0x42 image; a 0x33 block hangs on the last facet read (its list +0x44, prepended); facet
  lists are prepended as well (reverse file order).
- Size of a facet (`FUN_00436680`): Σ |dx| + |dy| + |dz| over the closed point ring + size of the attached blocks;
  block size (`FUN_00436730`) = sum of its facets.
- Part choice (`FUN_00436750`/`FUN_00436780`): per facet (list order) per attached block first recursively that block's
  part; if it is ≥ 1000 it is split off and taken; otherwise the whole block stays. Repeated until the root block itself
  is the part (`FUN_004367d0`).
- Part (`FUN_00436430`): points − mean of the distinct points (integer, towards 0), position = object position + mean
  (unrotated), matrix of the object. Motion per 20 ms (`FUN_0052c890`) see A154. SARAC: 24 parts, MAAT: 44.
- The sub-facet list +0x48 (walked in `FUN_00436350`/`FUN_004362c0`) is only filled by `FUN_00438950` from the dead
  `FUN_00437c40` – empty at run time (confirmed).

## Bitmap operations (facet +0x5C) and light facets – **confirmed, implemented** (A153)
Chosen in the 16-bit drawer `FUN_00454820` (from `FUN_00446e10`); all read the raw texel (without shading) and write no z:

| Op | Tag | Span | Formula per channel (RGB565 masked) | Fog | Data |
|---|---|---|---|---|---|
| 0 | – | `FUN_00573054` … | copy (texel; + L·0x841 only if +0x58 ≠ 0, never in the data – A199) | yes | all others |
| 1 | 0x86 | `FUN_00573aa6` | t > d → d = t − ((t − d) >> 2); texel 0 skipped | no | `WEAPON\LASER\LASER` |
| 2 | 0x87 | `FUN_005740fa` | d > t → d = t + ((d − t) >> 2); texel 0 skipped | no | `BUBBLES\FXBUBL*` |
| 3 | 0x84 | `LAB_00570052` | a = texel & 0x1F; d = (d·(128 − a) + 0xFFFF·a) >> 7, then the fog table of the pixel level | yes (also on the background) | 24 models `LIGHTS\*` |

`DAT_006201d0` (player +0x414, shield artefact, `FUN_004b6610`) sets every bitmap facet of the own SARAC to 3.
**Light facets** (`FUN_0044fa30`, EDX = facet colour +0x20 for bitmap facets, 0 for colour facets): colour &
`DAT_00620370` ≠ 0 → second fog step `DAT_006343a8` (2400/1100 instead of 900/400) and no dark value.
`DAT_00620370` = 0x1F, while drawing game objects their +0x150 (`FUN_0051e7d0`; SARAC/transporter 0x1F, MAAT 0x11).
In the data 2063 bitmap facets carry light bits (mostly 1 or 0x1F; lamps, cones 0x41).

## Light cones (`FUN_00521890`, vtable 0x594AF0) – **confirmed, implemented** (A153)
`OBJECT\LIGHTS\{B,M,MM,S,D,}CONE{O,I}.OB$` (outer/inner cone, texture `ylight`, all facets op 3, colour 0x41) and
`…COND{O,I}` (not referenced). Carriers, position, visibility: `docs/gameplay/18_world_rendering.md`.

## Texture coordinates (`FUN_0046bae0`) — **largely confirmed**
State tags in the geometry block: `0x23` Stretch (applies to the next bitmap facet), `0x24` Fit4 (likewise),
`0x3D`/`0x3E` MappingOn/Off, `0x3F` mapping type (0..5), `0x4D` mapping group. Fit4/Stretch are reset after every
bitmap facet.
- **Fit4** (quads only): corners in facet order → (0,0), (W,0), (W,H), (0,H).
- **Explicit** (tag 0x46 after the facet): entry `(vi, u, v)` applies to the vi-th vertex in file order.
- **Planar** (default): basis U = edge idx1→idx0, V = orthogonalised edge idx1→idx2; **4 world units per texel**;
  origin = first vertex (file order), rotated so that the second lies on +U, U shifted to ≥ 0; if the extent is larger
  than the texture, scaled down uniformly; **Stretch**: stretched to W×H. Then `v = H − v`, clamped to
  [1/16, W−1/16] (16.16 fixed point).
- **Box** (MappingOn without Stretch): a common projection of every facet with the same texture, group
  (`DAT_006396ec`) and type: `FUN_00466410` creates 6 boxes per (texture, group) (`FUN_004b14a0`), `FUN_004664d0`
  (ECX = type) extends the box of the type by the facet points (`FUN_004b14c0`). Type from the text parser: "Mapping y"
  0, "x" 1, "z" 2, "y-" 3, "x-" 4, "z-" 5. Resolution `FUN_00466790` (jump table 0x466e2c): 0/3 (x,z), 1/4 (z,y),
  2/5 (x,y), u = W·(a − min)/(max − min), v = H·(b − min)/(max − min) (`FUN_00575e98` with shift 16); **u mirrored
  (W − u) for 3, 4 and 2** (not 5); then v = H − v, clamped to [1/16, size − 1/16], order of the entries reversed.
Implementation: `src/game/world_internal.h: computeUV`.

## Object radius (object +0x18)
`Ob_Load` remembers the object in `DAT_00639568`; `Ob_ReadVertices` (binary, 0x46b0ff) or `FUN_0046ae40` (text) sets per
point +0x18 = max(+0x18, `FUN_00575e72`(x, y, z)). `FUN_00575e72` = |p| from x²+y²+z² (64 bit) via the table root
`FUN_00575e24`: mantissa normalised to 13 bits (< 0x2000), even total shift, table 0x5b99f4 = ⌊√i·65536⌋ (8192
entries), result shifted by (shift/2 − 16) (to the right with rounding). OpenSARAC: `loadObject`
(`src/core/object.cpp`) computes the table by formula.

## Open
- Exact meaning of the facet variants and mapping types (0–5) → compare with the text parser `FUN_004677b0` (same
  constructors/vtables as the binary parser).
