# OpenSARAC network protocol

OpenSARAC has its own versioned protocol. It recreates the **gameplay** of the original online game, not its packet
layout, so OpenSARAC clients only talk to the OpenSARAC server (`docs/server.md`). The normative definition of every
message is the code: `src/net/message.h` (types, encoding) and `src/net/protocol.h` / `protocol.cpp` (fields, encoders,
strict decoders). This document describes the layers and the rules around them.

## 1. Transport (`src/net/transport.h`, `src/net/gns_transport.cpp`)
- Library: **GameNetworkingSockets** (Valve, BSD-3) 1.6.1, pinned in `CMakeLists.txt`; an installed package (vcpkg,
  distribution) is preferred, otherwise CMake fetches the source. Dependency: OpenSSL 3.
- UDP, default port 27100. The server listens on a fixed port; clients connect to `host:port` (numeric IPv4/IPv6).
- Two delivery kinds: **Reliable** (ordered and guaranteed: login, trade, chat, world events) and **Unreliable**
  (latest wins, no Nagle delay: the position reports). Large messages are fragmented by the library.
- Events in arrival order: Connected, Disconnected (with a reason), Message. Statistics per connection: ping,
  quality, data rate.
- The library always encrypts. Without certificates the peer is not authenticated (`IP_AllowWithoutAuth` = 1, A206);
  accounts are protected by a password in the protocol itself (below).

## 2. Encoding (`src/net/message.h`)
- Every message: `u16` type, then the fields of the type. Integers little-endian; strings = `u16` length + UTF-8
  bytes (each field has a maximum length); blobs = `u32` length + bytes; `f32` as the IEEE bit pattern.
- The `Reader` never reads past the end. Any violation (too short, string too long, bytes left over) makes the whole
  message invalid (`complete()`); the server rejects invalid messages as a whole.
- `kProtocolVersion` (currently **52**) is raised on every incompatible change; Hello carries it together with the
  magic `kProtocolMagic` = "OSAR", and the server refuses other versions. The comment at `kProtocolVersion` lists what
  each version added.

## 3. Session
| Type | Direction | Fields | Purpose |
|---|---|---|---|
| 1 Hello | C → S | magic, version, player name (1..31 bytes), game type, arena 1..10 | login |
| 2 Welcome | S → C | station (1-based), server time, new player, kills/downed/crashes of the record, server proof (32 bytes) | accepted |
| 3 Reject | S → C | reason, text | refused: 2 version, 3 database, 4 full, 16 invalid message, 17 name in use, 18 invalid name, 19 wrong password, 20 too many attempts |
| 108 AuthChallenge | S → C | new account (0/1), salt (16 bytes), rounds (u32), server nonce (32 bytes) | answer to an accepted Hello |
| 109 AuthReply | C → S | new account (0/1), client nonce, proof or stored key, server key (32 bytes each; server key zero for a known name) | password |
| 4 TimeRequest | C → S | client send time | clock sync |
| 5 TimeReply | S → C | echoed client time, server time | clock sync |
| 6 Bye | both | – | orderly leave |
| 15 GameInfo | S → C | game type, arena, area (cm) | right after Welcome |
| 16 PlayerInfo | S → C | station, city, name (empty = left) | player list |

Game types: 0 demo, 1 team combat, 2 free for all, 10 full game. Player names: 1..31 bytes, no control characters, no
space at the start or end. Before the login the server accepts only Hello, AuthReply and time requests; anything else, and a
missing login after `LoginTimeoutMs`, closes the connection.

**Accounts** (`src/net/auth.h`, A303): Hello → AuthChallenge → AuthReply → Welcome, after RFC 5802 (SCRAM-SHA-256).
With `S = PBKDF2-HMAC-SHA-256(password, salt, rounds)`: client key = `HMAC(S, "Client Key")`, stored key =
`SHA-256(client key)`, server key = `HMAC(S, "Server Key")`. Transcript `T` = the ASCII text `OpenSARAC login 1`, name
length (u8), name, client nonce, server nonce, salt, rounds (u32).
- Known name: proof = client key XOR `HMAC(stored key, T)`. The server recovers the client key and compares its hash.
- New name: the client sends the stored key and the server key; the server keeps them with the salt and the rounds.
- Welcome carries `HMAC(server key, T)`. The client closes the connection if it is wrong. It also refuses fewer than
  100000 rounds, which would make guessing cheap.
- A challenge is good for one answer. The exchange is not bound to the transport's encryption, so a relaying attacker on
  the network path is not detected.
- Hello has not changed since version 51, so old and new programs still tell each other their version.

## 4. Network time (`src/net/clock.h`)
The whole game clock of an online client runs on the server time (milliseconds), as in the original. `ClockSync`
estimates the offset from TimeRequest/TimeReply pairs: offset = server time + round trip/2 − receive time; of the last
8 samples the one with the shortest round trip counts. The first sample sets the offset; later a deviation above
500 ms jumps, smaller ones are approached by at most 10 ms per sample. `serverTime()` is monotonic (a backward correction
holds the clock instead of turning it back); samples with a jump above 20 minutes or a negative round trip are dropped.
After the login the client sends 5 requests 100 ms apart, then one every 10 s; position reports start after 3 samples.
The server corrects reports more than `FutureSlackMs` ahead of its time.

## 5. Position reports
- `SubState` (type 7, unreliable): network time, position (cm, i32 ×3; the world wraps after 0x400000 per axis),
  yaw/pitch/roll (angle·32768/π), velocity (cm/s), ship type, state bits (`SubState::Flag`), towing station, noise,
  remaining share, throttle (−10..100), light mode (0..4), up to 12 moving weapons (`WeaponEntry`), the winch kingpin
  (`KingpinEntry`) and the police boats attacking the sender (`PoliceEscort`).
- Client rate as in the original: 40 ms, +20 ms per report up to 1000 ms; every answer resets it. The server accepts
  at most one report per 250 ms and answers with `Sightings` (type 8, at most 11 stations) or, for a refused report,
  with `Correction` (type 9, the last accepted state).
- State bit `Teleported`: a jump is allowed (teleporter, restart); the client keeps it until the server answered a
  report carrying it. Other submarines are kept with their receive time and dropped after 4000 ms.

## 6. Game messages
Grouped by system; the field layout of each is in `src/net/protocol.h`. "C → S → one/all" means the server checks the
message and forwards it.

| System | Types |
|---|---|
| Combat | 10 Hits (C → S), 11 HitsTaken (S → C, numbered; confirmed by the next CargoState), 12 Destroyed, 13 KillNotice, 14 TeamScores, 17 WeaponEnded, 103 LauncherShot, 106 EnvHit (environment damage the client dealt itself) |
| Mines | 18 MineLay, 19 MineIgnite, 20 Mines, 21 MineGone (the server owns every mine) |
| Docking and towing | 22 DockRequest, 23 DockAccept, 24 DockRelease, 29 TowRequest, 30 TowAnswer, 31 TowRelease, 99 DockFlight, 105 CityEntered |
| Inventory and money | 25 CargoRequest, 26 CargoState, 27 Pickup, 71 Purchase, 72 MoneyTransfer, 69 UpgradeLicence, 43 Trade, 49 Money |
| Cities and economy | 28 CityInfo, 44 CityPricesRequest, 45 CityPrices, 46 CityTrade, 47 CityMission, 79 MissionsRequest, 48 SalaryRequest, 55 WarFlags, 100 CitySaracsRequest, 101 CitySaracs, 102 StartInfoDone |
| Points | 32 ScoresRequest, 33 ScoreList, 50 ScoreEvent, 51 Score |
| Radio | 34 ChatChannel, 35 ChatSay, 36 ChatRelay, 37 ChatFind, 38 ChatFound, 39 ChatNotFound, 40 ChatPrivate, 41 ChatMember, 42 ReportPlayer |
| Refineries | 52 RefineryBox, 53 RefineryDamage, 54 RefineryState, 56 RefineryAccount, 57 RefineryRepair, 58 RefineryAlarm, 59 RefineryOwnerAction, 60 RefineryPost, 61 RefineryMailbox, 62 RefineryReport, 63 RefineryVisit, 64 RefinerySellInfo, 65 RefineryRegulators, 66 RefineryGoods, 67 RefineryStock, 68 RefineryQueue, 77 RefineryName, 78 RefineryUpgradePrices, 75 TowerFire, 76 TowerKill |
| Transports | 73 TransportReport, 74 TransportInfo |
| Outposts | 80 OutpostInfo, 81 OutpostBox, 82 OutpostDamage, 83 OutpostMission, 84 OutpostAlarm, 85 OutpostPlayer |
| Police | 86 PoliceRequest, 87 PoliceBoatState, 88 PoliceLeave, 89 PoliceDamage, 90 PoliceDestroyed, 107 PoliceFire |
| Animals and seabed | 91 AnimalAttack, 92 AnimalKilled, 93 AnimalEvent, 94 AnimalSquare, 95 AnimalSquareInfo, 96 TerrainCellsRequest, 97 TerrainCells, 98 WeaponEffect, 104 Deposit |
| Cameras | 70 Camera |

Which checks the server applies to each message is summarised in `docs/server.md` ("Checks per message").

## 7. Tests
The self-test `protocol` encodes and decodes every message, rejects every truncation and one byte too many, wrong
types, overlong names and invalid names, and checks the clock sync (5000 ms offset with unequal round trips,
monotonicity, implausible jumps). `transport` runs a server and a client in one process over UDP on 127.0.0.1. `fuzz`
sends every message corrupted in many ways to a running server.
