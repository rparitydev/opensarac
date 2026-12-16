# 2 Data sources

A client loads nothing but the user's original installation. Every number in this documentation that does not come
from the data is fixed in the program (`SARAC.EXE`, version 78) and written out here. Byte-exact formats:
`docs/formats/`.

## 2.1 Access
- **Containers** `DATA.ALL`, then `DA00..DA99.ALL` (later overrides earlier); a loose file in the game directory takes
  precedence. Header: "All in one!\0", cipher type (4), flag, count N; directory (N × 0x30: path[0x28], offset, size)
  at the end of the file, encrypted as a whole (`formats/all_container.md`). 3418 files.
- **Text files** (`*$` except `OB$`/`RS$`/dialogs): encrypted with the 128-byte key at VA 0x5C2EEC:
  `out[0] = ror(w0,13) ^ len ^ 0xAAAAAAAA ^ k0`, `out[i] = (w[i−1] & k[(i−1)%32]) ^ ror(w[i],13)`; content = lines
  `u8 length + bytes` (cp1252). Lines with `;` are comments. Tool: `tools/codecs_sarac.py`.
- **Names** in binary files: `u8 n` + n bytes, `b[i] ^= n + i`.
- **Language**: the first letter of the extension is replaced (German `G`), compiled files end in `$`: `X.DLG` →
  `X.GL$`, `TEXTS.GX$`, catalogue `.GLP`.

## 2.2 Game value files
| File | Content | Chapter |
|---|---|---|
| `TRN\PLAYER.GX$` | 15 ship classes: price, cargo space, rank, speed/angle/rate values, noise, HitPointsFactor, energy/O₂, docking points, dialog names, engine points | 3.1 |
| `TRN\DEVICES.GX$` | 17 standard devices with zone weights, durability, repair rates | 4.2 |
| `TRN\SARAC00..03.GL$` (`.GLP`) | catalogue: placement in the terrain + goods/devices with price components, upgrade stages | 9.1, 11.3 |
| `CITY\RANKS.GX$` | ranks, bonuses, point values | 11.7 |
| `CITY\*.CI$` | 6 cities: position, objects, gates, teleporters, menu camera | 10.1 |
| `CITY\REMOTE.TX$` | 12 outposts | 14.1 |
| `OBJECT\REFINERY\REFINERY.TX$` | refineries | 13.1 |
| `OBJECT\ANIMALS\ANIMALS.TX$` | species and their areas | 8.1 |
| `TRN\SM_FISH.GX$` | small fish | 8.9 |
| `CABIN\SARACG.CB$`, `CABIN\*.TX$`, `CABIN\ONSCREEN.GX$` | cockpit, displays, HUD positions | 16 |
| `TEXT\TEXTS.GX$` | 677 UI texts `n :text` (the ids in this documentation) | all |
| `TRN\KLPHELP.GX$` | item descriptions (F11) | 10.5 |
| `TRN\SARAC.TRN`, `.GT$`, `.CL$`, `GRADIENT.CLZ`, `LMASK0/1.BLZ` | terrain, textures, colours, masks | 18 |
| `DLG\**\*.GL$` | 152 dialogs | 21 |
| `FONTS\*`, `RESOURCE.RS$` | fonts and font ids | 21.3 |
| `OBJECT\**\*.OB$`, `*.CLZ`, `*.BI$` | models, images, sprites | 18 |
| `SOUND\*.RAW`, `SOUND\*.MID` | sounds, music | 19 |
| `DLG\OPTIONS\GAME.KBD` | default key assignment | 17 |

## 2.3 Constants in the program (selection, see the chapters)
- Economy weights 75/75/150/75 (sell), 125/125/250/125 (buy); order list {1, 40, 1000, 25000} (11).
- Start capital 15000/20000, entry fee 10000, licences 300000/700000 (+50000) (10, 11).
- Sound table 0x5B2028 (19), command table 0x5B50C8 (17), fog curves (18.5), upgrade table (4.7), force feedback
  0x5C3A18 (17.10), sine table 0x5C7B04 (00).
- Animal distribution `srand(1)` and MSVC `rand` (8.2, 00).

The encryption key is read from the user's `SARAC.EXE` at run time; no original file is part of this repository.

## 2.4 Tools (Python, standard library only)
`tools/allx.py` (containers), `tools/export_images.py` (images), `tools/export_texts.py` (text files → `out/txt`),
`tools/obparse.py` (models), `tools/dlgparse.py` (dialogs), `tools/export_sounds.py` (WAV). With them every table of
this documentation can be checked against the data.
