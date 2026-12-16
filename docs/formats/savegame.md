# Save games / player files

## Original `<name>.nmhv` (357 bytes) — **not a save game**
Local settings file per player: name (char[32]), then blocks with file name tags `sarac.cfh` (options,
`FUN_00427000`), `periph.cfh` (input devices, `FUN_00427060`), `photocam.dat` (cameras). The game progress (credits,
cargo, rank, city) lived on the **server** of the online game – OpenSARAC therefore has its own format for single
player.
Layout (read off an example file): name `char[32]`, then per block a header of about 42 bytes (file name,
uninitialised stack remains, size as `u16`) and the content: `sarac.cfh` 0x9B bytes (layout
`docs/gameplay/21_options_ui.md`), `periph.cfh` 0x2C bytes (`docs/gameplay/17_input.md`), `photocam.dat` 0 bytes
(cameras). `SARAC.EXE` contains neither the `nmhv` extension nor a writer – the file probably comes from the network/
profile part (`VCNCNET.DLL`). OpenSARAC keeps `sarac.cfh` and `periph.cfh` as separate files in the save directory
(A108), the cameras in the save game.

## OpenSARAC save game (`src/game/save.*`)
A text file per agent: `<prefs>/agents/<name>.sav`, where `<prefs>` is SDL's preference path for
`OpenSARAC/OpenSARAC` (macOS: `~/Library/Application Support/OpenSARAC/OpenSARAC/`, Linux:
`~/.local/share/OpenSARAC/OpenSARAC/`, Windows: `%APPDATA%\OpenSARAC\OpenSARAC\`).
```
OpenSARAC-save 1
name <agent name>
mode <game mode>
home <city id 1..4>
credits <n>
shipclass <index in TRN\PLAYER.GX$>
points <player points, player +0x3C4>
damage <slot> <damage·10000>   (0..n lines, damaged standard devices only)
tanks <count> / tank <slot> <catalogue id> <fill> [<damage>] (built-in oxygen/energy tanks; no line → start tanks)
cargoanchor <anchor per bay> (−1 = own bay; multi-cell goods)
cargostate <state per bay> (0 = w×h, 1 = rotated)
cargofill <fill per bay> (−1 = full)
cargoammo <loaded magazine per bay> (launchers; −1 = built-in "+C" magazine)
cargoupgrades b0 b1 …  (weapon upgrades per cargo cell; bit i = stage i; launcher = loaded magazine)
cargodamage b0 b1 …    (damage of the cargo devices per cell, 1/10000)
cargopacked <0/1 per bay> (goods containers from a refinery, +0xC8: fill = units)
weapon <active weapon bay 1..4>
refinery <index> <ownership 0..3> <unit level per slot …> (refineries changed by the player), then per refinery:
  refplaced <placing time s per slot, 0 = from file> (effective level, A96), refpoints <p1..p4 remainders>,
  refgoods <id units …>, refqueue <id count …>, refproduced <id count …>
transport <refinery> <time> <damage> <city> / transportgoods <id> <units> (the last transport of goods)
outpost <index> <box city per platform 0..4 …> (outposts changed by the player)
camera <x> <y> <z> <yaw> <pitch> <name> (remote cameras)
dormant <x> <y> <z> <yaw> <too deep 0/1> <time ms since 1970> (dormant mode: the next session starts at sea)
capsule 1 (escape capsule: without a SARAC, player +0x388)
armor <slot> <catalogue id> <damage> [<upgrade mask>] (per built-in armour plate; bit i = stage i built in)
banned <kick bits> <last home>
carcass <catalogue id> <x> <y> <z> <yaw> <beacon points> <home> <ban> [<variant> <lying 0/1> <up x y z>
  <front x y z> [<device damage>]] (carcasses/beacons in the world, A135; lying = a landed carcass part, A87)
mine <kind 0 combat/1 floating/2 depth charge> <x> <y> <z> <dx> <dz> <hspeed> <vspeed> <time ms> <damage> <lying>
  <fixed> <manual> <smart> (mines in the world, A138; the net lives only ~12 s and is not saved)
cargo <catalogue id per cargo bay (12/24/36 per class), -1 = empty>
```
Written atomically (temporary file + rename). Saved when entering a city, when casting off and when quitting. An agent
with an existing save game starts directly in the home city via "Game" (without title/city choice). Older files without
the optional fields stay readable.

In multiplayer the same state lives in the server's database (`docs/database.md`).
