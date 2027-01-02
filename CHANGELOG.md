# Changelog

All notable changes to OpenSARAC. The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), versions
follow [Semantic Versioning](https://semver.org/).

## [Unreleased]

## [1.0.5] – 2027-01-02

The game and the server behave as in 1.0.4; clients and servers of 1.0.3, 1.0.4 and 1.0.5 work together (network
protocol 56).

### Added
- Style tools for contributors: `.clang-format` close to the existing formatting, a curated `.clang-tidy`, and
  `tools/tidy_report.py`, which measures the readability of all files or, with `--changed BASE`, checks only the lines
  changed since `BASE`. Single-letter names are reported except loop counters, coordinates and the pairs that are
  obvious in context (width and height, colour channels, lambdas comparing two values). The CI runs that check on every pull request; in 1.0.5 its findings are warnings, from 1.0.6
  they fail the run (`CONTRIBUTING.md`, "Style").

### Changed
- Code readability (no change in behaviour; every step checked against the full self test output):
  - Names say what a value means, with its unit, in the whole server (message handlers, database, stores and checks),
    the whole network layer, the online session, the transport ships and the network tests; header and definition
    use the same parameter names.
  - Types instead of number codes: weapon types, damage kinds, animal events and transport messages are `enum class`
    types (the values on the wire stay the same).
  - Shared definitions instead of copies: the 20-ms tick (`game/tick.h`), the π constants (`core/math_constants.h`),
    the fixed-point helpers for normalising and cross products (`core/fixmath.h`, with a bit-exact test), and named
    option structures instead of rows of loose numbers and flags.
  - Long functions split into named steps: no function is longer than 300 lines any more (before: 9), among them the
    online session's frame, the 20-ms step of the world, the front end, the application's event loop and frame, the
    sonar display and the world's construction.
  - The self test's hooks into the world live in the self test (`TestWorld`, `tests/selftest/test_world.h`) instead of
    `game/world.h`; the long network tests are split into named scenarios with a given / when / then comment.

## [1.0.4] – 2026-12-29

### Fixed
- A bleed reported by another player with a point that the animal's model does not have no longer makes the client
  read past the model's point list; the server refuses such a report (A322).
- The image viewer (`--viewer`) showed no images and the screenshot mode with `--asset` crashed (since 1.0.3).
- Explosions, clouds and the other animated sprites of the sea lasted one tick (20 ms) longer than in the original, and
  some frames changed one tick late: their clock now counts whole milliseconds like the original.
- Damaged oxygen and energy containers leaked faster than in the original at frame rates other than 50 per second
  (20 % faster at 30 and 60 frames per second, almost three times as fast at 144): the leak now runs in the same
  20-ms ticks as the consumption.
- Numbers on the command line and in the server's configuration are checked: `sarac_server --port 70000` used port
  4464 and `--port abc` port 0, `EconomySaveSeconds` and `MineSaveSeconds` turned any text into one second, and the
  client's numeric options took any text as 0. Such values now stop the start with a message naming the option and
  its range.
- The server no longer loses credits, a refinery's state or the refinery bonus without a trace when the database
  refuses a write (disk full, locked file): such writes are counted, logged and done again once the database takes
  them (A323).

### Changed
- The screenshot mode (`--shot` with `--fire`, `--capsule`, `--debris`, `--sim` and the other timed options) counts its
  simulated time in whole ticks and runs exactly the given time; before it often ran one tick (20 ms) longer.
- Code structure: the world (`World`) is broken into subsystems with their own state. Each was secured by a test of
  its behaviour before the move and has a test of its own that runs without game data; the game behaves the same.
  - Shared services: the world hands its clock, texts, messages, sound, submarine, terrain and objects to subsystems
    as one context (`game/world_context.h`, `game/world_objects.h`); the HUD message window and the scene object types
    are their own types.
  - Cameras: the orbit camera of the external view and the view of a remote camera (`game/view_cameras.*`).
  - Displays: the sonar display and its second view (`game/sonar_display.*`), the cockpit's Ernte (harvest) list
    (`game/harvest_list.*`).
  - Effects: the animated sprites of the sea with their emitters (`game/sprite_effects.*`), floating particles and
    ground bubbles (`game/sea_ambient.*`), the debris of destroyed objects (`game/debris_field.*`), the smoke and spark
    trails (`game/smoke_trails.h`).
  - Devices: the harvest beam (`game/harvest_beam.*`, carcass type `game/carcass.h`), the glide through a docking gate
    and docking to another player (`game/dock_run.*`), the winch and the tow with a towed SARAC
    (`game/winch_tow.*`), devices in flight such as the torpedo tower, control box and refinery unit
    (`game/flights.*`).
  - Weapons: the damage rules of hits and blasts (`game/blast_rules.h`), a torpedo's type and its own steps
    (`game/torpedoes.*`), the outposts' energy gun lasers (`game/outpost_lasers.*`), the mines' contact rules, now
    shared by the world and the server (`game/mine_sim.h`), the copies of other players' weapons
    (`game/weapon_copies.*`).
  - Animals: the square index for near searches and online squares (`game/animal_grid.*`), the pieces of a carcass
    (`game/carcass_pieces.*`), bleeding (`game/animal_bleeds.h`).
  - Places and ships: the transport ships (`game/transports.*`), the world side of refineries
    (`game/refinery_links.*`) and outposts (`game/outpost_links.*`; the refusal rule is shared in `game/outposts.h`),
    the police boats' network rules (`Police`).
- Screenshots (`--shot`) place the animals the same way every time; the full test now also runs the program in this
  mode.
- Self test: the network tests are split into one file per area (`net_combat.cpp`, `net_cargo.cpp`, … in
  `tests/selftest/`) and share one rig for the server and the scripted clients (`NetRig`).
- Self test: the cargo test logs its second client in only after the first is online (the city members come with
  the login answer only); before, it failed rarely under load.

## [1.0.3] – 2026-12-25

### Fixed
- Online, a jump (teleporter, restart) could rarely be refused and the submarine put back: the server's answer to the
  report before the jump could clear the jump mark of the next report.

### Changed
- Code structure: the front end (`game/flow.cpp`) is split into one file per area (`game/flow_*.cpp`); the rest of
  `platform/main.cpp` follows: the world picture and HUD (`platform/app_world.cpp`), the screenshot mode
  (`platform/app_shot.cpp`) and the window's events and frames (`platform/app_loop.cpp`) around one state (`platform/app.h`).
- Code structure: the world (`game/world.cpp`, 12,000 lines) is split into one file per area (`game/world_*.cpp`); the
  `World` class itself is unchanged. Breaking it into subsystems with their own state follows in 1.0.4.

### CI
- The check-out step is written once per workflow file and reused by the other jobs.

## [1.0.2] – 2026-12-22

**Clients and servers of 1.0.1 and 1.0.2 do not work together** (network protocol 56). Update both; a client of the wrong
version is now told so, with the server's version and download page.

### Added
- Choose the server in the game: a line on the code name screen names it; F2 or a click opens a prompt with the last
  eight servers (Up/Down to pick, Del to forget one, empty for single player).
- Change your password at the login: F3 after the old password.
- Device keys: after the first login with the password, a key of this computer (`opensarac.key`) logs you in from then
  on; the password stays the way back and to other computers. `DeviceKey = off` in `opensarac.cfg` switches it off;
  servers keep at most `MaxDeviceKeys` per agent, `sarac_server --reset-password` removes them.
- Every message after the login is sealed: a relay on the network path can neither change nor repeat messages.
- First start: when no game folder is found, the game asks for it in the system's folder dialog. A folder above the
  game or the CD is enough; the game is searched up to three levels below.
- Screen size: Options → Graphics → screen resolution offers 854×480, 1280×720, 1600×900, 1920×1080 and "Window" after the
  original's sizes (also `--res 1280x720`, or `Resolution` in `opensarac.cfg`). The 3D view is drawn at that size, wider
  screens see more to the sides; the cockpit, its displays and the dialogs stay 4:3 in the middle.
  640×480 stays the default. The 3D view is drawn in software: large sizes need a fast computer.
- The main menu and the other login screens show a live scene of a SARAC over the sea floor instead of the still, at
  every screen size.
- Wider screens: the city screens show the city across the whole width; beside other menus and dialogs the picture
  fills the sides blurred and darkened (`Borders = black` in `opensarac.cfg` keeps them black), in the cockpit the cabin
  goes on to the screen's edges.
- Alt+Enter switches between window and full screen everywhere.
- Server: `DownloadUrl` names the page an outdated client is sent to.

### Changed
- The server chooses the gate a submarine leaves a city through; the first position report after the login must lie
  there. A jump out of a city is accepted only at a gate.
- When the connection breaks while playing, the game shows the original "connection lost" screen and returns to the
  login, where "Spiel" connects again (the original ended the game).
- Code structure: the client's online session (`src/online/`), keyboard and joystick (`platform/keys_sdl`,
  `platform/joystick_sdl`), the server's message handlers (`server/server_*.cpp`) and the self test (one file per area)
  are split out. The rest of `platform/main.cpp` (world picture, HUD and event loop) follows in 1.0.3.

### Fixed
- At other screen sizes than 640×480, entering a city after the sea drew the city view and the shipyard preview with
  the wrong size and projection.
- Linux: the game crashed on every exit.
- Typing an "f" in the agent name switched to full screen.
- Leaving a city online asked the server for the gate twice and waited three seconds.
- Linux: the folder dialog of the first start needs `xdg-desktop-portal` or `zenity`; without them the game now says so
  and names the other ways.

## [1.0.1] – 2026-12-20

**Clients and servers of 1.0.0 and 1.0.1 do not work together** (network protocol 52). Update both.

### Added
- Accounts: every agent on a server is protected by a password. The first login with a name sets it, also for agents
  from a 1.0.0 server. The password is never sent or stored.
- `opensarac --password-file <file>`, `sarac_server --reset-password <agent>`.
- Limits per address for wrong passwords, new accounts and unfinished logins.
- The client stores `--connect` and `--name` in `opensarac.cfg` (`Server`, `Name`) and uses them when they are not given;
  `--offline` starts the single player game anyway.
- The connection screen says why a connection failed (unknown server name, no answer).

### Fixed
- Goods store: the category and goods lists ran out of their panels; they now show a window that the arrow buttons beside
  them scroll. As in the original, the lists open with a click on an empty bay or device place, goods that do not fit
  there are dark, and the purchase closes them again. Buttons that do nothing at the moment are grey. Choosing a good replaces the introduction text with its data, and F11 describes it.
- Online, leaving Janus, Demeter or Passage for the first time after the login put the submarine beside Gabriel. The
  client now reports its position only once the exit gate is known.
- Online, the server refused trades, repairs and purchases in the home city between the login and the first departure.
- `--connect` accepts host names, and 27100 is used when no port is given, as the help always said.
- Windows package: the Visual C++ runtime is included; without it the programs did not start on some computers.
- Linux package: no longer needs the distribution's `libprotobuf.so.32`; the README names the supported systems.
- `SHA256SUMS`: the line of the Windows package had a wrong line ending, so `sha256sum -c` failed for it.

## [1.0.0] – 2026-12-19

First public release.

### Added
- Client (`opensarac`) for macOS, Linux and Windows that runs the complete single player game with the data of an
  installed copy of "The SARAC Project": cities and departments, harvesting, animals, police, weapons, refineries,
  outposts, navigation, autopilot, teleporters, dormant mode, save games, options, key editor, joystick and force
  feedback.
- Multiplayer server (`sarac_server`) with an own network protocol (version 51): other players, combat, towing, docking,
  trade, radio and private chat, city economy with prices and orders, wars, refinery and outpost ownership, team combat
  and free for all.
- Server-side checks of every state-changing message (movement, hits, environment damage, cargo, credits, points,
  ownership, radio) and complete persistence of the game state in SQLite.
- Documentation of the game systems, the original file formats, the protocol, the server and every deviation from the
  original.
- Language editions: the edition of the game data (English, German, Japanese) is detected from the files, can be
  chosen with `--lang` or `Language =`, and is shown on the console and in the window title. OpenSARAC's own on-screen
  lines are translated in `config/lang` (English, German).
- `opensarac --help`.
