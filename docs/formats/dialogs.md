# Dialogs `*.DLG` → compiled `*.?L$` — structure **confirmed** (152/152 files parsed exactly)

OpenSARAC: `src/core/dialog.*`; reference tool `tools/dlgparse.py` (`dump` with trace, `check`). Original: tag loop
`FUN_00432780`, common widget header `FUN_004333a0`, widget constructors (binary branch = `param_7 == 0`; the text
branch parses the plain-text .DLG with `strtok`).

## File names / language
The code asks for e.g. `DLG\LOGIN\ENTER.DLG`. The language edition replaces the **first letter of the extension**
(German `G`: `DLG`→`GLG`, `TXT`→`GXT`; Japanese `J`; English keeps the name); compiled files end in `$`:
`ENTER.GL$` (German), `ENTER.DL$` (English). A sub-dialog without a variant of the edition falls back to the English
name. Editions and their detection: `docs/gameplay/01_game_flow.md` (1.1).
Dialog `$` files are **not** encrypted as a whole (like OB$); strings are `name`-encoded (`u8 n`, `b[i] ^= n+i`). The
file ends with tag `0x00` and one more `0x00`.

## Tags
Common header **H** = 5× i16: `id, x, y, w, h` (−1 = automatic/centred; coordinates relative to the dialog). Types:
b=u8, h=i16, d=i32, s=name, N=u8 counter for the following list.

| Tag | Constructor | Payload after H | Meaning (field semantics partly **unconfirmed**) |
|---|---|---|---|
| `Z` | – | (H only) | dialog: id, x, y, w, h (640×480 = full screen) |
| `[` | – | s, b, b | background image (e.g. `DLG\podlo` → `.CCC`/`.CLZ`), 2 flags (see below) |
| `\` | – | s, h | second image + value |
| `]` | – | h | field +0x50 |
| `_` | – | h | timeout (×1000 ms) |
| `^` | – | s | region mask (see below) |
| `` ` `` `|` | – | – | flags |
| `o` | – | b | |
| `l` | `FUN_00430d20` | s, h, h, h, h (without H) | animated title (`.fl2`): name, screen x, y, ms per frame (100), 0 – see `images.md` FL2 |
| `X` | `FUN_0056bb60` | h, h, then h b s s d d b×10 s | window/sub-dialog **provisional** |
| `Y` | `FUN_0056c690` | b b b b h | **provisional** |
| `a` | `FUN_0055c1a0` | – | basic button (graphic from the dialog image table by id) |
| `b`,`c` | `FUN_0055c6e0`/`FUN_0055d1d0` | b s b h h h b b | graphic button with image name |
| `d`,`s`,`t` | `FUN_0055d490` (+`56a620`/`56acd0`) | N b×10 h b, N×s | **text button** (captions, colour r,g,b in bytes 5–7, font id for `Fnt_Select`) |
| `e` | `FUN_0055e6c0` | b b b h h N, N×s | text lines |
| `f` | `FUN_0055ef30` | b h h h h h b×5 h s s s | scroll bar (3 image names) |
| `g`,`h` | `FUN_005604c0`/`FUN_00561180` | b×11 s | **text label** (b0 = maximum length +0x144 (input `h`), b1..3 = R,G,B, b4..6 = background (+0x14B..+0x14D → +0x158, field fill, 0 = none), b7..9 = frame colour (+0x14E..+0x150, 1-px frame), b10 = font id +0x168 → `Fnt_Select`; drawing `FUN_00560e00`) |
| `{`,`}` | `FUN_00561d50` | b×11 s | input field (IME) based on the label |
| `i` | `FUN_005632d0` | b×12, h nLines, b scroll, b b N N×h h h h, [scroll bar `f` if scroll], nLines×s | **text box** (multi-line) |
| `j` | `FUN_005671c0` | h h h, `g` body, h h, `b` body, h, `i` body | combo box (label + button + list) |
| `k` | `FUN_00567c40` | b×7 | |
| `m` | `FUN_005684d0` | – | |
| `n` | `FUN_0055c3f0` | s | image |
| `p` | `FUN_005687f0` | N b×6 h b b b h b b b h h h, N×s | TEXT_FONTS_BUTTON (colours from 3 bytes depending on colour depth) |
| `q` | `FUN_00569800` | b×5 | |
| `r` | `FUN_00569ac0` | b s b b h h b h | |
| `z` | `FUN_0056b300` | h b h h b b b s s | (b b b = colour RGB, `FUN_0056b8a0`) |

Colour triples are converted to a palette index/RGB565/RGB888 depending on `DAT_005c5a70` (colour depth 1/2/3).

## Example `DLG\LOGIN\SEL_CITY.GL$` (city selection)
`Z` 640×480 · `[` DLG\podlo · `g` "CHOOSE CITY" · 4× `d` Passage/Gabriel/Janus/Demeter · `d` Ok · `i` explanations.

## Region masks and graphic buttons — **confirmed**
- Tag `^ <name>`: 8-bit mask 640×480 (`.RLE`), **pixel value = widget id**. `a` buttons have no geometry of their own
  and are hit through their mask region (bounding box via table `DAT_00620088`, `FUN_0055bdc0`).
- Highlight: a variant of the background with the suffix `P` (e.g. `BSPODL` → `BSPODLP`) inside the region.
- Graphic buttons `b`/`c`: image name + `1D` (normal) / `1P` (pressed/active only, no hover image, `FUN_0055d0e0`),
  e.g. `DLG\BUYSELL\BUY1D.CLZ`; position −1 = top left corner of the mask region.
- Run-time placeholders in texts: `Message<n>`, `Msage<n>`, `???? Credits`, `[st_…]`.
- City screen `DLG\CITY\SEL_DEP.DLG`: the background `DLG\CITY` and the mask `DLG\CITYR` do **not** exist in the
  archive; they are rendered from the 3D city (camera `MenuOrg`×100, y relative to the ground **derived**, direction
  `MenuDir`); mask = `flag` of the city objects. Mapping (`FUN_004c8a30`): 1–10 docking lock/leave, 11–20 goods
  store, 21–30 agents' meeting point, 31–40 dry dock, 41–50 shipyard; 80 "Leave game".

## Background `[` – bytes after the name (`Dlg_ParseTags` 0x432780)
Byte 1 → dialog +0x5C = background mode when drawing (`FUN_004334d0`): 0 image, 1 `FUN_004337d0`, 10–0x14
`FUN_00433c80`, 0x1E (8 bit), 0x28 = the handler draws into the buffer through its callback (+0x68)
(`DAT_006200a0` = 1, `FUN_00434330`). Byte 2 → +0x74 = morph transition (`FUN_0049aeb0`), mode 0 only.
Used: (40, 0) in 68 dialogs (departments, refinery), (0, 0) in 21.
