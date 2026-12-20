# Goods catalogue — KLP lists `TRN\SARAC0x.?LP` (German `.GLP`, compiled `.GL$`)

OpenSARAC: `src/core/catalog.*`, shop logic `src/game/shop.*`.

The same files are read twice:
1. **Placement** in the terrain (`Trn_LoadObjectLists` `FUN_00544520`):
   `<id> <placement type> <file.ob> <category> <8 numbers> (cx cz)…`
   Placement types: Face, Plane, Object, BigObject, FloatingMine, CrawlingPlane, …;
   categories (class +0x30): 1 Vegetable, 2 Mineral, 3 Metal, 4 MetStone, 5 Meat, 6 Tool, 7 Crawling, 8 SmallFish,
   9 RefinedMaterial, 10 RefinedFood, 0 otherwise (Useless). The tractor beam catches 1, 2, 4–10 (`FUN_00537e60`);
   Metal 20–26 are ground plates (`Plane`) without a goods line above the ore deposits, the ore stones themselves are
   MetStone 50–56.
2. **Goods/equipment** (`FUN_004116c0`, error message "Uncorrect format of file KLP"): the following line of each entry.

## Raw materials (`FUN_0042e0b0` → `FUN_0042d6b0` → `FUN_0042a080`)
`<name> <q> <p1> <p2> <p3> <p4> [w h]` (`~` in the name = space).
Base object: capacity `300·w·h` (field +0xA8), fill level +0xAC; stored are `p_i·3·w·h` (the getters
`FUN_0042d860…d950` divide by 3·w·h again). `q` (usually 100) → field +0xC0; the Socrates info shows the weight of
animals as placement record +0x10 (4th number of the header line) · q, of swarms as +0xC0 · amount (`FUN_004407c0`).

## Equipment (`Tool`)
`<KEYWORD> [+C<id>] [+L<id>] (p1 p2 p3 p4) [(u1 u2 u3 u4)] [a b]`
- Cartridges/magazines: `(p1..p4)` = price components; the constructor sets 12 rounds (`FUN_00555630`).
- Launchers: second group `(u1..u4)` = **residual value** (see selling below); `a b` (e.g. 31 40) **open**.
- `+C<id>` matching magazine, `+L<id>` take over the values of a launcher (e.g. SHOCK_TORPEDO_LAUNCHER +L102).
- Keywords: LIGHT/SHOCK/HEAVY_TORPEDO_*, HARPOON_*, COMBAT/FLOATING_MINES_*, DEPTH_CHARGER_*, NET_ARRAY_*,
  LIGHT/MEDIUM/HARD_ARMOR, MAIN/SMALL_OXYGEN_BALLOON, MAIN/SMALL_POWER_STORAGE, ACCELERATING/STEALTH_DUCTS,
  ANNO_DOMINI, SONIC_RESONATOR, BURST_EMITTER, DEVICE_KINGPIN, BEACON_SCANNER, RADIO_DESCRAMBLER, ALIEN_DECODER,
  BEACON, REFINERY_BOX_1..5, CITY_1..4_CONTROL_BOX, WEAPON_TORPEDO_TOWER, *_ARTIFACT.
- Display names: `TEXT\TEXTS.GX$` lines 494–522 (order: light launcher, light magazine, shock, heavy …).
- Icons: `OBJECT\ICO\*.CLZ` (16×16; `_H`/`_V` = multi-cell horizontal/vertical).

## Prices — **confirmed** (the four values are *not* city prices)
The four numbers are price components, weighted with the economy table `DAT_00642824` (constructor `FUN_004aeb00`;
fixed in single player, set by the server in multiplayer):

| Field | Value (single player) | Meaning |
|---|---|---|
| +0x08..+0x14 | 75, 75, 150, 75 | sell weights % for p1..p4 |
| +0x1C..+0x28 | 125, 125, 250, 125 | buy weights % for p1..p4 |
| +0x04 | 1 | key of the order list (see below) |

- **Buying** a raw material (`FUN_0042db00`): `e = Σ p_i·buy_i / 100`; mode 2 (foreign city) `e = ftol(e·1.1)`,
  mode 1 `max(ftol(e·0.9), sell+1)` (caller unknown); `e = max(e, 1)`; price = `e · capacity / 100` = `e·3·w·h`.
- **Selling** a raw material (`FUN_0042d9e0` via `FUN_004297c0`/`FUN_00429100`/`FUN_0042a490`):
  `Σ p_i·sell_i / 100 · capacity / 100`, proportional to the fill level.
- **Buying** a tool (`FUN_00429020`): `Σ p_i·buy_i / 100`, modes as above, at least 1. Launchers (`FUN_0042b1e0`) add
  their built-in magazine object (without prices → 1) and apply the mode to the sum.
- **Selling** a launcher (`FUN_0042b270`): `max(Σ p_i·sell_i/100 − repair cost (FUN_004291e0), Σ u_i·sell_i/100)`
  + magazine → the second group `(u1..u4)` is the **residual value**. Magazines: `Σ p_i·sell_i/100 · rounds/12`.
- **Mode** (`FUN_004300b0`): 0 if the affiliation `player+0x3C1` equals the current city, otherwise 2 (+10 %).
  `+0x3C1/+0x3CC/+0x3CE` are set to the SEL_CITY id after the city choice (`FUN_00476db0`) → home city.
- Offer: every catalogue entry with `IsBuyable` (vtable +0x30, constant 1 for goods/tools) is sorted in by category
  (`FUN_004f1210`) → in single player **every city offers everything at the same price**.
- **Order list** (`DAT_006398c4`, at most 24 entries `{key, id, price, x}`): single player creates
  `{1, 40, 1000, 25000}` at the start (`FUN_0047f1d0`). For goods 40 (Bronnis) selling is then `1000·capacity/100`,
  buying `… · 1.6667` (with field +0xC8 additionally ·2.6). Selling raises event `FUN_004c3920(0x1A, …)`.
  Only the server removes entries (`FUN_0047f210` ← `FUN_004a7b50`) → in single player the Bronnis order never ends.
  Field 4 (25000) = demand in kg for radio message 259 ("We needed %i kg %s.", `FUN_0047f2c0`, from the channel setup
  `FUN_0041f8a0`, multiplayer radio). Key = SEL_CITY id (`FUN_0047f0e0`).
- **Selling with damage** (`FUN_0042b270`, tools): `max(sale value − repair cost, scrap value)`, repair cost
  `FUN_004291e0(mode 0)` = `500 · ⌈damage/10000⌉ · rate(+0x58) / 100`; launchers add their built-in magazine
  (`+0xB0` vtable +0x40). OpenSARAC: `sellPrice(it, fill, damage)`.
- **Refilling with upgrades** (`FUN_0042a4d0`): `(max − fill)·buy price/max` + per built-in stage
  `FUN_00429ca0(stage, mode)·(max − fill)` (`FUN_0042a580`), at least 1. +0x160 (`FUN_0042a5c0`): only if every
  built-in stage is offered in this city (`FUN_00553220`) and the magazine is not full – otherwise neither the price line
  nor button 226. OpenSARAC: `weapons::refillSurcharge`/`refillAllowed`.
- Texts (`TEXTS.GX$`): 47 "goods store" (title `"%s %s"`), 230/231 no room, 235 not enough credits, 286 sell price,
  287 buy price, 288 refill cost, 289 bonus, 318–320 repair/upgrade.

## Store dialog `DLG\BUYSELL\SHOP24.DLG` (Barracuda; other ships: SHOP_C/D/M/T)
Widgets: 500 categories (8), 501 goods, 453 credits, 454 title, 304 name, 510/511 price lines, 601–605 description,
224 buy, 225 sell, 226 refill, 227 rotate, 228 exit, 244 finance dialog; `X` widgets = tooltips.
Mask `bsmask24`: **131–154 cargo bays** (6×4), 25–48 ship components, 183/209 probably weapon bays, 239–242 list
scroll arrows.
Lists: 500 shows 5 of its 8 lines, 501 shows 4 (field 0 of the text box). The arrows 239/240 (categories) and 241/242
(goods) move the selection by one line (event 0x1C); the window follows when the selection leaves it. An arrow is hidden
when the selection cannot move that way (`FUN_004f3830`). A new category starts at the top with its first good selected.
Both lists and their arrows are shown only in selection mode 3, which begins with a click on an empty field: the last
category and good are chosen again if the good fits the field, otherwise the first one that does (`FUN_004f0fc0`,
`FUN_004f11d0`). Goods that do not fit, and categories without one that fits, are dark green (0, 0x40, 0)
(`FUN_004f1100`). "Fits" = the mask of a device state meets the flags of the field (`FUN_0042f430`): every good fits a
cargo bay, the places for plates, oxygen, power and ducts take only their own kind. Mode 3 ends with the purchase or a
click on an object. Buttons: 224 in mode 3 for a good that fits, 225 in modes 1 and 2, 226 with a refill price, 227 for
an object that can be turned (modes 1 and 3).
Handler `FUN_004f1320`, selection mode `DAT_0064345c`: 3 = goods from the list (buy 224), 1 = one cargo cell
(sell 225 / refill 226 / rotate 227), 2 = all cargo cells of the same kind (click with modifier flag 4 = MK_SHIFT from
the `wParam` of the mouse message, mouse callback `DAT_00635084` – confirmed) → sell sells all of them. Buying looks for
room with `FUN_0040fa70` (multi-cell/rotated), otherwise text 230; not enough credits → text 235 (both as an OK box).
Refill 226 (`DAT_005d3d50`, selection mode 1 only): price vtable +0x44 with mode `FUN_004300b0` (0 = full; otherwise at
least 1; not enough credits → text 235), then +0xE4 (`FUN_00419130`: +0xAC = +0xA8) and credits − price.
Shown in 511 "Refill cost: %ld credits" (text 288) if +0x160 (`FUN_0042a5c0`: built-in upgrade stages allowed in this
city and not full) and price ≠ 0/−1 (`FUN_004f3830`).
- Magazines/goods `FUN_0042a4d0`: `(max − fill) · buy price(mode) / max` + per built-in upgrade stage
  `upgrade price · missing` (`FUN_0042a580`). Launchers `FUN_0042e690` → built-in magazine (without prices → 1 credit).
- Oxygen `FUN_0042c8d0` / energy `FUN_0042d340`: `missing · economy(+0x1C / +0x20 = 125) / 100`, mode 1 ·0.9,
  mode 2 ·1.1 (ftol).
- Capacities (+0xA8): magazines/launchers light, shock, harpoon 12, heavy 1, mines 5, net 3 (create parameters);
  oxygen 150/20, energy 80/20 (`DAT_005df0f4..100`); goods 300 per cell (`FUN_0042d6b0`).
- Goods with `(w,h)` at the end of the line occupy several cells (`FUN_0042d6b0`); meat icons `meat2x1`/`meat1x2` etc.
  (`FUN_0042e0b0`). The only case: "Black Widowmaker" (2,1).
  Multi-cell placement/rotation and weapon bays: `docs/gameplay/06_cargo.md`, `docs/gameplay/07_weapons.md`.

## Placement of raw materials in the terrain
First KLP line: `<id> <placement type> <file.ob> <category> <8 numbers> (zone weight) …`.
`FUN_00544520` creates one entry `DAT_00644f80[zone·256 + id]` per pair (zone < 16).
**Confirmed** (`FUN_00548ce0`): zone = `(cell word terrain+0x74 >> 12) & 0xF` = **ground texture** (`a >> 12`, 0..11).
The 8 numbers (`FUN_00542120`): n0 model variants (+0x08, two-digit number before the extension counted up, e.g.
`rgor00..08`), n1 fixed variants (+0x24), n2..n3 count per cell (+0x0C/+0x10), n4..n5 depth in m (+0x14/+0x18,
0 → 100000), n6..n7 distance to the nearest city in m (+0x1C/+0x20, 0 → 100000). Example `1 Face
object\kelp\grass\grass00.ob Useless 1 0 10 16 0 6000 0 90000 (5 15) (9 15)`. "Useless" types (grass, corals,
seaweed …) are placed too (decoration, not tradeable).
Generation per visible cell (`FUN_00548ce0`, type ids ascending): `srand((id·64 + cell) & 0x7FFF)`,
`rand % 100 < weight` (`FUN_0047b280`, MSVC LCG `FUN_0057a9a9`); `FUN_00542390`: depth
`((sea level − height) + 30000)/100` m in [n4, n5], city distance in [n6, n7]; `FUN_00542480` reseeds → count
`rand % (n3 − n2 + 1) + n2`; `FUN_005424b0`: variant k < n1 → k, otherwise random; random position inside the cell
(`FUN_00542950`/`FUN_00542c30`; large single objects centred, object types tilted to the ground normal). Additional
entries of the cell list `DAT_00644088` (+0x14/+0x18) count towards the number.
**Regrowth**: harvesting/dropping changes the cell list (`FUN_0054d470`: (cell, type) +0x18 += Δ, for devices
> 100 with position +0x1C/+0x20; on the network `FUN_004ac320`). When a cell leaves the visible area (`FUN_00544ca0` →
`FUN_00549060`) its entries are deleted → on the next visit the cell is back in its initial state. Single player has no
timing. OpenSARAC: harvest keys of a cell expire beyond 6 cells.

## Sale value (confirmed)
vtable +0x40 `FUN_004297c0` = `FUN_00429100` (undamaged: +0x3C, otherwise max(value − repair, residual value)) +
upgrade stages. +0x3C: basic devices/containers/armour `FUN_00407ad0` = +0x28 (price, without fill deduction),
magazines `FUN_0042a490` = price · +0xAC / +0x244 (12), launchers `FUN_0042e660` = own price + +0x3C of the loaded
magazine (+0xB0); launcher +0x40 = `FUN_0042b270` (with damage) + magazine +0x40.

## Placement of ground objects per class (confirmed)

`FUN_00544520` maps the placement type to a class: `Face` → FACE_GROUND_OBJECT (vtable 0x595e40), `Plane` → PLANE
(0x595e1c), `Object` → FACETED (0x595df8), `BigObject` → BIG_FACETED (0x595dd4; without type +0x30 the creator
`FUN_00542a80` sets object +0x40 = 1, +0x44 = RGB(60, 70, 65)), `Mine` (0x595db0, then into the mine list
`DAT_00643ef4`), `FloatingMine` (0x595d8c, y = ground + `DAT_005dc5e0`), `CrawlingPlane` (0x595d68).
`FUN_005424b0` per piece k: variant k < n → k, otherwise `FUN_0047b1f0(n, count − 1)` (only if count > n + 1,
otherwise n); then vtable +4 (x0, z0, S, variant, 1):
- `FUN_00542950`: r = object radius; r < S/4 → z = z0 − rand(r, S − r), x = x0 + rand(r, S − r), otherwise cell
  centre; up = ground normal.
- `FUN_00542c30` (Face): z = z0 − rand(0, S), x = x0 + rand(0, S), no tilt; before every draw the direction =
  (object − camera) horizontally (`FUN_00541f60`).
- `FUN_005431e0` (crawler): z = z0 − r − rand(0, S − r − 2000) − 1000, x = x0 + rand(0, S − r − 2000) + r + 1000;
  then +0x148 = rand(500, 1000), +0x144 = rand(500, 1000), +0x140 = T = rand(60, 90), +0x13C = rand(0, 3). Path
  `FUN_00541fc0`: e = clock − creation; e < T·1024/2π: x = x0, z = z0 + (e·b·2π/T) >> 10; otherwise
  k = (e − T·1024/2π)/T, x = x0 + (a·sin k) >> 10, z = z0 + (b·cos k) >> 10, direction (a cos k, 0, −b sin k).
`FUN_0047b1f0(a, b)` = rand % (b − a + 1) + a (span < 10000, otherwise (rand·span) >> 15). No random rotation
(`FUN_00466fa0`: direction (0, 0, 1024)). Height: ground − smallest point y (`FUN_004b04e0`).
