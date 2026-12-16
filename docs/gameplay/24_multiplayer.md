# 24 Multiplayer

This chapter describes the multiplayer **rules from the player's point of view**, as in the original game (client
version 78) and as OpenSARAC implements them. The OpenSARAC client (`opensarac --connect`) talks to the OpenSARAC server
(`sarac_server`) with its own protocol (`docs/protocol.md`); the original packet format is not rebuilt. Where the
original trusted the client, the OpenSARAC server checks with the same rules (24.15). Assumptions: A202 (the original
server rules apply to client 78), A203 (ceasefire), A204 (points table).

## 24.1 Who decides
| Area | Original | OpenSARAC server |
|---|---|---|
| travel, position, life support, devices | the player's client | checks the position (speed, jumps, objects) |
| hits on other players | the client of the **shooter** | checks sight and the weapon in flight |
| hit points, own destruction | the client of the **hit** player | checks; books environment damage itself |
| animal attacks | server (one attacker per animal, lock) | referee |
| police boats | clients nearby | runs the boats attacking a player, decides their shots |
| torpedo towers | server (stock, cycle) | referee |
| city prices, stock, orders, diplomacy | server | cycle 900 s |
| refinery/outpost ownership, accounts, stores, production, transports | server | stored permanently |
| points and rank | server (the client reports the event) | computes points from its own view |
| terrain objects removed | client | checked and forwarded |

## 24.2 Login and game kinds
- Game kinds: full game (persistent world), **team combat**, **free for all**, demo; a lobby with chat channels ("main
  game chat", 5 team combat and 5 free for all channels each).
- Login with a player name; refused on a wrong version, a full server (full game up to 400 players, combat up to 40) or
  a database error. A new player starts as in single player (chapter 11.1) with the current city data; a known player
  gets the last state (position, points, rank, home city, statistics).

## 24.3 Seeing other players
- Every client reports its position at most every 250 ms. The world is split into 64 × 64 fields; a player receives the
  players of his field and the 8 neighbouring fields with a sum distance |dx| + |dy| + |dz| ≤ 99 999 cm (≈ 1 km), the
  nearest and those not sent for the longest time first, at most 11 per answer (throttled by bandwidth).
- A player attacked by an animal is additionally seen by the players in the ring of 5 × 5 fields.
- A foreign submarine counts as "fresh" while its last report is younger than 4000 ms; only then do hits take effect.

## 24.4 Combat between players
- The shooter computes hits and damage with the normal weapon rules (chapters 7, 4); the hit player applies the damage
  with his own damage function and sees "attacked by …" (direct, torpedo or guided torpedo).
- The hit player reports his destruction himself (with the shooter and the cause). Statistics: shooter **kills** +1,
  victim **downed** +1; accident/crash **crashes** +1; ramming (collision with the other player) kills and downed for
  both. Message to everyone.
- The cause follows the damage kind of the destroying hit: with a shooter "shot down" (collision with him: ramming);
  without a shooter a lying mine, an animal, a city, a foreign torpedo or another accident (depth, oxygen, ground).
- A player's mines and depth charges also hit other players. A **smart mine** (upgrade 0) carries the home city at
  laying time; it spares ships of that city and of cities it is not at war with; it always hits pirate ships. Mines
  without an id and pirate mines hit everyone. In free for all everyone is at war with everyone. In the original foreign
  players have city 0 for this check – smart mines with a city id therefore hit no other player there; OpenSARAC takes
  the city from the server's player list and checks it against the war table (A214, A216).
- The other players see the kingpin of the winch with its cable at the foreign submarine.
- **Towing** (winch, key K): both stand still. If the extending kingpin hits another submarine that stands, gives no
  thrust, is not in the rescue capsule and has its docking device retracted (otherwise "You cannot tow a ship that is
  docked."), it is asked. The kingpin stays on it; without an answer it returns after 10 s. If it accepts, it is pulled
  in at 2.5 m/s and a good 30°/s and then hangs 4 m below the tug ("towing device engaged"). Winch mode goes off, the
  kingpin disappears.
  - The tug then travels at a quarter of its top speed, less by the winch damage.
  - Collisions of its lower corners hit the towed boat instead of itself.
  - The towed boat uses no base or engine energy and can use neither the beam nor "harvest all" ("SARAC is being
    towed").
  - If it gives thrust, it uncouples.
  - Docking device (both) and teleporter (tug) are locked.
  - K at the tug, destruction, a broken winch (< 1 %) or the other uncoupling release the tow ("towing device
    released"). Afterwards the tug cannot couple again for 4 s.
  - The server checks every condition itself and keeps the tow pairs (A223).
- Foreign submarines appear in the sonar if own sensitivity · their noise / 100 (25..150) · 5 m reaches: blue = own city
  or its beacon, red = pirate, war, ban or free for all, green = neutral. Never in the sonar: escape capsules and
  submarines with an active sonar artefact ("quiet").
- Ramming: impact = the relative speed of both boats (own speed · front − his speed · his direction), damage
  (impact − 750) / 200 or / 50: for oneself / 200 with the bow or centre, / 50 with a rear corner; for the rammed boat /
  200 when hit at the front, otherwise / 50. At most once per 3 s per opponent; whoever is destroyed by it counts as
  rammed by the other. Against walls and terrain only the own forward speed counts (no damage backwards).
- Docking at another player: both docking devices extended, slowly with the bow or centre (without damage for him)
  against his front → both stop, he turns nose to nose, "docking successful". Docked, neither moves; retracting the
  device (at either), destruction or disappearing ends it. Without an answer after 3 s the own boat backs off 3 m.
- New agent: empty cargo bay, account 0; with the choice of the home city (20000 + 5000 per city with more members)
  credits, i.e. 20000 to 35000 – less popular cities attract with more start money. In single player always 20000.
- The server keeps inventory, account and ship class (as in the original); the client receives them after the login
  and reports every change. The server accepts artefacts (not buyable) only after a find it confirmed; the "quiet"
  effect of the sonar artefact only applies if it is installed in the server's inventory, no damper is installed and
  nothing was fired for 60 s; the server counts its lifetime (A221).
- The server checks ram hits and docking requests with the same rules on the last reports (contact, lock, damage limit
  from the speeds, docking position), limits the reported noise to the range of the ship class and allows the capsule
  bit only after a destruction (A220).
- All players in sight see mines and depth charges. In OpenSARAC the server manages them: it lets them sink, turns them
  into terrain mines after 10 s, checks the contact with every submarine and distributes the damage (A216). Mines
  survive the layer logging off and a server restart (database, A217). In the original every client ran every mine and
  checked by itself.
- The others see a player's fired torpedoes, harpoons and nets (up to 12 per player, with his position report); their
  copies fly on by themselves but hit nothing. When the weapon ends, the copy explodes at the reported place.
- A teleport is reported to everyone who sees the player.
- Terrain objects that are picked up or blown up disappear for everyone.
- **Environment damage** (OpenSARAC): damage from lying mines, depth, animals, police, towers and collisions is booked by
  the server even if the client keeps quiet about it; a player cannot make himself invulnerable by not reporting damage.

## 24.5 Animals
An animal only ever attacks **one** player. The client asks the server; the animal is free if it attacks nobody and its
last attack or death is at least 255 s ago. Otherwise the animal breaks off. Everyone sees the attack, its end and the
kill.

## 24.6 Police boats
8 boats per main city as in chapter 12. In the original the clients nearby steer them and the server keeps their state.
In OpenSARAC the server runs a copy of every boat that attacks a player with the shared attack tick and shooting rule,
decides its shots (`PoliceFire`), flies the torpedo and delivers sure hits itself. A boat is destroyed after **500**
damage points (sum of all players); after that no further damage counts for 15 s. Settings: `config/server/police.cfg`.

## 24.7 Cities: prices, orders, diplomacy
- **Prices** per city and component (oxygen, energy, compound, food) every 900 s from the **stock**: stock < 80 000 →
  300 %, < 200 000 → 200 %, < 400 000 → 100 %, < 620 000 → 60 %, < 1 000 000 → 25 %, otherwise 5 % of the base value
  (100..150 per city). Randomness ±5 % (pirate cities ±10 %), a spread of ±25 % between buying and selling, **war** +10 %
  on compound, **food shortage** (food < 80 000) ×1.5. Start stock 300 000; the city consumes continuously. Without
  randomness/war/shortage this gives exactly the single-player weights (chapter 11.2). Values: `config/server/prices.cfg`
  and the city files `config/server/<city>.cfg`.
- **Trade** changes the stock (selling to the city +, buying −) and with it the next prices. Per item its four price
  components p1..p4 count; containers, magazines and tanks only in proportion to the fill (refilling: the missing part),
  launchers together with the loaded magazine. The server recomputes components and price itself and accepts only trade
  it can confirm (player at the city, item present, price of the city, account sufficient).
- **City orders**: when a stock falls below 400 000, the city picks a random basic goods of this component; amount such
  that the stock reaches 750 000; price 30..50 % above the purchase value. Sales of these goods count against the order;
  fulfilled → message to everyone. Only the four main cities, one order per component; the goods are bought and sold at
  the order price. On entry every player receives all running orders. The server counts the sold amount itself and
  stores the orders permanently (a restart continues them).
- **Diplomacy** (war/ceasefire per city pair; message text 97 "%s has declared war on %s", text 98 "A ceasefire was
  agreed between %s and %s."):
  - If the players of a city own at least half of the active refineries **and** more than 3, that city declares war on
    the three other main cities.
  - If it loses a refinery and stays above this threshold, a ceasefire applies (taken over literally, A203).
  - If a city conquers an outpost of another (parent city), there is war between both; if the outpost is lost, a
    ceasefire.
  - War affects prices (compound), docking (chapters 10/14: war refuses entry) and points (24.10).

## 24.8 Refineries
Based on chapter 13; in multiplayer additionally:
- **Ownership**: whoever sets the stage 1 control unit (refinery free or already his). Refused if it belongs to another
  player, the stage already stands or the place is occupied. Maximum values: box 250, tower 150, transporter 600 (as
  offline). Destruction of stage 1 → the refinery is free, the refinery account goes to the previous owner (also
  offline); every destroyed box deletes the production orders. The server checks the launch of the unit with the client
  rules (stage 1 first, stage/place free, foreign ownership) **and** that the player really has the unit and the place is
  within tractor beam range; only a unit he launched before is set, with the damage from the server inventory. Hits on
  units count only after an own launch, in sight, at most 130 per hit. Ownership and units survive a server restart.
- **Account**: deposits/withdrawals by the owner, never below 0. The owner sets the **price slider** and the **upgrade
  prices** for customers (default upgrade prices 175/175/250/750/350/400).
- **Storing** (customer or owner): at most 21 600 kg in stock; customers are paid from the refinery account – if it is
  not enough, it is refused.
- **Production**: orders run **automatically** as soon as switched on and raw materials/orders arrive (offline only on a
  button press). Customers can buy produced pieces (the amount goes to the refinery account).
- **Transporter**: by hand to a city (7500 to the home city, otherwise 10 000 from the refinery account) or automatically
  from 21 450 kg; takes the whole stock. **Revenue on arrival** = Σ goods × components × purchase price of the target
  city (or the order price for a running city order) / 10 000 × **2.6**, credited to the owner (also offline); the
  amounts count against city orders. Settings: `config/server/refinery.cfg`, `transport.cfg`.
- **Sale to the city**: the refinery then belongs to the city (account and slider 0, automatic transport on, the stage 5
  unit removed); price as in chapter 13.6.
- **Attack** on a refinery of a city: an alarm to everyone at most every 110 s.
- **Torpedo towers** shoot: only with an owner (player or city), one shot per 3 s, limited stock; after the last torpedo
  the tower is gone. Kills give the owner points.
- **Refinery bonus**: daily per city by its share of the refineries (rate 500 per 1 %), distributed to the players.

## 24.9 Outposts
Based on chapter 14. The owner is the city whose control boxes stand on **all 8** platforms. Box maximum damage 250.
Settings: `config/server/outpost.cfg`.
- Attack: an alarm to everyone at most every 110 s.
- **Orders** of the cities (message to everyone): if a foreign city has boxes on the outpost (1..7), the parent city
  issues a recapture order; fulfilled when all 8 boxes of one city stand again. If a foreign city has at least 5 boxes,
  it issues a conquest order; it ends at 8 boxes or below 5.
- The revenue of own boxes is paid with the salary.

## 24.10 Points, ranks, salary, statistics
- The client reports every event (codes as in chapter 11.8); the **server** computes with its table and sends the new
  state; rank = the highest threshold ≤ points. OpenSARAC: the server computes kill and order goods points from its own
  view (shooter in sight, sold amount); from the client it only accepts events that cost points. Table:
  `config/server/scoretbl.cfg`.

| Rank | Points | Enemy (war) | Neutral | Ally | Return war | Return peace | Salary/h | Remote bonus % | Towing peace | Towing war |
|---|---|---|---|---|---|---|---|---|---|---|
| Recruit 2nd Class | 0 | 1250 | 1000 | 1250 | 750 | 500 | 5000 | 20 | 0 | 0 |
| Recruit 1st Class | 25 000 | 2500 | 2000 | 2500 | 1500 | 1000 | 7500 | 30 | 2500 | 5000 |
| Petty Officer 1st Class | 250 000 | 3500 | 3000 | 25 000 | 2500 | 2000 | 10 000 | 40 | 5000 | 10 000 |
| Chief Petty Officer | 500 000 | 5000 | 3500 | 50 000 | 2750 | 2200 | 15 000 | 45 | 7500 | 15 000 |
| Warrant Officer | 750 000 | 6000 | 4000 | 75 000 | 3500 | 3000 | 17 500 | 50 | 10 000 | 20 000 |
| Ensign | 1 000 000 | 8000 | 4500 | 100 000 | 4000 | 3750 | 20 000 | 55 | 12 500 | 25 000 |
| Lieutenant | 1 250 000 | 10 000 | 5000 | 125 000 | 4500 | 4000 | 22 500 | 60 | 15 000 | 30 000 |
| Lieutenant Commander | 1 500 000 | 12 500 | 6500 | 150 000 | 6000 | 5000 | 25 000 | 65 | 17 500 | 35 000 |
| Commander | 1 750 000 | 15 000 | 7500 | 175 000 | 7000 | 6000 | 27 500 | 70 | 20 000 | 40 000 |
| Captain | 2 000 000 | 17 500 | 8500 | 200 000 | 8000 | 7500 | 30 000 | 75 | 22 500 | 45 000 |
| Rear Admiral | 2 500 000 | 20 000 | 10 000 | 250 000 | 9000 | 8000 | 32 500 | 80 | 25 000 | 50 000 |
| Vice Admiral | 3 000 000 | 22 500 | 11 250 | 300 000 | 10 000 | 9000 | 35 000 | 90 | 27 500 | 55 000 |
| Admiral | 3 500 000 | 25 000 | 15 000 | 350 000 | 12 500 | 10 000 | 40 000 | 100 | 30 000 | 60 000 |

  Further values (event codes chapter 11.8): refinery stages 1..5 with four columns each (stage 1: 10 000 / 20 000 /
  10 000 / 20 000, stage 5: 5000 / 50 000 / 30 000 / 50 000; the first column "set", the fourth is deducted, the meaning
  of the middle ones is **unconfirmed**), police boat +30 000 / +15 000 / −30 000, beacon 10 000, transporter −25 000 /
  +40 000 / +20 000, outpost 15 000 / 15 000 / 25 000 / 25 000 / −30 000 / −50 000 / 20 000 / 40 000 (destroy a foreign
  box, set an own one, both in the own area, lose an own one, set an order box). Shooting down an ally costs the column
  "ally".
- Kills by a **Recruit 2nd Class** give nothing (unless one is one oneself); a Recruit 2nd Class who shoots down an ally
  **gains** a tenth of his points (so in the original rules; probably a sign error of the original, kept).
- Expulsion from the home city (e.g. own police boat destroyed) as in chapter 11.9, kept by the server.
- **Salary**: the hourly wage of the rank × hours at sea, plus the collected outpost revenue. The server counts the time
  at sea itself and pays only those hours; the remainder is stored across restarts.
- **Offline money**: credits that arrive while one is not in the game (e.g. transporter revenue) are added to the account
  and the money log on the next entry.
- Statistics per player: kills, downed, crashes (24.4); a high-score list in the lobby.
- These values differ from the client file `RANKS.GX$` (single player, chapter 11.7); in multiplayer the server values
  apply (A204).

## 24.11 Radio and chat
- In the cockpit (Socrates mode 3 "radio"): at the top channel and name, below the messages of the last 5 minutes
  ("name: text"; friends turquoise, own red, city messages green, others light grey). **Enter** writes ("You say: "),
  **Shift+R** changes the channel memory (free for all: channel 0 / public chat; otherwise four memories). Channel 0 and
  foreign city channels are listen-only; "satellite" (3) costs 5 energy units and also works under jamming. In team
  combat the team channel (the team's city channel) is in the active memory.
- **Ctrl+R** (not in the capsule) opens the radio screen at sea: at the top the four memories with number and newest
  message (a click chooses the active one), tabs radio/channels/participants, at the bottom the input line (only where
  sending is allowed). "Save messages" appends the channel with location and time to `chat.log`. In combat games
  memories 2..4 and the channel list are locked. Exit/Esc back to the sea.
- **R** (mode 3, not in combat games) sets the active memory by number (up to three digits, Return; memory 0 is fixed).
  In the radio screen memory numbers 2..4 can be overwritten directly. Unknown channels are named by their number (above
  1000 "private"); "book channel" adds the active channel to the list "channels" (saved in `chatchn.dat`). Double click
  on a channel of the list: "define as channel 1..3" or "delete channel". A channel no memory holds any more loses its
  messages.
- Page **participants**: every player messages came from (and remembered ones from `chatmpl.dat`), with city, rank and
  state "F" (friend) / "G" (blocked); grey, whoever has not written on a saved channel. Double click: friend on/off
  (messages turquoise), block on/off (his messages are discarded), delete (only without a mark and without messages).
  Friends and blocked players are saved and recognised at the next meeting.
- **Search agents** (page participants): enter a name, button or Return. If the agent is online, the game asks whether
  to invite him to a private chat; otherwise "agent … not found"; if he is already in a private chat "your party is not
  available". Without a network every name counts as not found.
- **Private chat**: invite via the search or the participant menu; the game waits 10 s for an answer ("calling your
  party" with seconds). The invitation appears in the radio screen as a window, at sea as a cockpit question (Y/N,
  10 s). Whoever already chats privately, is jammed or has blocked the inviting player declines automatically. A private
  room holds up to 8 agents; invitations from inside a room bring the guest in. While the room exists it is the current
  radio channel ("private"); entries and exits appear as green system lines. "End private chat" leaves it; if only one
  is left, the room ends for both.
- Every player has **6 channel memories**; a message reaches everyone else who has saved its channel.
- **Channel 1** = short-range radio: only players currently seeing the sender (24.3).
- **Channels 990..999 and 783** = encrypted city channels: players of the same home city always listen, others only with
  a switched-on **descrambler** (`RADIO_DESCRAMBLER`).
- **Jammer**: the state is sent with the status, the effect (interference in the area) is computed by the client.
- Search players by name (free/busy/not found); messages from the game appear in the coupled lobby as "name: text".
- **City messages** (channels 990..993, memory 3 = own city): bounties for beacons of hostile cities, needs of the city
  ("We need … kg …"), attacked own outposts/refineries/transports (visible for 2 min), structure missions, transports of
  hostile cities to destroy; rebuilt on tuning in and after attacks.
- **Report player to the SysOp** (participant menu, only if he spoke readably on the current channel): his messages are
  preselected (deselectable by a click), plus a subject; the channel line and 5 messages before and after each chosen one
  are sent. The server stores the report as a text file with an index; afterwards "report was sent". OpenSARAC checks the
  quoted lines against the messages the server forwarded (A239).

## 24.12 Combat games
Team combat and free for all in one of 10 arenas (2000 × 2000 m each, arena 1 in the map centre), at most 40 players,
their own terrain; teams = the four main cities. New players start without city data. The team score (kills, losses,
accidents, members per team) goes to everyone every 20 s; it is only counted in team combat.

Start: in team combat one first chooses the team (city choice `SEL_CITY`), then in both combat games the ship (`CSARAC`:
every class, free, without a rank; details as in the shipyard, but no price and no "back"; ESC keeps the previous
class). Then straight to the sea (A224). Start equipment: two large tanks each and a light torpedo launcher, also after
every restart. In team combat the Socrates display shows the team score as mode 6 (chapter 16.3). Leaving: "dormant
mode" ends a combat game without a resting time and shows the high-score list (code name, rank, enemies defeated, been
defeated, crashes): online the ten players with the most points, plus the own entry and in team combat the four teams;
"exit" leads to the code name.

In the game: start at a random free place of the arena (ground + 512 cm). Whoever reaches the edge is stopped there
("You are at the border of the combat arena", 2 s). No animals, no police boats, no life support (only artefacts expire),
no docking, no teleporter, no winch, no rescue capsule by key. 15 s after the destruction the SARAC restarts at a random
place of the arena.

## 24.13 Server cycles
| Cycle | Action |
|---|---|
| every position report (≥ 250 ms) | visibility (24.3), police boats, animal attacks |
| 20 s (combat game) | team score |
| 60 s | save terrain changes |
| 900 s | city prices, city orders, check transports, save cities |
| 1 day | refinery bonus |

Harvested terrain objects grow back on the server like in single player (chapter 9.1).

## 24.14 Open
Only to be settled with a run of the original: the high-score list on leaving (A227), the sequence of two clients when
towing, private chat and reporting (A223, A237, A239), the server rule level against client 78 (A202). Remaining
approximations per system: `docs/deviations.md`.

## 24.15 OpenSARAC server: checks
The server checks every message that changes game state or is passed on (table per message: `docs/server.md`, "Checks
per message"). Implausible data are discarded or corrected and counted (`refused…`). Examples: position against top
speed/jumps/collision; hits only in sight; cargo, account and trade on the server's copy of the ship; points are
computed by the server; artefact bits only with the artefact in the server inventory; weapon entries only with an
installed launcher; radio with the client's sending rules; environment damage booked by the server.
