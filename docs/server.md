# OpenSARAC server (`sarac_server`)

The multiplayer server of OpenSARAC. It recreates the gameplay of the original online game, not its packet format:
clients and server speak the OpenSARAC protocol (`docs/protocol.md`). The server keeps the complete game state in a
database (`docs/database.md`), so a restarted server continues seamlessly, and it **checks every message that changes
the game state** with the same rules the client uses (shared code) – it never trusts a client blindly.

## Running it
```
sarac_server [--config <file>] [--data <game dir>] [--port <n>] [--db <url>] [--mode <game mode>]
```
- `--port` takes 1–65535 and `--mode` 0–255, like `Port` and `GameMode` in the configuration file. A value that is
  not a whole number in its range stops the start with a message (exit status 2); every numeric key of the
  configuration file is checked the same way.
- The server needs the original game files (terrain, ship classes and models, catalogue, deposits) for its checks;
  without them it does not start. They are found like the client finds them: `--data`, the configuration key
  `GameDir`, the environment variable `OPENSARAC_DATA`, then `GameDir = <dir>` in the user configuration
  (`opensarac.cfg`, see `README.md`).
- The rule files of the economy and of the world (`config/server/*.cfg`) are found through `EconomyDir`; if that
  directory does not exist, the server looks next to its executable (`../share/opensarac/config/server`,
  `config/server`, `../config/server`). A missing file or key stops the start with a message.
- Ctrl+C / SIGTERM saves every player and every changed state, then quits.
- Clients connect with `opensarac --connect <host[:port]> --name <agent> [--arena <n>]` (default port 27100), with the
  lines `Server = <host[:port]>` and `Name = <agent>` in their `opensarac.cfg`, or by choosing the server on the code
  name screen (F2).

## Accounts
Every player name has a password, the same for all game types of the database (table `Accounts`).
- The first login with a name sets its password (at least 8 characters). This also holds for agents from a 1.0.0 server:
  let their owners log in before you open the server to others.
- The password never leaves the client: both sides prove that they know it (salted challenge-response after RFC 5802,
  PBKDF2-HMAC-SHA-256). The server stores only values to check the proof; keep the database private all the same, a weak
  password can be guessed from them.
- Players change their password themselves at the login (F3 after the old password); the change is stored only with a
  valid proof of the old one.
- After the login every message is sealed with keys from the login (protocol 55): a relay on the network path can
  neither add, change nor repeat messages. The first login of a name is the exception (its keys travel in the open), so
  players should make it over a network path they trust.
- Device keys: after a password login the game registers the key of the device (at most `MaxDeviceKeys` per account);
  later logins from that device need no password. The key file can be copied to other devices.
- Forgotten password: `sarac_server [--config <file>] [--db <url>] --reset-password <agent>`, also while the server
  runs. The next login with the name sets a new one, so tell the player first. The account's device keys are removed
  with it (a lost or stolen device).
- Wrong passwords, new accounts and unfinished logins are limited per address (IPv6: per /64 network). Players behind
  one shared address share these limits.
- An account is deleted together with its last agent (`PlayerOfflineLifeDays`).

> **Limits of the protection:** the server has no certificate. A server that does not know the account is recognised by
> the client, but an attacker who controls the network path could still relay and change a running connection. Over
> untrusted networks use a VPN.

## Configuration file
`Key = value ; comment`, keys case-insensitive, unknown keys are kept; a malformed line stops the start with its line
number. All keys are optional.

### Basics
| Key | Default | Meaning |
|---|---|---|
| Port | 27100 | UDP port |
| Database | `sqlite:sarac_server.db` | database URL (`sqlite:<path>`, `sqlite::memory:`) |
| GameDir | empty | the original game directory (see above) |
| EconomyDir | `config/server` of the source tree | directory of the rule files |
| GameMode | 10 | game type: 0 demo, 1 team combat, 2 free for all, 10 full game |
| Arena | 1 | combat games: arena 1..10 (a 2000 × 2000 m area; the full game uses the whole world) |
| MaxPlayers / MaxCombatPlayers | 400 / 40 | player limit for the full game / combat games |
| PlayerOfflineLifeDays | 180 | players offline for longer are deleted at the start |
| LoginTimeoutMs | 10000 | a connection without a login is closed after this time |
| AuthTimeoutMs | 120000 | time to type the password |
| PasswordIterations | 600000 | PBKDF2 rounds of new accounts (100000..5000000; computed by the client) |
| MaxDeviceKeys | 8 | device keys per account (0..64; 0: no logins with a device key) |
| AuthFailuresPerAddress / NewAccountsPerAddress | 10 / 20 | wrong passwords / new accounts per address within the window (0 = no limit) |
| AuthWindowMs | 600000 | length of that window |
| MaxPendingPerAddress | 20 | connections of one address that are not logged in yet (0 = no limit) |
| BandwidthBytesPerSec | 1800 | sighting budget per player and direction |
| ReportDir | `SARAC` | directory of player reports (`*.rep`, index `sarac.rep`) |
| DownloadUrl | the project's release page | named to clients of another version when their login is refused (empty: none; only `https://` addresses are shown) |
| EconomySaveSeconds / MineSaveSeconds | 60 / 60 | changed city stocks / mines are written at least this often (also on every price calculation and at the end); 1–86400 |

### Checks (anti-manipulation)
Every check can be tuned; the tolerances were measured with honest clients (self-tests `moveHonest`, `ramHonest`,
`weaponHonest`, `crashHonest`, `towerHonest`, `policeHonest`, `policeShotHonest`: zero false refusals).

| Keys (defaults) | Check |
|---|---|
| MaxSpeedCmPerS (5000), FutureSlackMs (1000) | hard speed limit of a position report; reports from the future are corrected |
| CheckMoves (1), MoveWindowMs (4000), MoveTolerancePercent (10), MoveSlackCm (300), MovePushCm (1500), GroundSlackCm (300) | movement with the ship's own speeds (class, upgrades, damage) over a window; not under the seabed, not above the surface, not inside solid objects |
| CheckJumps (1), JumpReachCm (5000) | a jump only after a destruction, to a paid teleporter's target, or at the exit of the city/refinery the ship was in (a city: the exit of the gate the server chose, without a choice of any of its gates; A307) |
| CheckStartPlace (1) | the first report of a session lies at the exit of the gate the server chose in the start city (the home city; without one Gabriel or Demeter), else it is not taken and the ship is sent there (A307) |
| TowSpeedPercent (25), TowReportSlackMs (500) | speed of a tow pair; reports around the start/end of a tow |
| HitAckMs (3000), HitKillGraceMs (3000), HitKlpPad (4) | damage book: delivered hits must show up in the victim's cargo report, otherwise the server books them; a ship destroyed by booked damage must report its destruction, otherwise the server destroys it |
| CheckLife (1), LifeSlackUnits (1), LifeGapMs (10000) | oxygen and energy with the client's life-support model |
| ArtifactSlackMs (2000), ArtifactSaveMs (10000) | artefact usage time is counted by the server |
| CheckNoise (1) | the noise a ship makes is recomputed by the server |
| RamContactSlackCm (300), RamContactSpeedPercent (0), RamImpactSlackCm (200), RamImpactSpeedPercent (0), RamExtrapolateMs (1000), RamSpeedWindowMs (1000) | ramming: contact and impact speed from both ships' reports |
| DockContactSlackCm (500), DockPosSlackCm (1000) | docking two SARACs nose to nose |
| CheckWeapons (1), WeaponLaunchSlackCm (300), WeaponLaunchMs (400), WeaponPosSlackCm (100), WeaponSpeedSlack (60), WeaponTurnSlackMrad (10), WeaponRangeSlackCm (500), WeaponHoldSlackMs (600), WeaponTowerMs (5000) | every reported torpedo/harpoon/net flies by the client's flight rules |
| CheckEscorts (1), EscortTolerancePercent (10), EscortSlackCm (300), EscortLiftCm (200) | path of the police boats a client reports |
| CheckTowerHits (1), TowerHitMarginCm (100), TowerLaunchLagMs (0), TowerLaunchWindowMs (300), TowerLaunchStepMs (50), TowerOthersCm (2000), TowerTraceGapMs (1000), TowerHitAckMs (2000) | the server flies torpedo-tower torpedoes itself; a sure hit the victim does not report is delivered by the server |
| CheckCrashes (1), CrashStopSlack (100), CrashContactCm (300), CrashGapMs (600), CrashVelChange (6000), CrashGroundCm (30), EnvHitAckMs (2000) | collisions with objects and the seabed and the own damage of a ram, proven from two reports |
| RunPolice (1), PoliceStartGraceMs (3000), PoliceSectorMarginCm (2000), PoliceHitWindowMs (30000) | the server runs the police boats attacking a player, decides their shots and flies their torpedoes |
| ChatPerMinute (60), ChatBurst (20) | radio flood limit per player |

### Rule files (`config/server/`)
| File | Content |
|---|---|
| `prices.cfg` | price ranges and coefficients of the city economy, prices of transports, missions, salaries |
| `passage.cfg`, `gabriel.cfg`, `janus.cfg`, `demeter.cfg`, `pirate1.cfg`, `pirate2.cfg` | start stocks and consumption of each city |
| `resource.cfg` | resource table: share of oxygen/power/compound/food per goods, restore times |
| `scoretbl.cfg` | points per event and rank |
| `refinery.cfg`, `outpost.cfg`, `transport.cfg` | refineries (units, towers, accounts), outposts, transport ships |
| `police.cfg`, `animals.cfg` | police boats, animal attacks |
| `terrain.cfg`, `salvage.cfg`, `camera.cfg` | seabed objects and their regrowth, salvage of lost goods, remote cameras |

Every file documents its keys in its comments.

## How the server works
- **Start:** database migration, every player "not in a game", expired players deleted, port opened.
- **Tick:** single-threaded `tick(nowMs, wallSeconds)`; `nowMs` is also the network time the clients synchronise to.
- **Login:** before the login only Hello, the password answer and time requests are accepted; anything invalid or unexpected is refused and
  the connection closed. Refusal reasons: version, full, database error, bad name, name in use, wrong game type/arena,
  wrong password, too many attempts.
  A free station (1-based) is assigned, the player loaded or created by name and game type.
- **Logout** (Bye, connection loss, server end): station freed, `InGame` = 0, `LastExitTime` = now, record saved.
- **Sightings:** at most one accepted state report per 250 ms (except a jump report out of reach without the jump, A321); the answer lists the stations in the own and the eight
  neighbouring areas (64 × 64 areas, the world wraps in x and z) within a distance sum of 99 999, only those with a new
  state, at most min(11, Δt · bandwidth / 38 000), ordered by distance and the time of the last transmission.
- **Persistence:** players, cameras, money transactions, mines, city economy and missions, refineries (owners, units,
  accounts, goods, production, mailbox), transports, outposts, police boats, animals, taken seabed objects, deposits and
  salvage pools are stored in the database and loaded at the start. Every new state of the server follows the same
  rule: load at the start, save on change or by timer, and a self-test of a restart.
- **Database errors** (A323): a write the database refuses (disk full, locked file, lost connection) is counted and
  written to the log (`sarac_server` prints `database: … not written (…)` on stderr). A state - a refinery, a player's
  record, the cameras - is written again every 5 s with its state of that moment until it succeeds; a booking -
  credits for an absent player, a money record, a score, the refinery bonus - is done again exactly once, in order.
  Timed saves (mines, economy, animals, police boats, seabed objects, deposits) simply run again at their next time.
  At the stop the server tries once more and reports what could not be written.

## Checks per message (overview)
The rule: the server never trusts the client. Everything that changes the game state or goes to other players is
checked with the client's rules and refused or corrected when implausible; the server has the last word (counters
`refused…`/`corrected…` per kind). Some things only the server decides at all (prices, missions, salary, points, war
flags, tower and police fire, mine explosions). Every check has a self-test with a forged message, and a fuzz test
sends every message truncated, extended, bit-flipped, with extreme values (0, ~0, INT_MIN/MAX, NaN, ±Inf), with
60000-character texts, random bytes and unknown types from logged-out, logged-in and playing sessions: no crash, no
sanitizer finding, accounts ≥ 0, valid inventories, a database that loads again after a restart.

| Area | Messages | Checked by the server | On violation |
|---|---|---|---|
| Login | Hello, AuthReply, KeyAdd, anything before the login | version, game type, arena, name valid and not playing, free place; proof of the password, each challenge good for one answer, limits per address; a password change only for a known name, with keys and the proof of the old password; after the login only sealed messages (`refusedUnsealed`); a device key login only for an offered, registered key with a valid signature, a KeyAdd only after the login, with a valid key, up to MaxDeviceKeys (`refusedKeys`); before the login only Hello/AuthReply/time | refused, disconnected |
| Movement | SubState | first report at the chosen gate of the start city, rate, time, speed and path (ship model, upgrades, damage), seabed/surface/objects, jumps, tow pairs, docking position; state bits (silent running, relief sonar, artefacts, jammer, engine) only when possible; noise, throttle, outpost gun bits recomputed | `Correction` with the last accepted state, bits removed or overwritten |
| Combat | Hits, Destroyed, WeaponEnded, LauncherShot, MineLay/MineIgnite | both at sea and in sight, value ranges, launcher installed in the server's inventory, ram zone and amount, weapon end inside its possible flight, mine position at the own ship and rate, own mines only | refused or shortened, no credit for the shooter |
| Damage book | HitsTaken/CargoState, EnvHit | every delivered hit must appear in the victim's cargo; environment damage (towers, collisions, own ram, police torpedoes) is proven by the server and booked as a lower bound | server copy sent back, damage booked, destruction forced |
| Inventory and money | CargoState, Pickup, Purchase, UpgradeLicence, MoneyTransfer, Trade, CityTrade | credits and ship class only from the server; items, contents, upgrades and damage against the server's copy plus what it handed out (purchases, finds, trades, salvage); oxygen/energy and artefact time with the server's models; prices computed by the server; trades only in a docked pair | server copy sent back, refused |
| Economy | CityPricesRequest, CityMission, SalaryRequest, Money, ScoreEvent, Score, CityEntered | prices, missions, salary (hours at sea counted by the server), points and money are decided by the server; city entry only at that city | refused / server values |
| Refineries | RefineryBox, RefineryDamage, RefineryRepair, RefineryAccount, RefineryOwnerAction, RefineryGoods, RefineryStock, RefineryQueue, RefineryPost/Mailbox/Report, RefineryVisit, RefineryRegulators, RefineryName, RefineryUpgradePrices, TowerKill | owner only where it matters, reach, own launch before setting a unit, hit limits per shot, accounts never below 0, goods actions on the server's copy with the client's functions | refused |
| Transports | TransportReport | owner, war state, stock, price, flight time, hits and mines near the route, arrival by the server's clock | refused |
| Outposts | OutpostInfo, OutpostBox, OutpostDamage | control box from the server inventory, free place, reach, own launch, hit limits; mine damage computed by the server | refused |
| Police | PoliceRequest, PoliceBoatState, PoliceDamage, SubState escorts, EnvHit 5 | the server runs attacking boats, starts attacks the client hides and refuses stops while the attack rule holds; hit and mine limits; escort paths | refused, attack forced, hit delivered |
| Animals and seabed | AnimalAttack, AnimalKilled, AnimalEvent, AnimalSquare, Pickup, TerrainCellsRequest, WeaponEffect, DockFlight, CitySaracsRequest | sender is the actor, reach, own shot before a kill, nets for schools, bleed points of the animal model (A322), global taking of seabed objects until regrowth, device installed, rates; the exit gate of a city is chosen by the server | refused, hit forced |
| Radio | ChatChannel, ChatSay, ChatPrivate, ChatFind, ReportPlayer | channel rules of the client (`Radio::maySend`, `Radio::reaches` with the server's inventory), rooms only for members, jammers, flood limit, reports only with lines the server heard | refused |
| Cameras | Camera | printable name, at the own SARAC, limit | refused |
| Read-only | CargoRequest, ScoresRequest, MissionsRequest | – | – |

The protocol and its checks are versioned together (`kProtocolVersion`); a new message always comes with a server
check and a self-test of a forged message.
