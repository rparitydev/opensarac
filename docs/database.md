# Server database

The OpenSARAC server stores the complete game state in a relational database so that a restarted server continues
where it stopped. Code: `src/server/db/` (`database.h` abstraction, `sqlite.cpp` backend, `schema.cpp` schema and
migrations); the stores per system live next to the systems (`economy_store`, `mine_store`, `refinery_store`, …).

## Backends
`Database = sqlite:<path>` (default `sqlite:sarac_server.db`) or `sqlite::memory:` (tests). The abstraction
(`Connection`, `Transaction`, typed column names via `typeName`) is kept SQL-neutral so another backend (e.g.
PostgreSQL) can be added; other URL schemes are refused today.

## Migrations
The table `SchemaVersion` holds the version. At start the server runs every missing step in its own transaction;
a database newer than the server is refused. Steps are only ever appended – never change an existing step.

| Version | Content |
|---|---|
| 1 | `Players` (one row per agent: name, game type/arena, in game, city, rank, score, account, kills/downed/crashes, last exit time, position and direction, light mask, current/last city, city flags, radio channels, scrambler, salary time, beacon flags, refinery count, cargo space type, upgrade licences, ship type, four cargo text columns), `Cameras`, `MoneyTransactions` (offline payments), `CommonData` (highest player index). Times are Unix seconds. |
| 2 | `Mines`: every mine with its complete simulation state and owner |
| 3 | `Cities`: per city (1..6) stocks, consumption factor, war flags, prices and the time of the last calculation |
| 4 | `CityMissions`: missions per city slot (goods, amount still wanted, price per 100 units) |
| 5–9, 11 | `Refineries` (owner, name, city, account, automatic transport/production, price regulators, leftover points, name, upgrade prices), `RefineryPlaces` (unit per place: level, damage, ammunition, upgrades), `RefineryMessages` (mailbox), `RefineryGoods` (raw goods stock and store), `RefineryOrders` (production queue), `PlayerCameras`, `RefineryBonus` |
| 10 | `Transports`: transport ships in flight |
| 12 | `Outposts`, `OutpostPlatforms`: owner, home and control boxes |
| 13 | `PoliceBoats`: damage and state per city and boat |
| 14 | `Animals`: killed animals and their age |
| 15 | `TakenObjects`: seabed objects taken by anyone, until they regrow |
| 16 | `Deposits`: objects lost or dropped by players (goods, carcasses, beacons) |
| 17 | `SalvagePools`: meat and goods a player may salvage from his own kills/losses |
| 18 | `Accounts`: per player name salt, rounds, stored key and server key of the password login (hex text), time of creation |
| 19 | `AccountKeys`: device keys of an account (Ed25519 public key as hex text), time added; several per name |

The exact columns are in `src/server/db/schema.cpp`. Cargo columns hold OpenSARAC's own text format of the inventory
(`src/game/inventory.*`).

## Rules for new state
Every new piece of server state gets: a table or column via a new migration step, loading at start, saving on change
or by timer (and at the end), and a self-test that restarts the server and checks the state survived.
