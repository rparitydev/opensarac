# 6 Cargo bay: shapes, finding room, dragging, rotating, stowing

OpenSARAC: `src/game/cargo.*`.

## 6.1 Shapes per state
Every device has up to three states (each with width w, height h, slot mask):
- state 0 = `w × h` in the cargo bay (mask 1, symbol `*_h`),
- state 1 = `h × w` (only if w ≠ h, symbol `*_v`),
- state 2 = installed (installation mask, symbol `*_a`). For armour/tanks/ducts 1×1 (not rotatable), for bay devices
  (launchers etc.) `w × h` – rotating them leads to state 1 (uninstalled).
Symbols: 16 px per cell.

| Device | w × h | Installation mask | Initial state |
|---|---|---|---|
| magazines light/shock/harpoon/mines/net | 1 × 1 | – | 0 |
| heavy magazine | 2 × 1 | – | 0 |
| launchers light/shock/harpoon/mines (3 kinds)/net | 2 × 1 | 0x10 | 2 |
| heavy launcher, Anno Domini, anti-artefact weapon | 3 × 1 | 0x10 | 2 (anti-artefact 1) |
| torpedo tower | 3 × 2 | 0x10 | 0 |
| sonic resonator | 2 × 1 | 0x10 | 1 |
| burst emitter, artefacts, refinery/control boxes | 1 × 1 | 0x10 | 0 |
| armour plates | 2 × 2 | 2 | 2 |
| oxygen large/small | 2 × 1 / 1 × 1 | 8 | 2 |
| energy large/small | 2 × 1 / 1 × 1 | 4 | 2 |
| ducts | 1 × 1 | 0x100 | 2 |
| goods | from the catalogue line (e.g. meat 2×1) | – | 0 |

With installation mask 0x10 only the anchor cell must carry the mask; the other cells must be free.

## 6.2 Slot table of the bays
Field code `[0] = 30 + column·rows + row` (rows = 4, type 2: 6). Bay 0 = column 0 at the bottom, the bays run upwards
column by column. `[3]` = next column (+x on screen), `[4]` = next row (+y), `[2]`/`[5]` the opposite directions.
Weapon bay i = 1..4 = slot `base − 1 + i` (base 30, type 2: 31) = bays 0..3 (column 0, flag 0x10).

## 6.3 Is there room? (`TestFreeSpace`, `FUN_0040f2f0`)
From the anchor `w` steps via `[3]`, per column `h` steps via `[4]`; every cell must exist, carry the mask and be free.
Free = empty on the device's level or the device itself; with a cell selection set (purchase) the selected cell counts
as occupied.

## 6.4 Finding room (`FindFreeSpace`, `FUN_0040f5a0`)
Input: start cell, device, state, grip offset (dx, dy).
- Part 1: `col = start`; for `w − dx` columns: per column `h − dy` cells backwards via `[5]` from `col`, then `dy`
  cells forwards via `[4]` from `[4](col)`; then `col = [2](col)`.
- Part 2 (only dx > 0): from `[3](start)` dx columns forwards.
- Every candidate cell: apply the grip offset, TestFreeSpace. Start cell −1 → no success.

## 6.5 Placing (`FUN_0040fa70`; purchase, refinery, dropping)
1. Exactly at the cell in the current state, then in states of the same shape.
2. FindFreeSpace around the cell: current state, states of the same shape, all others.
No search elsewhere. Buying in the goods store: check the credits (text 235); cell = the last clicked empty cell;
without room around it 230 "You have to make room for this item". The purchase ends the selection of the cell.

## 6.6 Putting back and rotating (global search)
- Putting back: the old place, then FindFreeSpace per cell, then the other states.
- Rotating (button 227): target state = the first state with the swapped shape; an object on board (selection mode 1)
  needs room at the own cells, then anywhere; otherwise text 231 "You have to make room in your cargo bay". A new good
  from the store's list (mode 3) only changes its state.

## 6.7 Drag and drop (mouse)
- Grip offset: dx = column(grip) − column(anchor), dy = row(anchor) − row(grip).
- Target empty or the same device → place (6.5) with the offset; another device → **reload** (launcher + matching
  magazine, chapter 7), otherwise **swap**: take both out, put the target exactly on the anchor of the dragged device
  (first fitting state 0/1/2 with its current shape) and the dragged one on the anchor of the target; otherwise both go
  back. Without room nothing happens.

## 6.8 Selection
Shift-click selects every compatible goods container (same type, same "packed" state), otherwise only the clicked item.
Selection modes: 1 = one item, 2 = all of the same kind, 3 = an entry of a refinery list.

## 6.9 Stowing caught objects (`FUN_00410310`)
1. If the object fits into an existing container of the same kind (fill + amount ≤ capacity), they are merged.
2. Cell order per cargo type:
   - launchers, artefacts, Anno Domini, resonator, emitter, anti-artefact weapon, boxes, torpedo tower: 1, 2, …, N−1, 0.
   - otherwise (goods, containers, magazines, armour, tanks, ducts, kingpin, scanner, decoder, beacon): 1..29, then the
     bay columns from the last to the first (ascending within a column), finally 0.
3. First the installed state at every empty place of the order, then place by place every other state.
4. No room → message 203 "No room" / 204 "in the cargo bay" (3000 ms).

## 6.10 Shipyard purchase (converting the cargo bay)
Take everything out, set the new type; insert level-0 objects in slot order around the converted slot `[6 + target
type]` – one failure restores everything (the purchase fails, texts 349/350). Then level 1 likewise; failures go
through putting back (6.6).
