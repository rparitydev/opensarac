# 14 Outposts and missions

OpenSARAC: `src/game/outposts.*`, `world_outposts.cpp`.

Multiplayer rules of the server (owner, war with the parent city, recapture/conquest orders 0x73/0x75): chapter 24.

## 14.1 File `CITY\REMOTE.TX$` (at most 12 entries)
| Key | Meaning |
|---|---|
| `Remote` … `End` | block |
| `SupplyShop` / `Repair` / `Upgrade` | kind 1 goods store / 2 repair / 3 upgrade |
| `X v` / `Z v` | `(v − 512)·4096` / `(512 − v)·4096` cm (map grid 1024) |
| `DX v` / `DZ v` | extent `v << 12` |
| `Object ob a b (dx,dz) Docking (x,y,z)…` | building at (a·100, b·100), local docking points |
| `Platform ob ob2 a b (dx,dz)` | control box platform (`ob` empty, `ob2` with a box), up to 8 |
| `EnergyGun ob a b (dx,dz)` | energy gun of the previous platform, up to 8 |

Original: 12 outposts, 4 each of supply shops (build1, 1 docking point), repair (build2, 2), upgrade (build3, 6);
8 platforms and 8 guns each. World position of the parts `(X + a·100, Z + b·100)`, rotation `(dx,dz)`: local (x, z) →
`((x·dz + z·dx) >> 10, (z·dz − x·dx) >> 10)`.
Buildings/platforms stand on `ground(origin) − smallest y of the model` and are aligned to the ground normal (front =
n(side × N), side = n(N × front), up = N). Guns are not aligned.

## 14.2 Ownership
- Fire a `CITY_n_CONTROL_BOX` (weapon bay) with the tractor beam onto an outpost platform. Messages: refinery platform
  chosen 336/337 "wrong control unit"; no platform 236/217; occupied 237/219; ship moving 140/238; path blocked
  599/600.
- Box flight: start 5 m in front of the SARAC, 500 cm/s to the part point of the platform; occupied on arrival →
  salvage object.
- Owner = the city whose boxes stand on **all** platforms, otherwise 0. With an owner the message "%s %s" (city + 281
  "outer") + kind (47 goods store / 282 repair buildings / 283 upgrade buildings) + 239 "is activated" (5000 ms).
  Offline all platforms start empty (owner 0).
- Map marker: a square frame ±2 in the city colour, or the neutral colour without an owner.

## 14.3 Docking
Every frame (not destroyed): player inside the outpost rectangle → per docking point (closer than ship radius + 800, gate
normal against the direction of travel > 60°). Refusals (3000 ms): without an owner 224/213 "outpost out of order";
combat mode 334/335; war 111/112; expelled 111 + 115 + "%s %s" (110, city). Always allowed with the capsule or a beacon
of the city. Then the docking run as for cities (chapter 10), exit centre + normal·(range + 1300).
- Department: kind 1 → goods store, kind 2 → dry dock repair only, kind 3 → dry dock upgrade only (price lines hidden).
  **Quirk**: the switches are never reset → after an outpost visit the restriction also applies in the city dry dock.
  Prices of the owner city.
- Leaving: loading screen with text 223 "Leaving outpost" (without an owner additionally 224 255 in red).

## 14.4 Combat
- Platform hit by the player: flag "has attacked city X"; box damage += damage while < 250; the next hit destroys the
  box → message "%s %s" + kind + 255 "is deactivated", owner 0.
- Explosion of lying mines: pre-filter < 20000 cm to the outpost corner; per platform 3D < 2500 (full < 1500, otherwise
  ⅓).
- **Energy guns**: active while the player is < 90000 cm away; per gun every 2000 ms: city = box of the platform
  (without a box 5); target = a player with the attacker flag of this city, distance ≤ 50000; lead target + speed·
  distance/5000; no shot if gun and target lie on different sides of the building in x and z or the target is below the
  ground. Laser `object\weapon\laser\laser.ob`: 5000 cm/s, range 50000, damage 10. Muzzle = gun + (0, 0x21C, 0).

## 14.5 Missions
Order list (at most 24 `{key, id, price, x}`): in single player only `{1, 40, 1000, 25000}` = the Bronnis order: goods
40 are bought in Passage for 1000 and give +100 points per sold container (MissionMaterial). It never ends. Further
orders only through the server.
