// OpenSARAC server core: connections, login, stations, time service. One Server = one game (game mode from
// the configuration), like one game of the original server. Driven by tick; no threads of its own.
// docs/server.md
#pragma once
#include <array>
#include <deque>
#include <functional>
#include <cstdint>
#include <map>
#include <set>
#include <unordered_map>
#include <string>
#include <vector>

#include "net/protocol.h"
#include "net/seal.h"
#include "net/transport.h"
#include "server/city_economy.h"
#include "server/score_table.h"
#include "server/config.h"
#include "server/db/database.h"
#include "server/game_data.h"
#include "server/combat.h"
#include "server/mines.h"
#include "server/ram_check.h"
#include "server/weapon_check.h"
#include "server/tower_check.h"
#include "server/crash_check.h"
#include "server/accounts.h"
#include "server/players.h"
#include "server/cameras.h"
#include "server/salvage.h"
#include "server/refinery_board.h"
#include "server/outposts.h"
#include "game/animals.h"
#include "game/lifesupport.h"
#include "game/move_rules.h"
#include "game/sensor_rules.h"
#include "server/animals.h"
#include "server/flood.h"
#include "server/terrain_changes.h"
#include "server/deposits.h"
#include "server/police.h"
#include "server/refinery_store.h"
#include "server/reports.h"
#include "server/transports.h"

namespace sarac::server {

class Server {
public:
  struct Session {
    net::ConnId conn = 0;
    int64_t connectedAt = 0;  // server ms
    bool loggedIn = false;
    std::string address;  // remote address for the limits (Event::reason of Connected)
    struct Login {        // A303: Hello accepted, the password exchange is running
      std::string name;
      bool newAccount = false;
      net::auth::Verifier verifier;  // known name: the record; new name: salt and iterations of the challenge
      net::auth::Key serverNonce{};
      int64_t sinceMs = 0;
      // A313: the name's device keys - offered in the challenge, with the server's X25519 value of this login
      std::vector<net::auth::PublicKey> keys;
      net::auth::Ephemeral eph;
      bool keyOffered = false, retried = false;
    };
    std::optional<Login> login;
    bool closing = false;  // rejected / leaving: further messages are ignored
    uint16_t station = 0;  // 1-based while logged in
    PlayerRecord player;
    // submarine state
    bool hasState = false;
    net::SubState state;        // last accepted report
    uint32_t stateVersion = 0;  // +1 per accepted report
    int64_t lastAcceptMs = 0;   // server time of the last accepted report
    int64_t salaryMs = 0;       // A249: time at sea not yet paid (stored as Players.SalaryTime, seconds)
    int64_t lastAnswerMs = 0;   // server time of the last Sightings answer
    int refused = 0;            // implausible reports (statistics, A208)
    struct Sent { uint32_t version = 0; int64_t atMs = 0; };
    std::unordered_map<uint16_t, Sent> sent;  // per other station: what was sent to this one
    // A215: the own stepInfo entries of this station (key type << 8 | id) as last reported - the end (0x0F)
    // is accepted only for such a weapon near that place or for an unreported one near the submarine
    struct WeaponSeen { std::array<int32_t, 3> pos{}; int maxSpeed = 0; int64_t atMs = 0; };
    std::unordered_map<uint16_t, WeaponSeen> weaponsSeen;
    std::set<uint32_t> weaponsShown;  // entries forwarded to this station (station << 16 | type << 8 | id)
    std::array<uint16_t, 6> chatChannels{};   // radio memories (station, original 0x16)
    std::unordered_map<uint32_t, uint32_t> minesKnown;  // mine id -> version sent to this station
    int64_t lastMineMs = -1000000;    // last accepted launch (cool-down)
    int64_t lastReportMs = -1000000;  // last accepted player report (A239)
    // A220: checks of the collision branch
    bool destroyed = false;  // destroyed (exit code >= 0x0E) until the next jump report: capsule allowed
    uint16_t ramLast = 0;    // Player seen from the server: last rammed station and time
    int64_t ramLastMs = -1000000;
    uint16_t dockAsked = 0;             // 0x1C sent to this station (Player_DockToPlayer), at dockAskedMs
    int64_t dockAskedMs = 0;
    int32_t dockAskedPos[3]{};  // the pose the asked one gets
    uint16_t dockedWith = 0;    // docked pair (Player == 2 / on both sides)
    int32_t dockPos[3]{};       // position when docked: a docked SARAC does not move
    // A221: the inventory is the server's (Players.CargoSpace1 / Account / SaracType)
    inv::Items items;
    // A258: the ship's parts (Players.CargoSpace2); unknown until the first report of an older record
    inv::Ship ship;
    bool shipKnown = false;
    // A259: what the server handed out since the last accepted cargo report (pickups, city purchases,
    // trades, salvage) - the only way an item may appear (inv::conserved)
    inv::Items granted;
    std::set<uint32_t> depositsKnown;    // deposits this client has (own losses / sent copies)
    int64_t carcassMinuteMs = -1000000;  // carcasses granted in the current minute (SalvageRules)
    bool jumpPaid = false;               // a paid teleporter's target (x, z) for the next jump report
    int32_t jumpTo[2]{};
    int carcassCount = 0;
    std::map<long long, std::array<int32_t, 3>> taken;  // spawn keys taken, until the SARAC is far away (respawn)
    int64_t lastShotMs = -1000000;    // last weapon / mine / kingpin launch seen (sonar artifact)
    bool started = false;             // first city chosen / start capital given
    int64_t combatRenewUntilMs = -1;  // combat respawn - renewed start equipment until then
    // A223: winch tow
    uint16_t towAsked = 0;                    // 0xA7 relayed from this station to that one, at towAskedMs
    int64_t towAskedMs = 0;
    uint16_t towing = 0;              // tow pair: this one tows that one ...
    bool towScored = false;           // the towing points (0x1B / 0x1C) of this tow were booked
    uint16_t towedBy = 0;             // ... is towed by that one
    int64_t towedSinceMs = 0;         // A278: server time the pair began (stale reports before it)
    uint16_t towEndedBy = 0;          // A278: the tower of a pair the server ended, at towEndedMs
    int64_t towEndedMs = 0;           // (reports from before the client learnt it may still name it)
    int64_t towReleaseMs = -1000000;  // last release: pause = 4000 ms
    // A251: control units launched (0x4F) and taken from the inventory, waiting for their arrival (0x51)
    struct BoxFlight { int refinery = 0, place = 0, level = 0, damage = 0; int64_t ms = 0; };
    // control boxes launched at an outpost platform (0x42 accepted), until they arrive (0x44)
    struct OutpostFlight { int outpost = 0, platform = 0, city = 0, damage = 0; int64_t ms = 0; };
    std::vector<OutpostFlight> outpostFlights;
    // observed police boats (station, here every city: bit (city - 1) * 8 + boat)
    uint32_t policeObserved = 0;
    int64_t policeHitShotMs = -1;  // the shot the last police hits were counted for ...
    int policeHitsOnShot = 0;      // ... and how many
    // the last terrain answer, weapon effect per kind (decoy / resonator / anti-artefact), docking flight
    int64_t terrainAskMs = -1000000, dockFlightMs = -1000000;
    int64_t effectMs[3] = {-1000000, -1000000, -1000000};
    int64_t citySaracsMs = -1000000;  // the last answer to 0x3D
    // A307: the gate the server chose in its last 0x3F (city selection id, world instance / gate) and the place after
    // undocking there (net coordinates); exitSel 0 = none
    int exitSel = 0, exitInst = -1, exitGate = -1;
    int32_t exitAt[3]{};
    std::map<int, int64_t> netted;     // schools reported in this player's net (0x2C) -> server time
    std::vector<int64_t> launcherShots;  // times of the accepted 0xAE within LauncherReloadMs
    int64_t outpostHitShotMs = -1;  // the shot the last outpost hits were counted for ...
    int outpostHitsOnShot = 0;      // ... and how many
    // A272: the outpost attack flags (Player + 4 c, FUN_0051bcfd) - bit c - 1 = an accepted hit (0x46)
    // on a box of city c; cleared outside the gun zone, in the capsule and by a jump (FUN_004c39f0 / FUN_00521e70)
    int outpostAttacked = 0;
    std::vector<BoxFlight> boxFlights;
    int64_t hitShotMs = -1;  // the launch the last refinery hits were counted for ...
    int hitsOnShot = 0;      // ... and how many (one per control unit place)
    int64_t lastPostMs = INT64_MIN;  // the last refinery mailbox line (MailboxSeconds, A255)
    int visiting = -1;               // refinery docked at as a customer (REFINERY, 0x79)
    // A279: the price table the client holds - the last 0x1F the server sent it (main.cpp: setEconomy with
    // every answer); the refinery's customer prices (vtable) come from it on the client
    EconomyTable prices;
    bool pricesSent = false;
    // A280: the mission list the client holds - built from the 0x72/0x74 the server sent it with the
    // client's own rule (FUN_0047f140: one entry per city + ware); the server prices its trades with this list
    std::vector<sarac::CityMission> missions;
    // A54: the city the station docked into (accepted CityEntered, the original server case 3:
    //); cleared by its next position report (the client reports only at sea). In a city the jammer has no
    // effect on the radio (DAT_005dbd44 != 0: FUN_0041cc80 / FUN_0041c740 / FUN_004e7180 skip DAT_00603b64)
    int inCity = 0;
    // A260: transport hits counted for the launch transportShotMs (HitsPerShot like the refinery hits)
    int64_t transportShotMs = -1;
    int transportHits = 0;
    // A261: refineries this SARAC hit (refinery, FUN_005128b0) -> server time of the last hit
    std::unordered_map<int, int64_t> attacked;
    // the last tower shots at this station (TowerFire) and whether one kill report (0x8D) was taken for them
    struct TowerShot { int refinery = 0; int64_t ms = 0; int damage = 0; };
    // A291: the server's flights of the tower torpedoes at this station, the tower hits it reported
    // (EnvHit; booked, not yet matched by a sure hit of a flight), the accepted ones (per shot at most one) and the
    // next cargo report's damage check
    std::vector<sarac::server::TowerShot> towerSims;
    struct EnvReport { int refinery = 0; int64_t ms = 0; int source = 1, amount = 0; };  // refinery = ref
    std::vector<EnvReport> envReports, envUsed;
    bool envCheckDue = false;
    // A292: collision damage the server proved (object 2, own ram 3, ground 4) waiting for the client's
    // EnvHit until dueMs; the last ground damage known (the client's cooldown); the last animal message
    struct EnvExpect { int source = 0, ref = 0, zone = 1, amount = 0; int64_t dueMs = 0; };
    std::vector<EnvExpect> envExpects;
    int64_t lastGroundMs = -1000000, animalMs = -1000000;
    // A293: the server's copies of the boats attacking him, their shots (boat, server time), the cities
    // he attacked (Player, bit c - 1), since when the server sees a boat's attack due (-1: not)
    std::vector<sarac::server::PoliceChase> policeChases;
    struct PoliceShotRec { int boat = 0; int64_t ms = 0; };
    std::vector<PoliceShotRec> policeShots, policeUsed;
    uint8_t policeAttacker = 0;
    std::array<int64_t, 32> policeDueMs = [] {
      std::array<int64_t, 32> dueMs{};
      dueMs.fill(-1);
      return dueMs;
    }();
    std::vector<TowerShot> towerShots;
    std::map<uint8_t, WeaponTrack> weaponTracks;  // the moving weapons by running number
    std::vector<int64_t> towerLaunches;           // type 1 entries started at a tower (one per TowerFire)
    int64_t towerKillMs = -1000000;
    int64_t destroyedMs = -1000000;  // the last accepted own destruction (Destroyed)
    // A285: oxygen and energy of the server's copy - the client's model (accumulators), the inputs of the
    // last report, its time (-1: not at sea), the time not yet booked on the copy, the copy's state
    LifeSupport life;
    LifeSupport::Input lifeIn;
    int64_t lifeMs = -1, lifePendingMs = 0;
    bool energyOut = false;
    // A287: the artifacts' used time - the last report it was counted to (-1: not at sea), the last save
    int64_t artMs = -1, artSavedMs = 0;
    bool artDirty = false;
    int destroyedCause = 0;
    // A281: the damage book - hits delivered to this station (HitsTaken::seq) not yet booked on the
    // server's copy of its ship / cargo; booked when a cargo report confirms them (hitsApplied) or after hitAckMs
    struct PendingHit {
      uint32_t seq = 0;
      uint16_t from = 0;
      DamageKind kind = DamageKind::Silent;
      int zone = 0, amount = 0;
      int64_t ms = 0;
    };
    std::vector<PendingHit> pendingHits;
    uint32_t hitSeq = 0;       // the last delivered seq
    int64_t killDueMs = -1;    // the booked damage destroyed the SARAC: Destroyed expected until then
    uint16_t killShooter = 0;  // the hit that did it
    bool lifeKill = false;     // due for lack of oxygen (lifeFlush)
    bool forcedDestroyed = false; // the server destroyed it (a late own Destroyed is not booked again)
    // A282: movement check - accepted reports within MoveWindowMs (net time), the ship's speeds (refreshed
    // every second from the server's copy), the run of reports with the centre inside an object, the last free state
    struct MovePoint { std::array<int32_t, 3> pos{}; int64_t t = 0; double reach = 0; std::array<int16_t, 3> vel{}; };
    std::deque<MovePoint> moveHist;
    int moveVmax = 0, moveVert = 0, moveClass = -1, moveFwd = 0, moveRev = 0;
    move::SpeedBound speedBound;  // A286: the reported throttles' speed bound (MovePoint::reach)
    bool throttleBad = false;     // ... the last report's throttle contradicted by its way
    Player limitsPlayer;          // the server's copy as a player (moveLimits, at most once a second)
    int64_t moveLimitsMs = -1000000;
    int insideRun = 0;
    bool hasFree = false;
    std::array<int32_t, 3> freePos{};
    int depthAcc = 0;             // pressure damage (FUN_004bf650) accumulated by the server, 6000 = one hit of 6
    std::string pendingName;  // a refinery name asked for (0x7C), until the answer
  };

  Server(Config cfg, db::Connection& db, net::Transport& transport);

  // Opens the game: schema migration, all players "not in game" (original UpdateAllPlayersNotInAGame), players
  // inactive longer than PlayerOfflineLifeDays removed (**assumption** A207: cleanup at start), listening.
  bool start(int64_t wallSeconds, std::string* err = nullptr);
  // Processes network events and timers. nowMs = monotonic server clock (also the network time sent to clients),
  // wallSeconds = Unix time for the database.
  void tick(int64_t nowMs, int64_t wallSeconds);
  // Saves and logs out every player (server shutdown).
  void stop(int64_t wallSeconds);

  int onlineCount() const;
  const net::TeamScores& teamCounters() const { return teams_; }
  int refusedHits() const { return refusedHits_; }
  int refusedDamage() const { return refusedDamage_; }    // cargo reports below the booked hit damage
  int refusedHitAcks() const { return refusedHitAcks_; }  // hits booked by the server (not confirmed in time)
  int forcedKills() const { return forcedKills_; }        // destructions the server enforced
  int refusedMoves() const { return refusedMoves_; }
  int refusedInside() const { return refusedInside_; }  // of refusedMoves: inside a static object (A292)
  int animalHits() const { return animalHits_; }                // animal collisions the server dealt
  int forcedAnimalHits() const { return forcedAnimalHits_; }    // ... the attacked client kept quiet about
  int refusedAnimalEnds() const { return refusedAnimalEnds_; }  // attack ends without a reason the server sees
  int depthHits() const { return depthHits_; }              // pressure damage the server dealt
  int refusedChat() const { return refusedChat_; }
  int refusedChatFlood() const { return refusedChatFlood_; }  // radio over the flood limit
  int refusedSpeed() const { return refusedSpeed_; }    // position reports over MaxSpeedCmPerS (A208)
  int futureReports() const { return futureReports_; }  // position reports more than FutureSlackMs ahead
  // A285: cargo reports with more oxygen / energy units than the server's model left (beyond / within
  // LifeSlackUnits), stations the server destroyed for lack of oxygen, state bits dropped for lack of energy
  int refusedLife() const { return refusedLife_; }
  int lifeSynced() const { return lifeSynced_; }  // ... within: the report takes the server's fills
  int lifeResent() const { return lifeResent_; }  // ... within, but the tanks moved: the server's copy goes back
  int oxygenKills() const { return oxygenKills_; }
  int energyBits() const { return energyBits_; }
  int correctedThrottle() const { return correctedThrottle_; }
  int artifactsRaised() const { return artifactsRaised_; }
  int correctedNoise() const { return correctedNoise_; }  // a reported noise other than the server's  // reports far behind the server's used time
  int artifactsExpired() const { return artifactsExpired_; }  // ... artifacts the server's time used up  // farther than the reported throttle allows
  size_t privateRooms() const { return rooms_.size(); }
  size_t tradeRooms() const { return tradeRooms_.size(); }
  int refusedPrivate() const { return refusedPrivate_; }
  int refusedReports() const { return refusedReports_; }
  int refusedTrade() const { return refusedTrade_; }  // trade messages refused (A243)
  int refusedPrices() const { return refusedPrices_; }  // city price requests refused (bad city)
  int refusedCityTrades() const { return refusedCityTrades_; }  // trades with a city refused (A247)
  int refusedSalary() const { return refusedSalary_; }          // salary requests beyond the time at sea (A249)
  int refusedScores() const { return refusedScores_; }          // points events the server does not take (A250)
  int refusedRefinery() const { return refusedRefinery_; }      // refinery messages refused (A251)
  const RefineryBoard& refineries() const { return refineries_; }
  const RefineryRules& refineryRules() const { return refRules_; }
  const ScoreTable& scoreTable() const { return scores_; }
  int cityTrades() const { return cityTrades_; }                // trades with a city applied to the stocks
  CityEconomy& cityEconomy() { return economy_; }       // CITIES (prices, stocks)
  const CityEconomy& cityEconomy() const { return economy_; }
  // A279: the client's price table (its last 0x1F, else the home city's) and its mission list (the 0x72 /
  // 0x74 of all cities) - refinery customer trades and the departments are priced with them like on the client
  EconomyTable clientPrices(const Session& session) const;
  const std::vector<sarac::CityMission>& clientMissions(const Session& session) const { return session.missions; }
  int tradesDone() const { return tradesDone_; }
  int reportsWritten() const { return reportsWritten_; }
  int refusedCameras() const { return refusedCameras_; }
  int refusedCredits() const { return refusedCredits_; }  // cargo reports with other credits (A258)
  int refusedItems() const { return refusedItems_; }      // cargo reports with items not handed out (A259)
  int beaconsDropped() const { return beaconsDropped_; }  // beacons of destroyed SARACs as deposits
  int beaconScores() const { return beaconScores_; }      // beacon sales booked (events 2 / 3 / 4)
  int towScores() const { return towScores_; }            // towing points booked (0x1B / 0x1C)
  int refineryScores() const { return refineryScores_; }  // refinery unit points booked (0xB..0xE)
  int refusedCityEntries() const { return refusedCityEntries_; }  // CityEntered refused (not at that city)
  int towedIntoCity() const { return towedIntoCity_; }  // towed ones taken into a city (0x01 code 3)
  int refusedJumps() const { return refusedJumps_; }    // jump reports without a known jump (A259)
  int refusedStarts() const { return refusedStarts_; }  // first reports away from the start gate (A307)
  int refusedPasswordChanges() const { return refusedPasswordChanges_; }  // malformed password changes (A310)
  int refusedUnsealed() const { return t_.refused(); }  // A312: messages without a valid seal of the session
  int passwordChanges() const { return passwordChanges_; }
  int keyLogins() const { return keyLogins_; }      // A313: logins with a device key
  int keysAdded() const { return keysAdded_; }      // device keys registered
  int refusedKeys() const { return refusedKeys_; }  // unknown or invalid device keys, keys over the limit
  // A307: pos is the exit place of the gate chosen for city sel (none chosen: of any gate of it), within JumpReachCm;
  // `to` gets the place to correct to
  bool atCityExit(const Session& session, int sel, const int32_t pos[3], int32_t to[3]) const;
  int refusedPasswords() const { return refusedPasswords_; }  // wrong password (A303)
  int refusedAuthLimit() const { return refusedAuthLimit_; }  // refused by a limit per address (A303)
  int refusedArena() const { return refusedArena_; }          // logins for another arena / game instance (A213)
  int refineryMineHits() const { return refineryMineHits_; }  // units / towers hit by a server mine (0xA0 / 0xA1)
  const MineField& mines() const { return mines_; }
  void setCheckJumps(bool on) { cfg_.checkJumps = on; }       // Config::checkJumps at run time
  void setCheckStartPlace(bool on) { cfg_.checkStartPlace = on; }
  int refusedPurchases() const { return refusedPurchases_; }  // dock / shipyard / teleporter / licence refused
  int purchases() const { return purchases_; }
  int refusedTransfers() const { return refusedTransfers_; }
  int refusedTransports() const { return refusedTransports_; }  // transport reports refused (A260)
  int transportsArrived() const { return transportsArrived_; }  // ships that reached their city and were paid
  int64_t transportRevenue() const { return transportRevenue_; }  // credits paid for them in total
  const TransportBoard& transports() const { return transports_; }
  size_t wrecks() const {  // transport containers still catchable (pools of kind 0)
    size_t count = 0;
    for (const auto& pool : deposits_.pools()) count += pool.kind == 0 ? 1 : 0;
    return count;
  }
  int towerShotsFired() const { return towerShotsFired_; }  // TowerFire sent (A261)
  int towerKills() const { return towerKills_; }            // 0x8D taken
  int refusedTowerKills() const { return refusedTowerKills_; }
  // A291: environment hits reported by the clients (booked / refused), the server's tower flights
  int envHitsBooked() const { return envHitsBooked_; }
  int refusedEnvHits() const { return refusedEnvHits_; }
  int towerSureHits() const { return towerSureHits_; }        // flights that hit for sure
  int towerHitsConfirmed() const { return towerHitsConfirmed_; }  // ... and the victim reported it
  int towerHitsForced() const { return towerHitsForced_; }    // ... not reported: delivered by the server
  int towerSimMisses() const { return towerSimMisses_; }
  int towerSimUnsure() const { return towerSimUnsure_; }
  // A292: collision damage proven by the server (object, ground, own ram), confirmed by the client's
  // report, delivered without one, reported below the proven amount
  int crashesProven() const { return crashesProven_; }
  int crashesConfirmed() const { return crashesConfirmed_; }
  int crashesForced() const { return crashesForced_; }
  int crashShortfalls() const { return crashShortfalls_; }
  // A293: police run by the server - shots, sure hits confirmed / delivered, attacks it started, stops
  // it refused
  int policeShotsFired() const { return policeShotsFired_; }
  int policeSureHits() const { return policeSureHits_; }
  int policeHitsConfirmed() const { return policeHitsConfirmed_; }
  int policeHitsForced() const { return policeHitsForced_; }
  int policeForcedStarts() const { return policeForcedStarts_; }
  int policeStopsRefused() const { return policeStopsRefused_; }
  int refusedNames() const { return refusedNames_; }            // 0x7C refused (not owner / name used / bad)
  int refusedUpgradePrices() const { return refusedUpgradePrices_; }
  int64_t bonusPaid() const { return bonusPaid_; }              // refinery bonus credited (0x25 kind 3)
  // A262: outposts
  const OutpostBoard& outposts() const { return outposts_; }
  OutpostBoard& outpostsMutable() { return outposts_; }  // tests
  const OutpostRules& outpostRules() const { return outpostRules_; }
  int refusedOutposts() const { return refusedOutposts_; }  // launches / sets / hits / requests refused
  int outpostMineHits() const { return outpostMineHits_; }  // boxes hit by a server mine (0xA2)
  // A263: police boats
  const PoliceBoard& police() const { return police_; }
  PoliceBoard& policeMutable() { return police_; }  // tests
  const PoliceRules& policeRules() const { return policeRules_; }
  int refusedPolice() const { return refusedPolice_; }  // requests / attacks / hits refused
  int policeKills() const { return policeKills_; }
  // A264: animals
  const AnimalBoard& animals() const { return animals_; }
  const AnimalRules& animalRules() const { return animalRules_; }
  int refusedAnimals() const { return refusedAnimals_; }  // asks / ends / kills / events refused
  // A265: seabed objects taken (for all), weapon effects, docking flights
  const TakenObjects& takenObjects() const { return taken_; }
  const TerrainRules& terrainRules() const { return terrainRules_; }
  int refusedTerrain() const { return refusedTerrain_; }  // area requests / effects / docking flights refused
  int refusedLauncherShots() const { return refusedLauncherShots_; }  // 0xAE refused
  const Deposits& deposits() const { return deposits_; }              // lost objects
  void saveTakenObjects();
  int correctedEscorts() const { return correctedEscorts_; }
  int correctedEscortPaths() const { return correctedEscortPaths_; }  // escort places beyond the movement  // escort entries of boats not attacking the reporter
  // tests: run the bonus calculation as if `days` days had passed since the last one
  void debugRefineryBonus(int64_t wallSeconds) { refineryBonusTick(wallSeconds, true); }
  // A323 (own): database writes that failed - counted, written to the log and done again later (retryWrites)
  int dbErrors() const { return dbErrors_; }
  size_t pendingWrites() const { return pendingStates_.size() + pendingBookings_.size(); }
  void setLog(std::function<void(const std::string&)> log) { log_ = std::move(log); }  // empty: no log
  void debugSaveRefinery(int refinery) { saveRefineryNow(refinery); }  // tests: the handlers' save of that refinery
  ReportStore& reports() { return reports_; }
  int droppedWeapons() const { return droppedWeapons_; }  // stepInfo entries outside the sight range (A215)
  int refusedWeapons() const { return refusedWeapons_; }
  // A289: entries dropped by the flight rules, by reason (WeaponVerdict 1 launch .. 5 range)
  int refusedWeaponFlights() const { return refusedWeaponFlights_; }
  // new entries without a matching launcher
  int weaponVerdicts(WeaponVerdict verdict) const { return weaponVerdicts_[size_t(verdict)]; }
  int refusedWeaponEnds() const { return refusedWeaponEnds_; }  // 0x0F for no such weapon / far from it
  int goneWeaponBlasts() const { return goneWeaponBlasts_; }  // torpedoes of a leaving player at the mines
  void debugOwnerGone(uint16_t st) {  // tests: the logout's weapon part (ownerGoneWeapons)
    if (const Session* session = station(st)) ownerGoneWeapons(*const_cast<Session*>(session), lastNowMs_);
  }
  const Session* station(uint16_t number) const;
  const Config& config() const { return cfg_; }
  MineField& mineField() { return mines_; }  // tests
  int refusedMines() const { return refusedMines_; }
  int refusedDocks() const { return refusedDocks_; }
  int correctedStates() const { return correctedStates_; }  // noise clamped / capsule bit removed (A220)
  int refusedCargo() const { return refusedCargo_; }      // inventory changes refused (A221)
  int refusedPickups() const { return refusedPickups_; }
  int refusedTows() const { return refusedTows_; }        // tow requests / answers / states refused (A223)
  bool earlyJump(const Session& session, const net::SubState& report) const;  // A321
  int moveLimit(const Session& session) const;  // cm/s of the move check: towing / towed at TowSpeedPercent
  const GameData& gameData() const { return game_; }

private:
  void onMessage(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs, int64_t wallSeconds);
  void login(Session& session, const std::vector<uint8_t>& data, int64_t nowMs);
  void authReply(Session& session, const std::vector<uint8_t>& data, int64_t nowMs);
  void sendChallenge(Session& session, Session::Login&& attempt);  // A303 / A313
  void onKeyAdd(Session& sender, const std::vector<uint8_t>& data);
  bool nameBusy(const std::string& name);
  void reject(Session& session, int reason, const std::string& text);
  void logout(Session& session, int64_t wallSeconds);
  void onSubState(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs);
  void onHits(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs);
  void onDockRequest(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs);
  void onDockAccept(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs);
  void onDockRelease(Session& sender, const std::vector<uint8_t>& data);
  void undockPair(Session& session);  // ends a docked pair: the partner gets 0xB8 from this one
  void onTowRequest(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs);
  void onTowAnswer(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs);
  void onTowRelease(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs);
  void leftCity(Session& session);
  void onCityEntered(Session& sender, const std::vector<uint8_t>& data);  // A276
  void endTow(Session& session);      // logout / destruction: the session's pairs end
  void onDestroyed(Session& sender, const std::vector<uint8_t>& data);
  void bookDestroyed(Session& session, const net::Destroyed& md);
  // A281: damage book
  void deliverHits(Session& target, uint16_t from, const std::vector<net::HitEntry>& entries, int64_t nowMs);
  bool bookHits(Session& session, uint32_t upTo, int64_t nowMs);
  // A285: life support of the server's copy
  void lifeReport(Session& session, net::SubState& state, bool fromCity, int64_t nowMs);
  void lifeFlush(Session& session, int64_t nowMs);
  bool throttleSuspect(Session& session, const net::SubState& report, int64_t nowMs);
  std::vector<RamTrace> ramTraces(const Session& session) const;
  // A289: the flights of the weapon entries (server/weapon_check.h)
  WeaponLimits weaponLimits(const Session& session, WeaponType type, bool tower) const;
  // the kept reports (moveHist) for the ram check
  void weaponFlights(Session& session, net::SubState& report, int64_t nowMs);
  void artifactTick(Session& session, const net::SubState& state, bool fromCity, int64_t nowMs);
  void noiseCheck(Session& session, net::SubState& state, int64_t nowMs);
  void moveLimits(Session& session, int cls, int64_t nowMs);
  int lifeCheck(Session& session, inv::Items& items, inv::Ship& ship, bool hasShip, int64_t nowMs);
  void hitTick(int64_t nowMs);
  // A283: the chases the server follows (one per attacking animal, the shared chase code against the
  // attacked station's reports); positions relative to the start (ref, wrapped world)
  struct AnimalChase {
    int animal = 0;
    uint16_t station = 0;
    Animal an;
    int32_t ref[3]{}, askY = 0;
    int64_t startMs = 0, simMs = 0, contactMs = -1;
    bool started = false;  // the attacked client reported the start of its chase (kind 5)
  };
  // A283: referee of the animal collisions
  bool chaseStartOk(const Session& asker, int animal, const int32_t pos[3]) const;
  void startChase(const Session& asker, int animal, const int32_t pos[3], const int16_t dir[3], int64_t nowMs);
  bool chaseContact(const AnimalChase& chase, const Session& victim, int* face) const;  // the centre in the animal box
  void chaseHit(AnimalChase& chase, Session& victim, bool forced, int64_t nowMs);
  bool chaseEndOk(const AnimalChase& chase, const Session& victim, int64_t nowMs) const;
  void animalTick(int64_t nowMs);
  // A282: 0 = plausible, else the reason (1 too fast, 2 below ground / above the surface, 3 inside an object)
  int moveVerdict(Session& session, const net::SubState& report, int64_t nowMs);
  void moveAccepted(Session& session, const net::SubState& before, bool hadState, const net::SubState& after,
                    int64_t nowMs);
  void onCargoState(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs);
  void onPickup(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs);
  void sendCargo(Session& session);
  net::CityInfo cityInfo();  // original 0x0E: online / members per city
  void saveCargo(Session& session);
  void grant(Session& session, const inv::Item& item);  // a grant, saved at once (CargoSpace3)
  void onWeaponEnded(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs);
  void ownerGoneWeapons(Session& session, int64_t nowMs);  // 0x01 FUN_004a33c0 - his torpedo copies explode
  void onMineLay(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs);
  void mineTick(int64_t nowMs, int64_t wallSeconds);
  // a unit / tower of the refinery at the place takes damage (0x53 / 0x59 / mine blast): owner loss, alarm, stored
  void applyRefineryDamage(int refinery, int place, int damage, int64_t nowMs, int64_t wallSeconds,
                           Session* shooter = nullptr);
  int refineryMineHits_ = 0;
  void sendMines(Session& session);
  void sendToAll(const std::vector<uint8_t>& bytes);
  void sendScores(Session& session);  // best list (original 0x23)
  void onChatSay(Session& sender, const std::vector<uint8_t>& data);   // radio (original 0x08)
  void onChatFind(Session& sender, const std::vector<uint8_t>& data);  // agent search (original 0xB3)
  void onChatPrivate(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs);  // private chat (original 0x17)
  void onChatChannel(Session& sender, const std::vector<uint8_t>& data);  // channel memory (original 0x16)
  bool inRoom(uint16_t room, uint16_t station) const;
  bool chatJammed(const Session& session) const;      // A241: DAT_00603b64 from the reports
  bool hasDescrambler(const Session& session) const;  // A241: 0x3C from the server's inventory
  static constexpr int64_t kJamFreshMs = 4000;  // a report older than this does not jam (RemoteSubs drops it then)
  // own (anti-manipulation, A238): invitations the server forwarded (kind 3); an accept (kind 0) or refusal (kind 2)
  // needs one from the receiver to the sender, at most kInviteMs old
  struct Invite { uint16_t from = 0, to = 0, room = 0; int64_t atMs = 0; };
  std::vector<Invite> invites_;
  // **assumption** A278: a report up to this much (clock sync error) after the start of a tow pair may still be from
  // before the acceptance
  static constexpr int64_t kInviteMs = 15000;  // client timer 10 s (FUN_0041efd0) + delivery
  bool takeInvite(uint16_t from, uint16_t to, uint16_t room, int64_t nowMs);
  int refusedPrivate_ = 0;
  // "Melde Spieler" (original 0x93 / 0x94, written by
  // the original server). Own (anti-manipulation, A239): the server keeps the radio messages it relayed
  // (kHistoryMs, kHistoryMax) and checks the quoted lines against them
  struct Said { uint16_t station = 0; std::string name; uint16_t channel = 0; std::string text; int64_t atMs = 0; };
  std::deque<Said> said_;
  int64_t lastNowMs_ = 0;  // server time of the message being handled
  int64_t tickNowMs_ = 0;  // server time of the last tick (the clock at a stop)
  int64_t lastWallS_ = 0;  // Unix time of the message being handled
  static constexpr int64_t kHistoryMs = 15 * 60 * 1000;  // client keeps 300 s (FUN_0041ca70)
  static constexpr size_t kHistoryMax = 4000;
  static constexpr int64_t kReportGapMs = 10000;  // own: one report per 10 s and reporter
  void onReportPlayer(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs, int64_t wallSeconds);
  void onTrade(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs);  // A243
  struct PendingTrade { uint16_t from = 0, to = 0; bool credits = false; int amount = 0; inv::Item item; int64_t ms = 0; };
  std::vector<PendingTrade> trades_;
  static constexpr int64_t kTradeAnswerMs = 12000;  // the sender's timeout (FUN_004ed820 0x2EE1)
  int refusedTrade_ = 0, tradesDone_ = 0, refusedPrices_ = 0, refusedCityTrades_ = 0, cityTrades_ = 0;
  CityEconomy economy_;
  ScoreTable scores_;  // the original server (config scoretbl.cfg)
  int refusedSalary_ = 0, refusedScores_ = 0;
  // the original server: points of an event for s, rank anew, 0x91 to s, player info on a rank / city change
  void addScore(Session& session, int event, int index, bool expel);
  void killScores(Session& victim, Session* shooter);  // the events of a destruction, by the server (A250)
  uint64_t economySaved_ = 0;
  int64_t nextEconomySaveMs_ = -1;
  void saveEconomy();
  // the economy's mission messages (0x72 / 0x74) to all players of a full game (the original server)
  void sendMissionEvents();
  void sendMissions(Session& session);  // the original server: every running mission to one player
  void onCityPrices(Session& sender, const std::vector<uint8_t>& data);
  void onCityTrade(Session& sender, const std::vector<uint8_t>& data);
  void onSalary(Session& sender, const std::vector<uint8_t>& data);
  void onScoreEvent(Session& sender, const std::vector<uint8_t>& data);
  void sendOfflineMoney(Session& session);
  // refineries (the original server) - owner and control units
  RefineryRules refRules_;
  CameraRules camRules_;
  SalvageRules salvage_;  // lost objects / carcasses (A259)
  int refusedItems_ = 0;  // cargo reports with items the server did not hand out
  int beaconsDropped_ = 0, beaconScores_ = 0, towScores_ = 0;  // A275
  int refineryScores_ = 0, refusedCityEntries_ = 0, towedIntoCity_ = 0;  // A276
  int refusedJumps_ = 0, refusedStarts_ = 0, refusedPasswordChanges_ = 0, passwordChanges_ = 0;
  int keyLogins_ = 0, keysAdded_ = 0, refusedKeys_ = 0;  // A313
  uint32_t exitDraw_ = 0;  // the gate draw (A307): seeded from the clock at the start
  int refusedArena_ = 0;
  bool jumpAllowed(Session& session, const net::SubState& to);
  bool startPlaceOk(Session& session, const net::SubState& report, int32_t to[3]) const;
  bool nearCityAt(const int32_t pos[3], int city) const;
  void noteLost(Session& session, const inv::Items& known, const inv::Ship& knownShip, const inv::Items& incoming,
                const inv::Ship& incomingShip, int64_t nowMs);
  int refusedCameras_ = 0;
  int refusedCredits_ = 0, refusedPurchases_ = 0, purchases_ = 0, refusedTransfers_ = 0;
  RefineryBoard refineries_;
  int refusedRefinery_ = 0;
  void onRefineryBox(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs, int64_t wallSeconds);
  void onRefineryDamage(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs, int64_t wallSeconds);
  void onRefineryAccount(Session& sender, const std::vector<uint8_t>& data, int64_t wallSeconds);  // 0x5B
  void onRefineryRepair(Session& sender, const std::vector<uint8_t>& data, int64_t wallSeconds);   // 0x64 / 0x66
  void refineryAlarm(int refinery, int64_t nowMs);  // 0x8E
  void onRefineryOwnerAction(Session& sender, const std::vector<uint8_t>& data, int64_t wallSeconds);  // 0x80 / 0x7D
  void onRefineryPost(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs, int64_t wallSeconds);  // 0x61
  void onRefineryMailbox(Session& sender, const std::vector<uint8_t>& data);  // 0x62
  void onRefineryReport(Session& sender, const std::vector<uint8_t>& data, int64_t wallSeconds);  // 0x97 / 0x96
  void sendMailbox(Session& session, int refinery);  // 0x63
  // stock and customers
  void onRefineryVisit(Session& sender, const std::vector<uint8_t>& data);                       // 0x79
  void onRefineryRegulators(Session& sender, const std::vector<uint8_t>& data);                  // 0x5D
  void onRefineryGoods(Session& sender, const std::vector<uint8_t>& data, int64_t wallSeconds);  // 0x77 / 0x76
  void onRefineryStock(Session& sender, const std::vector<uint8_t>& data);                       // 0x4C
  void sendStock(Session& session, int refinery);  // 0x4D
  void sendSellInfo(int refinery);                 // 0x5E to the visitors
  net::Deposit depositMessage(const Deposits::Entry& entry, uint8_t kind) const;  // 0x18 +1 with a beacon's data
  // the factory
  void onRefineryQueue(Session& sender, const std::vector<uint8_t>& data);   // 0x82
  void onUpgradeLicence(Session& sender, const std::vector<uint8_t>& data);  // 0x88
  void onCamera(Session& sender, const std::vector<uint8_t>& data, int64_t wallSeconds);  // 0x9C / 0x9D
  void onPurchase(Session& sender, const std::vector<uint8_t>& data);                     // own
  void onMoneyTransfer(Session& sender, const std::vector<uint8_t>& data, int64_t wallSeconds);  // 0x25 kind 1 / 0x24
  bool nearCity(const Session& session, int city) const;  // the last report inside the city's area + kCityReach
  bool repairArtifact(const inv::Items& items) const;  // REPAIR_ARTIFACT in the cargo
  // A275: combat cargo - a fresh combat agent of a class (newAgent + FUN_004169f0(1)) and the start
  // equipment renewed on the server's copy (arena respawn FUN_00532b90)
  void combatFresh(int shipClass, inv::Items& items, inv::Ship& ship) const;
  void combatRenewed(const Session& session, inv::Items& items, inv::Ship& ship) const;
  void onCombatCargo(Session& sender, const net::CargoState& cargoState, inv::Items items, inv::Ship ship, bool fixed,
                     int64_t nowMs);
  // A275: city a's war flag against city b (CITY, economy_), a 1..6, b 1..6
  bool cityWar(int cityA, int cityB) const;
  int beaconItem() const;  // catalog id of the BEACON (FUN_005596c0), -1 = none
  // FUN_004be760(1): the beacon of a destroyed SARAC as a deposit for everybody (points, home | expulsion bits << 8)
  void dropBeacon(Session& session);
  // FUN_004f1320: the points of a sold beacon from the server's copy of it (event 4 / 3 / 2, rank of its points)
  void beaconSold(Session& session, const inv::Item& beacon, int city);
  bool shipPartsOk(const Session& session, const inv::Items& items, const inv::Ship& ship) const;
  // transport ships (the original server, A260)
  TransportRules transRules_;
  TransportBoard transports_;
  uint64_t transportsSaved_ = 0;
  int refusedTransports_ = 0, transportsArrived_ = 0;
  int64_t transportRevenue_ = 0;
  // the cargo of a destroyed ship, dropped by the client of the destroyer as WreckItem containers (FUN_00510aa0)
  // (stored as Deposits pools of kind 0 since A271)
  void onTransportReport(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs, int64_t wallSeconds);
  // the original server: false = nothing started (no stock, no money); asker gets the 0x6E (may be null)
  bool startTransport(Session* asker, int refinery, int city, bool automatic, int64_t wallSeconds);
  void autoTransport(int refinery, Session* asker, int64_t wallSeconds);  // the automatic transport above AutoAmount
  net::TransportInfo transportInfo(const ShipTransport& ship, TransportInfoKind kind, uint32_t receiver,
                                   int64_t wallSeconds) const;
  void sendTransports(Session& session, int64_t wallSeconds);           // 0x69: every ship to one player
  void sendTransportsToAll(const ShipTransport& ship, TransportInfoKind kind, int64_t wallSeconds);
  void transportArrived(uint16_t id, int64_t wallSeconds);                        // the original server + removed
  void transportDestroyed(Session& destroyer, uint16_t id, int64_t wallSeconds);  // 0x6C / 0x78, wreck, points
  void transportTick(int64_t wallSeconds);
  int32_t transportEstimateMs(int refinery, int city) const;
  int64_t routeDistance(int refinery, int city, const int32_t pos[3]) const;
  void saveTransportList();
  bool autoProduce(int refinery);  // the original server when is set; true = something made
  // A261: torpedo towers fire (decided by the server), tower kills, names, upgrade prices, bonus, 0x71
  void towerTick(int64_t nowMs);
  bool towerHostile(int refinery, const Session& target, int64_t nowMs) const;  // FUN_00517690 for the server
  std::unordered_map<uint64_t, int64_t> towerLastShot_;              // (r, place) -> server ms of the last shot
  int64_t nextTowerTickMs_ = 0;
  int envHitsBooked_ = 0, refusedEnvHits_ = 0, towerSureHits_ = 0, towerHitsConfirmed_ = 0, towerHitsForced_ = 0;
  int towerSimMisses_ = 0, towerSimUnsure_ = 0;
  int crashesProven_ = 0, crashesConfirmed_ = 0, crashesForced_ = 0, crashShortfalls_ = 0;
  int policeShotsFired_ = 0, policeSureHits_ = 0, policeHitsConfirmed_ = 0, policeHitsForced_ = 0;
  int policeForcedStarts_ = 0, policeStopsRefused_ = 0;
  mutable std::vector<PoliceBoat> policeGeo_;  // the 32 boats of the game data (loaded on first use)
  int towerShotsFired_ = 0, towerKills_ = 0, refusedTowerKills_ = 0, refusedNames_ = 0, refusedUpgradePrices_ = 0;
  void onTowerKill(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs);
  void onEnvHit(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs);
  void towerFlights(Session& session, int64_t nowMs);
  void towerHitTick(Session& session, int64_t nowMs);
  // damage the client dealt itself
  void bookOwnDamage(Session& session, int amount, int zone, DamageKind kind, int64_t nowMs);
  void crashCheck(Session& session, const net::SubState& before, const net::SubState& after, int64_t nowMs);
  void expectEnv(Session& session, int source, int ref, int zone, int amount, int64_t nowMs);
  void envTick(Session& session, int64_t nowMs);
  void policeTick(Session& session, int64_t nowMs);              // chases, shots, forced starts
  bool policeAggroSure(const Session& session, int boat) const;  // the client's attack rule, surely met
  const PoliceBoat* policeGeo(int boat) const;                   // the world's boat (geometry)
  void startChase(Session& session, int boat, const int32_t pos[3], const int16_t dir[3]);
  TowerTolerance towerTolerance() const {
    return {cfg_.towerHitMarginCm, cfg_.towerLaunchLagMs, cfg_.towerLaunchWindowMs, cfg_.towerLaunchStepMs,
            cfg_.towerOthersCm, cfg_.towerTraceGapMs};
  }
  void onRefineryName(Session& sender, const std::vector<uint8_t>& data, int64_t wallSeconds);
  void onRefineryUpgradePrices(Session& sender, const std::vector<uint8_t>& data);
  void sendUpgradePrices(int refinery);  // 0x83 to the customers of the refinery
  std::vector<RefineryBonusRow> bonus_;
  int64_t bonusPaid_ = 0;
  void refineryBonusTick(int64_t wallSeconds, bool force = false);
  // A323: every database write goes through store(). `what` names the write in the log and, for LatestState, is its
  // key: the write is done again until it succeeds, a later write of the same key replaces it, and the write reads the
  // state it stores when it runs (never an old copy). A Booking (credits, a money record, a score) is done again
  // exactly once, in order. NoRetry: only counted and logged (writes that run again by themselves, reads).
  enum class Retry { NoRetry, LatestState, Booking };
  bool store(const std::string& what, Retry retry, const std::function<void()>& write);
  void retryWrites(int64_t nowMs, bool force = false);  // every kRetryMs, and at the stop
  void saveRefineryNow(int refinery);        // the refinery with its places, stock and towers
  void savePlayerNow(uint32_t playerIndex);  // the record of an online player (from his session)
  static constexpr int64_t kRetryMs = 5000;
  int dbErrors_ = 0;
  int64_t nextRetryMs_ = 0;
  std::map<std::string, std::function<void()>> pendingStates_;
  std::vector<std::pair<std::string, std::function<void()>>> pendingBookings_;
  std::function<void(const std::string&)> log_;
  // the original server at the start information
  void sendLoginBonus(Session& session, int64_t wallSeconds);
  int64_t centreDistance(int refinery, const int32_t pos[3]) const;
  // A263: police boats (as in the original server)
  PoliceRules policeRules_;
  PoliceBoard police_;
  uint64_t policeSaved_ = 0;
  int refusedPolice_ = 0, policeKills_ = 0, correctedEscorts_ = 0, correctedEscortPaths_ = 0;
  struct Blast { uint32_t id = 0; int32_t pos[3]{}; int damage = 0; int64_t ms = 0; };
  std::vector<Blast> blasts_;  // the server's mine blasts of the last BlastSeconds (0x98 checks)
  void onPoliceRequest(Session& sender, const std::vector<uint8_t>& data);                // 0x27 / 0x9A
  void onPoliceState(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs);   // 0x29 / 0x2A
  void onPoliceLeave(Session& sender, const std::vector<uint8_t>& data);                  // 0x2B
  void onPoliceDamage(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs);  // 0x39 / 0x98
  net::PoliceBoatState policeState(int city, int boat, uint8_t kind) const;
  // the original server: to the observers of the boat (with the sender when `withSender`), each first
  // gets the attacked player's state if it does not know him (the original: his step info)
  void sendToObservers(int city, int boat, const std::vector<uint8_t>& msg, const Session* sender, bool withSender);
  void sendStateOf(Session& to, uint16_t st, int64_t nowMs);  // the original server: one player's state
  bool policeNear(const int32_t pos[3], int city) const;  // within Reach of the city's area
  void freePolice(Session& session, int64_t nowMs);              // the original server + the escorts' last position
  void filterEscorts(Session& session, net::SubState& state, int64_t nowMs);  // only boats attacking the reporter
  void savePoliceBoats();
  // A264: animals (as in the original server)
  AnimalRules animalRules_;
  AnimalBoard animals_;
  uint64_t animalsSaved_ = 0;
  int refusedAnimals_ = 0;
  void onAnimalAttack(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs);  // 0x12 / 0x14 / 0x95
  void onAnimalKilled(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs);  // 0x13
  void onAnimalEvent(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs);   // 0x35 / 0x2C / 0xBB
  void onAnimalSquare(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs);  // 0x37 -> 0x38
  bool animalNear(const int32_t pos[3], int id) const;  // the reporter within Reach of the animal's centre
  void saveAnimalBoard(int64_t nowMs);
  // A265: TERRAIN facet change array (here: taken spawn keys), 0x81 / 0x8A / 0xB0, 0x21
  TerrainRules terrainRules_;
  TakenObjects taken_;
  uint64_t takenSaved_ = 0;
  int64_t takenSavedMs_ = 0;
  int refusedTerrain_ = 0;
  int refusedLauncherShots_ = 0;
  // A267: objects lost by players for everybody (0x18 +1), saved every 60 s and at the stop
  Deposits deposits_;
  uint64_t depositsSaved_ = 0;
  int64_t depositsSavedMs_ = 0, depositsExpiredS_ = 0;
  void saveDepositsNow();
  void sendDeposit(const Deposits::Entry& entry, uint8_t kind, const Session* skip);  // to the stations within sight
  void sendDepositsNear(Session& session, const int32_t pos[3]);  // the ones s does not have yet
  int64_t restoreSeconds(int itemId) const;  // the original server * 1024 s (0 = never)
  void onTerrainCells(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs, int64_t wallSeconds);  // 0x36
  void onWeaponEffect(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs);  // 0x81 / 0x8A / 0xB0
  void onDockFlight(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs);    // 0x21
  void onCitySaracs(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs);    // 0x3D
  void onLauncherShot(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs);  // 0xAE
  // A262: outposts (the original server)
  OutpostRules outpostRules_;
  OutpostBoard outposts_;
  int refusedOutposts_ = 0, outpostMineHits_ = 0;
  void onOutpostInfo(Session& sender, const std::vector<uint8_t>& data);                // 0x40 -> 0x41
  void onOutpostBox(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs);  // 0x42 / 0x44
  void onOutpostDamage(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs);  // 0x46
  net::OutpostInfo outpostInfo(int outpost) const;
  void sendOutposts(Session& session);  // the original server: 0x41 per outpost, the running missions 0x73
  void sendOutpostMissions(Session& session);
  // AddBoxDamage / AddBoxMineDamage: damage, the box lost (income of an offline setter to his account, cease-fire
  // between home and the lost owner, owner 0), alarm 0x8F, 0x70 to all, points for the destroyer, missions, saved
  void applyOutpostDamage(int outpost, int platform, int damage, Session* shooter, int64_t nowMs);
  int outpostGunBits(Session& session, const net::SubState& state);  // FUN_004c39f0 for the server, bit c - 1 = city c
  void outpostMissions(int outpost);         // the original server: 0x73 / 0x75 to all
  void outpostPlayerChanged(Session& session);  // the original server: the box records of the player, 0x7B to all
  bool setWar(int cityA, int cityB, bool war);    // the original server (main cities only) + 0x26 to all
  // |dx| + |dz| to the platform (wrapping)
  int64_t outpostDistance(int outpost, int platform, const int32_t pos[3]) const;
  // the last report within TradeReach of the outpost's area
  bool nearOutpost(const Session& session, int outpost) const;
  void saveOutpost(int outpost);
  int repairRate(const std::string& keyword) const;  // loose number 0 of the device (REFINERY_BOX_n / WEAPON_TORPEDO_TOWER)
  std::vector<int64_t> refineryAlarmMs_;  // REFINERY: last alarm per refinery
  net::RefineryState refineryState(int refinery, uint32_t player, int64_t wallSeconds) const;
  void sendRefineries(Session& session, int64_t wallSeconds);  // every refinery to one player (at login)
  void refineryChanged(int refinery, int64_t wallSeconds);       // stored, then to every player of the full game
  int64_t placeDistance(int refinery, int place, const int32_t pos[3]) const;  // |dx| + |dz| (wrapping)
  // war by supremacy (the original server): the players of `city` own at least half of the
  // active refineries and more than 3 -> war (claimed) / cease-fire (lost, A203) with the other three main cities;
  // 0x26 to all. `active` = the original server at that moment
  void supremacy(int city, int active, bool war);
  void countCityPlayers();  // CITY = logged-in players of the city
  net::WarFlags warFlags() const;  // 0x26 from the cities' flags..
  ReportStore reports_{""};
  int refusedReports_ = 0, reportsWritten_ = 0;
  // the original server / kind 5: the station out of its room
  void leaveRoom(Session& session, uint16_t roomId);
  void onTradeRoom(Session& sender, const net::ChatPrivate& msg);  // 0x17 kinds 6 / 7 (A242)
  uint16_t tradeRoomOf(uint16_t station) const;
  void closeTradeRoom(uint16_t id, uint16_t leaver);
  std::set<uint16_t> tradeRooms_;                      // rooms_ of docked pairs (memory 5)
  Session* sessionAt(uint16_t station);
  // private chat rooms: id and up to eight stations; ids from 1001 like the original server
  std::map<uint16_t, std::array<uint16_t, 8>> rooms_;
  int lastRoom_ = -1;
  static constexpr int kRoomSize = 8;  // local_3F0: 8 in the full game (2 in a lobby game)
  int refusedChat_ = 0, refusedChatFlood_ = 0, refusedSpeed_ = 0, futureReports_ = 0;
  int correctedThrottle_ = 0, correctedNoise_ = 0, artifactsRaised_ = 0, artifactsExpired_ = 0;
  int refusedLife_ = 0, lifeSynced_ = 0, lifeResent_ = 0, oxygenKills_ = 0, energyBits_ = 0;
  // A284: the radio flood buckets by player name (a new login does not refill them)
  std::unordered_map<std::string, TokenBucket> chatBuckets_;
  bool chatAllowed(const Session& session);
  net::TeamScores teamScores() const;  // counters + members (logged-in players per team)

  Config cfg_;
  db::Connection& db_;
  net::SealedTransport t_;  // A312: sealed after the login
  PlayerStore players_;
  AccountStore accounts_;
  AddressLimit authFailures_, newAccounts_;
  int refusedPasswords_ = 0, refusedAuthLimit_ = 0;  // A303
  std::map<net::ConnId, Session> sessions_;
  std::vector<net::ConnId> stations_;  // station - 1 -> connection (0 = free)
  std::vector<net::ConnId> dropQueue_;
  net::TeamScores teams_;       // losses / kills / crashes per team since the start (members counted on sending)
  int64_t nextTeamScoresMs_ = -1;
  int refusedHits_ = 0;
  int refusedDamage_ = 0, refusedHitAcks_ = 0, forcedKills_ = 0, refusedMoves_ = 0, refusedInside_ = 0, depthHits_ = 0;
  int animalHits_ = 0, forcedAnimalHits_ = 0, refusedAnimalEnds_ = 0;
  std::vector<AnimalChase> chases_;
  int droppedWeapons_ = 0;
  int refusedWeapons_ = 0;
  int refusedWeaponFlights_ = 0;
  std::array<int, 6> weaponVerdicts_{};
  int refusedWeaponEnds_ = 0;
  int goneWeaponBlasts_ = 0;
  MineField mines_;
  int64_t mineClockMs_ = -1;
  int refusedMines_ = 0;
  int refusedDocks_ = 0;
  int correctedStates_ = 0;
  int refusedCargo_ = 0;
  int refusedPickups_ = 0;
  int refusedTows_ = 0;
  GameData game_;
  Session* sessionOf(uint16_t st);
  uint64_t minesSaved_ = 0;    // MineField::changes at the last save
  int64_t nextMineSaveMs_ = -1;
  void saveMines();
};

}  // namespace sarac::server
