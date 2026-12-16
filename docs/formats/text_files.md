# Text/script files (`*$` except `OB$`, `RS$`) — **confirmed**

OpenSARAC: `src/core/textfile.*`, `src/core/bfile.h`, cities `src/core/city.*`.

The original opens text files through `FUN_004881d0(name, …)`: first the plain-text file `name` is tried with `fopen`;
if it is missing, the name is rewritten with `FUN_004923d0` (last character of the extension → `$`, e.g.
`PLAYER.GXT` → `PLAYER.GX$`) and loaded as a `B_FILE` (`FUN_00488030` → `FUN_00487ef0` loads it completely, then
`FUN_00578370` decrypts it completely).

→ **Loose plain-text files in the game directory override the archive version** (modding/debugging).

## Encryption (`FUN_00578370(buf, len, key)`)
Same key as the container (128 bytes at VA `0x5C2EEC`, read from the user's `SARAC.EXE`). `w` = u32 LE words,
`kd` = key dwords:
```
t0 = ror(w[0],13); out[0] = t0 ^ len ^ 0xAAAAAAAA ^ kd[0]
out[i] = (w[i-1] & kd[(i-1)%32]) ^ ror(w[i],13)        (i ≥ 1; w = cipher text)
```
The remaining bytes (`len % 4`) stay unchanged. Reference: `tools/codecs_sarac.py: decrypt_bfile`.

## Content after decryption
A sequence of lines: `u8 length` + bytes (without a line break). Encoding cp1252; Japanese fields (`JapName`) in
Shift-JIS → a Japanese version existed. Export: `tools/export_texts.py out/raw out/txt` (282 files).

## File kinds (by extension)
| Extension | Example | Content |
|---|---|---|
| `CI$` | `CITY\GABRIEL.CI$` | city definition: name, position X/Z, map, objects (`.ob`) with docking/teleport points (see below) |
| `TX$` | `CITY\REMOTE.TX$`, `OBJECT\ANIMALS\ANIMALS.TX$`, `OBJECT\REFINERY\REFINERY.TX$` | outposts, animals, refineries |
| `GX$` | `TEXT\TEXTS.GX$` (677 UI texts, German in the known release, `n :text`), `TRN\PLAYER.GX$` (ship classes; e.g. `EnginesForward`/`EnginesBackward (x,y,z) (x,y,z)` → class +0xE4/+0xFC, engine bubbles `FUN_00520a20`), `TRN\KLPHELP.GX$`, `CABIN\ONSCREEN.GX$`, `CITY\RANKS.GX$` | texts and game values |
| `GL$` | `TRN\SARAC00.GL$` … (157) | object placement/resources in the terrain – columns: `catalog.md` |
| `CL$` | `TRN\SARAC.CL$`, `Z\0xx.CL$` (91) | colour tables "r, g, b" |
| `GT$` | `TRN\SARAC.GT$` | list of terrain textures (`TRN\HICOLOR\SAND1` …) |
| `BI$` | `OBJECT\BLOOD\BLOOD.BI$` | animation/particle frame lists (`sprites.md`) |
| `CB$` | `CABIN\SARACG.CB$` | cockpit configuration |
| `OT$`, `LT$` | `TRN\SARAC.OT$` | empty |
| `RS$` | `RESOURCE.RS$` | binary resource script (fonts, `fonts.md`) |

## City definition `CITY\*.CI$` — placement **confirmed** (parser `FUN_004212a0`, object `FUN_004202c0`)
- `X`, `Z`: cell coordinate of the city **corner**; world: `x = (X-512)*4096`, `z = (512-Z)*4096`. `DX`/`DZ`: extent in
  cells (`<<12`). The BETON ground texture (index 10) covers exactly this area (+ teleporters).
- `Object <file.ob> <flag> <a> <b> (<dx>, <dz>) [Docking (x,y,z)] [Teleport (x,y,z)…] [Moving …]`: position = corner +
  (a·100, b·100) world units (+z = smaller rows), direction (dx,dz)/1024, stored as the matrix `(dx,0,dz / dz,0,-dx)`;
  world object (`FUN_00421220` → `Ob_Load`) front = (dx,0,dz), side = (dz,0,−dx) → local (x, z) ↦
  (dz·x + dx·z, −dx·x + dz·z) (**confirmed**, A11); height = terrain. At most 64 objects ("nObjects>%d").
- **Docking** (confirmed, `FUN_004bffc0` every frame while playing): per city a bounding-box test (`FUN_00421cb0`), then
  per docking object (`FUN_00420400`, vtable `0x58fb34` +0xC = `FUN_00420e20`) and **every gate** of the
  `Docking (..) (..)` list: `|position − gate| < player+0xC8 + 800` (player+0xC8 = `DockingCoord.z` from `PLAYER.GXT`,
  Barracuda 805 → 1605 = 16 m) **and** `dot(−gate normal, view direction) > 0x80000` (both ·1024 → cos > 0.5, ≤ 60°;
  `FUN_00420d20`, normal from a facet of the building model). **No speed limit.** Then the locks (war: texts 111/112,
  `FUN_004c3760`/`FUN_004bfc60`), docking animation `FUN_00420630` → state machine `FUN_004bb610` (player+0x220),
  completion `FUN_00534950` → `FUN_00472530` → city (`FUN_00471e40`; a foreign city with ≥ 10000 credits →
  `ASK2PAY.DLG` entry fee, `docs/gameplay/11_economy_points.md`). **Every** object with a `Docking` list can be docked
  at, whatever its flag (A196).
  **Gates** = facets with tag 0x1C "StoreFacet" (model +0xD4, k-th list element ↔ k-th docking point; the list is
  prepended, so the k-th StoreFacet from the back), all FlickBitmap 0x26 with 11 frames `object\door\d00..d10`
  (closed → open). Normal `FUN_00420d20` = (p2−p1)×(p0−p1) of the facet points. At rest: frame 0 (`FUN_00420550`,
  +0x64 = 0x80000001).
  **Docking run** (`FUN_00420630` with the player): target = gate centre + normal·(DockingCoord.z − 400), y − 100; step
  = distance·20/2500 per 20-ms tick (`FUN_004b66a0`, `DAT_006439c0` = 1), the direction turns towards the gate; the gate
  opens (`FUN_005349f0`: from frame 0, 200 ms per frame). Last frame reached (`FUN_004495e0` in `FUN_00534aa0`, after
  2000 ms) → `DAT_006439c0` = 2, the gate stays open → city (`FUN_00472530`).
  **Casting off** (`FUN_004c0ad0` PlaceToDockingGate → `FUN_00420630(.., 0)`): gate centre + normal·(DockingCoord.z +
  1300), looking along the normal; the gate closes backwards from the last frame.
  OpenSARAC: implemented like this; the normal is oriented outwards, the turn is linear (A129).
- `MenuOrg`/`MenuDir`: camera position/direction for the city background `DLG\city` in the menu.

## Cities (`FUN_00474b00`)
Always six cities, pointers in `DAT_00639700[0..5]` (constructor `FUN_004212a0`, 0x198 bytes): `city\passage`,
`city\gabriel`, `city\janus`, `city\demeter`, `city\pirate`, `city\pirate2`. PIRATE: cell 782/85, 10×10, 56 objects;
PIRATE2: 1008/919, 10×10, 40 objects. OpenSARAC loads all six (world index 0 Gabriel, 1 Janus, 2 Demeter, 3 Passage,
4 Pirate, 5 Pirate2; A159). Name: "_" → " " from the second character on; both pirate cities are called "Pirate City".

## Open
- The grammar of the single file kinds is documented with their users (`catalog.md`, `sprites.md`, the gameplay
  chapters).
