# Changelog

All notable changes to OpenSARAC. The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), versions
follow [Semantic Versioning](https://semver.org/).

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
