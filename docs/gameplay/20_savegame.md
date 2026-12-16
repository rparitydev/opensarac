# 20 Save game and player files

## 20.1 Original
An agent's progress (credits, ship, cargo, points, home) was kept by the server. Locally there are only `<name>.nmhv`
(settings: name char[32] and the blocks `sarac.cfh`, `periph.cfh`, `photocam.dat`), `sarac.cfh` (options, 0x9B bytes,
chapter 21), `periph.cfh` (joystick, chapter 17), `*.kbdv` (key schemes) and `money.dat` (money log, chapter 11). A
single-player client therefore needs its own save format. Format details: `docs/formats/savegame.md`.

## 20.2 OpenSARAC save game `<Prefs>/agents/<name>.sav`
Text file, one entry per line `<key> <values>`, first line `OpenSARAC-save 1`. Written atomically (tmp + rename) when
entering a city, when casting off or leaving an outpost, on refinery sales and on quitting (also from dormant mode).
Unknown lines are skipped; missing ones take start values. An agent with a save game starts via "game" straight in the
home city (or at sea after dormant mode).

| Key | Values |
|---|---|
| name, mode, home | agent name, game mode, home city 1..6 (0 = without a home) |
| credits, points, shipclass | credits, points, class index in `PLAYER.GX$` |
| banned | expulsion bits, last home city |
| salary | salary remainder in s |
| damage | slot, damage·10000 (damaged standard devices) |
| armor | slot, catalogue id, damage, upgrade mask |
| tanks / tank | count / slot, catalogue id, fill, damage (missing → two start tanks on the first free slots, A72) |
| cargo | catalogue id per bay (−1 empty) |
| cargoanchor, cargostate, cargofill | anchor (−1 own), shape 0/1 (rotated), fill (−1 full) per bay |
| cargoammo, cargodamage, cargoupgrades, cargopacked | magazine (−1 built in), damage, upgrade mask, refinery container per bay |
| weapon | active bay 1..4 |
| refinery | index, ownership state, unit stage per place; followed by refowner, refauto, refdamage, refplaced (set time s), refpoints (4 remainders), refgoods, refqueue, refproduced, refqueuemask, refproducedmask |
| transport / transportgoods | refinery, time, damage, city / goods, units |
| outpost | index, box city per platform |
| camera2 | x y z yaw pitch, matrix rows front/up/side, name |
| carcass | catalogue id, x y z, yaw, beacon points, home, ban, variant, position, up/front vector, damage |
| mine | kind (0 combat/1 floating/2 depth charge), position, direction, speed, sinking, timer, damage, lying, fixed, manual, smart |
| dormant | x y z, yaw, too deep, time (ms since 1970) |
| capsule | 1 = in the escape capsule (without a SARAC) |

Not saved (as in the original offline): licences, net, torpedoes in flight, animals and police (distributed anew from
fixed start values), timers of the refinery economy except the set times.

## 20.3 World restart
The world is built from the original data on every entry (terrain, cities, catalogue placement with fixed random
numbers, animals `srand(1)`, refineries/outposts from their files) and then overlaid with the saved differences
(refinery/outpost state, carcasses, mines, transports, cameras).

Multiplayer: the server keeps the agent (chapter 24, `docs/database.md`); the local save game is not used online.
