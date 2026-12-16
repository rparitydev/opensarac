# Fonts `FONTS\*` — **confirmed** (glyph images rendered)

OpenSARAC: `src/core/font.*`. Font manager of the original: type chosen by extension in `FUN_00488d10`
(`Fnt_Define`): `fnp`, `tfp`, `fnc`, `fn2`, `fa2`, `faa`, `fnt` (+ Windows fonts via `CreateFontIndirectA` for IME
input).

## Proportional font (`FUN_0048a0c0`: fnp, fn2, fa2, faa)
```
i16 n          # number of characters (224 = 0x20..0xFF, cp1252)
i16 height
i16 width[n]
glyph[n]       # width*height*bpp bytes each, row by row, back to back
```
bpp by extension: last character `2` → 2 (RGB565, coloured glyph, 0 = transparent); additionally a second-to-last
character `a` (fa2) → 3 (RGB565 + alpha, **unconfirmed**, no such file); otherwise 1.
- `FNP`: 8-bit mask (≠0 = set). `FAA`: 8-bit alpha/antialiasing.
- Character `c` → glyph `c - 0x20`. 8–26 trailing bytes at the end of the file are **unexplained**.

## "True proportional" (`FUN_0048b060`: tfp?)
As above, but `width[n]` is followed by a second `i16[n]` (kerning/offset **unconfirmed**). `FNT_XX09.FNP` only fits
this layout by size (despite the .FNP extension) – **open**.

## Files
ALIENFT.FN2 (61 characters, h15), ARIAL13.FN2 (h13), ARIAL21S.FN2 (h21), FNT_XX08.FNP (h8), FNT_XX09.FNP (h9),
FONT_X12.FNP (h12), FT.FAA (h21), SARAC8A.FAA (h8).

## Drawing (confirmed)
Extensions in `Fnt_Define`: `fnp` → `Fnt_LoadProportional`, `tfp` → `Fnt_LoadTrueProportional` (glyph byte ≠ 0 →
text colour, `FUN_0048a290`), `fnc`/`fn2` → `FUN_0048a7b0`, `fa2` → `FUN_0048b3b0`, `faa` → `FUN_0048b800`, `fnt` →
`FUN_0048b340`, `win`/… → Windows fonts. FN2: pixels are converted with `FUN_0045c510`; a histogram of the colours ≠ 0
(`FUN_0048aa50`, at most 256, first maximum `FUN_0048abc0`) gives the key colour +0x2C; `FUN_0048ad20` draws the key
colour in the text colour when +0x30 = 1, every other colour as it is, 0 = background/transparent.

## Font ids (`RESOURCE.RS$`)

`RESOURCE.RS$` (310 bytes) is a binary resource script that `FUN_00426480` runs at start-up (`FUN_004267c0`): one
command byte per entry; the file is not encrypted, names are XOR-encoded (`BFile_GetName`: length byte, characters
XOR (length + i)).
- `'S'` id byte + name → `Fnt_Define` (`FUN_00488d10`, EDX = id, class by extension), selected with `Fnt_Select`
  (`FUN_00488fa0`, ECX = id → `DAT_0063a2c8`).
- `'R'` name → preloaded image (`cloud.bi`, `expl.bi`, `blood.bi`); then `'T'` (screen saver), `'P 640 960'` (buffer).

| Id | File |
|---|---|
| 1 | FONTS\font_x12.fnp |
| 2 | FONTS\fnt_xx09.fnp (HUD at 640×480) |
| 3 | FONTS\fnt_xx08.fnp (HUD from 680 lines; Socrates displays in Japanese) |
| 4 | FONTS\sarac8a.faa (Socrates info/harvest/status, sonar, messages) |
| 5 | FONTS\alienft.fn2 (`DAT_005a590c`, alien line) |
| 13 | FONTS\arial13.fn2 (city labels, `DAT_005c9b18`) |
| 21 | FONTS\arial21s.fn2 |
| 22 | FONTS\ft.faa |

OpenSARAC: `parseResourceFonts` / `Ui::fontId` (`src/game/ui.cpp`), self-test "resource fonts".
