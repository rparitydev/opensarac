# 11 Economy, prices, money, points and ranks

OpenSARAC: `shop.*`, `points.*`, `moneylog.*`.

## 11.1 Start capital and home
New agent: 15000 credits (player init), after the city choice `(n·5 + 20)·1000` with n = the number of cities with more
members (a server value, offline 0 → 20000). The city choice sets the home city, the docked city and the last home city
to the chosen SEL_CITY id; after the briefing the game starts docked in the home city. Start ship: the first class
(Barracuda trade) with the 17 standard devices (damage 0), 0 points and the start equipment (`FUN_004169f0(1)`): a
large oxygen balloon and a large energy cell (full), a light torpedo launcher in cargo bay 0 and – at rank 0, so always
for a new agent – a net launcher in bay 1. In combat games two large tanks each and the light torpedo launcher, also
after every restart (A225).

## 11.2 Economy table (fixed in single player)
| Field | Value |
|---|---|
| sell weights p1..p4 (%) | 75, 75, 150, 75 |
| buy weights p1..p4 (%) | 125, 125, 250, 125 |
| key of the order list | 1 |

Price mode: 0 = home city (citizen of the current city), 2 = foreign city (+10 %), 1 = ·0.9 (caller unknown).

Multiplayer: there the weights change per city (the server's price model with stock, consumption, randomness, war,
food shortage, cycle 900 s) – chapter 24 and `config/server/prices.cfg`.

## 11.3 Catalogue (`TRN\SARAC00..03.GL$`, German `.GLP`)
Every entry has two lines:
1. Placement: `<id> <placement type> <file.ob> <category> n0..n7 (zone weight)…` (chapters 9.1/18).
2. Goods/device:
   - raw material: `<name> <q> <p1> <p2> <p3> <p4> [w h]` (`~` = space); capacity `300·w·h`.
   - device: `<KEYWORD> [+C<id>] [+L<id>] (p1 p2 p3 p4) [(u1 u2 u3 u4)] [a b]` (`+C` magazine, `+L` values from the
     launcher, u = residual value, for armour a = repair rate, b = durability (+ a third number, upgraded
     durability)).
   Header lines without a data line: `Useless`, 151 SmallFish (fish package model), 152 RefinedMaterial
   (`refined.ob`), 153 RefinedFood (goods "food", text 248, price components (0,0,0,100), symbol `refifood`).
Display names of the devices: `TEXT\TEXTS.GX$` 494–522; symbols `OBJECT\ICO\*.CLZ`. Format details:
`docs/formats/catalog.md`.

## 11.4 Prices
- **Buying raw materials**: `e = Σ p_i·buy_i/100`; mode 2 `ftol(e·1.1)`, mode 1 `max(ftol(e·0.9), sell + 1)`;
  `e = max(e,1)`; price = `e · capacity/100` = `e·3·w·h`.
- **Selling raw materials**: `Σ p_i·sell_i/100 · capacity/100`, proportional to the fill. Packed: unit price ×2.6,
  then × capacity/100 × fill/capacity.
- **Buying devices**: `Σ p_i·buy_i/100`, modes as above, at least 1; launchers + built-in magazine, the mode on the sum.
- **Selling devices**: undamaged the price; otherwise `max(value − repair cost, Σ u_i·sell_i/100)`; launchers plus the
  magazine; magazines `Σ p_i·sell_i/100 · rounds/12`; containers/armour without a fill deduction; + upgrade stages.
- **Refilling**: magazines/goods `(max − fill)·buy price/max` + per installed stage `upgrade price·(max − fill)`, at
  least 1; launchers → built-in magazine; oxygen/energy `missing · 125/100`, mode 1 ·0.9, mode 2 ·1.1. Capacities:
  magazines light/shock/harpoon 12, heavy 1, mines 5, net 3; oxygen 150/20, energy 80/20; goods 300 per cell.
- **Order list** (at most 24 `{key, id, price, amount}`), offline only `{1, 40, 1000, 25000}`: goods 40 (Bronnis) sell
  for `1000·capacity/100`, buying ·1.6667 (packed ·2.6); every sale +100 points. The order of the city of the current
  price table counts (offline always city 1, i.e. everywhere). Online the orders come from the server (chapter 24).
- Beacon: buy price −1 (not offered, except in pirate cities), sell price 0.

## 11.5 Money log `money.dat`
Records of 0x70 bytes: month, day, year%100, hour, minute, text a (0x21), text b (0x40), kind, unit, amount, sum. On
writing, the records of the last 31 days are kept (`year·365 + month·30 + day`). Kinds: 0 buy (91), 1 sell (92),
2 repair (93), 3 send (94), 4 receive (95), 5 salary (209), 6 bonus (250), 7 sell, 8 refill (329), 9 upgrade of (330),
10 complete repair (331); |0x80 = continuation record. Unit 0 "kg" (344), 2 " %".
Writers: goods store buy/sell/refill, dry dock repair/complete/upgrade, licence ("stage" + 360), shipyard (348),
teleporter (214), refinery sale (249), salary.

## 11.6 Salary
At sea per full 3600 s (system time) the rank column c6 goes to the credits (record kind 5, "money" 96). It starts when
casting off and is paid when entering a department and before an expulsion; the remainder (s) is remembered.

## 11.7 Ranks (`CITY\RANKS.GX$`)
Line `<name> <points> c1 c2 c3 c4 c5 c6 <double> d1 d2`. Rank = the highest one with threshold ≤ points. The names
come from the installed language version; the table gives them in English.

| Rank | Points | c1 | c2 | c3 | c4 | c5 | c6 (salary/h) | double | d1 | d2 |
|---|---|---|---|---|---|---|---|---|---|---|
| recruit 2nd class | 0 | 1250 | 1000 | 0 | 750 | 500 | 5000 | 0.5 | 0 | 0 |
| recruit 1st class | 100000 | 2500 | 2000 | 10000 | 1500 | 1000 | 7500 | 0.75 | 2500 | 5000 |
| petty officer | 750000 | 3500 | 3000 | 75000 | 2500 | 2000 | 10000 | 1 | 5000 | 10000 |
| chief petty officer | 1500000 | 5000 | 3500 | 150000 | 2750 | 2200 | 15000 | 1.5 | 7500 | 15000 |
| staff boatswain | 2500000 | 6000 | 4000 | 250000 | 3500 | 3000 | 17500 | 1.75 | 10000 | 20000 |
| sub-lieutenant | 3500000 | 8000 | 4500 | 350000 | 4000 | 3750 | 20000 | 2 | 12500 | 25000 |
| lieutenant | 4500000 | 10000 | 5000 | 450000 | 4500 | 4000 | 22500 | 2.5 | 15000 | 30000 |
| lieutenant commander | 5500000 | 12500 | 6500 | 550000 | 6000 | 5000 | 25000 | 2.75 | 17500 | 35000 |
| commander | 6500000 | 15000 | 7500 | 650000 | 7000 | 6000 | 27500 | 3 | 20000 | 40000 |
| captain | 7500000 | 17500 | 8500 | 750000 | 8000 | 7500 | 30000 | 3.5 | 22500 | 45000 |
| rear admiral | 8500000 | 20000 | 10000 | 850000 | 9000 | 8000 | 32500 | 3.75 | 25000 | 50000 |
| vice admiral | 9500000 | 22500 | 11250 | 950000 | 10000 | 9000 | 35000 | 4 | 27500 | 55000 |
| admiral | 10500000 | 25000 | 15000 | 1050000 | 12500 | 10000 | 40000 | 5 | 30000 | 60000 |

Further lines: `Level1..5` (4 values each: 10000/5000 …, refinery stages), `Maat 15000 7500`, `BeaconPrize 10000`,
`Transport 25000 40000 20000`, `RemoteStructure 15000 15000 25000 25000 30000 50000 20000 40000`,
`MissionMaterial 100`, `AnimalKill 1250 1000 1250 1500 500 2500`, `FishInNet 20`.
(Rank names: `_` = space; exact key comparison, `Maat_` is a rank, `Maat` the bonus line.)

## 11.8 Awarding points `Event(e, i, expel)`
Points += value, never below 0. Multiplayer: the server computes with its own table (`config/server/scoretbl.cfg`, other
thresholds/values) and a recruit rule – chapter 24 (A204).

| e | Value | e | Value |
|---|---|---|---|
| 0/1 | rank c1/c2 | 0xB..0xD / 0xE | Level[i][0..2] / −Level[i][3] |
| 2/3 | rank c4/c5 | 0xF..0x12, 0x18, 0x19 | RemoteStructure[0..3], [6], [7] |
| 4 | BeaconPrize | 0x13/0x14 | −RemoteStructure[4]/[5] |
| 5/6/7 | Maat[0] / Maat[1] / −Maat[0] | 0x15..0x17 | −Transport[0..2] |
| 8/9/10 | −c3 / −c1 / −c2 | 0x1A | MissionMaterial |
| 0x1B..0x1E | d1, d2, −d1, −d2 | 0x1F / 0x20 | AnimalKill[i] / FishInNet·i |

Triggered in single player:
- Animal kill: 0x1F with index TrupIndex − 60 (single animals only; index 20..22 read FishInNet/MissionMaterial/
  BeaconPrize as neighbouring values, above that 0).
- Police boat destroyed: home city → 7 with expulsion; war/expelled → 5; otherwise 6.
- Selling a beacon: the beacon's city at war → 4; = docked city → 3 (2 if the city is at war); index = rank of the points
  in the beacon.
- Selling order goods: 0x1A per container.

## 11.9 Expulsion
Set bit (city − 1), message 115 "You have been thrown out" + 110 "of" + home city (3 s), pay the salary, last home =
home, home = 0, outpost owners anew. In single player only through a destroyed police boat of the home city.

## 11.10 Beacon
On death in the full game: a beacon with points, home city and expulsion bits as a salvage object 100 cm below the
SARAC. Whoever carries the beacon of a city: no entry check there, the police of this city is peaceful. Selling → points
(11.8).
