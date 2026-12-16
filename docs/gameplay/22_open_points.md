# 22 Limits: deviations, own additions, multiplayer

The complete list of every assumption, approximation and own addition with its ID and state is in
`docs/deviations.md`. Here are the points a new client has to know because they cannot be derived from the original or
deviate on purpose.

## 22.1 Not determinable offline (assumptions)
| ID | Point | OpenSARAC |
|---|---|---|
| A72 | ~~start equipment of a new agent~~ (confirmed: `FUN_004169f0(1)`, chapter 11.1); only old save games without tanks remain open | large oxygen balloon + large energy cell on the first free slots |
| A169 | refinery sale price to the home city (offline only defined for Passage) | for every home city 1..4 |
| A171 | order of the key schemes (`_findfirst`) | creation order (birth time) |
| A174 | location of the screenshots | player folder instead of the game directory |
| A175 | F1 overview: which keys close it | every executed command |

## 22.2 Own additions (the original does not have them offline)
- Save game (A09, A138; chapter 20) incl. mines, carcasses, refinery/outpost state, transports, cameras.
- `sarac.cfh`, `money.dat`, key schemes in the save game folder instead of the game directory (A108, A161).
- Laptop substitute keys for commands without their own key, a WASD free camera in the seraphim view (A141).
- Held driving keys are released when leaving the sea (A189).
- Default keys: sink on Page Down, roll left/right on Home/End (original: Home = sink, End = roll left, Page Down = roll
  right) (A194).
- BLOWTANK/FILLTANK (start of rising/sinking) fade out in 300 ms after the rising/sinking state ends; the original plays
  them in full (12.9/11.7 s) (A193).
- The game data are read from the user's own installation (`--data`, `OPENSARAC_DATA`, `GameDir`), checked with a
  guide on failure (A295).

## 22.3 Technical approximations
- Rasterizer with a z-buffer instead of the facet order; transparent facets afterwards, cones back to front (A158).
- Order of point lights added in the same frame (A140); ground bubbles: emergency brake and start value +0x24 (A166).
- Kingpin object test as for the torpedo (A186); F11 description only with German/English indentation (A179).
- Back-face test: a facet with a point behind the camera always counts as visible (A198).
- Refinery support test against every main object instead of only those of the cell (A192).
- Fog per pixel with blending instead of whole levels per scan-line span (A201, kept for now).
- Joystick/force feedback via SDL (A180–A184), cheat characters from key codes (A188).
- MIDI synth on Linux (A143); camera display without point lights (A185); debug boxes (A187); Ctrl-D times (A173).

## 22.4 Multiplayer
Server login, arenas and combat modes (team combat, free for all, terrain `saracc`), other players' SARACs and towing
them, radio/chat/agents' meeting point/jammer, trade and money transfers between players, wars between cities, member
counts (start capital), refinery conquest and refinery account, outpost missions beyond the fixed Bronnis order list,
catching small fish with nets, tower targeting (`tower.ob` combination 3).

All of this is implemented in OpenSARAC (client `opensarac --connect`, server `sarac_server`). Rules from the player's
view: chapter 24; server operation: `docs/server.md`; protocol: `docs/protocol.md`.
