# OpenSARAC – gameplay specification

These chapters describe the gameplay of "The SARAC Project" (SARAC.EXE, build 5.7.2000, version 78) as OpenSARAC
recreates it: flows, formulas, constants and data sources. Together with the format descriptions in `docs/formats/`
they are meant to be enough to write a client that loads the original game data. Evidence (addresses, functions of
the original) is given sparingly; the code has more. Deviations and assumptions: chapter 22 and `docs/deviations.md`.

## Chapters
| No. | File | Content |
|---|---|---|
| 0 | `00_README.md` | conventions, units, helper functions |
| 1 | `01_game_flow.md` | program flow, states, loading screens, tick, sea timer |
| 2 | `02_data.md` | data sources, containers, encryption, file overview |
| 3 | `03_submarine.md` | ship classes, driving physics, attitude, depth, collision, docking device |
| 4 | `04_damage_devices.md` | devices, zones, damage, armour, repair, upgrades |
| 5 | `05_life_support.md` | oxygen, energy, leaks, light, artefacts, escape capsule |
| 6 | `06_cargo.md` | cargo grid, shapes, finding room, drag and drop |
| 7 | `07_weapons.md` | launchers, torpedoes, mines, nets, emitters, targeting |
| 8 | `08_animals.md` | species, distribution, paths, schools, attacks, carcasses |
| 9 | `09_harvesting.md` | resources in the terrain, tractor beam, catching, harvest all, winch |
| 10 | `10_cities.md` | cities, docking, entry, goods store, dry dock, shipyard, account statement |
| 11 | `11_economy_points.md` | prices, money log, salary, ranks, points, expulsion, beacon |
| 12 | `12_police.md` | police boats |
| 13 | `13_refineries.md` | refineries, ownership, economy, transports |
| 14 | `14_outposts.md` | outposts, control boxes, guns |
| 15 | `15_navigation.md` | map, autopilot, teleporters, cameras, dormant mode |
| 16 | `16_cockpit_hud_sonar.md` | views, cockpit, Socrates, HUD, sonar, alarm, messages |
| 17 | `17_input.md` | command table, dispatcher, key editor, joystick, force feedback, cheats |
| 18 | `18_world_rendering.md` | terrain, models, projection, fog, light, effects |
| 19 | `19_audio.md` | sounds, 3D sound, music |
| 20 | `20_savegame.md` | player files, save game format |
| 21 | `21_options_ui.md` | dialog system, message boxes, fonts, options, `sarac.cfh` |
| 22 | `22_open_points.md` | assumptions, own additions, approximations, multiplayer boundary |
| 24 | `24_multiplayer.md` | multiplayer rules (server): authority, visibility, diplomacy, prices, refineries, points, radio, combat games |

Reading order for a rewrite: 2 → 18 (loading and drawing) → 1 → 3 → 17 → 16 → 4–9 → 10–15 → 19–21.

## Conventions
- **Lengths** in centimetres (world unit). Terrain cell 4096 cm, world 1024 × 1024 cells (torus), origin in the centre
  of the map, +y up. Sea level y = 524288; depth = 524288 − y.
- **Time**: game tick 20 ms (50 Hz); timers in ms are decreased by 20 per tick; speeds in cm/s, step per tick
  `v·20/1000`. Display km/h = `v·36/1000`.
- **Angles**: yaw 4096 = 360°; pitch/roll internally 0x1000 = 45°; some motions use 1024 = 360° (stated).
- **Vectors**: directions and matrix rows (front, up, side) with length 1024; products `>> 10`.
- **Sine/cosine**: quarter-wave table at VA 0x5C7B04 with `trunc(1024·cos)`; `sin1024`/`cos1024` return values in
  ±1024. `acos1024` and square roots via tables (root: mantissa normalised to 13 bits, table `⌊√i·65536⌋`).
- **Integer arithmetic**: C semantics (division towards 0), `ftol` = truncation. `a·b/c` with a 64-bit intermediate.
- **Random numbers**: MSVC `rand()`: `s = s·214013 + 2531011`, result `(s >> 16) & 0x7FFF`. `rand(a, b)`
  (`FUN_0047b1f0`): swap if a > b, d = b − a; d < 10000 → `a + rand() % (d + 1)`, otherwise `a + (rand()·d >> 15)`.
  Fixed seeds are stated (e.g. animals `srand(1)`).
- **Colours**: RGB565 in the frame buffer; given as (R,G,B) with 8 bits.
- **Screen**: dialogs and HUD in 640×480 coordinates; the game scene per display mode (chapter 18.4).
- **Texts**: numbers like "text 235" are ids in `TEXT\TEXTS.GX$`. A client never shows built-in texts. Quotes of German
  texts are given in English translation.
- **Markers**: "**assumption**" = not proven; an id Axx refers to `docs/deviations.md`.

## Single-player boundary
In single player there is no server. Everything it provided (other players, wars, chat, refinery accounts, start
equipment) is listed in chapter 22. The game logic of these chapters is the client's in offline mode
(`/NoUsingVNet`); chapter 24 describes the multiplayer rules of the OpenSARAC server.
