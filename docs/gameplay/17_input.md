# 17 Input: command table, dispatcher, key editor, joystick, force feedback, cheats

OpenSARAC: `keymap.*`, `joystick.*`, `cheats.*`, `platform/app_loop.cpp`.

## 17.1 Key codes
DirectInput scan codes < 0x80 (the window procedure reads lParam bits 16..23 → extended keys share the code of their
numpad counterpart: arrows = Num 8/4/6/2, Page Up/Down = Num 9/3, Home/End = Num 7/1, Insert = Num 0, Num Enter =
Enter). 0x7F = no key; 0x64..0x6D = joystick buttons 1..10.
Modifier bits: 0 Ctrl, 1 Shift, 2 Alt, 3 (8) = once on press (otherwise while held), 4 (0x10) = on release (unused).
Labels (German release) "Strg "/"Umschalt "/"Alt " + key name.

## 17.2 Command table (108 entries, default = `DLG\OPTIONS\GAME.KBD`)
Entry: handler, binding 1 (mod, code), binding 2, text id, group (1 driving, 2 views, 3 camera, 4 devices/weapons,
5 radio, 6 screens, 7 settings, 8/9 debug), context mask (bit 0 dispatched, bit 1 only after entering the world, bit 2
visible in the editor).

| # | Key 1 | Key 2 | Text | Command |
|---|---|---|---|---|
| 0 | Num+ (hold) | – | 402 | increase thrust |
| 1 | Num− (hold) | – | 403 | decrease thrust |
| 2 | Num* (hold) | – | 404 | increase reverse thrust |
| 3/4 | ← / → (hold) | – | 405/406 | yaw left/right |
| 5/6 | ↓ / ↑ (hold) | – | 407/408 | pitch up/down |
| 7/8 | Page Down / End (hold) – OpenSARAC: End / Home (A194) | – | 409/410 | roll right/left |
| 9/10 | Page Up / Home (hold) – OpenSARAC: Page Up / Page Down (A194) | button 7 / 6 | 411/412 | rise/sink |
| 11 | Num5 | – | 413 | trim ("no bubbles") |
| 12 | E | – | 414 | start/stop engine |
| 13 | Insert | – | 415 | quick stop |
| 14 | Q | – | 416 | silent running on/off |
| 15 | L | – | 417 | light intensity |
| 16 | F2 | button 3 | 418 | cabin view |
| 17 | F4 | button 2 | 419 | outside view |
| 18–23 | F5..F10 | (F10: button 4) | 420–425 | look ahead/port/astern/starboard/up/down |
| 24 | F11 | – | 426 | seraphim perspective |
| 25–30 | Alt 1..6 (hold) | – | 427–432 | turn/zoom/tilt the F4 camera |
| 31 | S | – | 433 | sonar radius |
| 32 | F3 | – | 435 | sonar view on/off |
| 33 | Alt S | – | 434 | sonar view (relief/circles) |
| 34/35 | Tab / Shift Tab | button 10 / – | 436/437 | cockpit mode forward/back |
| 36 | D | – | 438 | docking device |
| 37 | K | – | 439 | winch/kingpin (9.6; towing only in multiplayer) |
| 38 | T | button 8 | 440 | tractor beam |
| 39 | H | – | 441 | harvest all |
| 40–43 | Alt ←/→/↓/↑ (hold) | – | 442–445 | move the beam point |
| 44 | Alt P | – | 446 | rescue capsule |
| 45 | Alt A | – | 447 | autopilot on/off |
| 46–49 | 1..4 | – | 653–656 | weapon bay 1..4 |
| 50 | 0 | – | 448 | next weapon |
| 51 | Space | button 1 | 449 | fire |
| 52 | ` (DE ^) | – | 563 | burst emitter |
| 53 | Alt Space | button 5 | 450 | ignite manually |
| 54 | Del | – | 451 | next target |
| 55/56 | [ / ] (hold) | – | 452/453 | harvest line up/down |
| 57/58 | Shift [ / ] | – | 454/455 | harvest category |
| 59/60 | Y (DE J) / N | – | 456/457 | yes/no |
| 61–65 | Enter, R, Shift R, J (DE G), X | – | 458–462 | radio/chat/jammer (multiplayer; the jammer costs energy) |
| 66 | B | – | 463 | cargo bay/finances |
| 67 | M | – | 464 | map/navigation |
| 68 | C | – | 466 | cameras |
| 69 | Ctrl R | – | 467 | radio |
| 70 | Alt O | – | 468 | options |
| 71 | Esc | – | 469 | exit (question → no, otherwise dormant mode) |
| 72 | F1 | – | 470 | main command overview |
| 73 | F12 | – | 471 | game help |
| 74 | O | – | 568 | refinery owner |
| 75/76 | Ctrl Num− / Ctrl Num+ | – | 473/474 | shrink/enlarge the 3D window |
| 77/78 | Ctrl Alt Num− / + | – | 475/476 | music quieter/louder |
| 79/80 | Alt Num− / + | – | 477/478 | sound quieter/louder |
| 81–88 | Ctrl F1..F8 | – | 479, 480, 482, 569, 481, 570, 571, 483 | detail level, ground/object textures, light effects, visual effects, explosions, mapping, low resolution |
| 89/90 | Alt F3 / Alt F2 | – | 628/629 | brighter/darker (D3D only) |
| 91–107 | Ctrl F12, Ctrl Alt F1..F4, Ctrl L, Ctrl Z, Ctrl D, Ctrl Tab, Alt R, Ctrl P, Ctrl E, Ctrl T, Ctrl B, Alt B, Shift J, Alt M | – | 493/484 | debug, screenshot (17.7) |

Language dependent after every load of GAME.KBD: text 563 Japanese key "5", otherwise 0x29; yes key German 0x24 ("J"),
otherwise 0x15; jammer German 0x22 ("G"), otherwise 0x24.

## 17.3 Dispatcher (every frame, A19)
- Key presses/releases go into a queue with a time stamp.
- Press: every command of the key with matching modifier bits 0..2 (otherwise, with a modifier held, those without) at
  once, with ECX = clock − event time (outside 0..20000 → 0); the key goes to the front of the hold list, "just
  pressed".
- Release: off the hold list; only commands with bit 0x10.
- Hold list: "just pressed" is only cleared; otherwise commands without bit 8 with ECX = clock − clock of the previous
  call (first 0), only if < 3000 ms.
- Handlers set timers (ms) or compute `ms/20` steps (chapter 3.3).
- Control commands switch off the autopilot (text 167); during silent running steering, the beam, harvest all, the
  docking device and the autopilot refuse with 118 + 125.

## 17.4 Silent running (Q)
Not destroyed, not docking, not in the capsule. Off → on: beam/winch off, engines/thrust/steering off, light 4 (only the
position light), docking device off, text 126 (3000 ms). On → off: text 127 (5000 ms), 5000 ms run-down, then the end
with the WARNING sound, light 1 (and the engines on if ended with E). A running dormant mode ends as silent running.
Sensor values chapter 16.7.

## 17.5 F1, F12, Esc, cargo bay commands
- **F1** main commands: grey picture, frame 2 px (16,252,220), title text 90 (font 13), two columns with the commands
  of the context bits 3 and 0 (group heads 485.. white), pages with "Page Down"/"Page Up" (red). The world keeps
  running; Esc closes, every executed command closes.
- **F12** help: topic from the situation (beam → CLAIMREF/TRBEAM; seraphim; docking device DOCKINGP; winch TOWING;
  dormant mode DORMANT; cockpit → COCKPIT/CMAP/CRADIO/CINFO/CHARVEST; camera view VCAMERA; in dialogs by dialog id:
  city, DRYDOCK, CSHIP, SUPLSHOP, PURCUPGR, CARGOBAY, MONEY, PLPLDOCK, AUTOPIL, DORMANT, CAMERA, TELEPORT, MANPLANT,
  REFOWNBR, REFOWNMS, REFOWNWH, REFCUSTS, REFOWN). Dialog `DLG\HELP\<topic>.DLG` with the halved current picture.
  Return/F12/Esc close, at sea also a view command (executed afterwards); other keys nothing.
- **Esc** = command 71: an open question in the message window → no, otherwise the dormant mode screen.
- **Cargo bay (B) at sea**: buttons 235 rotate, 237 activate (install; errors 229/230, magazine 228), 236 store
  (uninstall; 231), 238 overboard (dropped as salvage objects), 240 back, 244 money. Command keys: views (F2..F11) at
  once, the screen ends; B/M/camera/radio/refinery owner → the screen ends, the command after the return; others nothing.

## 17.6 Key editor (`KEY_SET.DLG`, options → peripherals → setup)
List of the commands with context bit 2 ("name\tkey 1\tkey 2"), scheme combo ("Default" + `*.kbdv` version 1 in the
player folder), new (`NEW_KEY.DLG`), delete (text 85), undo, ok, cancel. A double click in column 2/3 records a key (on
release; Esc/mouse click aborts); a double binding → `BUG_KEY.DLG` (ok: the other command loses the key). Default is
read-only (new first). File format GAME.KBD/`.kbdv`: u32 version 1, per command 4×u32 (mod1, key1, mod2, key2). The
chosen name is written to `sarac.cfh` only with "ok" in the peripherals dialog. OpenSARAC looks up scheme files without
regard to case (A297).

## 17.7 Debug and screenshot
Without the debug flag: Ctrl Z screenshot `SLIDE%03i.bmp` (24 bit); Ctrl D status line (frame rate, height, depth, x/z,
km/h, life); Ctrl Alt F1..F4 rasterizer switches. With the debug flag (cheat word): Ctrl F12 model boxes, Ctrl Tab jump
to a city rectangle, Alt R to the nearest outpost, Ctrl P to the nearest refinery, Ctrl E instant stop, Ctrl T teleporter
everywhere, Ctrl B/Alt B goods store/dry dock at sea, Alt M money at sea.

## 17.8 Cheat words
Typed characters (at sea and in dialogs) are checked against 26 words; a pause > 2000 ms or a wrong character → from the
start. Toggle the debug flag: text 615 (German "nvxpiyrw"). With the flag: `gfvfa/f/k/t/b/l/r` 100 damage on zone 0..6,
`zzzz` dormant mode done at once, `wryipxvn` invulnerable, `vfgf` warm-up times of the refinery units 60 s, `gggvvv`
Bronnis on every free place, `gggaaa` self-destruction, `fffwww` credits = 50000000. With the flag the credit checks are
skipped (shipyard incl. the rank lock, goods store, dry dock, teleporter, refinery). Online the server ignores all of
this (it checks every credit transaction itself).

## 17.9 Joystick
- Axes X, Y, Z (thrust), R (rudder), POV, 10 buttons (buttons = key codes 0x64..0x6D).
- Calibration `periph.cfh` (11 int32): Xmin, Xmid, Xmax, Ymin, Ymid, Ymax, Rmin, Rmid, Rmax, Zmin, Zmax. Dead zone
  (Xmax − Xmin)/16; scales (mid − min − dead)·2/3; rudder dead zone |Rmax − Rmin|/16; thrust stages p1/p13/p19 = Zmin +
  (Zmax − Zmin)·{1, 13, 19}/20.
- Per player tick: POV 0°/90°/180°/270° → view 8/7/6/5, centre → the previous view. Stick: `∓0x200·(distance − dead)/
  scale`, as key duration `ms = v·20/700` (≤ 20) on yaw/pitch; rudder `v·20/450` on roll; thrust: z < p1 → 100, < p13 →
  linear 100..0, < p19 → 0, otherwise −10 (only on a change ≥ |Zmax − Zmin|/25). Axis movement switches off the
  autopilot.
- Dialog `PERIPH.DLG`: 1 setup (key editor), 21/31/41 calibrate, check boxes 20 stick/30 rudder/40 thrust/70 force
  feedback, 60 ok (saves), 61 cancel (reloads).
- Calibration: window 610×200, font 21; stick: press button 1..4 at min/max/centre (texts 73–76); rudder/thrust with
  Return (77–82); invalid → texts 83/605/606.

## 17.10 Force feedback (14 effects)
| Bit | Form | Duration | Period | Strength | Trigger |
|---|---|---|---|---|---|
| 1 | sine | ∞ | 100 ms | 1000 | speed < 60 km/h |
| 2 | sine | ∞ | 100 ms | 3500 | speed > 89 km/h |
| 0x10 | sawtooth up | ∞ | 142.857 ms | 6000 | ground contact |
| 4 | sawtooth up | ∞ | 142.857 ms | 3000 | hull 25..49, depth 400000..450000, smoke |
| 8 | sawtooth up | ∞ | 142.857 ms | 4000 | hull < 25, depth ≥ 450000 |
| 0x20 | sine | ∞ | 125 ms | 4500 | teleport until the end of the cross-fade |
| 0x40 | square | 400 ms | 250 ms | 5000 | docking at a refinery |
| 0x80 | square | 800 ms | 200 ms | 7000 | destroyed |
| 0x100/0x200 | square | 200 ms | 200 ms | 4000/7000 | hit ≤ 50 / > 50 (direction by zone) |
| 0x400 | custom [0,5000,5000,5000,0] | 500 ms | | | harpoon/net |
| 0x800 | custom [0,10000,30000,0] | 400 ms | | | light/shock torpedo |
| 0x1000 | custom [0,20000,60000,60000,0] | 500 ms | | | heavy torpedo |
| 0x2000 | custom [0,−20000,−60000,−60000,0] | 500 ms | | | mines/depth charge |

Envelopes per effect: attack/fade times are taken over from the original effect definitions (A184, the envelope check
is postponed).
