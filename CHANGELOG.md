# Changelog

All notable changes to OpenSARAC. The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), versions
follow [Semantic Versioning](https://semver.org/).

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
