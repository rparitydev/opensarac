# Own on-screen texts `config/lang/<language>.cfg`

OpenSARAC shows a few lines that the original does not have: the docking hint near a city lock, the tractor beam line
and the key line at the bottom of the sea view. Their texts are not built into the program; they come from one file
per language. OpenSARAC: `src/core/own_texts.*`.

## Files and lookup
- `config/lang/en.cfg` (English, also used for the Japanese edition) and `config/lang/de.cfg` (German edition).
- The language follows the edition of the game data (`docs/gameplay/01_game_flow.md`, "Editions").
- `en.cfg` is read first, the edition's file over it: a key missing in `de.cfg` shows the English text. A key missing
  in both shows as `[key]`.
- Directory: the repository's `config/lang` in development builds; installed `share/opensarac/config/lang`; in the
  macOS app `Contents/Resources/config/lang`; also `config/lang` next to the program.

## Format
- UTF-8 text, one entry per line: `key = text`. Lines starting with `#` and empty lines are ignored.
- One space after `=` belongs to the syntax. Text in double quotes keeps its leading and trailing spaces
  (`"  - turn the bow towards the lock"`).
- `{1}` … `{9}` are filled in by the program (see the comments in `en.cfg`).
- The game fonts use one byte per character: characters up to U+00FF (Latin-1: accented letters, the degree sign) are converted,
  others become `?`.

## Keys
| Key | Placeholders | Use |
|---|---|---|
| `hint.dock` | city, distance in m, direction, turn hint | docking hint within 400 m of a lock |
| `hint.dock.ahead` / `.right` / `.left` | – / angle / angle | direction part of `hint.dock` |
| `hint.dock.turn` | – | appended when the lock is in reach but the bow does not point at it |
| `hint.beam.view` | – | tractor beam on outside the cabin views |
| `hint.beam.none` | – | no object at the beam point |
| `hint.beam.target` | object name, distance in m | object at the beam point (Space catches it) |
| `help.drive` / `help.seraphim` | – | key line in the sea view / with the Seraphim camera |
| `login.ask` / `.new` | agent name | password prompt of the online login for a known / new account |
| `login.repeat` / `.keys` / `.short` / `.differs` | – | second entry, key line, notes of the prompt |
| `login.host` / `.noanswer` | – | why the connection failed |
| `login.wrong` / `.limit` / `.version` / `.inuse` | – | reason of a refused login |

A new language is a new file `<code>.cfg` with the same keys; the language code of an edition is set in
`src/core/edition.cpp` (`editionTextLanguage`).
