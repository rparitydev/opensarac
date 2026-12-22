# OpenSARAC

> **Disclaimer: this project was created primarily agentically.** Most of the code, tests and documentation were
> written by an AI coding agent (Claude Code), directed, reviewed and tested by a human maintainer. Expect the
> strengths and the blind spots of that approach; bug reports and reviews are very welcome (see `CONTRIBUTING.md`).
>
> **The architecture is not good yet.** The first aim was to reach a working result quickly, not a clean design: expect
> very large source files (`src/game/world.cpp`, `src/game/flow.cpp`), systems that know
> too much about each other and logic that is duplicated instead of shared. Cleaning this up is the next step, and
> help with restructuring is welcome.

OpenSARAC is a reimplementation of **"The SARAC Project"** (1999/2000), an underwater trading, harvesting and combat
game with a persistent online world. It contains a cross-platform client (macOS, Linux, Windows) with the full single
player game and a multiplayer server that keeps the shared world.

OpenSARAC is an engine only: **it ships no original game files.** You need your own copy of the original game; the
programs read its data (terrain, models, textures, sounds, texts, dialogs) at run time, the same way OpenMW uses the data
of an installed Morrowind.

Version 1.0.2 · protocol 56 · licence GPLv3 or later (see `LICENSE` and `NOTICE.md`).

## Screenshots
Rendered by OpenSARAC from the German release of the original game (`tools/readme_screenshots.py`). The artwork in
the pictures is the original game's and belongs to its rights holders; it is not covered by this repository's licence
(see `NOTICE.md`).

| | |
|---|---|
| ![Under way near Gabriel, external view](docs/screenshots/sea.png) | ![Cockpit view](docs/screenshots/cockpit.png) |
| At sea: external view on the way to the city lock | Cockpit with status bars, sonar and cargo display |
| ![The city of Gabriel](docs/screenshots/city.png) | ![Goods store with the equipment layout](docs/screenshots/shop.png) |
| Choosing a city | Goods store: equipping the SARAC |
| ![Map with the distances to the cities](docs/screenshots/map.png) | ![Radio with the public chat](docs/screenshots/radio.png) |
| Map | Multiplayer radio: public chat channel |

## Features
- The complete single player game: cities, goods store, dry dock, shipyard, harvesting with the tractor beam, animals,
  police, refineries, outposts, weapons, navigation, autopilot, teleporters, dormant mode, save games.
- Multiplayer with its own server: other players, combat, towing, docking, trade, radio and private chat, city economy
  with prices and orders, wars, refinery and outpost ownership, team combat and free for all arenas.
- An authoritative server: every message that changes the game state is checked with the client's own rules (movement,
  hits, cargo, credits, points, ownership, radio). The complete state lives in a database, a restarted server continues
  seamlessly.
- A software renderer that reproduces the original's look (fog, lights, effects) at 640×480 and above.

## Your game data
OpenSARAC looks for the directory of the original game (the one with `SARAC.EXE` and `DATA.ALL`) in this order:
1. the command line: `--data <dir>`
2. the environment variable `OPENSARAC_DATA`
3. the line `GameDir = <dir>` in the user configuration `opensarac.cfg`:
   - macOS: `~/Library/Application Support/OpenSARAC/opensarac.cfg`
   - Windows: `%APPDATA%\OpenSARAC\opensarac.cfg`
   - Linux: `$XDG_CONFIG_HOME/opensarac/opensarac.cfg` (default `~/.config/opensarac/opensarac.cfg`)

At the first start nothing of this is needed: when the game finds no usable directory (and none was given with
`--data` or `OPENSARAC_DATA`), it asks you to choose the folder in a dialog. The folder you pick may also be one above
the game or the CD; the game is searched up to three levels below it and stored as `GameDir` (on Linux the folder
dialog needs `xdg-desktop-portal` or `zenity`; without them the game names the other ways). The server and the
self test do not ask: if the files are missing or incomplete, they say which files they miss and how to point them at
the game. The known releases are recognised by the checksum of their `SARAC.EXE`; other versions are tried with a note.

**Editions.** The game was released in language editions (English, German, Japanese); the language decides which text,
dialog and item list files are read. OpenSARAC detects the edition from your files and shows it on the console and in
the window title (e.g. `OpenSARAC 1.0.2 - German edition`); `opensarac --lang en|de|ja` or the line `Language = de` in
`opensarac.cfg` choose it explicitly. Tested with the German release (build 5.7.2000, version 78). The English edition
is supported after the original's naming rules but untested; the Japanese edition loads, but its own layouts and
double-byte input are not implemented. Details: `docs/gameplay/01_game_flow.md` ("Editions").
OpenSARAC's few own on-screen lines (docking hint, tractor beam line, key line) come from `config/lang/en.cfg` and
`de.cfg` in the language of the edition (`docs/formats/own_texts.md`).

## Building
Requirements: CMake ≥ 3.28, a C++20 compiler (Clang, GCC 12+; on Windows clang-cl), SQLite 3. SDL3 and
GameNetworkingSockets are taken from the system if present, otherwise CMake builds pinned versions from source.

```bash
# macOS (Homebrew)
brew install cmake sdl3 sqlite
# Linux (Debian/Ubuntu)
sudo apt install build-essential cmake git pkg-config libsqlite3-dev libssl-dev libprotobuf-dev protobuf-compiler \
  libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxss-dev libxtst-dev libxkbcommon-dev \
  libwayland-dev wayland-protocols libegl-dev libgl-dev libgles-dev libdrm-dev libgbm-dev \
  libasound2-dev libpulse-dev libdbus-1-dev libudev-dev        # the X11/Wayland/audio parts are for SDL3
# Windows: Visual Studio 2022 with its Clang component + vcpkg (vcpkg.json lists the dependencies); configure with
#   cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -T ClangCL \
#         -DCMAKE_TOOLCHAIN_FILE=<vcpkg>/scripts/buildsystems/vcpkg.cmake

cmake -S . -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build -j
ctest --test-dir build -L nodata          # tests that need no game data
ctest --test-dir build -j8                # the full self test, if your game data is configured (SARAC_DATA_DIR)
cmake --install build --prefix <dir>      # programs, server rule files, documentation
```

Release packages: macOS on Apple silicon, one package per macOS version (`macos15` runs on macOS 15 or later,
`macos26` on macOS 26 or later; a release may lack one of them when no build machine was available;
`OpenSARAC.app` and `sarac_server/`, all libraries included,
signed ad hoc only – open it with right click → Open the first time), Linux (`tar.gz`, x86_64; needs glibc 2.38 or later,
OpenSSL 3 and SQLite 3 of the distribution – Ubuntu 24.04, Debian 13, Fedora 39 or later; older ones: build from
source), Windows (`zip`, Windows 10 or later, all DLLs included).

## Playing
```bash
opensarac --data /path/to/SARAC                               # single player
opensarac --data /path/to/SARAC --lang en                     # choose the edition of the data
opensarac --help                                              # all options
opensarac --connect host[:port] --name <agent> [--arena <n>]   # multiplayer, default port 27100
opensarac --offline                                           # single player despite a stored server
opensarac --version
```
`--connect` and `--name` are stored in the user configuration `opensarac.cfg` (see above) and used from there the next
time they are not given, so a plain `opensarac` then plays online again. You can also write the lines yourself:
```
Server = play.example.org
Name = Nemo
```
`--offline` starts the single player game and leaves these lines alone; delete `Server` to make that permanent.

In the game, the code name screen shows the server at the bottom: press F2 or click the line to type another address,
step through the saved servers with Up/Down (Del forgets one) or leave it empty for single player. The choice, the
last eight servers (`Favorites`) and the name of the last login are stored in `opensarac.cfg`.

Keys follow the original (F1 shows the main commands in game); they can be changed in Options → Peripherals → Setup.
Alt+Enter switches between window and full screen everywhere, F as well outside the sea when no text field is open.

**Screen size.** The game shows 640×480 like the original. Options → Graphics → screen resolution offers larger sizes
after the original's three: 854×480, 1280×720, 1600×900, 1920×1080 and "Window" to follow the window (the list scrolls). The 3D
view is drawn at that size in pixels, wider screens see more to the sides; the cockpit, its displays and all dialogs
stay 4:3 in the middle, and a window larger than the desktop is scaled down. The city screens show the city across the
whole width, the main menu and the other login screens (at every size) a live scene of a SARAC over the sea floor. Beside other menus
and dialogs the picture itself fills the sides, blurred and darkened (`Borders = black` in `opensarac.cfg` keeps them
black); in the cockpit the cabin goes on to the edges. Ok stores the choice as `Resolution` in
`opensarac.cfg`; `--res 1280x720` chooses a size for one start, `Resolutions = 1280x720, 2560x1440` in `opensarac.cfg`
changes the offered sizes. The 3D view is drawn in software: 1280×720 costs about three times, 1920×1080 about six
times the time of 640×480. The original's options for a smaller 3D window and lower resolution apply at 640×480 only.

## Running a server
```bash
sarac_server --data /path/to/SARAC [--config server.cfg] [--port 27100] [--db sqlite:sarac_server.db]
```
The server needs the game data for its checks and its rule files (`config/server/*.cfg`, installed to
`share/opensarac/config/server`). Every setting, the checks and the database are described in `docs/server.md` and
`docs/database.md`.

**Accounts:** every agent is protected by a password. The first login with a name sets it; the game asks for it, or reads
it from a file with `--password-file`. The password itself is never sent or stored. After a login with the password,
the game registers a key of your device (`opensarac.key` next to `opensarac.cfg`), and later logins from this device
need no password; copy the file to use another device the same way, or write `DeviceKey = off` in `opensarac.cfg` to
always use the password. To change the password, type the old one at the login and press F3 instead of Enter. A forgotten password: `sarac_server --db <url> --reset-password <agent>` lets a
player choose a new one. Agents from a 1.0.0 server have no password yet: they belong
to whoever logs in with the name first, so let their owners log in before you open the server to others.

## Documentation
- `docs/gameplay/` – the game systems: flows, formulas, constants (start with `00_README.md`)
- `docs/formats/` – the original file formats (containers, encryption, images, models, terrain, dialogs, sounds, …)
- `docs/protocol.md` – the OpenSARAC network protocol
- `docs/server.md`, `docs/database.md` – server operation, configuration and storage
- `docs/deviations.md` – every place where OpenSARAC deviates from or adds to the original (IDs `A<n>` in the code)

## Contributing
See `CONTRIBUTING.md`. Bug reports and pull requests are welcome; please never attach original game files.

## Legal
OpenSARAC is an independent project and is not affiliated with or endorsed by the authors or rights holders of "The
SARAC Project". The names "SARAC" and "The SARAC Project" are used only to describe compatibility. See `NOTICE.md`.
