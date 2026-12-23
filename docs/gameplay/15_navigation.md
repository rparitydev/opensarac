# 15 Navigation: map screen, autopilot, teleporter, cameras, dormant mode

OpenSARAC: `world_outposts.cpp` (teleporter, autopilot), `world_hud.cpp` (map), `sub.cpp`, `flow_nav.cpp`.
With the map screen open the world keeps running in the 200-ms timer as with every screen at sea (chapter 1.5); the sea
loop (input, camera, sound) rests.

## 15.1 Map screen `DLG\NAVIG\AUTOPILO.DLG` (key M, text 464)
- Widgets: 97 map `gamemap` (450×450 at (0,15), Japanese `gamemapj`), 36 autopilot ON/OFF (67/68), 26 height (m),
  4 cameras, 5 dormant mode, 6 ok, 7 view, 8 camera list, 11 cancel, 35 photo list, 29..33 info lines, 38/39 hint.
- Projection: column = x/4096 + 512, row = 512 − z/4096 − 1, pixel = column·450/1024. Click → x = (px − W/2)·0x400000/W,
  z = (H/2 − py)·0x400000/H (pixel exact), y = ground + height·100.
- Opening: point = the current autopilot point, height = (y − ground)/100, or 20 without a point.
- Info lines: 30 depth, 29 height (list), 31 "compass course:" + " %d degrees", 32 "distance:" + 3D/100 m, 33 time
  `|course diff|/10 + 5` s (+ distance/target speed at a horizontal distance > 4000; 0 cm/s → "*****"; + 15 when moving
  without the autopilot; + |Δy|/2000).
- Ok: silent running → OK box 118/125; without a point → close; invalid height → 613 (height 20); h < 4 → message "4";
  h > (sea − ground + 29500)/100 → maximum; water depth `sea + (300 − h)·100 − ground` outside 5000..390000 → a
  question; a path through a city rectangle → a question with the city name (the path is split at the world edge); then
  set the autopilot.
- Map markers: player (255,0,0) with a course line (front >> 5), target (80,255,180) with a line, cameras (255,255,0)
  cross ±2, own refineries (0,0,255), outposts.

## 15.2 Autopilot
- Setting: on, point set, phase 1, target. Alt+A toggles: on → off; without a point text 277; silent running → no;
  otherwise on + text 278.
- Switched off by every control key (thrust, yaw, pitch, docking …): text 167 "autopilot switched off"; target reached:
  text 397 (5000 ms), point deleted.
- Phases (in the player tick):
  1. Level pitch/roll, engine on, thrust 0 → 2.
  2. Wait for speed 0 and attitude 0; horizontal distance (wrapping) < 15001 and ≤ braking distance + 1000 → 5,
     otherwise 3.
  3. Turn: n = n(target − pos); acos(n·course) ≤ 0x32 → 4 with thrust 100; otherwise turn the course 3 units (1024 =
     360°) towards the target (matrix set directly).
  4. Travel: distance < 15001 and < braking distance + 500 → 5 (thrust 0). Track the course; obstacles (solid objects
     whose box one of the three 15000 cm rays from the stern left/right/centre intersects): top edge + 500 → at d < 501
     stop and rise, with too little rise time rise; otherwise hold the target height above the ground (depth < 6000 →
     sink, > 387000 → rise, ±500 band, half the climb rate).
  5. Brake to speed 0 (obstacles against the braking distance) → 6.
  6. Vertically to the target height; |Δy| ≤ sink rate·80/1000 → done. Ground contact → done.
- In phases 3..5 the autopilot matrix stays; in 3..6 the vertical/yaw model does not run; phases 1..3 thrust 0.
- Braking distance: speed steps without thrust down to 0, sum of speed·0.02.

## 15.3 Teleporter
- Per city a teleporter object `object\teleport\tel.ob` with 8 landing places (`Teleport (x,y,z)`). Entering (player
  < 1000 cm from a landing place, edge) → stop → `TELEPORT.DLG`.
- Info lines: 31 course, 32 distance (3D, m), 35 price = distance/10 credits, 36 credits.
- Ok: height < 4 → 4; above the maximum → maximum; water depth at the target outside 5000..390000 → a question (ok jumps
  without the price check and without paying – an original quirk); too few credits → message; otherwise jump, credits
  − price, log 214.
- Jump: a target closer than 50000 to a city rectangle → x or z to the nearest side ± 50000. Autopilot off, message 214
  (5000 ms), sound TELEPORT with a cross-fade.

## 15.4 Cameras (photos)
- Key C (text 466) or the button "cameras" → `PHOTO.DLG`: 32 name, 21 photo list, 7 view, 9 delete, 2 autopilot,
  5 dormant mode, 11 cancel. Enter in the name field: a new name → camera at the player position + (0,500,0) with the
  player orientation.
- Cameras are waypoints (lists in AUTOPILO/TELEPORT set the point; height = (camera y − ground)/100).
- Camera view: arrow keys turn (row1 ∓= row3·t/1024 or ±row2·t/1024, t = ms since the last turning step, ≈ 56°/s),
  Num5 → initial state, Esc → back. The saved camera stays unchanged.

## 15.5 Dormant mode (ending a session at sea)
- Access: Esc at sea (except destroyed) or button 5 → `GO_DORM.DLG`: question "Do you really want to switch to dormant
  mode?"; at a water depth > 390000 instead the warning "Too deep … the SARAC would be destroyed"; artefact hint.
- Sequence: state 1 (capsule 3): autopilot and engine off, sinking with half the range (rate 1.0), message 232
  "switching to dormant mode", first tick sound WARNING; ground contact → state 2: stop, counter +20 ms per tick,
  message with seconds; from 10000 ms state 3, position saved, end of the session.
- Next start: depth damage for the waiting time (chapter 3.9), then straight to the sea (loading screen 38 "leaving
  dormant mode").
