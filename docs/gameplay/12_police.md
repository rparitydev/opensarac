# 12 City police MAAT

OpenSARAC: `src/game/police.*`, `World::updatePolice`.

Multiplayer: the OpenSARAC server runs the boats that attack a player with the same code (attack tick, shooting rule,
torpedo flight), decides their shots and stores their state (damage, destruction from damage 500, 15 s lock) –
chapter 24 and `config/server/police.cfg`.

## 12.1 Creation
Per city 0..3 (Passage, Gabriel, Janus, Demeter) 8 boats (model `object\maat\police\maat.ob`) with a pair of light cones
`object\lights\mmconeo.ob` at (0, −163, 500), direction (0,0,0x400), light mask 0x11. City rectangle from the city file
(x, z, width, depth).

| Field | Boats 0..3 (inner) | Boats 4..7 (outer) |
|---|---|---|
| side `n % 4` | 0 +z, 1 +x, 2 −z, 3 −x (u along, v outwards) | |
| line | half depth (or width) + 25000 | + 75000 |
| length | width (sides 0/2) or depth (1/3) | |
| sector v | half + 3000 … half + 49500 | half + 50500 … half + 100000 |
| sector u | ±v_max · width/depth (diagonals through the corners) | |

The constructor narrows the u range by city objects in the sector (distance 2000 + ⌊√(dx²+dz²)⌋/2 of the box).

## 12.2 Management (every frame)
Player outside "sector ± 100000" → boat inactive (not ticked, the state stays); if the player is at no boat of a city,
that city's attacker bit is cleared.

## 12.3 States
- **0 patrol**: time-based along the line at 500 cm/s, a 180° turn at the ends in 10240 ms (always the same way round),
  height ground + 500 (+ ground lift over the box corners). Start at the beginning of the line, direction +u.
- **1 wait** 3000 ms.
- **2 attack**: the course turns at most 0.628 rad/s, pitch towards the target up to ±65° at 0.314 rad/s (0 if the
  target is > 70° off the course); from 2000 cm distance and the target inside the movement area speed 500 cm/s (100
  at > 70° deviation); the height adapts at 1000 cm/s. Ends when the attack condition no longer holds → 3.
- **3 return**: projection onto the line; phase 1 turn/reduce pitch, phase 2 linear (distance/500, height/1000),
  phase 3 turn along the line → patrol.
- **4 new boat** (after a destruction): 2000 ms at the first docking point of the first city object (only then in the
  sonar), 4000 ms out, rise to ground + 20000 at 1500 cm/s, turn, fly at 1500 cm/s, align, sink to ground + 500.

## 12.4 Attack condition
No pause window (10 s after a debug teleport), player not destroyed, no capsule, not LEISE+TARNUNG, inside the sector
(|u| ≤ u_max, 0 < v ≤ v_max, outer boats from v_min, `|u|·depth < v·width`) and at most 15000 cm above the ground, and
**hostile**: not docked, and the attacker bit **or** (not a citizen, no beacon of this city, and war or expelled).
Attacker bit: a hit on the boat by the player (except a mine explosion type 4), mines/depth charges inside the city
rectangle + 100000.

## 12.5 Shooting
In an attack, ≥ 4000 ms since the last shot, 3D distance < 30000, target inside the cone `cos(0x56/1024 circle)`
(≈ 30°), no own torpedo under way → aiming; still in the cone after 2000 ms → a guided heavy torpedo (range 35000, vmax
6000, damage 100, start 1000 cm/s, held at the boat for 1000 ms).

## 12.6 Damage and destruction
Nets are ignored. Damage += amount; > 1000 → wreck (debris), a new boat (state 4), the gate of the first city object
opens (200 ms per frame, closes again at once), points: home city −15000 with expulsion; war/expelled +15000; otherwise
+7500 (chapter 11).

## 12.7 Sonar colour
Attacker red, home city blue, war/expulsion red, otherwise green.
