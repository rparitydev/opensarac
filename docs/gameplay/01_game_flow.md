# 1 Program flow, states and tick

OpenSARAC: `game/flow` (`FrontEnd`), `platform/main.cpp`, `platform/app_*.cpp`.

## 1.1 Command line and modes
Language: English (default), `/Japan`, `/German` (file extensions: the first letter of the extension is replaced, e.g.
`.DLG` → `.GLG` → compiled `.GL$`; see "Editions" below). Game mode: 1 full game, 4 demo (`/Demo`), 5 AOL, 0x82 team combat, 0x83 free for
all (combat modes use the terrain `trn\saracc`). Single player: `/NoUsingVNet` (no network). `/FastStart`, `/Arena:n`.

### Editions
The original was sold in language editions; the installer started it with the language switch. The language decides:

| What | English | Japanese | German |
|---|---|---|---|
| text files (`TEXT\texts`, `trn\devices`, `trn\player`, `trn\sm_fish`, `city\ranks`, `cabin\onscreen`, `TRN\KLPHELP`) | `.txt` | `.jxt` | `.gxt` |
| item lists `TRN\SARACnn` / `TRN\SARACC00` | `.klp` | `.jlp` | `.glp` |
| dialogs (`.DLG`; sub-dialogs fall back to the English name) | `.DLG` | `.JLG` | `.GLG` |
| cockpit button files `cabin\sarac`, `cabin\saracc` (team combat) | `.cbn` | `j.cbn` | `g.cbn` |
| artefact names (built into `SARAC.EXE`) | FALSE, PHONY, MOCK, FAKE, DUMMY, BOGUS, USELESS, NULL, STEALTH, CLOAK, GHOST, SPEED, REPAIR, DEPTH, SHIELD, BLIND, DIVERT, DAMPER | as English | FALSCH, OFUNKT, WERTLOS, SINNLOS, DUMMY, ATTRAP, NUTZLOS, OWERT, LEISE, TARNUNG, SONOPRO, GESCHW, REPAR, STABIL, SCHILD, ANTISON, DUEPPEL, DAEMM |
| default keys: "yes" / jammer / blast wave emitter | Y / J / key left of 1 | Y / J / 5 | J / G / key left of 1 |
| key labels (modifiers) | Ctrl, Shift, Alt | own table | Strg, Umschalt, Alt |
| loading screen logo `DLG\logo` at (481, 0) | – | – | shown |
| "blocked" column of the radio participant list | J | J | G |

The Japanese edition has further branches (double-byte text input and wrapping, other line layouts, `resource.jsc`).

OpenSARAC has no installer that passes the switch. It detects the edition from the files: an edition counts as present
when at least 4 of its 7 text files exist and are not empty (a German installation contains an empty loose
`TEXT\Texts.txt`). With exactly one edition present that one is used, with several English (the original's default)
unless the user chooses: `--lang en|de|ja` or `Language = en|de|ja` in the user configuration (`opensarac.cfg`). The
console, the window title ("OpenSARAC 1.0.0 - German edition"), the server log and the self test name the edition in
use; a chosen edition that the data do not contain stops the program with a message that lists the editions found.
Supported and tested: the German release. English follows the table above but could not be tested without its data;
for Japanese the files are loaded, but its own layouts and double-byte input are not implemented (`docs/deviations.md`,
A300).

OpenSARAC's own on-screen lines (docking hint, tractor beam line, key line) come from `config/lang/<en|de>.cfg`
(`docs/formats/own_texts.md`) in the language of the edition (Japanese: English).

## 1.2 State machine
A global "next state" pointer is called every frame. Dialogs: `Dlg_Show(next state, file, handler)`; on closing, the
result holds the id of the triggering element, then the next state follows.

```
Start → loading screen 1 → CODENAME.DLG ─3→ full game ─┐   (4 free for all, 5 team combat, 0xB end)
                                                        ↓
                       ENTER.DLG (main menu): 3 options, 4 game, 5 back to the code name, 6 credits
                                                        ↓ 4
             save game exists? ─yes→ home city (after dormant mode: the sea)
                                └no→ TITLES.DLG → SEL_CITY.DLG → (full game) BREEFING.DLG → home city
City: entry (chapter 10.3) → SEL_DEP (city screen) ↔ departments; lock → loading screen 2 → sea
Sea ↔ screens (cargo bay B, map M, cameras C, options Alt O, dormant mode Esc, refinery, outpost)
```
- Titles/briefing: pages with 3 back, 4 next, 5 end (titles → city choice; briefing → home city). Placeholders
  `[st_playername]`, `[st_cityn]`.
- SEL_CITY: buttons 1..4 (Passage, Gabriel, Janus, Demeter) choose, 6 Ok sets the home and the start capital
  (chapter 11.1).
- Code name: a new name → a new agent (licences cleared). An existing save game is loaded (chapter 20).
- "Leave game" (city region 80): question 85 → end of the program (save game written).

## 1.3 Loading screens
- **Program start**: background `DLG\PODLO`, German logo `DLG\logo` at (481,0); bar: white frame (49,399) 542×22,
  text 36 "Loading project S.A.R.A.C." (font 22, (16,252,200), centred above y 390), fill (50,400) 20 px high,
  `540·n/300` wide. Steps: +5 fog, +3 classes, +3 object lists, +3, +3 cities, terrain +15, +3 per ground texture (12),
  +5 `trn\surface`, +5 `trn\gradient`, +1 per city object (176), +2 → end at 256/300. No video (`AVI\SARAC.AVI` is
  missing).
- **Going to sea** (city, outpost, dormant mode): in a city its rendered view with the name (font 22, (16,252,220),
  top 35) and text 37 "Leaving docking zone"; otherwise PODLO with 38 "Leaving dormant mode" or 223 "Leaving outpost"
  (+ "Outpost is deactivated" in red without an owner). Bar total 80: +20 sounds, +10 +10 particles (only with "visual
  effects"), +5, +10 animals, +10 → 65/80 (45 without effects). The world stands still meanwhile.
- Leaving a refinery: no loading screen.

## 1.4 Tick
- **Physics and game tick 20 ms (50 Hz)**: every timer −20 per tick, integration `·20/1000`. The elapsed frame time is
  split into 20-ms steps (the remainder is kept for the next frame).
- Key handlers receive hold times in ms (chapter 17.3) and compute `ms/20` steps or set timers.
- Frame-based (not in the tick): camera, drawing the sonar, particles, deformations (frame clock in ms); sprite
  animations run in the tick (+20 ms).
- **Sea timer**: when the player leaves the sea view for a screen (cargo bay, map, cameras, options, help,
  refinery/outpost screens, departments from the sea), the world (`Movers_Tick`: every vehicle, animal, weapon,
  refinery, life support) keeps running as a 200-ms timer, at most 50 ticks per call; input, camera and sound of the
  sea rest. Returning to the sea removes the timer. F1 keeps running in the sea view. In a city (docked) the world
  stands still.
- Clock: system time for the salary (chapter 11.6), the money log and dormant mode; frame clock (ms) for motions and
  time stamps.

## 1.5 Order per sea frame (simplified)
1. Input: key/joystick queue → commands (chapter 17), mouse in the cockpit.
2. Ticks (per 20 ms): player (chapter 3.2: speed, attitude, collision, depth, life support, damage), weapons/torpedoes/
   mines/net (7), animals (8), harvesting/beam (9), police (12), refineries/transports (13), outposts (14), autopilot
   (15), effects (18.7).
3. Docking check city/refinery/outpost (10.2, 13, 14).
4. Camera (16.1), scene (terrain, objects, effects, particles; 18), cabin/cockpit/HUD/sonar (16), message window.
5. Sound (19.2), music.

## 1.6 End of the game and death
- Hull destroyed → escape capsule (chapter 5.6), the wreck breaks into debris, beacon (11.10); next city: a mandatory
  purchase at the shipyard.
- Dormant mode (Esc): chapter 15.5.
- Quitting the program writes the save game.
