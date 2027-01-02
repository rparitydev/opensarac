# 13 Refineries

OpenSARAC: `src/game/refineries.*`, `refinery_ui.*`, `world_refinery.cpp`.

Multiplayer rules of the server (ownership, declaration of war on superiority, account, store, automatic production,
transport revenue, sale to the city): chapter 24 and `config/server/refinery.cfg`.

## 13.1 File `OBJECT\REFINERY\REFINERY.TX$`
Head: `MainRefineryObjectName` (refinery.ob), `RefinBoxLevel0ObjectName` (empty box place `slot.ob`),
`RefinBoxLevelLargeObjectName` (`slot&box.ob`), `RefinTorpedoPlatformPresTowerObjectName` (`tower.ob`),
`RefinTorpedoPlatformNonPresTowerObjectName` (`platform.ob`). Per refinery:

| Key | Meaning |
|---|---|
| X / Z | position (·100 = cm) |
| DirXZ (dx,dz) | direction, normalised to 1024 |
| RefineryName | name (default "NoName") |
| RefinBoxPlace a b [n] | box platform (control unit) |
| TorpedoPlatformPlace a b | tower platform |
| OwnCity c … | bit mask bit c−1 (cities it may be sold to) |

Place position: `x = X + (dx·b + dz·a)·100 >> 10`, `z = Z + (dx·a − dz·b)·100 >> 10`; at most 30 places together.
Original: 70 refineries, mostly 5 box places and 4 platforms.
Height of the main object: top = the highest ground at the centre and the corners (−514,517) (−514,−516) (515,−516)
(512,517); docking height = top + 2000, rest height = top + 1000; the main object rises in 10000 ms as soon as a unit
stands. A tower platform stands on the highest ground of the centre and the corners (±334, ±334) + 600; legs down to the
ground.

## 13.2 Ownership
State: 0 free, 1 own, 2 another player (multiplayer), 3 city. In single player all start free.
- **Control units** REFINERY_BOX_1..5 (weapon devices 1×1) are "fired" with the active tractor beam onto a chosen box
  platform. Check order/messages (3 s): outpost platform 336/337; no platform 216/217; occupied 218/219; boat moving
  140/220; foreign 227; stage already there 225/226; not stage 1 and the refinery not active 602/603; the path (5 m
  ahead to the place) crosses the building 599/600; a unit already flying there: nothing.
- Flight: the unit starts 5 m in front of the ship, 500 cm/s, arrival < 300 cm → installed. A free refinery + stage 1 →
  property (texts 233/234). Place occupied in the meantime → the unit becomes a salvage object.
- **Built stage** = the number of consecutive stages 1, 2, … (a gap ends it). **Effective stage**: unit k only counts
  once `ready_k = max(ready_{k−1}, set_k) + warm-up[k−1]` is reached; warm-up 10, 1800, 3600, 5400, 7200 s (local time
  in s). Units from the file count at once.

## 13.3 Docking
Only with the docking device extended, not destroyed. Check point = position + front · docking range; per refinery with
an owner: Manhattan distance to the reference point < 5001 and distance to one of the 4 docking places (hexagon centres
local (±491, −197, ±459) at the docking height) < 300 → docking animation, game mode GS_MODE_DOCKINGREFINERY.
Own refinery → owner screen, otherwise the customer screen. Casting off: position −= front/10 (≈ 1 m back), docking
device retracted, speed stays; without an owner message 249 + 255 "is deactivated" (7000 ms).

## 13.4 Economy
- Stock: up to 100 entries (goods, units), capacity 21600 (text 676 "free room %d kg"); residual points p1..p4.
- Raw material points per entry k = 1..4: `p_k · units / 100` (order goods ·2); packed containers: `p_k · 3 · w · h · 2
  · fill / capacity`. p_k = the price components of the catalogue goods line.
- Product cost per piece = p1..p3 of the product (launchers: own + magazine template).
- Accepting raw materials: group (type code 0→2, 1→4, 2/3→3, 4→1, 5→5) ≤ effective stage; customers may not sell packed
  containers; devices never. Otherwise texts 355/356.
- **Factory** (orders, at most 72 pieces): production only on the click "produce" (no passing of time): the whole order
  if p1..p3 suffice, otherwise piece by piece; empty → 339, nothing → 362, full → 358. Afterwards the consumable raw
  materials are removed, the p1..p3 remainders saved, the p4 sum → refinery goods (id 152, units = p4/2).
- Producible: light/heavy torpedo launchers, every magazine, harpoon, combat mines, net, armour, ducts, oxygen/energy,
  Anno Domini, sonic resonator, burst emitter, kingpin, torpedo tower, anti-artefact weapon. Upgrade options per order
  only with the licence of the stage (chapter 10); costs do not depend on upgrades.
- **Warehouse**: produced pieces one by one into the cargo bay (without pieces text 335/339).
- **Raw material screen**: put (mode 1 one container / 2 all of the same kind; the rest stays in the last container;
  full → 358), get (a packed container with min(units, capacity); no room → 230), fill (top up a container), rotate.
  Categories: 0 plants, 1 minerals, 2 small fish, 3 meat/crawlers, 4 metal/ore, 5 food.

## 13.5 Customer screen
- Sell (raw materials): price = sell price with the owner city; a non-city refinery × (slider + 100)/100 from the
  refinery account (too little → 357). Offline the container is **not** put into the stock.
- Buy: buy price × (unit price % + 100)/100; credits (235), room (230). Foreign refineries are empty offline.

## 13.6 Hub (owner node)
Buttons: 207 exit, 211 raw materials, 210 messages (multiplayer), 214 factory, 212 warehouse, 215 map.
- Control units stage 1..5: damage "%d %%", repair cost (text 285), repair → credits (235 when short).
- Towers 1..4 likewise.
- Call a transporter (198..201 = city 1..4): stock empty → 274; price 7500 (home city) or 10000; credits.
- Sale to the city (own only, stage > 3, home city with its bit in OwnCity): price 175000 (stage 5: 225000) − repair
  cost of damaged units (stage 5 only if < 50000), at least 1; credits += account + price, ownership city, the stage 5
  unit is removed. If the effective stage at sea changes from < 4 to > 3, a message (kind 4, 10000 ms) asks "Sell
  refinery %s to %s ?" with Y/N/Esc.
- Price slider (−100..999 %), automatic transport, upgrade prices: only for foreign customers (multiplayer).
- Map: `DLG\NAVIG\gamemap`, projection `centre + trunc(size·world/2²²)`; cities as an 11×11 ellipse in the city colour,
  refinery a blue double cross, player a red cross ±2; distance to the city rectangle corner in m.

## 13.7 Damage to units and towers
- Box place: hit points 250 per stage; explosion full < 1000, ⅓ < 2000 (only refineries < 15000 cm); from 250 the unit
  is gone. Loss of the stage 1 unit of an own refinery: the account goes to the credits, message 557 ("… was
  conquered" with the grid square), ownership free. Below stage 5 orders are deleted.
- Repair price of a unit `500 · points · rate/100` (rate 10/25/30/35/40 for stages 1..5), at least 1.
- Torpedo tower (device 3×2) is set like the units (texts 240/217, 241/219, 140/242, 602/604, 227, 599/601), the tower
  flies at 500 cm/s, arrival < 800 cm; hit points 150, explosion full < 1500, ⅓ < 2500; repair via the hub. Towers do not
  shoot in single player.

## 13.8 Transport ship
Model `object\refinery\transpor\transp.ob`; takes a copy of the stock (the refinery is empty afterwards) and flies
it in twelve phases to the third gate of the destination city (drawing and table below; turns in units of 1024 per
full turn). **No credit** in single player.

Route points (positions in cm; directions are (x, 0, z) vectors of length 1024):

```
Top view (not to scale)

   refinery                                                     destination city
  +------------+                                  +--------------------------------------+
  | dockPoint  |                                  |                                      |
  |    o <-----o holdPoint                        |                                      |
  +------------+  \                               |                                      |
                   \ departDir     cityWaypoint   |                                      |
                    `---------- 6 -------------> o ---------- 9 ----------> o gateStart  |
                                                  |       approachDir       | 12         |
                                                  |                         o gateEnd    |
                                                  |                       [gate]         |
                                                  +--------------------------------------+

Side view (height over the ground along the route, not to scale)

  22000 -                                  o============ 9 ============o
                                           |                            \ 10
                                         7 |                             \
   4500 -         ,--------- 6 --------.   |                              o -- 12 --> gate
   2000 -      1 | 5                    `--o cityWaypoint              gateStart
                 |             (higher over other cities, up to 30000)
   dockPoint o---o holdPoint      (2, 3, 4: to the dock, pause, back)
```

- `dockPoint`: where the ship hangs at the refinery's dock (phase 3).
- `holdPoint`: 2000 in front of the dock along the refinery's direction `dockDir`. The ship arrives here from 10000
  above (phase 1) and starts its departure from here.
- `cityWaypoint`: the dock point clamped into the destination city's rectangle widened by 40000, at ground + 2000.
  The ship flies towards its copy next to the refinery on the wrapping world (`cityWaypointWrapped`).
- `gateStart` / `gateEnd`: the entry into the city's third gate, ending 1100 in front of the gate centre. `gateDir`
  points into the gate.

| Phase | Motion | Duration |
|---|---|---|
| 1 | down onto the hold point from 10000 above | 6666 ms (1500 cm/s) |
| 2 | hold point → dock point | 2000 ms (1000 cm/s) |
| 3 | pause at the dock | 5000 ms |
| 4 | dock point → hold point | 2000 ms |
| 5 | turn `dockDir` → `departDir`, climb to ground + 4500 | the longer of turn (100 units/s) and climb (1500 cm/s) |
| 6 | hold point → city waypoint at 1805 cm/s; 4500 over the ground within 15000 of the refinery, falling to 2000 at 20000; over other cities up to 30000 | distance / 1805 cm/s |
| 7 | climb by 20000 at the city waypoint | 13333 ms (1500 cm/s) |
| 8 | turn `departDir` → `approachDir` | 100 units/s |
| 9 | city waypoint → gate start at ground + 22000 | distance / 1805 cm/s |
| 10 | down to the gate height | height / 1500 cm/s |
| 11 | turn `approachDir` → `gateDir` | 100 units/s |
| 12 | gate start → gate end; the gate opens 1000 ms before the end | 4000 ms |

The way time reported to the server is the sum of all twelve durations.

Attackable/targetable: hit points 600; destroyed → message 558 with the grid square, the cargo falls into the sea as
salvage objects (at most 20 visible).
