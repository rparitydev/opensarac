# 10 Cities: docking, entry, departments

OpenSARAC: `flow.cpp`, `flow_money.cpp`, `shop.*`, `drydock.*`, `shipyard.*`, `agents.*`, `points.*`.

## 10.1 Cities (`CITY\*.CI$`)
Six cities: Passage (id 1), Gabriel (2), Janus (3), Demeter (4), Pirate (5), Pirate2 (6); both pirate cities are called
"Pirate City". City file: `X`, `Z` = cell coordinate of the corner → world `x = (X − 512)·4096`, `z = (512 − Z)·4096`;
`DX`/`DZ` extent in cells (`<<12`); `Object <file.ob> <flag> <a> <b> (<dx>,<dz>) [Docking (x,y,z)…] [Teleport (x,y,z)…]
[Moving …]` (at most 64): position = corner + (a·100, b·100) (+z = smaller rows), front (dx,0,dz), side (dz,0,−dx),
height = ground − smallest y; `MenuOrg`/`MenuDir` = camera for the city background (MenuOrg y relative to the ground);
`MAPX`/`MAPZ` map pixels. Ground texture 10 (BETON) covers exactly the city area.
City colour: home city (0,0,255), war/banned (255,0,0), otherwise (0,255,0).

## 10.2 Docking at a city (every frame at sea)
- Per city a rectangle test, then per object with a `Docking` list (any flag) and per gate (facets with tag 0x1C
  "StoreFacet" in the building model, the k-th from the back ↔ the k-th docking point; 26 gates in six cities, A196):
  `|position − gate| < DockingCoord.z + 800` (Barracuda 1605) and `dot(−gate normal, view direction) > 0x80000`
  (≤ 60°); normal = (p2−p1)×(p0−p1) of the facet points. **No speed limit**, no docking device needed.
- Locks: war (111/112), expelled without a beacon (111 + 115 + "%s %s" 110 city).
- Docking run: target = gate centre + normal·(DockingCoord.z − 400), y − 100; per tick a step `distance·20/2500`, the
  direction turns linearly towards the gate; the gate opens (11 frames `object\door\d00..d10`, 200 ms per frame); after
  2000 ms (last frame) → city. Speed and engine stay unchanged.
- Casting off: position = gate centre + normal·(DockingCoord.z + 1300), looking along the normal; the gate closes
  backwards. Leaving loading screen: the rendered city with its name (font 22, (16,252,220)) and text 37 "Leaving
  docking zone".

## 10.3 Entry (`FUN_00471e40`)
A foreign city (≠ home city) and no beacon of this city on board (cities 1..4):
- without a home: not expelled → `ASK2JOIN.DLG` (12 "choose city" → home city = this city; 13 "enter city"); expelled
  and credits ≥ 10000 → `ASK2PAY.DLG`.
- Citizen of another city: war → departments with a lock; expelled and ≥ 10000 → `ASK2PAY`.
- otherwise the department selection `SEL_DEP.DLG`; expelled (or war) without a beacon → lock 3: only the lock (regions
  1..10) reacts, text 60 "You have to leave the city at once!".
- `ASK2PAY.DLG`: 1 city name, 2 "Pay $10000 …", 3 "%s $%i" (credits); 12 pay → clear the expulsion bit, credits −10000,
  check again; 13 leave city → sea.
- Pirate cities (5/6): without a home city ASK2JOIN (home = 5/6), otherwise straight in; no beacon/ban/fee check.
- Whoever has < 10000 credits enters the (locked) city without a fee.

## 10.4 City screen (`DLG\CITY…`, rendered city)
Regions of the reaction mask `DLG\CITYR.BBB`: 1–10 lock (leave the city), 11–20 goods store (text 47), 21–30 agents'
meeting point (48), 31–40 dry dock (49), 41–50 shipyard (317) **only in the home city** (or both pirate cities).
Labels font 13 (ARIAL13), (255,255,0), centred in the region rectangle, ≥ 5 px from the screen edge.
- Leaving the city (lock, not with lock 3): in turn oxygen 0 (291), energy 0 (292), hull ≥ 100 % damage (293) → each a
  yes/no "…\n560 Do you really want to leave the city?"; yes checks on, no aborts. Then the loading screen to the sea.
- The salary is paid when entering a department (chapter 11).

## 10.5 Goods store (`DLG\BUYSELL\SHOP24.DLG`; per ship SHOP_C/D/M/T, pirates `shop24_p`)
- Widgets: 500 categories (8), 501 goods, 453 credits, 454 title "%s %s" (city + 47), 304 name, 303 symbol box
  (510,65, 60×60), 510/511 price lines, 601–605 description, 224 buy, 225 sell, 226 refill, 227 rotate, 228 exit,
  244 account statement; cargo mask `bsmask24` (131–154 bays, 25–48 components).
- Offer: every buyable catalogue entry, by category; in single player every city offers everything at the same price.
- Selection modes: 0 nothing (no lists), 3 goods from the list (buy; after a click on an empty cell or device place,
  what does not fit there is dark green), 1 one cell (sell/refill/rotate), 2 Shift-click = every compatible cell
  (sell sells all).
- Buy: credits (235), room at the chosen cell (230), money record. New goods templates: fill 300 (2×1 half full),
  meat/magazines/tanks full.
- Sell: sale value (chapter 11); beacon → points; order goods → points.
- Refill (mode 1 only): price see chapter 11; only if every installed upgrade stage is offered in this city and it is
  not full; line 511 "Refill cost: %ld credits" (288).
- Rotate (chapter 6.6).
- Marking: `object\ico\galka` on the cells of the selection, `object\ico\baksik` on the chosen empty cell; symbol at
  x + (width·h − image width)/2, y + (height·h − image height)/2.
- Description 601–605: "Damage: %d%%" (159) + "   "; loading/active state (352/353); "Size" (354) "%ldx%ld"; fill line
  "%ld kg name (%ld max.)" (text 165); upgrade lines 383–388. F11 toggles the item description from `TRN\KLPHELP.GX$`
  (sections `.IND <type>`, paragraphs `.ENDPAR`; 1001/1002/1003 = help shop/dock/cargo bay). While the description is
  shown, 601–606 and the symbol box 303 are off; a new selection ends it. Without a description 303 is visible in the
  shop and the dry dock, in the cargo bay at sea only with a selected object. In the refinery factory F11 describes the
  entry of the last chosen list (501 product, 502 order, 503 store), nothing without a list.

## 10.6 Dry dock (`REP24.DLG`, pirates `rep24_p`)
- Widgets: 224 repair, 225 complete repair, 226 upgrade, 227 rotate, 228 exit, 500 upgrade list (6 lines; possible
  stages in the list colour, others (0,64,0); arrows 239/240), 998 licences, title "%s %s" (city + 49).
- Repair (chapter 4.6), texts 318 (complete), 319 (single); not enough credits 235; money record.
- Upgrade: stage = line; possible (chapter 4.7) → price (line 511 "Upgrade price: %ld credits", 320) → debit, install
  the stage, money record.
- Outpost switches (chapter 14.3) can hide repair or upgrades.
- **Licences** (998, city dry dock only): sub-window `LICENCE.DLG`; per stage 0..5 a tick `galka` (bought) or price +
  "buy", only if the city offers the stage. Price: stage 0/1 300000, otherwise 700000, +50000 outside the home city.
  Licences are global and only valid for the session (cleared with the code name, never saved offline – OpenSARAC
  likewise). Effect: upgrade options of the refinery factory.

## 10.7 Shipyard (`SARAC.DLG`, pirates `SARAC_P.DLG`)
- Lists 500 (hull: Barracuda, Mako, Kraken, Hammerhead, Megalodon) and 501 (trade, standard, combat); class =
  `(line500 − 1)·3 + line501`.
- Display: 601 name (138), 602 durability (312), 603 manoeuvrability (313), 604 cargo capacity (314: 12/24/36),
  605 top speed `(Vmax0·36 + 18)/1000` km/h (315), 606 range of base detection `Noise·500/100` m (316), 608 minimum
  rank, 510 "Purchase price: %ld credits" (287).
- Price = Cost (0 for the own class) + sum of the repair prices of damaged standard devices.
- Rank < MinPlayerRank → buy hidden, 831/832 "You need a higher rank …".
- Buy: own class → 394 (except after the escape capsule); credits < price → 235; convert the cargo bay (chapter 6.10;
  failure 349/350); credits −; devices new with HitPointsFactor; OK 393 "SARAC was bought".
- 3D preview in widget 1 (60,32, 324×276): start matrix dir (−729,−555,−455), up (−100,721,−720), side (−711,468,568)/
  1024, camera 3500 cm in front, black background, turns one unit per millisecond (1024 = 360°) about the vertical axis.
- After the escape capsule: mandatory purchase, exit locked.

## 10.8 Agents' meeting point (`CHAT_CIT.DLG`, pirates `CHAT_PIR.DLG`)
Network chat; offline only the tabs, the city name (100) and the exit (46); input locked (channel 0). The rest is
multiplayer (chapter 24).

## 10.9 Account statement (`BSMONEY.DLG`, pirates `BSMONEYP.DLG`)
From the goods store (244) or the cargo bay: list 402 (date "%02d.%02d.%02d" month.day.year, time, city/kind/text
wrapped, amount + unit, sum), 453 credits. Transfer 239: amount > credits → 235; name = own → 308; invalid or ≤ 0 →
592; otherwise credits − amount (lost offline, no record).

## 10.10 Department handlers (common events)
0x0D open, 0x10 redraw, 0x14/0x1D click on a widget, 0x1B click into a mask region, 0x2D drag/drop, 0x2E refresh,
0x16 command key, 0x25 input done, 0x26 list selection. Error messages in the OK window.
