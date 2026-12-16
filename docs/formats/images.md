# Image formats

OpenSARAC: `src/core/image.*`; reference tool `tools/codecs_sarac.py`.

Pixel format of the game: **RGB565 little-endian** (16 bit, `DAT_005c4620 == 2` = bytes per pixel). If the graphics card
reports 555, the original converts every pixel after loading (`FUN_0045c510`). Generic image loader:
`FUN_00492f70(&w, &h, …)` — chooses by extension (2nd + 3rd character after the `.`).

## CCC — uncompressed — **confirmed**
`u16 w, u16 h, u16 pixel[w*h]`. Full-screen backgrounds 640×480 (e.g. `DLG\PODLO.CCC`, `DLG\CITY.CCC`,
`DLG\TUTOR.CCC`, `map%i.ccc`), but also small textures (4×4 in `OBJECT\CARGO\…`).

## CLZ / BLZ — LZW16 — **confirmed**
`u16 w, u16 h`, then an LZW stream (`FUN_004925e0` → `FUN_0056d2b0`), output `w*h*bpp` bytes.
- `CLZ`: bpp = 2 (RGB565). `BLZ`: bpp = 1 (8 bit, e.g. masks `TRN\LMASK0.BLZ` 320×240).
- LZW: fixed **16-bit LE codes** (no bit packing). 0–255 literals, `0x101` = end of block → reset the dictionary; if
  another `0x101` follows directly, the stream ends. New codes from `0x102`, growing up to `0x3FFF` (no growth after
  that). Standard KwKwK case. The loader appends `01 01`.
- Reference: `tools/codecs_sarac.py: lzw16_decode, decode_clz`.

## RLE — 8-bit masks — **implemented** (`core/image decodeRLE`, all 31 files)
`u16 w, u16 h, u8 kind` (`FUN_00492450`), output 8 bit (masks, e.g. `CABIN\DAMAGE_M.RLE`, `DLG\…\MASK_C.RLE`):
- Kind 0: pairs `(count, value)`.
- Kind 1: two values `p0, p1`, then per byte `count = b & 0x7F`, value `p[b >> 7]`.
- Kind 2: `n` (≤ 16) values, then per 3 bytes `(count1, index, count2)`: count1 × `p[index & 15]`,
  count2 × `p[index >> 4]`.
The rest up to w·h is filled with 0.

## PLT — palette `GLOBAL.PLT` (770 bytes) — 8-bit display only, **not needed**
`u8 first, u8 last` index, then (last − first + 1) × RGB (`FUN_00493b50`). Loaded only when `DAT_005c4620 == 1`
(1 byte per pixel); `SARAC.EXE` runs with 2 bytes per pixel (RGB565), so the palette plays no role.

## CBB — window strips of the cabin (`CABIN\SARAC_3.CBB`) — drawing optimisation, **not needed**
`FUN_0040c580` (`"%s%i.cbb"`): `i16 count, u16 bytes` (≤ 24000), then strips `(u32 pixel offset, u32 length)` of the
cabin image after `DAT_005e090c` ("strips"). They describe which row pieces of the cabin are drawn opaquely; OpenSARAC
draws the cabin image with colour key 0 (same visible result).

## FL2 — animated dialog titles — **confirmed, implemented** (`core/image decodeFlick/FlickPlayer`)
18 files (`DLG\CARGO\CARGO`, `$$$$`, `DLG\NAVIG\AUTOPIL`, `DORMANT`, `CAMERA`, `TELEP`, `DLG\CHAT\CHANNEL/PEOPLE/RADIO`),
each with an RGB555 twin `…5.FL2` (`FUN_0044d4e0`, only for a 15-bit display `DAT_006350d8`). Python:
`tools/codecs_sarac.py decode_fl2`.
- **Header** 128 bytes as in Autodesk FLC (`FUN_0044df20`): `+4` u16 0xAF12, `+6` frames (21 or 26), `+8` width,
  `+0xA` height (84×71 or 80×70), `+0xC` depth 16, `+0x50` u32 first frame (0 → 0x80). `+0` (size) and `+0x10` (speed)
  unused.
- **Frame**: u32 size, u16 0xF1FA, 10 bytes; then chunks (u32 size, u16 type) up to the end of the frame (the chunk
  count is not read). `FUN_0044e1d0` knows the 8-bit types 7/0xC/0xF/0x10 (not used by the files) and **0xAA**
  (`FUN_0044e670`, 16 bit): u16 subtype
  - `0xF` whole frame: per row up to the width: `s16 n`; n ≤ 0 → −n pixels follow, n > 0 → next pixel n times;
  - `7` delta: u16 first row, u16 end row (exclusive); per row a sequence: `0x7FFF x` sets the column (**not** reset on
    a row change), `0` ends the row, n < 0 → −n pixels, n > 0 → next pixel n times;
  - other subtypes are skipped (every frame starts with an 8-byte chunk of subtype 0xAA).
  The canvas (w·h RGB565) persists between frames.
- **Playback** (`FUN_0044e0a0`, object 0x34 bytes): `+0x1C` frame counter, `+0x18` read position, `+0x24` position of
  frame 2. After the last frame: loop mode `+0x20` = 1 → continue with frame 2 from `+0x24` (frame N equals frame 1 in
  the 26-frame files), otherwise frame 1 again.
- **Dialog element `l`** (`FUN_00430d20`: name, x, y, ms per frame = 100, 0; loop mode): `Dialog_Draw` (`FUN_004334d0`)
  advances every element once (`FUN_00430da0(30000)`), `Dialog_Run` (`FUN_00434760`) adds the frame time and advances
  at ≥ 100 ms (then resets the counter). Each step copies the canvas opaquely to the **screen** position (x, y)
  (`FUN_0045de00` → `FUN_00577517`, `rep movsw` per row). Positions: AUTOPILO/AUPIL_CM/GO_DORM/PHOTO/PHOTOREF/TELEPORT
  (535, 8), CARGO_*/CARGO24/TRANSF_*/GMONEY (540, 16).

## Brightening when loading 3D textures — **confirmed, implemented**
Image manager `FUN_00493b50`, 16-bit mode only (`DAT_005c4620` = 2), asm 0x493e02..0x493ff3:
- Name starts with `TRN\HICOLOR` (`FUN_0057b010`, 11 characters): **every** pixel per channel (8 bit:
  `FUN_0045c4b0/c0/d0`) + 0x3C, at most 0xFF, back to RGB565 (`FUN_0045c450`).
- Name starts with `OBJECT` and contains none of `EXPL`, `CLOUD`, `BLOOD`, `BUBBLES`, `\LIGHTS\`, `ICO`: every pixel
  ≠ 0 likewise (0 remains the transparency key).
- UI images (DLG, CABIN, …) stay unchanged. Effect: ground and buildings about 1.4× brighter.

## Transparency — **confirmed**
`FUN_004942b0` (image +0x28): if the image contains at least one pixel 0 (16 bit: `FUN_005763fc`, 8 bit: `memchr`), it
is drawn with the keyed routines (`FUN_00573192`/`FUN_0057324e`: `or ax, ax; je` → texel 0 skipped), otherwise
opaquely (`FUN_00573054`/`FUN_005730f7`). Chosen in `FUN_00446e10` via +0x28. OpenSARAC: `Image::keyed`; the rasterizer
skips 0 texels without writing Z.
