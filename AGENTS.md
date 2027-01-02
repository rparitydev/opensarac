# OpenSARAC – notes for coding agents

OpenSARAC reimplements "The SARAC Project" (1999/2000): a cross-platform client (macOS, Linux, Windows) with the full
single player game and a multiplayer server. It ships **no original game files**; the programs read the data of the
user's own installation (`--data`, `OPENSARAC_DATA`, `GameDir` in `opensarac.cfg`).

## Read first
- `README.md` – building, game data, running client and server
- `docs/gameplay/00_README.md` – the game systems, conventions, units; chapters per system
- `docs/formats/` – original file formats; `docs/protocol.md` – network protocol
- `docs/server.md`, `docs/database.md` – server configuration, checks per message, storage
- `docs/deviations.md` – every assumption/approximation/own addition with its ID `A<n>`

## Rules
- **Never add original game files** (executables, `*.ALL` containers, models, textures, sounds, music, texts).
- **Follow the original.** Where OpenSARAC differs or guesses, add a line to `docs/deviations.md` (next free ID) and mark
  the code with `**assumption**` / `**approximation**` and the ID.
- **No built-in game values:** read them from the game data, otherwise from configuration files
  (server: `config/server/*.cfg`).
- **No built-in display texts:** game texts come from the game data in the user's edition (`Vfs::local`, never a fixed
  `.GXT` name); OpenSARAC's own on-screen lines go to `config/lang/en.cfg` and `de.cfg` (same keys in both).
- **The server trusts no client.** Every message that changes game state or is passed on (movement, hits, cargo,
  credits, ownership, points, radio, …) is checked on the server with the same rules as the client (shared code).
  Implausible data are discarded or corrected and counted (`refused…`). New messages need a server check and a self test
  with a forged message; update "Checks per message" in `docs/server.md`.
- **The server stores its complete state** in the database; new state needs loading at start, saving (periodically or
  on change) and a restart self test.
- **Other screen sizes and aspect ratios: like a good remaster.** The chosen resolution is exact: 640×480 stays 4:3
  like the original, with all its options; wide screens come from a wide resolution in the list (854×480, 1280×720, …).
  3D scenes are Hor+ (the same vertical view, more to the sides; never cut top/bottom, never stretch). The original's
  interface (HUD, dialogs, menus, text) stays undistorted 4:3 in the middle, scaled to the screen height, input in
  640×480 coordinates. Whatever is rendered live (sea, city, menu scene) is drawn across the full width; pre-rendered
  pictures are never stretched - fill the sides (blurred), continue their frame (cabin) or replace them by a live scene.
  Each such addition gets its own ID in `docs/deviations.md`; where it clearly changes the picture it can be switched off.
- **Names say what a value means**, with its unit where it has one (`dtSeconds`, `rangeCm`, `delayMs`, `sender`,
  `animalType`), in short functions too. Single letters only for loop counters and coordinates (`x`, `y`, `z`), and
  where the context makes them obvious: `w` and `h` of a width and a height given together, `r`, `g`, `b` (and `a`)
  of colour channels, and `a`, `b` of a lambda that compares two values (`[](const Row& a, const Row& b) { … }`).
  Names of the original (`FUN_…`, `DAT_…`, offsets) are never used as identifiers.
- **Comments say first what the code does and why**, then where it comes from, in parentheses at the end:
  `// the leak runs in the same 20-ms ticks as the consumption (FUN_004b66a0)`.
- Small, complete steps; update the docs together with the code; comments and docs in English.

## Build and test
```bash
cmake -S . -B build-rel -DCMAKE_BUILD_TYPE=RelWithDebInfo     # once
cmake --build build-rel -j && (cd build-rel && ctest -j8 --output-on-failure)
build-rel/sarac_selftest --list <game dir>                    # names of all test sections
build-rel/sarac_selftest --only 'outpost*,refLevel' <game dir> # only these sections
build-rel/sarac_selftest --no-data                             # only the sections without game data
cmake -S . -B build-asan -DCMAKE_BUILD_TYPE=RelWithDebInfo -DSARAC_SANITIZE=ON   # ASan + UBSan
python3 -I tools/check_public.py src tests config CMakeLists.txt docs           # no original files
python3 -I tools/tidy_report.py --changed origin/main   # clang-format + clang-tidy on the changed lines
```
- The self test lives in `tests/selftest/`: one file per area with a function `run…()` (called in order from `main.cpp`);
  switches, helpers and all result variables are in `common.h`. Network sections with a server and scripted clients
  use `NetRig` there (database, server on a free port, clients, `pump`).
- Every test block is `if (section({"name"})) { … }`; conditions as `x = CK(a) && CK(b)` (a failing part is logged with
  its file and line). A new section needs a result variable (`common.h`) and an entry in `results[]` (`main.cpp`);
  sections without game data are listed in `tests/selftest_nodata.inc`; heavy sections can be assigned to a shard in
  `kShardOf` (`common.h`).
- Only commit after a green build and test.
- `tidy_report.py --changed` checks only the changed lines; in the CI its findings fail a pull request from 1.0.6 on
  (warnings in 1.0.5). A changed line that declares a short name needs a new name (with its uses); the length and the
  complexity of a function only warn.

## Layout
| Path | Content |
|---|---|
| `src/core/` | engine core without SDL (formats, virtual file system, catalogue, terrain, cities, installation lookup) |
| `src/game/` | game logic and front end without SDL (world, submarine, departments, refineries, outposts, UI) |
| `src/render/` | software rasterizer |
| `src/net/` | network transport (GameNetworkingSockets) and protocol messages |
| `src/online/` | the client's online session without SDL (login, server messages, own reports, city exit) |
| `src/server/` | multiplayer server (database abstraction `db/`, checks, economy) |
| `src/platform/` | SDL3 front end (`opensarac`) |
| `tests/` | `selftest/` (all game systems, one file per area; 8 shards via ctest) |
| `config/server/` | server rule files |
| `config/lang/` | OpenSARAC's own on-screen texts per language (`docs/formats/own_texts.md`) |
| `tools/` | Python helpers (standard library only, run with `python3 -I`) |
