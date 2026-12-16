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
- C++20, the existing formatting (two-space indent, 120 columns), comments and documentation in English.
- Small, focused commits with a message that says what changed and why.
- Update the documentation (`docs/gameplay/`, `docs/formats/`, `docs/protocol.md`, `docs/server.md`) together with the
  code.

## Reporting bugs
Use the issue templates. Name your platform, the OpenSARAC version (`opensarac --version`), the game release the
programs detected, and the steps to reproduce. Screenshots are fine; game files are not.
