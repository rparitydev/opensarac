# 16 Cockpit, Socrates display, HUD, sonar, messages

OpenSARAC: `world_hud.cpp` (`renderSonar`, maps), `world_cockpit.cpp` (status display), `hud.*`. All coordinates at 640×480.

## 16.1 Views
F2 cockpit (view 2), F4 orbit camera (3), F5–F10 further view directions (camera axes, eye point, dark value, headlight
masks per view after `FUN_00457990`; chapter 18), camera view (0xC). "Cockpit visible" = view 2. Screen sizes 1..n
shrink the 3D window (the HUD scales, 16.4).

### F4 orbit camera
Alt+1..6 (group 3, only in F4, texts 427–432), per frame with the hold time ms: 1/2 angle ∓ms/4, 3/4 distance ∓ms·4
(max. 20000), 5/6 pitch ±ms/4; angle/pitch wrap around (±0x400). Start: angle 0, pitch 0x37 (≈ 19°), distance 2000.
Camera = ship − direction·distance (direction = the horizontal ship direction turned by angle/pitch), minimum distance
`(r·14)/10` (r = object radius).

## 16.2 Cockpit file `CABIN\SARACG.CB$`
Binary: command byte + data, names encrypted like OB$ (`u8 n`, `b[i] ^= n+i`). Barracuda: `01 "CABIN\sarac_"` (cabin
picture + resolution digit → `SARAC_3.CLZ`, window mask `SARAC_3.CBB`), `06 01 05 "CABIN\buttg"` (apparatus 1: mode
buttons `BUTTG1..5`), `06 02 02 "CABIN\proxi"` (apparatus 2: warning lamp `PROXI1/2`), `00` end. Apparatus positions
from the reaction mask `SARAC_3R.BLZ` (pixel value = apparatus id; anchor pixel 1 at (10,320), 2 at (559,439)).

## 16.3 Socrates display (`CABIN\BDISPLAY.TX$`: `Display 176 326 292 140`)
Modes: 1 status, 2 map, 3 radio (multiplayer), 4 info, 5 harvest. Tab +1, Shift+Tab −1 (texts 436/437); in the capsule
only 2/3. Only Tab/Ctrl+Tab, the start of a trip and destruction change the mode. Free for all: only 1–4. Team combat:
1–4 and 6 "score" (own mode buttons `SCORG`): a table with "you" and the four teams – enemies defeated, been defeated,
crashes; own line and own team in red.

### Status
- Damage silhouette `DamageBmpName` (Barracuda `cabin\damage24`) at (0x15, 0x3C) from the display corner;
  `DAMAGE24.RLE` is an index mask of the mask ids (chapter 4.1), 255 = outline.
- Colour per region: a device on level 1 (armour) before level 0; stage = damage%/25: 0 → (0,100,0), 1 → (75,75,0),
  2 → (100,50,0), ≥ 3 → (100,0,0); no device (30,30,30); outline (50,50,50); "changed" (damage crossed a multiple of
  10000; cleared when drawn) → (200,200,0).
- Weapon part (font 4 SARAC8A, F = font height): D = 12, S = 6 at window y ≤ 0x28 (otherwise 6/4); symbol field 21×60;
  frame T = F + 3 + D to B = T + F + 68; bay k: x0 = 11 + k·(S+21), x1 = x0 + 23; symbol scaled at (x0+1, T+1);
  ammunition "%d" centred at y = T + 65; number box (0,100,0) lines B+3..B+F+5, number (8,8,8) at y = B+5; active
  (0,200,0), otherwise (0,50,0). Name of the active weapon at (11, D) centred in L = 4·(S+21) + 10 (too wide → without
  "upgraded ", then shrunk). Blinking 500 ms with an empty, reloadable weapon.

### Map
`DLG\NAVIG\GAMEMAP.CLZ` (450×450), a section of the display size centred on the player, wrapping. Map pixel =
cell·size/1024. Cities (MAPX/MAPZ) as an 11×11 ellipse (ring ±4) in the city colour (own (0,0,255), war/banned
(255,0,0), **green ones not drawn**); cameras (255,255,0) cross ±2; outposts square frame ±2; own refineries (0,0,255)
double cross; autopilot target (0,255,0) cross ±2; player (255,0,0) cross ±2 + a 32 px course line.

### Info
- Target: the tractor beam object, otherwise the beam choice, otherwise the target candidate (chapter 7.9); nothing →
  own data: name, 135 "current rank: %s", 153 "citizen of %s" (or 144) + 136 "points collected: %i", 137 "%i points
  needed to become %s".
- Goods/device: group (99 mineral, 100 ore, 101 fish, 102 animal resource, 103 plant, 248 food, 104 equipment,
  197 weapon, 215 control unit; "upgraded" 338), name, "%ld kg" mass, amount, damage "%s : %d%%"; artefact → 106 + name
  in alien/plain font.
- Animal: 154 "animal", 138 name + catch goods, 129 weight = number of pieces (4th number of the header line) · q kg,
  64 distance m. School: 155, name, 130 amount, 131 total weight.
- Transport ship: 256, 295 owner, 258 destination, distance.
- Drawing: n lines (≤ 5), step h/(n+1), centred, font 4, (0,200,0).

### Harvest
Chapter 9.5.

## 16.4 HUD (`CABIN\ONSCREEN.GX$`)
`OnScreenDisplay 28`, then per line `[e] <type> x y …` (`e` = also visible in the capsule):
- `Text x y Left|Right|Left2|Right2 <label> <value>`: font 2 (`FNT_XX09.FNP`), (0,200,0), blinking every second for
  500 ms in (255,0,0).
- `HorzScale`/`RHorzScale`/`VertScale`/`RVertScale x y w h n`: n segments w×h with a 1 px gap; filled (0,200,0), empty
  (0,100,0), negative (200,0,0); the R variants colour the first (H) or lowest (V) three segments red/orange/yellow.
- `Compass x y w h`: step w/9; course a = ((0x100 − atan2) & 0x3FF)·360 >> 10; 9 ticks, every third with N/E/S/W or
  degrees; pointer (255,128,0).
- `Anglemeter x y w h`: pitch in 10° steps, colour (0,g,0) g = 75 at v < −5, 240 at v > 6, otherwise (v+10)·15; red
  marks at the pitch limits of the class; pointer orange.
- `GunHyroscope x y w h`: roll display (world vertical).
- `Emergency x y <text>`: warning lamp (16.6).

Values (index = line order):

| # | Element | Value |
|---|---|---|
| 0/1 | speed | `%4d` km/h = speed·36/1000; scale min(100, km/h) |
| 2/3 | thrust | `%4d` |
| 4–6 | depth | `%5d` depth/100; scale (500000 − depth)/5000 (feet ·3) |
| 7–9 | height above the ground | `%5d` /100; scale /5000 |
| 10 | time | local time `%02d:%02d:%02d` |
| 11 | compass | course |
| 12/13 | cargo capacity | `%2d` free cargo cells; scale free·100/total (12/24/36) |
| 14–17 | oxygen / energy | `%3d` units, scale ·100/max |
| 18 | inclinometer | pitch |
| 19 | GunHyroscope | roll |
| 20 | emergency "proximity" | warning bits |
| 21/22 | damage | `%3d` 100 − hull; scale hull; blinks below 10 |
| 23/24 | minutes O₂/energy | `%3d ` remaining time/60000 (energy −1 → 999); < 5 blinking, < 10 red, < 20 yellow, otherwise green (also 14/16) |
| 25–27 | bay/weapon | `" %d: "` active bay; name ["upgraded"] + class, launcher `"%s (%d)"`; blinks empty+reloadable |

Shrunk 3D window: position x·W/640, y·H/480; elements reaching over the edge move to W − width − 2; at window y > 40
font 3 (`FNT_XX08.FNP`).

Target marker: a candidate exists and (info mode without the beam or a locked target): brackets in the target colour
(legs x±4..x±10 at y±10 and vice versa); a new locked target → 173/174 "target lock activated" (3 s).

## 16.5 Sonar (`CABIN\DISPLAY.TX$`: `Display 512 302 112 94`)
- Range 25000 → 50000 → 100000 (key S, text 433). Alt+S (434): cycle (relief, circles) (1,1)→(1,0)→(0,1)→(0,0).
  F3 (435): a second sonar view 100×100 at (535,375), visible without the cockpit; in sea dialogs in widget 399.
- Palette of 96 entries: for k = 0..31, i = 8k: (i,i,i), (i,i,i+8), (i,i+8,i+8); entry 0 = (0,0,8); base index 0x2E.
- A new picture every 0x200 ms. Interference (artefacts nearby): lines shifted by
  `(sin(3t + 32·line)·interference >> 12) + rand(−k..k)`, k = (interference − 2)/8 + 1.
- Scale: hw = (w+3)>>1, hh = (h+3)>>1, half = max(hw, hh); course horizontally normalised; step `s = (course·R/half) >>
  10`; up = ahead.
- Relief: `B = (terrain − player y) << 5`, `index = 0x2E + (B[y+1][x+1] >> sh) + ((B[y+2][x+2] >> sh) − (B[y][x] >>
  sh))·4`, 0..0x5C, `sh = R/50000 + 13`. Relief off (or silent running, capsule, dormant mode, no energy) → black.
- Static objects (|dx|+|dz| ≤ 150000, box > 500×500): the footprint stamped in steps of 256, colour of the top edge.
  Owner markers: plus (tower platform with a tower, outpost platform with a box), square 5×5 (refinery), double frame
  7×7 (outpost building); colour home blue / war red / otherwise green, free refinery (8,8,8).
- Moving objects (visible by the sensor values 16.7): a 2×2 dot in the object colour (animals (255,255,0), police after
  chapter 12.7, projectiles red); from 50000 cm a line of sight through the height buffer; a frame (0,255,255) around
  animals whose goods match the harvest selection.
- Resources (7×7 cells, only with the relief and an intact chromatograph): a dot (0,255,255) on a matching harvest
  selection (ore also id − 30). Artefacts in the area: smallest distance d (≥ 625) → interference `5000/d·4 + 1`.
- Centre: a red cross ±2. Circles: radii 100/200 m (R ≤ 25000), 200/400 (≤ 50000), otherwise 400/800; (0,150,0), a gap
  at the top |x| ≤ 8, labels (0,255,0) font 4.
- Grid square: `mx = ((x>>12)+512)·45 >> 10`, `my = (512−(z>>12)−1)·45 >> 10`; letter `'A' + (my/9)·5 + mx/9` (without
  I), then `my%9+1`, `mx%9+1` → "%c%d%d" at (7, h−13).
- Autopilot target (|Δx|+|Δz| ≤ 150000, |Δy| ≤ 100000): cross (0,255,0), distance "%6ld" m at (centre − 30, h − 10).

## 16.6 Warning lamp and alarm
Bits (per tick, other movers with an x/z distance < 30000): 1 torpedo nearby, 2 guided torpedo at the player, 4 police
boat aiming; 8 oxygen/energy < 1 %, 0x10 depth damage. State: 2 → 6, 1+4 → 5, 1 → 4, 4 → 3, 8 → 2, 0x10 → 1. The lamp
is on permanently in 3/6, otherwise for 500 ms after each second mark. Sound every 1000 ms or on a change: 1/2/4/6
ALARM, 3/5 TORPWARN.

## 16.7 Sensor values (noise/sensitivity)
- Silent running: noise = Noise·25/100, sensitivity = Sens·150/100.
- Otherwise without relief: 50/125; thrust > 50 → noise = thrust, sensitivity = 175 − thrust. With relief: 100/100;
  thrust > 75 → thrust + 25 / 175 − thrust.
- Ducts: acceleration ×1.2 / ×0.8, stealth ×(1 − 0.2w) / ×(1 + 0.2w) (w = efficiency); then × Noise/Sens of the class
  /100.
- Visible in the sonar: police/torpedoes/depth charges at a distance ≤ clamp(sensitivity, 25, 150)·500.

## 16.8 Message window
`Message(kind, duration, text1..4, callback, clear, mute)`: the same texts/callback only extend the time; otherwise new,
and – when not muted and at sea – sound WARNING. Up to 8 lines, wrapped to the display width − 15. Kinds: 1 normal, 2/4
questions (Y/N/Esc/Enter via the commands 59/60/71). Drawn in the Socrates display: font 4, area (8,8,8) with a 10 px
margin, frame lines (200,0,0) 5 px around the text, lines centred in (200,0,0), spacing 2·line height. Without the
cockpit the same box centred on the screen. When it expires the callback, then clear. A new message replaces an open
question.
