# Deviations from the original

OpenSARAC follows the original game wherever the original's behaviour could be established. Every place where it does
not – an assumption, an approximation, an own addition or a gap – has an ID `A<n>`. The ID appears in code comments
(`**assumption**`, `**approximation**`) and in these docs, so a reader can find the reason.

Kinds: *assumption* – the original behaviour could not be determined, a plausible rule is used; *approximation* – the
original is known, OpenSARAC does it differently or more simply; *own addition* – the original has nothing comparable
(e.g. a save game, server checks); *gap* – not implemented.

State: *open* – the deviation is in effect; *resolved* – OpenSARAC now follows the original or the entry was replaced by
a later one (the ID is kept so old references stay valid).

| ID | Kind | Area | State | Summary |
|---|---|---|---|---|
| A01 | assumption | terrain | resolved | follows the original (confirmed) or replaced by a later entry |
| A02 | approximation | harvesting | resolved | follows the original (confirmed) or replaced by a later entry |
| A03 | approximation | harvesting | resolved | follows the original (confirmed) or replaced by a later entry |
| A04 | assumption | harvesting | resolved | follows the original (confirmed) or replaced by a later entry |
| A05 | assumption | economy | resolved | follows the original (confirmed) or replaced by a later entry |
| A06 | assumption | goods store | resolved | follows the original (confirmed) or replaced by a later entry |
| A07 | approximation | goods store | resolved | follows the original (confirmed) or replaced by a later entry |
| A08 | assumption | economy | resolved | follows the original (confirmed) or replaced by a later entry |
| A09 | own addition | save game | open | Own text save game format (the original kept progress on the server). |
| A10 | approximation | cities | resolved | follows the original (confirmed) or replaced by a later entry |
| A11 | assumption | cities | resolved | follows the original (confirmed) or replaced by a later entry |
| A12 | approximation | docking | resolved | follows the original (confirmed) or replaced by a later entry |
| A13 | gap | docking | resolved | follows the original (confirmed) or replaced by a later entry |
| A14 | approximation | objects | resolved | follows the original (confirmed) or replaced by a later entry |
| A15 | approximation | rendering | resolved | follows the original (confirmed) or replaced by a later entry |
| A16 | assumption | UI | resolved | follows the original (confirmed) or replaced by a later entry |
| A17 | approximation | UI | resolved | follows the original (confirmed) or replaced by a later entry |
| A18 | assumption | UI | resolved | follows the original (confirmed) or replaced by a later entry |
| A19 | assumption | movement | resolved | follows the original (confirmed) or replaced by a later entry |
| A20 | approximation | movement | resolved | follows the original (confirmed) or replaced by a later entry |
| A21 | assumption | movement | resolved | follows the original (confirmed) or replaced by a later entry |
| A22 | gap | movement | resolved | follows the original (confirmed) or replaced by a later entry |
| A23 | assumption | collision | resolved | follows the original (confirmed) or replaced by a later entry |
| A24 | approximation | collision | resolved | follows the original (confirmed) or replaced by a later entry |
| A25 | approximation | collision | resolved | follows the original (confirmed) or replaced by a later entry |
| A26 | assumption | collision | resolved | follows the original (confirmed) or replaced by a later entry |
| A27 | assumption | collision | resolved | follows the original (confirmed) or replaced by a later entry |
| A28 | gap | damage | resolved | follows the original (confirmed) or replaced by a later entry |
| A29 | assumption | damage | resolved | follows the original (confirmed) or replaced by a later entry |
| A30 | own addition | dry dock | resolved | follows the original (confirmed) or replaced by a later entry |
| A31 | gap | dry dock | resolved | follows the original (confirmed) or replaced by a later entry |
| A32 | assumption | cockpit | resolved | follows the original (confirmed) or replaced by a later entry |
| A33 | own addition | cockpit | open | No mouse operation of the cockpit mode buttons (as in the original); keys only. |
| A34 | gap | cockpit | resolved | follows the original (confirmed) or replaced by a later entry |
| A35 | assumption | dialogs | resolved | follows the original (confirmed) or replaced by a later entry |
| A36 | gap | audio | resolved | follows the original (confirmed) or replaced by a later entry |
| A37 | assumption | cockpit | resolved | follows the original (confirmed) or replaced by a later entry |
| A38 | approximation | cockpit | resolved | follows the original (confirmed) or replaced by a later entry |
| A39 | approximation | cockpit | resolved | follows the original (confirmed) or replaced by a later entry |
| A40 | approximation | cockpit | resolved | follows the original (confirmed) or replaced by a later entry |
| A41 | assumption | sonar | resolved | follows the original (confirmed) or replaced by a later entry |
| A42 | approximation | sonar | resolved | follows the original (confirmed) or replaced by a later entry |
| A43 | gap | sonar | resolved | follows the original (confirmed) or replaced by a later entry |
| A44 | assumption | world | resolved | follows the original (confirmed) or replaced by a later entry |
| A45 | assumption | keys | resolved | follows the original (confirmed) or replaced by a later entry |
| A46 | assumption | sonar | resolved | follows the original (confirmed) or replaced by a later entry |
| A47 | approximation | sonar | resolved | follows the original (confirmed) or replaced by a later entry |
| A48 | assumption | shipyard | resolved | follows the original (confirmed) or replaced by a later entry |
| A49 | gap | shipyard | resolved | follows the original (confirmed) or replaced by a later entry |
| A50 | approximation | shipyard | resolved | follows the original (confirmed) or replaced by a later entry |
| A51 | assumption | player | resolved | follows the original (confirmed) or replaced by a later entry |
| A52 | assumption | devices | resolved | follows the original (confirmed) or replaced by a later entry |
| A53 | assumption | city | resolved | follows the original (confirmed) or replaced by a later entry |
| A54 | approximation | agents' meeting point | resolved | follows the original (confirmed) or replaced by a later entry |
| A55 | assumption | agents' meeting point | resolved | follows the original (confirmed) or replaced by a later entry |
| A56 | assumption | UI | resolved | follows the original (confirmed) or replaced by a later entry |
| A57 | assumption | armour | resolved | follows the original (confirmed) or replaced by a later entry |
| A58 | assumption | armour | resolved | follows the original (confirmed) or replaced by a later entry |
| A59 | assumption | armour | resolved | follows the original (confirmed) or replaced by a later entry |
| A60 | assumption | equipment | resolved | follows the original (confirmed) or replaced by a later entry |
| A61 | approximation | equipment | resolved | follows the original (confirmed) or replaced by a later entry |
| A62 | assumption | equipment | resolved | follows the original (confirmed) or replaced by a later entry |
| A63 | gap | equipment | resolved | follows the original (confirmed) or replaced by a later entry |
| A64 | approximation | cargo bay | resolved | follows the original (confirmed) or replaced by a later entry |
| A65 | gap | cargo | resolved | follows the original (confirmed) or replaced by a later entry |
| A66 | assumption | cargo | resolved | follows the original (confirmed) or replaced by a later entry |
| A67 | assumption | cargo bay | resolved | follows the original (confirmed) or replaced by a later entry |
| A68 | assumption | loading | resolved | follows the original (confirmed) or replaced by a later entry |
| A69 | assumption | loading | resolved | follows the original (confirmed) or replaced by a later entry |
| A70 | gap | loading | resolved | follows the original (confirmed) or replaced by a later entry |
| A71 | own addition | loading | resolved | follows the original (confirmed) or replaced by a later entry |
| A72 | assumption | life support | resolved | follows the original (confirmed) or replaced by a later entry |
| A73 | assumption | life support | resolved | follows the original (confirmed) or replaced by a later entry |
| A74 | gap | life support | resolved | follows the original (confirmed) or replaced by a later entry |
| A75 | assumption | equipment | resolved | follows the original (confirmed) or replaced by a later entry |
| A76 | own addition | life support | resolved | follows the original (confirmed) or replaced by a later entry |
| A77 | assumption | weapons | resolved | follows the original (confirmed) or replaced by a later entry |
| A78 | gap | weapons | resolved | follows the original (confirmed) or replaced by a later entry |
| A79 | assumption | weapons | resolved | follows the original (confirmed) or replaced by a later entry |
| A80 | approximation | weapons | resolved | follows the original (confirmed) or replaced by a later entry |
| A81 | approximation | weapons | resolved | follows the original (confirmed) or replaced by a later entry |
| A82 | approximation | weapons | resolved | follows the original (confirmed) or replaced by a later entry |
| A83 | approximation | weapons | resolved | follows the original (confirmed) or replaced by a later entry |
| A84 | assumption | animals | resolved | follows the original (confirmed) or replaced by a later entry |
| A85 | approximation | animals | resolved | follows the original (confirmed) or replaced by a later entry |
| A86 | assumption | animals | resolved | follows the original (confirmed) or replaced by a later entry |
| A87 | gap | animals | resolved | follows the original (confirmed) or replaced by a later entry |
| A88 | assumption | animals | resolved | follows the original (confirmed) or replaced by a later entry |
| A89 | approximation | animals | resolved | follows the original (confirmed) or replaced by a later entry |
| A90 | assumption | catalogue | resolved | follows the original (confirmed) or replaced by a later entry |
| A91 | gap | refineries | resolved | follows the original (confirmed) or replaced by a later entry |
| A92 | approximation | refineries | resolved | follows the original (confirmed) or replaced by a later entry |
| A93 | approximation | refineries | resolved | follows the original (confirmed) or replaced by a later entry |
| A94 | assumption | refineries | resolved | follows the original (confirmed) or replaced by a later entry |
| A95 | assumption | refineries | resolved | follows the original (confirmed) or replaced by a later entry |
| A96 | assumption | refineries | resolved | follows the original (confirmed) or replaced by a later entry |
| A97 | approximation | refineries | resolved | follows the original (confirmed) or replaced by a later entry |
| A98 | approximation | outposts | resolved | follows the original (confirmed) or replaced by a later entry |
| A99 | assumption | outposts | resolved | follows the original (confirmed) or replaced by a later entry |
| A100 | approximation | outposts | resolved | follows the original (confirmed) or replaced by a later entry |
| A101 | approximation | navigation | resolved | follows the original (confirmed) or replaced by a later entry |
| A102 | approximation | navigation | resolved | follows the original (confirmed) or replaced by a later entry |
| A103 | approximation | navigation | resolved | follows the original (confirmed) or replaced by a later entry |
| A104 | approximation | light | resolved | follows the original (confirmed) or replaced by a later entry |
| A105 | approximation | submarine | resolved | follows the original (confirmed) or replaced by a later entry |
| A106 | approximation | UI | resolved | follows the original (confirmed) or replaced by a later entry |
| A107 | approximation | navigation | resolved | follows the original (confirmed) or replaced by a later entry |
| A108 | own addition | options | open | `sarac.cfh` in the original format, stored in the save folder instead of the game directory. |
| A109 | approximation | views | resolved | follows the original (confirmed) or replaced by a later entry |
| A110 | assumption | submarine | resolved | follows the original (confirmed) or replaced by a later entry |
| A111 | approximation | artefacts | resolved | follows the original (confirmed) or replaced by a later entry |
| A112 | approximation | renderer | resolved | follows the original (confirmed) or replaced by a later entry |
| A113 | approximation | renderer | resolved | follows the original (confirmed) or replaced by a later entry |
| A114 | approximation | renderer | resolved | follows the original (confirmed) or replaced by a later entry |
| A115 | approximation | renderer | resolved | follows the original (confirmed) or replaced by a later entry |
| A116 | approximation | submarine | resolved | follows the original (confirmed) or replaced by a later entry |
| A117 | approximation | weapons | resolved | follows the original (confirmed) or replaced by a later entry |
| A118 | approximation | weapons | resolved | follows the original (confirmed) or replaced by a later entry |
| A119 | approximation | weapons | resolved | follows the original (confirmed) or replaced by a later entry |
| A120 | approximation | devices | resolved | follows the original (confirmed) or replaced by a later entry |
| A121 | approximation | HUD | resolved | follows the original (confirmed) or replaced by a later entry |
| A122 | approximation | sonar | resolved | follows the original (confirmed) or replaced by a later entry |
| A123 | approximation | sonar | resolved | follows the original (confirmed) or replaced by a later entry |
| A124 | approximation | cockpit | resolved | follows the original (confirmed) or replaced by a later entry |
| A125 | approximation | HUD | resolved | follows the original (confirmed) or replaced by a later entry |
| A126 | assumption | points | resolved | follows the original (confirmed) or replaced by a later entry |
| A127 | approximation | front end | resolved | follows the original (confirmed) or replaced by a later entry |
| A128 | approximation | police | resolved | follows the original (confirmed) or replaced by a later entry |
| A129 | approximation | docking | resolved | follows the original (confirmed) or replaced by a later entry |
| A130 | approximation | departments | resolved | follows the original (confirmed) or replaced by a later entry |
| A131 | approximation | shipyard | resolved | follows the original (confirmed) or replaced by a later entry |
| A132 | approximation | cargo bay | resolved | follows the original (confirmed) or replaced by a later entry |
| A133 | approximation | refineries | resolved | follows the original (confirmed) or replaced by a later entry |
| A134 | approximation | refineries | resolved | follows the original (confirmed) or replaced by a later entry |
| A135 | assumption | world | resolved | follows the original (confirmed) or replaced by a later entry |
| A136 | approximation | harvesting | resolved | follows the original (confirmed) or replaced by a later entry |
| A137 | approximation | objects | resolved | follows the original (confirmed) or replaced by a later entry |
| A138 | own addition | world | open | Mines, carcasses, beacons and dropped devices are kept in the save game (the original has no save game). |
| A139 | approximation | front end | resolved | follows the original (confirmed) or replaced by a later entry |
| A140 | approximation | options | open | Graphics options dialog: remaining layout details of the list approximated. |
| A141 | own addition | controls | open | Laptop substitute keys for commands without a key; WASD free camera in the seraphim view. |
| A142 | approximation | audio | resolved | follows the original (confirmed) or replaced by a later entry |
| A143 | approximation | audio | open | Own MIDI synthesizer where the system has none (Linux): simple oscillators, no reverb/chorus. |
| A144 | approximation | departments | resolved | follows the original (confirmed) or replaced by a later entry |
| A145 | approximation | equipment | resolved | follows the original (confirmed) or replaced by a later entry |
| A146 | approximation | sonar | resolved | follows the original (confirmed) or replaced by a later entry |
| A147 | approximation | terrain | resolved | follows the original (confirmed) or replaced by a later entry |
| A148 | own addition | HUD | open | Message window in the cockpit after the original; display time per message approximated. |
| A149 | approximation | departments | resolved | follows the original (confirmed) or replaced by a later entry |
| A150 | approximation | UI | resolved | follows the original (confirmed) or replaced by a later entry |
| A151 | gap | options | resolved | follows the original (confirmed) or replaced by a later entry |
| A152 | gap | movement | resolved | follows the original (confirmed) or replaced by a later entry |
| A153 | gap | light | resolved | follows the original (confirmed) or replaced by a later entry |
| A154 | gap | objects | resolved | follows the original (confirmed) or replaced by a later entry |
| A155 | gap | models | resolved | follows the original (confirmed) or replaced by a later entry |
| A156 | gap | models | resolved | follows the original (confirmed) or replaced by a later entry |
| A157 | approximation | light | resolved | follows the original (confirmed) or replaced by a later entry |
| A158 | own addition | renderer | open | Own software rasterizer with a z-buffer instead of the original facet order; transparent facets drawn afterwards. |
| A159 | approximation | city | resolved | follows the original (confirmed) or replaced by a later entry |
| A160 | gap | city | resolved | follows the original (confirmed) or replaced by a later entry |
| A161 | own addition | money | open | Money log `money.dat` in the save folder (original: game directory, shared by all agents). |
| A162 | approximation | dry dock | resolved | follows the original (confirmed) or replaced by a later entry |
| A163 | assumption | navigation | resolved | follows the original (confirmed) or replaced by a later entry |
| A164 | approximation | front end | resolved | follows the original (confirmed) or replaced by a later entry |
| A165 | gap | views | resolved | follows the original (confirmed) or replaced by a later entry |
| A166 | own addition | effects | open | Ground bubbles: emergency brake and start value +0x24 approximated. |
| A167 | approximation | renderer | resolved | follows the original (confirmed) or replaced by a later entry |
| A168 | assumption | refinery | resolved | follows the original (confirmed) or replaced by a later entry |
| A169 | own addition | refinery | open | Refinery sale price to the home city available for every home city 1..4 (original offline: only Passage). |
| A170 | approximation | dialogs | resolved | follows the original (confirmed) or replaced by a later entry |
| A171 | assumption | controls | open | Order of the key schemes = creation order (the original used the directory order of the file system). |
| A172 | approximation | dialogs | resolved | follows the original (confirmed) or replaced by a later entry |
| A173 | approximation | controls | resolved | follows the original (confirmed) or replaced by a later entry |
| A174 | assumption | controls | open | Screenshots go next to the player folder instead of the game's working directory. |
| A175 | assumption | controls | open | The F1 overview closes on every executed command. |
| A176 | assumption | help | resolved | follows the original (confirmed) or replaced by a later entry |
| A177 | approximation | cargo bay | resolved | follows the original (confirmed) or replaced by a later entry |
| A178 | approximation | refineries | open | Refinery owner hub at sea without the questions about an empty refinery account (filled only by the server). |
| A179 | approximation | dialogs | open | F11 item description: indentation only for German/English (no Japanese). |
| A180 | approximation | joystick | open | Joystick axes via SDL (X, Y, Z thrust, R rudder) instead of DirectInput/winmm. |
| A181 | approximation | joystick | open | Joystick device selection via SDL instead of DirectInput enumeration. |
| A182 | approximation | joystick | resolved | follows the original (confirmed) or replaced by a later entry |
| A183 | approximation | force feedback | open | Force feedback effects mapped to SDL haptics (units, strength, direction). |
| A184 | approximation | force feedback | open | Missing SDL wave forms → sine; custom forces approximated; envelope check postponed. |
| A185 | approximation | cockpit display | resolved | follows the original (confirmed) or replaced by a later entry |
| A186 | approximation | kingpin | open | Kingpin object test with ten box points as for the torpedo. |
| A187 | approximation | debug Ctrl F12 | resolved | follows the original (confirmed) or replaced by a later entry |
| A188 | approximation | cheat words | open | Cheat characters taken from key codes instead of composed characters. |
| A189 | own addition | controls | open | Held driving keys are released when leaving the sea (own addition). |
| A190 | gap | dialogs | resolved | follows the original (confirmed) or replaced by a later entry |
| A191 | approximation | collision | resolved | follows the original (confirmed) or replaced by a later entry |
| A192 | approximation | collision | resolved | follows the original (confirmed) or replaced by a later entry |
| A193 | own addition | audio | open | BLOWTANK/FILLTANK fade out 300 ms after rising/sinking ends (original plays them in full). |
| A194 | own addition | controls | open | Default keys: sink = Page Down, roll left/right = Home/End (user decision). |
| A195 | approximation | collision | resolved | follows the original (confirmed) or replaced by a later entry |
| A196 | approximation | docking | resolved | follows the original (confirmed) or replaced by a later entry |
| A197 | assumption | renderer | resolved | follows the original (confirmed) or replaced by a later entry |
| A198 | approximation | renderer | resolved | follows the original (confirmed) or replaced by a later entry |
| A199 | approximation | renderer | resolved | follows the original (confirmed) or replaced by a later entry |
| A200 | gap | renderer | resolved | follows the original (confirmed) or replaced by a later entry |
| A201 | approximation | renderer | open | Fog per pixel with blending instead of whole levels per scan-line span (kept for now). |
| A202 | approximation | multiplayer | open | The original server rules are assumed to apply unchanged to client version 78. |
| A203 | own addition | multiplayer | open | Ceasefire after a refinery loss uses the same condition as the declaration of war (taken over literally). |
| A204 | own addition | multiplayer | open | Multiplayer points use the server table (`config/server/scoretbl.cfg`), single player the client file `RANKS.GX$`. |
| A205 | own addition | multiplayer | open | Server database: 64-bit Unix times, cargo as text, no lookup tables. |
| A206 | own addition | multiplayer | open | Transport encryption without certificates (peers not authenticated); the messages after the login are sealed on top (A312). |
| A207 | own addition | multiplayer | open | Own login rules: timeout, name rules, double login refused, clean-up of old players. |
| A208 | own addition | multiplayer | open | Position reports: answer order and own plausibility checks (future time, speed). |
| A209 | approximation | multiplayer | open | Foreign submarines extrapolated in 20-ms steps from the receive time until the next report. |
| A210 | own addition | multiplayer | open | Combat rules of the server: hits only forwarded in sight; kill credit only for a shooter in sight. |
| A211 | own addition | multiplayer | open | Area damage on foreign submarines only for own torpedoes/mines; own wording of third-party messages. |
| A212 | approximation | multiplayer | open | Combat start: war table only in the world; own team = home city. |
| A213 | own addition | multiplayer | open | Multiplayer menu: server address via `--connect` or `Server` / `Name` in `opensarac.cfg` (the command line wins and is stored there), `--offline` for single player; own error display. |
| A214 | approximation | multiplayer | open | Smart mines take the city of foreign ships from the server's player list. |
| A215 | approximation | multiplayer | open | Visible foreign weapons in an own format (with speed/top speed). |
| A216 | own addition | multiplayer | open | Mines are run by the server with the single-player rules; contact and damage decided there. |
| A217 | own addition | multiplayer | open | Mines are stored permanently in the server database. |
| A218 | own addition | multiplayer | open | Kingpin sent as an optional part of the position report (own format). |
| A219 | approximation | multiplayer | resolved | follows the original (confirmed) or replaced by a later entry |
| A220 | approximation | multiplayer | open | Collision/docking checks on reports up to 250 ms old, with measured margins from the config. |
| A221 | approximation | multiplayer | open | Server inventory in an own text format; artefacts only after a confirmed find. |
| A222 | own addition | multiplayer | open | Start capital is granted by the server with the first city choice. |
| A223 | approximation | multiplayer | open | Towing with own messages; the server checks the client rules. |
| A224 | own addition | multiplayer | open | Combat start: ship choice free of charge for every class; fresh cargo per class. |
| A225 | approximation | equipment | open | Start equipment only for new agents and the combat restart. |
| A226 | approximation | multiplayer | resolved | follows the original (confirmed) or replaced by a later entry |
| A227 | approximation | multiplayer | open | High-score list on leaving a combat game as one answer; dialog opens at once with "loading…". |
| A228 | approximation | multiplayer/radio | resolved | follows the original (confirmed) or replaced by a later entry |
| A229 | approximation | multiplayer/radio | resolved | follows the original (confirmed) or replaced by a later entry |
| A230 | own addition | multiplayer/radio | open | Radio screen: command keys only with Ctrl/Alt/Shift or F1..F10 so letters reach the input field. |
| A231 | own addition | multiplayer/radio | open | `chat.log` next to the agent folder in the save directory. |
| A232 | own addition | multiplayer/radio | open | `chatchn.dat`/`chatmpl.dat` in the save directory, written on every change. |
| A233 | approximation | multiplayer/radio | resolved | follows the original (confirmed) or replaced by a later entry |
| A234 | own addition | multiplayer/radio | open | Participant data (name, city, rank) from the distributed player info. |
| A235 | gap | multiplayer/radio | resolved | follows the original (confirmed) or replaced by a later entry |
| A236 | gap | multiplayer/radio | resolved | follows the original (confirmed) or replaced by a later entry |
| A237 | approximation | multiplayer/radio | resolved | follows the original (confirmed) or replaced by a later entry |
| A238 | own addition | multiplayer/radio | open | Radio anti-manipulation: channel memories, room membership checked by the server. |
| A239 | approximation | multiplayer/radio | open | Report player: dialog after the original; quoted lines checked against forwarded messages. |
| A240 | own addition | multiplayer/radio | open | City messages offline only from the sources of this world (war, start order). |
| A241 | own addition | multiplayer/radio | open | Jammer/descrambler bits checked by the server. |
| A242 | own addition | multiplayer/radio | open | Trade room of docked SARACs checked by the server. |
| A243 | own addition | multiplayer/trade | open | Trade between docked SARACs in an own format; open hand-overs dropped after 12 s. |
| A244 | own addition | multiplayer/trade | open | Trade dialog: marking and partner display approximated. |
| A245 | approximation + own format | multiplayer/economy | open | City prices from `config/server/*.cfg`, stock in the database; consumption by logged-in players. |
| A246 | approximation + own format | multiplayer/economy | open | Economy stored permanently; own config keys `CalcSeconds` and `Usage`. |
| A247 | approximation + own format | multiplayer/economy | open | Trade with the city in an own message format; server recomputes components and price. |
| A248 | approximation + own format | multiplayer/economy | open | City orders in an own format; raw material table `config/server/resource.cfg`. |
| A249 | approximation + own format | multiplayer/economy | open | Salary and offline money: own messages; the server counts the time at sea. |
| A250 | approximation + own format | multiplayer/points | open | Points computed by the server; only point-costing events accepted from the client. |
| A251 | approximation + own format | multiplayer/refineries | open | Refineries run by the server with own messages; state of all refineries sent on entry. |
| A252 | approximation + own format | multiplayer/war | open | War by superiority derived from ownership. |
| A253 | own addition | multiplayer/refinery account | open | Refinery account with an own message; the server checks beyond the original. |
| A254 | own addition | multiplayer/refinery towers | open | Towers, repair and alarm via the refinery messages. |
| A255 | own addition | multiplayer/refinery owner | open | Refinery sale, automation, mailbox and report with own messages. |
| A256 | own addition | multiplayer/refinery store | open | Refinery store, customers and price slider with own messages. |
| A257 | own addition | multiplayer/production, licences, cameras | open | Production, licences and cameras by the server with the client rules. |
| A258 | own addition | multiplayer/account | open | The account belongs to the server; reported credits are not accepted. |
| A259 | own addition | multiplayer/goods | open | Goods conservation: the server only accepts cargo it can account for. |
| A260 | own addition | multiplayer/refineries | open | Transport ships run by the server with own checks. |
| A261 | own addition | multiplayer/refineries | open | Torpedo towers, tower launch, refinery name, upgrade prices, refinery bonus by the server. |
| A262 | own addition | multiplayer/outposts | open | Outposts run by the server; start state from `config/server/outpost.cfg`. |
| A263 | own addition | multiplayer/police | open | Police boats online: state kept by the server (attacks since A293 run by the server). |
| A264 | own addition | multiplayer/animals | open | Animals online: the server is the referee per animal. |
| A265 | own addition | multiplayer/terrain, weapon effects, docking | open | Removed sea-floor objects are shared with everyone via the server. |
| A266 | approximation + own format | multiplayer/city | open | Casting off online: free gate chosen with the SARACs at the city. |
| A267 | approximation + own format | multiplayer/weapons | open | Guided torpedo on foreign SARACs. |
| A268 | approximation + own format | animals/net, multiplayer | open | Catching small fish with the net. |
| A269 | own addition | multiplayer | open | Tow speed on the server as a share of the top speed. |
| A270 | own addition | multiplayer | open | Allocations by the server stored at once (survive a restart). |
| A271 | own addition | multiplayer/server inventory | open | Damage of cargo items only falls via the dock/shipyard or a repair artefact. |
| A272 | own addition | multiplayer/state bits | open | All artefact and device state bits checked by the server. |
| A273 | own addition | multiplayer/display | open | Socrates info of a foreign SARAC as target. |
| A274 | own addition | multiplayer/radio, economy | open | Private chat checked by the server; jammer of the receiver. |
| A275 | own addition | multiplayer/combat game, economy, radio | open | Cargo in combat games checked by the server. |
| A276 | approximation | multiplayer/points | open | Refinery unit points computed by the server. |
| A277 | approximation | multiplayer/refinery | open | Customer screen waits for the server's answer. |
| A278 | own addition | multiplayer/towing | open | Reports of a towed boat may lag a tow start/end by up to `TowReportSlackMs`. |
| A279 | assumption + own addition | multiplayer/economy | open | Online the client uses the server's price table and orders; the server checks every department. |
| A280 | own addition + approximation | multiplayer/economy | open | The server keeps the order list the client holds, per session. |
| A281 | own addition + approximation | multiplayer/damage | open | Damage book on the server: every delivered hit is booked on the server's copy. |
| A282 | own addition + approximation | multiplayer/movement | open | Movement check on the server with the client's driving model. |
| A283 | own addition + approximation | multiplayer/animals | open | Animal collisions booked by the server. |
| A284 | own addition | multiplayer/radio | open | Radio flood limit (token bucket per player name). |
| A285 | own addition + approximation | multiplayer/life support | open | Oxygen and energy run by the server on its copy. |
| A286 | own addition + approximation | multiplayer/life support | open | Throttle and light in the position report for the energy model. |
| A287 | own addition | multiplayer/artefacts | open | Artefact usage time counted by the server. |
| A288 | own addition + approximation | multiplayer/collision, noise | open | Noise and ram checks on the server. |
| A289 | own addition + approximation | multiplayer/weapon copies, police | open | Flight rules of weapon copies and police path checked by the server. |
| A290 | own addition | multiplayer/acceptance | open | Damage left to the client: resolved by the server booking environment damage (A291–A293); flat ground contacts and the area damage of near misses stay with the client. |
| A291 | own addition + approximation | multiplayer/tower torpedoes | open | The server flies every tower shot itself. |
| A292 | own addition + approximation | multiplayer/collisions | open | Collision damage booked by the server as a proven lower bound. |
| A293 | own addition + approximation | multiplayer/police | open | The server runs the attacking police boats itself. |
| A294 | own addition | multiplayer/acceptance | open | Acceptance of the invulnerability cheats (load-test cheater client). |
| A295 | own addition | installation | open | Game data from the user's installation (`--data`, `OPENSARAC_DATA`, `GameDir`), checked with a guide. |
| A296 | own addition | publication | open | Code without origin hints of the original server. |
| A297 | own addition | platforms | open | Platforms macOS, Linux, Windows; dependencies from packages or pinned sources. |
| A298 | own addition | publication | open | Public documentation in English; this list generated from the internal register. |
| A299 | own addition + approximation | publication | open | Release packaging: Linux packages use the distribution's glibc, OpenSSL and SQLite; the Windows package was tried on a real computer, single player and online (2026-12-20). |
| A300 | own addition + assumption + gap | editions | open | Language edition detected from the data files (or chosen with `--lang` / `Language =`); several editions → English. English untested; Japanese layouts and double-byte input missing; screenshot key in dialogs missing. |
| A301 | own addition | own texts | open | Own on-screen lines (docking hint, tractor beam line, key line) from `config/lang/<en|de>.cfg`. |
| A302 | own addition | release tooling | open | The public tree is exported by an allowlist and checked (no original files or names, no private references, no dangling links); release packages are checked for the programs, the server rules and the own texts. |
| A303 | own addition | multiplayer | open | Password login (challenge-response after RFC 5802, table `Accounts`, limits per address) with an own prompt on the connection screen; agents of 1.0.0 databases get their password with the first login. Not bound to the transport encryption. |
| A305 | own addition | multiplayer/city | open | Until the first position report of a session the server takes an agent to be in the home city (without one: Gabriel or Demeter) and allows trade, repairs, purchases and the question for a free gate only there. The first report is accepted anywhere. |
| A306 | own addition | multiplayer | open | A login refused for its version says who has to update: the server's answer names its program version and download page (`DownloadUrl`), the client shows "please update" with that page or, for an older server, the server's version and the release page. |
| A307 | own addition | multiplayer/city | open | The server chooses the exit gate when a SARAC leaves a city (the client's rule: a gate with another SARAC within three radii of its exit is busy, a random free one) and names it in the last CitySaracs; the client leaves through it. The first report of a session must lie at that gate's exit (`CheckStartPlace`), a jump out of a city only at a gate's exit (`CheckJumps`). Protocol version 53. |
| A308 | own addition | multiplayer | open | When the connection breaks while playing, the client shows the original "connection lost" screen (`NET_EX.DLG`, game texts 183/184). The original then ends the game; OpenSARAC returns to the login, where "Spiel" connects again (a server that stops cleanly is noticed at once, a vanished one after the transport's timeout). |
| A309 | own addition | multiplayer | open | The server is chosen in the game: a line at the bottom of the code name screen names it (or single player); F2 or a click opens a prompt with the saved servers (Up/Down, Del forgets one, empty = single player). Server, the last eight servers (`Favorites`) and the name of the last login are stored in `opensarac.cfg`; an empty value removes a key there. |
| A310 | own addition | multiplayer | open | Players change their password at the login: F3 after the old password asks for a new one (twice, at least 8 characters). The login answer then carries the new password's salt and keys; the server stores them only together with a valid proof of the old password and confirms it in the login answer (protocol 54). |
| A311 | own addition | start | open | First start: when no usable game folder is found and none was given on the command line or in `OPENSARAC_DATA`, the client asks for it (message box, then the system's folder dialog). The picked folder and up to three levels below it (hidden folders skipped, at most 4000 folders) are searched for `SARAC.EXE` with `DATA.ALL`; the first hit is stored as `GameDir`. The texts follow `Language`, else the system's language (German or English). |
| A312 | own addition | multiplayer | open | Every message after the login is sealed (protocol 55): sequence number and a 16-byte HMAC-SHA-256 tag with per-direction keys derived from the login (from the client key for a known name, never sent). A relay on the network path cannot add, change or repeat messages, and the keys of a new password travel masked. The first login of a name (and the first after a password reset) sends its keys in the open and is not protected. |
| A313 | own addition | multiplayer | open | Device keys: after a login the client registers an Ed25519 key of the device (`opensarac.key`, `DeviceKey = off` to disable; at most `MaxDeviceKeys` per account, removed with `--reset-password`). Later logins sign the exchange together with fresh X25519 values instead of the password proof; the session secret comes from X25519, so a relay learns nothing. An unknown key is answered with a password challenge. A key login does not prove that the server knows the account (protocol 56). |
| A314 | own addition | rendering | open | Other screen sizes (`--res`, `Resolution`): the 3D view is drawn at the chosen size with the vertical view of 640×480 (wider screens see more to the sides); cabin picture, displays, HUD and dialogs stay 640×480, scaled into the 4:3 middle. The window size and resolution options of the original apply at 640×480 only; the headlight mask keeps its 4:3 shape with its edges continued. |
| A315 | own addition | platform | open | Window and full screen: Alt+Enter everywhere; F outside the sea only when no text field takes input (a name with "f" switched the screen before). |
| A316 | own addition | options | open | The graphics options offer the other screen sizes as further lines of the list "screen resolution" after the original's three (default 854×480, 1280×720, 1600×900, 1920×1080, then "Window"; `Resolutions` in `opensarac.cfg` names others); the list keeps its three rows and gets the scroller of the key scheme list. A size switches at once, Cancel takes it back, Ok stores it as `Resolution`. The scene is drawn at the size in pixels; a window larger than the desktop is scaled down with its aspect. With another size the screen size bar and the resolution stages (Shift+F8) do nothing. |
| A317 | own addition | display | open | Beside the 4:3 picture without a 3D scene behind it (menus, city, departments, dialogs, also 640×480 in full screen or a wide window) the picture itself fills the sides: shrunk, blurred, darkened and enlarged to cover the whole screen. `Borders = black` in `opensarac.cfg` leaves the sides black. |
| A318 | own addition | cockpit | open | On screens wider than 4:3 the cabin picture goes on to the screen's edges: every row continues its outermost columns outwards, smoothed and darkening towards the edge; where the edge is a window the 3D view shows. The instruments stay in the 4:3 middle. |
| A319 | own addition | display | open | At other screen sizes the city screens render the city once at the screen's size; the dialog uses the same picture and building regions scaled to 640×480, the full-width picture shows behind it. |
| A320 | own addition | display | open | At every screen size the screens with the still of a SARAC over the sea floor (code name, main menu, options, credits, login, city choice) show a live scene at the screen's size instead: a SARAC hovering in front of a slope, gently moving. |
| A321 | own addition | multiplayer | open | A position report with the jump bit is taken even within 250 ms of the last accepted report when its position is out of reach without the jump; otherwise the answer to the report before the jump could clear the client's jump bit and the jump came back as an impossible move. |
| A322 | own addition | multiplayer | open | A foreign bleed (animal event kind 0) must name one of the animal model's points: the client drops one that does not and ends a bleed whose point no longer fits, instead of reading past the point list; the server refuses such an event. |
| A323 | own addition | server | open | A database write that fails (disk full, locked file) is counted, logged and done again: a state (a refinery, a player's record, cameras) every 5 s with the state of that moment until it succeeds, a booking (credits for an absent player, a money record, a score, the refinery bonus) exactly once and in order; at the stop a last try, what still fails is reported. |
