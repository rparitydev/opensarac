# 4 Devices, damage, armour, repair, upgrades

OpenSARAC: `src/game/ship.*`, `cargo.*`.

## 4.1 Slots (cargo space)
The slot tables lie in `SARAC.EXE` (11 ints per slot):

| Cargo type | Table | Slots | Bays |
|---|---|---|---|
| 0 | 0x5A8988 | 42 | 12 (from slot 30) |
| 1 (Barracuda) | 0x5A8040 | 54 | 24 (slots 30–53, 4 columns × 6 rows) |
| 2 | 0x5A90C0 | 66 | 36 (from slot 31) |
| 3 | 0x5A9C18 | 66 | 36 |

Fields: `[0]` field code, `[1]` mask id (region in the cargo dialog), `[2]` previous column, `[3]` next column (+x),
`[4]` next row (+y), `[5]` previous row, `[6..9]` mapping to the slot numbers of the other cargo types (shipyard
purchase, `[6 + target type]`), `[10]` flags.
Flags: 1 cargo cell, 2 armour slot, 4 energy cell, 8 oxygen, 0x10 installation row/weapon bay (column 0), 0x40
protected by armour, 0x100 ducts; 0x200/0x800 unknown.
Fixed slots: 1/2 engines, 3/4 thrusters (yaw), 5–10 armour slots, 11–14 ballast tanks (vertical), 15 rudder, 16/17
oxygen, 18/19 energy (Barracuda), 20 hull, 22/23 auxiliary headlights, 24/25 main headlights, 27 ducts, 28
chromatograph, 29 winch.
Two levels per slot: level 0 = standard devices, level 1 = every catalogue (KLP) item (goods, magazines, launchers,
tanks, armour, artefacts …).

## 4.2 Standard devices (`TRN\DEVICES.GX$`)
Line `<name> <short> n1 … n11` (`@` = space): n1 durability, n2 repair rate, n3..n9 zone weights, n10 slot, n11
"essential".

| Device | n1 | n2 | n3 (Z3) | n4 (Z5) | n5 (Z6) | n6 (Z4) | n7 (Z1) | n8 (Z2) | n9 (Z0) | Slot | ess. |
|---|---|---|---|---|---|---|---|---|---|---|---|
| escape capsule | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| hull | 75 | 11 | 40 | 30 | 30 | 30 | 20 | 15 | 27 | 20 | 0 |
| ballast tank front left | 35 | 6 | 5 | 10 | 0 | 0 | 8 | 0 | 4 | 11 | 0 |
| ballast tank front right | 35 | 6 | 5 | 0 | 10 | 0 | 8 | 0 | 4 | 12 | 0 |
| ballast tank rear left | 35 | 6 | 3 | 10 | 0 | 7 | 0 | 10 | 5 | 13 | 0 |
| ballast tank rear right | 35 | 6 | 3 | 0 | 10 | 7 | 0 | 10 | 5 | 14 | 0 |
| engine left | 40 | 8 | 5 | 10 | 0 | 5 | 5 | 0 | 4 | 1 | 1 |
| engine right | 40 | 8 | 5 | 0 | 10 | 5 | 5 | 0 | 4 | 2 | 1 |
| thrusters left | 35 | 9 | 0 | 0 | 0 | 5 | 0 | 15 | 3 | 3 | 1 |
| thrusters right | 35 | 9 | 0 | 0 | 0 | 5 | 0 | 15 | 3 | 4 | 1 |
| auxiliary headlight left | 20 | 9 | 0 | 10 | 0 | 0 | 0 | 0 | 2 | 22 | 0 |
| auxiliary headlight right | 20 | 9 | 0 | 0 | 10 | 0 | 0 | 0 | 2 | 23 | 0 |
| main headlight left | 30 | 8 | 0 | 0 | 0 | 0 | 10 | 0 | 2 | 24 | 0 |
| main headlight right | 30 | 8 | 0 | 0 | 0 | 0 | 10 | 0 | 2 | 25 | 0 |
| rudder | 30 | 7 | 0 | 0 | 0 | 5 | 0 | 20 | 4 | 15 | 1 |
| chromatograph | 20 | 10 | 5 | 0 | 10 | 0 | 10 | 0 | 4 | 28 | 0 |
| winch | 30 | 13 | 5 | 10 | 0 | 0 | 10 | 0 | 4 | 29 | 0 |

(Column heads: zone weight n3 applies to zone 3, n4 zone 5, n5 zone 6, n6 zone 4, n7 zone 1, n8 zone 2, n9 zone 0.)
New ship: all 17 devices in their slots. Durability `Hmax = ftol(n1 · HitPointsFactor/100) · 10000`, damage 0. The
escape capsule (durability 0) is indestructible.

## 4.3 Incoming damage (`FUN_004bf7b0`)
`Damage(attacker, type, amount, zone)`:
- Types: 4 mine explosion, 5 blast wave (smoke 1000 ms), 6 pressure, 10 collision, 0xC animal attack, 0xE/0xF net,
  0x10/0x13 other players' weapons with energy drain (multiplayer).
- Only in the full game (mode 1) without doubling; other modes ·2.
- Sound/force feedback per type (chapter 19).

Zones: 0 = whole ship, 1 = front (bow, object collision at bow/centre/front corners), 2 = rear (rear corners), 3 = top,
4 = bottom (ground contact), 5/6 = sides. Armour symbols per slot 5..10: `_f`, `_k`, `_r`, `_l`, `_t`, `_b`.

### Distribution (`FUN_00410f60`)
1. Zone 0 → ⅙ each to zones 1, 2, 5, 6, 3, 4 (recursively).
2. `full = amount · 10000`.
3. The armour plate of the zone (zone 1..6 → slot 5, 6, 9, 10, 7, 8, level 1) absorbs
   `a = min(ftol(full · (1 − k)), Hmax − damage + 1)`; the plate takes `a` as damage (capped). `rest = full − a`.
4. Cargo objects (both levels, only with durability: armour, containers, launchers, tools; not goods; not for type
   0xE/0xF) share `rest` equally; per object `share · zone factor` (zone 0/1/4: 0.1, 2: 0.15, 3: 0.05, 5/6: 0.075),
   capped at the durability.
5. Standard devices with durability (for 0xE/0xF only essential ones): a device on a slot with flag 0x40 gets `rest`,
   otherwise `full`; per device `damage += ftol(weight[zone] · value · 0.01)`, capped at Hmax.

### Efficiency (`FUN_00430020`)
`d` = damage in %: d ≤ 50 → 1.0; d ≥ 100 → 0; otherwise `(100 − d)·0.02`. Hull: state = `100 − d`; < 1 → destroyed.

## 4.4 Armour (`ARMOR_DEVICE`)
Catalogue `TRN\SARAC03.GL$`: `LIGHT_ARMOR … 4 180 240` (id 107), `MEDIUM_ARMOR … 5 220 280` (108), `HARD_ARMOR … 6 260
320` (109): 1st number repair rate, 2nd durability, 3rd durability after the upgrade.

| Plate | k | k (upgrade) | Absorption | (upgrade) | Speed factor | Upgrade base value |
|---|---|---|---|---|---|---|
| light | 0.75 | 0.6 | 25 % | 40 % | 0.9825932 | 3 |
| medium | 0.5 | 0.35 | 50 % | 65 % | 0.9684465 | 5 |
| heavy | 0.25 | 0.1 | 75 % | 90 % | 0.9531843 | 8 |

- Shape 2×2 in the cargo bay, installed 1×1 only on armour slots (flag 2; Barracuda slots 5–10). Initially installed
  (first free armour slot, otherwise the cargo bay).
- Upgrade stage 3 (armour upgrade) sets the durability to the 3rd number · 10000 and k to the upgrade value.

## 4.5 Speed factor (`KLP_RELAX_SPEED_DEVICE`)
`Relax` = product of the factors of every **installed** cargo device (without an energy or damage check): armour
plates (table above), accelerating ducts 1.2, stealth ducts 0.9 (slot 27, flags 0x140). Six light plates: 0.9002.

## 4.6 Repair
- Standard device: `price = 500 · ⌈damage/10000⌉ · n2 / 100`; in a foreign city ·1.1.
- Cargo device (armour, containers, launchers): `rate · 500 · ⌈damage/10000⌉ / 100`, foreign ·1.1.
- Complete repair = sum over every device of both levels (armour first).
- Repair artefact: every device `−Hmax · 20/600000` per tick (fully repaired in 10 min).

## 4.7 Upgrades
Stage table (6 entries, `FUN_00553070`):

| Stage | Name (text) | Cities (mask, bit = city id − 1) | Price factor |
|---|---|---|---|
| 0 | smart (377/383) | all | 175 |
| 1 | manual ignition (378/384) | all | 175 |
| 2 | range/stealth (379/385) | Demeter (8) | 250 |
| 3 | armour upgrade (380/386) | Gabriel (2) | 750 |
| 4 | guidance system (381/387) | Janus (4) | 350 |
| 5 | damage increase (382/388) | Passage (1) | 400 |

- Per device: allowed stages (mask), installed stages, base value per stage.
- Possible = allowed, not installed, city in the mask. Price = `base value · factor`, mode 1 ·0.9, mode 2 ·1.1
  (foreign city), ftol.
- Base values: armour stage 3: 3/5/8; magazines chapter 7.
- Standard devices have no upgrades.
- Licences (chapter 10) unlock the purchase per stage.

## 4.8 Damage to cargo objects – consequences
- Containers (oxygen/energy) leak from 80 % damage (chapter 5).
- Launchers/emitters: efficiency and accuracy drop (chapter 7); from the limit of 80 % they stop working.
- Reloading keeps the damage on the launcher.
- Goods take no damage (durability 0).
