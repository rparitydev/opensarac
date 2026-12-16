# Terrain `TRN\SARAC.TRN` (or `trn\saracc` in combat modes)

OpenSARAC: `src/core/terrain.*`.

Size 4 194 314 bytes = 10-byte header + 1024 × 1024 cells × 4 bytes. Loader: `FUN_00539760` (name + `.trn`, error
"Can't open terrain file %s"); the name is chosen in `State_Intro` (`trn\saracc` if game mode & 0x80, otherwise
`trn\sarac`).

## Header (u16) — **confirmed**
| Field | Value | Meaning (code) |
|---|---|---|
| 0 | 16 | **GridStep**; internally `<< 8` = 4096 (must be a power of two: "GridStep not the power of 2") |
| 1 | 2048 | **HeightStep** (power of two; "HeightStep not the power of 2"); **sea level** terrain+0x5C = HeightStep << 8 = 524 288 (just above the maximum height 4095·128 = 524 160) |
| 2 | 1024 | width W |
| 3 | 1024 | depth D |
| 4 | 8 | optional (only if the file size = W·D·4 + 10), default 7 — meaning open |

## Coordinates — **confirmed** (`FUN_00540760`, height query `FUN_0053ce30` = vtable+0x6C)
`cx = ((x >> 12) + W/2) & (W-1)`, `cz = ((D/2 - (z >> 12) - 1)) & (D-1)`:
cell = 4096 world units, **origin in the centre of the map**, the row index grows with **decreasing z**, the map
repeats (masking) at the edges.

## Cell (u32 little-endian = u16 a, u16 b)
| Bits | Content | Status |
|---|---|---|
| `a & 0x0FFF` | raw height 0..4095; **world value = raw << 7 = raw × 128** | **confirmed**: the 12-bit class `FUN_00543f70` (vtable 0x595CE8, getter `FUN_00550110`) sets shift = log2(HeightStep) − 4 = 7 (the base class 0x595B68 only uses `& 0xFF << 11`) |
| `a >> 12` | ground texture 0..11 → `TRN\SARAC.GT$` (12 entries: MASK, SAND1, SAND2, FLOWER, SILT2, KELP, GROUND1, GROUND2, STONES, ROCK, BETON, SILT1) | fits exactly; it is also the zone of the resource placement (`catalog.md`) |
| `b` | object/vegetation class; 32 = nothing (91 %), 34–43 | **open**; bits 4–5 = cell type ((cell word >> 20) & 3, `FUN_005500d0`): 2 everywhere in the map; type 3 (local height patch) only via `TERRAIN_OBJECT`s from `TRN\SARAC.OT$` – empty |

Bit fields in the cell dword (vtable setters): bits 8–13, 14–15, 16–17, 18–31 (= `b >> 2`: area/object code,
`FUN_0053def0`). In `FUN_00546c30` (rendering) `& 0xFFF` also enters a brightness formula (`light/2 - 0x800 + raw`).

## Further terrain files
- `TRN\SARAC.GT$` (text): texture list (256×256 CLZ). The loader then reads a second list (`DAT_005dc734`).
- `TRN\SARAC.CL$` + `Z\0xx.CL$` (text): colour tables "r, g, b": `SARAC.CL$` = ground colours without textures (see
  below); `Z\0xx.CL$` is not evaluated (it is not the fog – that is fixed in the code). `TRN\GRADIENT.CLZ` (100×500).
- `TRN\SARAC0x.GL$`, `SARACC00.GL$` (text, loader `FUN_00544520`): object/resource lists with the types `Vegetable`,
  `Mineral`, `Metal`, `MetStone`, …; language suffix `00.klp`/`jlp`/`glp` (`catalog.md`).
- `TRN\LMASK0/1.BLZ` (8 bit 320×240): headlight masks (`FUN_0044f330`, `docs/gameplay/18_world_rendering.md`).

## Height query (`FUN_0053ce30`)
`TERRAIN2` (vtable 0x595ce8) +0x6C = `FUN_00549ec0` → `FUN_00549bc0` (confirmed from the asm): corners A = (x0, z top),
B = (x0+S, z top), C = (x0, z bottom), D = (x0+S, z bottom) via the getter vtable +0x54. While level L (8, 4, 2) > 1,
|A − B − C + D| > cell · L / 32 and `DAT_005dc5c8` ≠ 0 (start 1, Ctrl Alt F3 without the debug flag): split the cell
into quarters; the quarter containing the point keeps its corner, edge centres = half sums, centre = quarter sum
(integer, rounded towards 0). Then the triangle: S − dt > dx (dt = distance to the top edge) →
A + (C − A)·dt/S + (B − A)·dx/S, otherwise D + (B − D)·(S − dt)/S + (C − D)·(S − dx)/S, products `FUN_00575f34` =
(a·b) >> log2(S). So the diagonal runs (x+S, z top)–(x, z bottom). Normal `FUN_0054a040`: the same triangle without
quartering, (A − B, S, C − A) or (C − D, S, D − B), normalised to 1024.
Cells of type 3 (object areas) use a local 64×64 height patch with a 2048-unit grid and heights directly in world units
(`FUN_00540e20` GetHeight, `FUN_00540f70` GetNormal).

## Ground colours `TRN\SARAC.CLR` (`.CL$`)
Text (`FUN_00488320(1)`: ";" comments, blank lines skipped), one line "R, G, B" per texture of the `.GT$` (strtok
" ,()\r\n\t", atoi), `FUN_00543f70` → table +0xCCE as RGB565 `(R & 0xF8) << 8 | (G & 0xFC) << 3 | B >> 3`
(`FUN_0045c450`). Used without ground textures (`FUN_00546c30` case 2).
