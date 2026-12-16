# `.ALL` containers ("All in one!") — **confirmed**

OpenSARAC: `src/core/vfs.*`, `src/core/crypto.*`; reference tool `tools/allx.py`. Original `SARAC.EXE`: `FUN_00485fd0` (VFS init),
`FUN_00486570` (open container), `FUN_005783e6` (cipher type 4), `FUN_0057832a` (cipher type 3), `FUN_00486e00` (open
file), `FUN_00487060` (read).

## Layout

| Offset | Type | Content |
|---|---|---|
| 0 | char[12] | `"All in one!\0"` |
| 12 | u8 | cipher type (3 or 4; every known file: **4**) |
| 13 | u8 | "encrypted" flag (0 → the original shows the error "Do You remember that all files…") |
| 14 | i16 | number of entries `N` |
| 16 | … | file data (raw, not encrypted at container level) |
| EOF − N·0x30 | Entry[N] | directory, encrypted **as a whole** (length N·0x30) |

Entry (0x30 bytes, after decryption):

| Offset | Type | Content |
|---|---|---|
| 0x00 | char[0x28] | path, NUL-terminated, backslashes, e.g. `DLG\BUYSELL\BS24G.CLZ` |
| 0x28 | u32 | offset in the container |
| 0x2C | u32 | size |

## Virtual file system / load order
1. `data.all` is loaded first, then `da00.all` … `da99.all` (the name is made by replacing the two characters before
   the `.`). **Later containers override entries of the same name** (patches). Present in the known release: DA01
   (1 entry), DA02 (108), DA91 (199). Merged: 3418 files.
2. When a file is opened (`FUN_00486e00`), **a real file in the game directory is tried first** (`_open`), only then
   the archive. Names compare case-insensitively (`_strcmpi`). Loose files can therefore override archive files
   (mods, debugging).

## Cipher type 4 (`FUN_005783e6(buf, len, key)`)
Key: 128 bytes in `SARAC.EXE` at VA `0x5C2EEC` (.data; file offset 0x1BDEEC). OpenSARAC reads it from the user's own
`SARAC.EXE` at run time; it is not part of this repository.

Phase 1 (only if `len ≥ 0x40`): byte swaps from back to front
```
i = len-0x21; ki = i & 0x7F
repeat len-0x20 times:
    j = i + (key[ki] & 0x1F) + 1;  swap(buf[i], buf[j])
    ki = (ki == 0) ? 0x7F : ki-1;  i--
```
Phase 2: chained dword transform (`kd` = key as 32 u32 LE, `sw` = swap of the two low-order bytes, `ror`/`rol` on
32 bits):
```
t0 = ror(sw(w[0]), 13); w[0] = t0 ^ len ^ 0xAAAAAAAA ^ kd[0]
for i in 1..len/4-1:  w[i] = (raw[i-1] & kd[(i-1) % 32]) ^ ror(sw(raw[i]), 13)
```
(`raw` = the words before the phase-2 transform; the remaining `len%4` bytes stay unchanged.)

## Cipher type 3 (`FUN_0057832a`) — **unconfirmed**
XOR with `0x74180969` and a rotate per dword; not used by any known container.

## File types (count in DATA.ALL)
CLZ 2501, OB$ 368, CL$ 91, BLZ 86, CCC 45, RLE 31, RAW 26, FL2 18, TX$ 9, BI$ 7, CI$ 6, FNP 3, FN2 3, FAA 2, one each
of TRN, RS$, PLT, OT$, LT$, KBD, GT$, CBB. Details: the other files in `docs/formats/`.
