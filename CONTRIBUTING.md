# Contributing to OpenSARAC

Thanks for helping! A few rules keep the project healthy and legal.

## Ground rules
- **No original game files**, ever – not in commits, issues, pull requests or test data. Tests that need game data read
  the contributor's own installation (`OPENSARAC_DATA` / `SARAC_DATA_DIR`).
- **Follow the original.** Where the behaviour of the original game is known, OpenSARAC does the same. Where it is not,
  or where OpenSARAC deliberately differs, add an entry to `docs/deviations.md` (next free ID `A<n>`) and mark the code
  with `**assumption**` or `**approximation**` and the ID.
- **No built-in game values.** Values come from the game data where possible, otherwise from configuration files
  (server: `config/server/*.cfg`).
- **The server trusts no client.** Every message that changes the game state is checked on the server with the same
  rules the client uses (shared code). New messages need a server check and a self test with a forged message; list the
  check in `docs/server.md` ("Checks per message").
- **The server stores its complete state.** New server state is loaded at start, saved (periodically or on change) and
  covered by a self test of a restart (`docs/database.md`).

## Building and testing
```bash
cmake -S . -B build-rel -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build-rel -j
(cd build-rel && ctest -j8 --output-on-failure)      # with your game data configured; else: ctest -L nodata
```
- Run single sections while working: `build-rel/sarac_selftest --only 'outpost*' <game dir>`, list them with `--list`.
- A new test: a result variable, a block `if (section({"name"})) { … }` with conditions written as `CK(a) && CK(b)`, and
  an entry in `results[]`. Sections that need no game data go into `tests/selftest_nodata.inc`.
- Sanitizers: configure a separate build with `-DSARAC_SANITIZE=ON`; every finding fails the test.
- Before a pull request: `python3 -I tools/check_public.py src tests config CMakeLists.txt` must pass.

## Style
- C++20, the existing formatting (two-space indent, 120 columns), comments and documentation in English. Format the
  lines you change with `git clang-format` (settings in `.clang-format`); never reformat whole files.
- Static checks: `python3 -I tools/tidy_report.py --changed origin/main` runs clang-format and clang-tidy
  (`.clang-tidy`) on the lines you changed (needs a configured build directory). The CI runs the same check on every
  pull request; in 1.0.5 its findings are warnings, from 1.0.6 they fail the run. Only the changed lines count: older
  code keeps its style until someone changes it, and whoever changes a line that declares a short name renames it
  (with its uses). The length and the complexity of a function are reported but never fail the run.
- **Names say what a value means**, with its unit where it has one (`dtSeconds`, `rangeCm`, `delayMs`, `sender`,
  `animalType`), in short functions too. Single letters only for loop counters and coordinates (`x`, `y`, `z`), and
  where the context makes them obvious: `w` and `h` of a width and a height given together, `r`, `g`, `b` (and `a`)
  of colour channels, and `a`, `b` of a lambda that compares two values (`[](const Row& a, const Row& b) { … }`).
  Names of the original (`FUN_…`, `DAT_…`, offsets) are never used as identifiers.
- **Comments say first what the code does and why**, then where it comes from, in parentheses at the end:
  `// the leak runs in the same 20-ms ticks as the consumption (FUN_004b66a0)`.
- Small, focused commits with a message that says what changed and why.
- Update the documentation (`docs/gameplay/`, `docs/formats/`, `docs/protocol.md`, `docs/server.md`) together with the
  code.

## Reporting bugs
Use the issue templates. Name your platform, the OpenSARAC version (`opensarac --version`), the game release the
programs detected, and the steps to reproduce. Screenshots are fine; game files are not.
