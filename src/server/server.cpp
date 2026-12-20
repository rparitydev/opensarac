#include "opensarac_version.h"
#include "game/animal_chase.h"
#include "game/ram_sim.h"
#include "server/server.h"

#include "game/move_rules.h"
#include "game/police.h"
#include "game/weapons.h"

#include "game/cargo.h"
#include "game/radio.h"
#include "game/drydock.h"
#include "game/refinery_ui.h"
#include "game/teleport.h"

#include <algorithm>
#include <functional>
#include <limits>
#include <cmath>

#include "net/game_bridge.h"
#include "net/protocol.h"
#include "server/ram_check.h"
#include "server/db/schema.h"
#include "server/economy_store.h"
#include "server/mine_store.h"
#include "server/refinery_store.h"
#include "server/visibility.h"

namespace sarac::server {

namespace {
constexpr int64_t kSalaryGapMs = 5000;  // own (A249): longest gap between two reports counted for the salary
// A215, own plausibility margins for the end of a weapon (0x0F): the client's report interval grows by 20 ms
// up to 1000 ms (Net_SendStatus); a weapon's last report is kept a minute (any flight ends earlier: range <= 50000 cm at
// >= 3000 cm/s, the net about 15 s); 3000 cm slack like the mine launch; at most so many relayed entries per receiver
constexpr int64_t kStatusGapMs = 1000;
constexpr int64_t kWeaponSeenMs = 60000;
constexpr int64_t kWeaponEndSlack = 3000;
// A215: a leaving player's torpedo copy flies on at the receivers at most so long after his last report
// (they drop a silent station after 4000 ms, Client::pruneOthers / RemoteSubs::kDropMs, and its copies explode)
constexpr int64_t kWeaponLeftMs = 4000;
constexpr size_t kMaxWeaponsShown = 4096;
}  // namespace

using namespace sarac::net;

Server::Server(Config cfg, db::Connection& db, Transport& transport)
    : cfg_(std::move(cfg)), db_(db), t_(transport), players_(db), accounts_(db) {
  reports_ = ReportStore(cfg_.reportDir);  // declared before cfg_: set here
  stations_.assign(static_cast<size_t>(cfg_.playerLimit()), 0);
}

// the original server: city, CityFlags & 0x3F, BeaconFlags
static PlayerInfo playerInfo(const Server::Session& s) {
  return {s.station, static_cast<uint8_t>(s.player.city), static_cast<uint8_t>(s.player.cityFlags & 0x3F),
          static_cast<uint8_t>(s.player.beaconFlags & 0xFF), s.player.name, static_cast<uint8_t>(s.player.rank)};
}

bool Server::start(int64_t wallSeconds, std::string* err) {
  try {
    db::migrate(db_);
    players_.markAllNotInGame();
    if (cfg_.playerOfflineLifeDays > 0) {
      players_.removeInactive(wallSeconds - static_cast<int64_t>(cfg_.playerOfflineLifeDays) * 86400);
      accounts_.removeOrphans();
    }
  } catch (const db::Error& e) {
    if (err) *err = std::string("database: ") + e.what();
    return false;
  }
  // the server works only with the original game data (terrain, ship classes and models, catalog) - every
  // check of the client's rules needs them; without GameDir it does not start
  if (cfg_.gameDir.empty()) {
    if (err) *err = "game data: GameDir not set";
    return false;
  }
  std::string e;
  if (!game_.load(cfg_.gameDir, cfg_.gameMode == kTeamCombat || cfg_.gameMode == kFreeForAll, &e)) {
    if (err) *err = "game data: " + e;
    return false;
  }
  if (!mines_.load(cfg_.gameDir, &e)) {
    if (err) *err = "game data: " + e;
    return false;
  }
  // city prices from the economy files; the stored state of the last run (stocks, prices, war flags, time of
  // the last calculation) continues, else the start state is stored at once
  if (!economy_.load(cfg_.economyDir, &e)) {
    if (err) *err = "economy: " + e;
    return false;
  }
  if (!scores_.load(cfg_.economyDir, &e)) {  // the original server
    if (err) *err = "economy: " + e;
    return false;
  }
  if (!refRules_.load(cfg_.economyDir, &e)) {  // the original server
    if (err) *err = "economy: " + e;
    return false;
  }
  if (!camRules_.load(cfg_.economyDir, &e)) {  // remote cameras (own rules, A257)
    if (err) *err = "economy: " + e;
    return false;
  }
  if (!salvage_.load(cfg_.economyDir, &e)) {  // lost objects / carcasses (own rules, A259)
    if (err) *err = "economy: " + e;
    return false;
  }
  if (!transRules_.load(cfg_.economyDir, &e)) {  // transport ships (own rules, A260)
    if (err) *err = "economy: " + e;
    return false;
  }
  if (!outpostRules_.load(cfg_.economyDir, &e)) {  // original box damage limit + own rules (A262)
    if (err) *err = "economy: " + e;
    return false;
  }
  outposts_.init(game_.outposts(), outpostRules_);
  if (!policeRules_.load(cfg_.economyDir, &e)) {  // original boat damage limit + own rules (A263)
    if (err) *err = "economy: " + e;
    return false;
  }  // the original server ctor: every outpost its home's
  if (!animalRules_.load(cfg_.economyDir, &e)) {  // the original server 255 s + own rules (A264)
    if (err) *err = "economy: " + e;
    return false;
  }
  if (!terrainRules_.load(cfg_.economyDir, &e)) {  // the original server + own rules (A265)
    if (err) *err = "economy: " + e;
    return false;
  }
  // FULL_GAME: one entry per animal (the clients' distribution, FUN_0047ffe0)
  animals_.resize(game_.animals() ? game_.animals()->animals().size() : 0);
  refineries_.setTowerShots(refRules_.towerShots);  // '$' shots of a tower
  refineries_.setDefaultUpgradePrices(economy_.params.upgradePrices);  // the original server: UpgradePrices
  refineries_.init(game_.refineries());
  try {
    if (!loadEconomy(db_, economy_)) {
      economy_.setLastCalc(wallSeconds);
      sarac::server::saveEconomy(db_, economy_);
    } else {
      economy_.checkMissions(false);  // after the stored state, like the original server
      sarac::server::saveEconomy(db_, economy_);
    }
    (void)economy_.takeEvents();
    economySaved_ = economy_.changes();
  } catch (const db::Error& x) {
    if (err) *err = std::string("database: ") + x.what();
    return false;
  }
  try {  // the original server - the refineries of the last run (else the free start state stored)
    if (!loadRefineries(db_, refineries_)) saveRefineries(db_, refineries_);
    // CITIES - the bonus calculations of the last run; a new game starts its clock now
    bonus_ = loadRefineryBonus(db_);
    if (bonus_.empty() && !cfg_.combat()) {
      for (int c = 1; c <= 4; ++c) bonus_.push_back({wallSeconds, c, 0});
      addRefineryBonus(db_, bonus_, 0);
    }
  } catch (const db::Error& x) {
    if (err) *err = std::string("database: ") + x.what();
    return false;
  }
  try {  // the boats' damage: the killed animals (ages relative to the new clock 0)
    loadPolice(db_, police_);
    loadAnimals(db_, animals_, 0);
    animalsSaved_ = animals_.changes();
    loadTaken(db_, taken_);  // the original server
    takenSaved_ = taken_.changes();
    loadDeposits(db_, deposits_);
    depositsSaved_ = deposits_.changes();
  } catch (const db::Error& x) {
    if (err) *err = std::string("database: ") + x.what();
    return false;
  }
  try {  // the original server (else the start state is stored)
    if (!loadOutposts(db_, outposts_) && !cfg_.combat()) saveOutposts(db_, outposts_);
  } catch (const db::Error& x) {
    if (err) *err = std::string("database: ") + x.what();
    return false;
  }
  try {  // the original server - the ships in flight go on (their start time is wall clock time)
    loadTransports(db_, transports_);
    transportsSaved_ = transports_.changes();
  } catch (const db::Error& x) {
    if (err) *err = std::string("database: ") + x.what();
    return false;
  }
  try {  // A217: the mines of the last run lie where they were
    mines_.restore(loadMines(db_));
    minesSaved_ = mines_.changes();
  } catch (const db::Error& x) {
    if (err) *err = std::string("database: ") + x.what();
    return false;
  }
  return t_.listen(cfg_.port, err);
}

int Server::onlineCount() const {
  return static_cast<int>(std::count_if(stations_.begin(), stations_.end(), [](ConnId c) { return c != 0; }));
}

const Server::Session* Server::station(uint16_t s) const {
  if (s == 0 || s > stations_.size() || !stations_[s - 1u]) return nullptr;
  auto it = sessions_.find(stations_[s - 1u]);
  return it == sessions_.end() ? nullptr : &it->second;
}

void Server::tick(int64_t nowMs, int64_t wallSeconds) {
  tickNowMs_ = nowMs;
  if (taken_.changes() != takenSaved_ && nowMs - takenSavedMs_ >= 60000) {  // the original server 60 s
    takenSavedMs_ = nowMs;
    saveTakenObjects();
  }
  if (wallSeconds - depositsExpiredS_ >= 60) {  // lost objects expire (LostSeconds), saved every 60 s
    depositsExpiredS_ = wallSeconds;
    for (uint32_t id : deposits_.expire(wallSeconds, salvage_.lostSeconds)) {
      Deposits::Entry gone;
      gone.id = id;
      sendDeposit(gone, 1, nullptr);
    }
    deposits_.expirePools(wallSeconds, salvage_.lostSeconds);
  }
  if (deposits_.changes() != depositsSaved_ && nowMs - depositsSavedMs_ >= 60000) {
    depositsSavedMs_ = nowMs;
    saveDepositsNow();
  }
  std::vector<Event> ev;
  t_.poll(ev);
  for (auto& e : ev) {
    switch (e.type) {
      case Event::Type::Connected:
        {
          Session ns;
          ns.conn = e.conn;
          ns.connectedAt = nowMs;
          ns.address = e.reason;
          const auto pending = std::count_if(sessions_.begin(), sessions_.end(), [&](const auto& x) {
            return !x.second.loggedIn && !ns.address.empty() && x.second.address == ns.address;
          });
          Session& s = sessions_[e.conn] = std::move(ns);
          if (cfg_.maxPendingPerAddress > 0 && pending >= cfg_.maxPendingPerAddress) {  // A303
            ++refusedAuthLimit_;
            reject(s, static_cast<int>(RejectReason::TooManyAttempts), "too many connections");
          }
        }
        break;
      case Event::Type::Disconnected:
        if (auto it = sessions_.find(e.conn); it != sessions_.end()) {
          logout(it->second, wallSeconds);
          sessions_.erase(it);
        }
        break;
      case Event::Type::Message:
        if (auto it = sessions_.find(e.conn); it != sessions_.end()) onMessage(it->second, e.data, nowMs, wallSeconds);
        break;
    }
  }
  countCityPlayers();
  if (economy_.tick(wallSeconds)) {  // the original server every CalcSeconds, stored at once
    sendMissionEvents();
    saveEconomy();
  }
  if (nextEconomySaveMs_ < 0) nextEconomySaveMs_ = nowMs + int64_t{cfg_.economySaveSeconds} * 1000;
  if (nowMs >= nextEconomySaveMs_) {  // other changes (stocks) at most every EconomySaveSeconds
    saveEconomy();
    nextEconomySaveMs_ = nowMs + int64_t{cfg_.economySaveSeconds} * 1000;
  }
  mineTick(nowMs, wallSeconds);
  hitTick(nowMs);  // damage book
  for (auto& [c, v] : sessions_)
    if (!v.towerSims.empty()) towerHitTick(v, nowMs);  // sure tower hits nobody reported
  for (auto& [c, v] : sessions_)
    if (!v.envExpects.empty()) envTick(v, nowMs);  // proven collision damage nobody reported
  animalTick(nowMs);  // animal collisions
  transportTick(wallSeconds);
  towerTick(nowMs);                  // torpedo towers fire (A261)
  refineryBonusTick(wallSeconds);    // the original server once a day
  if (nextMineSaveMs_ < 0) nextMineSaveMs_ = nowMs + int64_t{cfg_.mineSaveSeconds} * 1000;
  if (nowMs >= nextMineSaveMs_) {
    saveMines();
    nextMineSaveMs_ = nowMs + int64_t{cfg_.mineSaveSeconds} * 1000;
  }
  // team combat: team counters every 20 s to all (the original server)
  if (cfg_.gameMode == kTeamCombat) {
    if (nextTeamScoresMs_ < 0) nextTeamScoresMs_ = nowMs + kTeamScoresMs;
    if (nowMs >= nextTeamScoresMs_) {
      sendToAll(encode(teamScores()));
      nextTeamScoresMs_ = nowMs + kTeamScoresMs;
    }
  }
  // **assumption** A207 (own): connections that do not log in within the timeout are closed
  for (auto& [c, s] : sessions_)
    if (!s.loggedIn && !s.closing &&
        (s.login ? nowMs - s.login->sinceMs > cfg_.authTimeoutMs : nowMs - s.connectedAt > cfg_.loginTimeoutMs)) {
      s.closing = true;
      dropQueue_.push_back(c);
    }
  for (ConnId c : dropQueue_) {
    if (auto it = sessions_.find(c); it != sessions_.end()) {
      logout(it->second, wallSeconds);
      sessions_.erase(it);
      t_.close(c, "closed by server");
    }
  }
  dropQueue_.clear();
}

// own (A217): the whole mine list in one transaction; a failure is tried again at the next interval
void Server::saveMines() {
  if (!mines_.ready() || mines_.changes() == minesSaved_) return;
  try {
    sarac::server::saveMines(db_, mines_.mines());
    minesSaved_ = mines_.changes();
  } catch (const db::Error&) {
  }
}

// the cities' state in one transaction; a failure is tried again at the next interval
void Server::saveEconomy() {
  if (!economy_.loaded() || economy_.changes() == economySaved_) return;
  try {
    sarac::server::saveEconomy(db_, economy_);
    economySaved_ = economy_.changes();
  } catch (const db::Error&) {
  }
}

void Server::stop(int64_t wallSeconds) {
  saveMines();
  saveTakenObjects();
  saveDepositsNow();
  saveEconomy();
  // the killed animals are stored with their age; saved with each change, that age is older at the stop - the
  // next process (its clock starts at 0) would bring them back too late. Saved again with the clock of the stop.
  try {
    saveAnimals(db_, animals_, std::max(lastNowMs_, tickNowMs_), int64_t{animalRules_.forgetSeconds} * 1000);
    animalsSaved_ = animals_.changes();
  } catch (const db::Error&) {
  }
  for (auto& [c, s] : sessions_) {
    if (s.loggedIn) t_.send(c, encodeBye(), Delivery::Reliable);
    logout(s, wallSeconds);
    t_.close(c, "server shutdown");
  }
  sessions_.clear();
}

void Server::onMessage(Session& s, const std::vector<uint8_t>& data, int64_t nowMs, int64_t wallSeconds) {
  if (s.closing) return;
  lastNowMs_ = nowMs;
  lastWallS_ = wallSeconds;
  const auto type = peekType(data);
  if (!type) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed message");
  switch (*type) {
    case MsgType::Hello:
      if (s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "already logged in");
      return login(s, data, nowMs);
    case MsgType::AuthReply:
      return authReply(s, data, nowMs);
    case MsgType::TimeRequest: {
      auto m = decodeTimeRequest(data);
      if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed time request");
      t_.send(s.conn, encode(TimeReply{m->clientTime, nowMs}), Delivery::Unreliable);
      return;
    }
    case MsgType::SubState:
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onSubState(s, data, nowMs);
    case MsgType::Hits:
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onHits(s, data, nowMs);
    case MsgType::DockRequest:
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onDockRequest(s, data, nowMs);
    case MsgType::DockAccept:
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onDockAccept(s, data, nowMs);
    case MsgType::DockRelease:
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onDockRelease(s, data);
    case MsgType::TowRequest:
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onTowRequest(s, data, nowMs);
    case MsgType::TowAnswer:
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onTowAnswer(s, data, nowMs);
    case MsgType::TowRelease:
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onTowRelease(s, data, nowMs);
    case MsgType::CityEntered:
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onCityEntered(s, data);
    case MsgType::Destroyed:
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onDestroyed(s, data);
    case MsgType::ChatChannel:  // original 0x16
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onChatChannel(s, data);
    case MsgType::ChatSay:  // original 0x08
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onChatSay(s, data);
    case MsgType::ChatPrivate:  // original 0x17
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onChatPrivate(s, data, nowMs);
    case MsgType::CityPricesRequest:  // original 0x1E
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onCityPrices(s, data);
    case MsgType::RefineryBox:  // original 0x4F / 0x51
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onRefineryBox(s, data, nowMs, wallSeconds);
    case MsgType::RefineryDamage:  // original 0x53
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onRefineryDamage(s, data, nowMs, wallSeconds);
    case MsgType::RefineryVisit:  // original 0x79
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onRefineryVisit(s, data);
    case MsgType::RefineryRegulators:  // original 0x5D
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onRefineryRegulators(s, data);
    case MsgType::RefineryGoods:  // original 0x77 / 0x76
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onRefineryGoods(s, data, wallSeconds);
    case MsgType::RefineryQueue:  // original 0x82
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onRefineryQueue(s, data);
    case MsgType::Purchase:  // own: dock / shipyard / teleporter
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onPurchase(s, data);
    case MsgType::MoneyTransfer:  // original 0x25 kind 1 the original server
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onMoneyTransfer(s, data, wallSeconds);
    case MsgType::Camera:  // original 0x9C / 0x9D
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onCamera(s, data, wallSeconds);
    case MsgType::UpgradeLicence:  // original 0x88
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onUpgradeLicence(s, data);
    case MsgType::RefineryStock:  // original 0x4C
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onRefineryStock(s, data);
    case MsgType::TransportReport:  // original 0x68 / 0x6B / 0x6D / 0x6F / 0x7A / 0x99
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onTransportReport(s, data, nowMs, wallSeconds);
    case MsgType::TowerKill:  // original 0x8D
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onTowerKill(s, data, nowMs);
    case MsgType::EnvHit:  // own: environment damage the client dealt itself
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onEnvHit(s, data, nowMs);
    case MsgType::RefineryName:  // original 0x7C
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onRefineryName(s, data, wallSeconds);
    case MsgType::RefineryUpgradePrices:  // original 0x83
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onRefineryUpgradePrices(s, data);
    case MsgType::OutpostInfo:  // original 0x40
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onOutpostInfo(s, data);
    case MsgType::OutpostBox:  // original 0x42 / 0x44
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onOutpostBox(s, data, nowMs);
    case MsgType::OutpostDamage:  // original 0x46
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onOutpostDamage(s, data, nowMs);
    case MsgType::PoliceRequest:  // original 0x27 / 0x9A
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onPoliceRequest(s, data);
    case MsgType::PoliceBoatState:  // original 0x29 / 0x2A
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onPoliceState(s, data, nowMs);
    case MsgType::PoliceLeave:  // original 0x2B
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onPoliceLeave(s, data);
    case MsgType::PoliceDamage:  // original 0x39 / 0x98
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onPoliceDamage(s, data, nowMs);
    case MsgType::AnimalAttack:  // original 0x12 / 0x14 / 0x95
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onAnimalAttack(s, data, nowMs);
    case MsgType::AnimalKilled:  // original 0x13
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onAnimalKilled(s, data, nowMs);
    case MsgType::AnimalEvent:  // original 0x35 / 0x2C / 0xBB: passed on to all
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onAnimalEvent(s, data, nowMs);
    case MsgType::TerrainCellsRequest:  // original 0x36
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onTerrainCells(s, data, nowMs, wallSeconds);
    case MsgType::WeaponEffect:  // original 0x81 / 0x8A / 0xB0: passed on to all
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onWeaponEffect(s, data, nowMs);
    case MsgType::LauncherShot:  // original 0xAE: passed on to all
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onLauncherShot(s, data, nowMs);
    case MsgType::CitySaracsRequest:  // original 0x3D
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onCitySaracs(s, data, nowMs);
    case MsgType::DockFlight:  // original 0x21: passed on to all
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onDockFlight(s, data, nowMs);
    case MsgType::AnimalSquare:  // original 0x37
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onAnimalSquare(s, data, nowMs);
    case MsgType::MissionsRequest:  // original 0x71
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      sendMissions(s);
      return sendOutpostMissions(s);  // the original server: the outposts' 0x73 as well
    case MsgType::RefineryOwnerAction:  // original 0x80 / 0x7D
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onRefineryOwnerAction(s, data, wallSeconds);
    case MsgType::RefineryPost:  // original 0x61
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onRefineryPost(s, data, nowMs, wallSeconds);
    case MsgType::RefineryMailbox:  // original 0x62
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onRefineryMailbox(s, data);
    case MsgType::RefineryReport:  // original 0x97 / 0x96
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onRefineryReport(s, data, wallSeconds);
    case MsgType::RefineryRepair:  // original 0x64 / 0x66
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onRefineryRepair(s, data, wallSeconds);
    case MsgType::RefineryAccount:  // original 0x5B
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onRefineryAccount(s, data, wallSeconds);
    case MsgType::ScoreEvent:  // original 0x90
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onScoreEvent(s, data);
    case MsgType::SalaryRequest:  // original 0x92
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onSalary(s, data);
    case MsgType::CityTrade:  // original 0x20
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onCityTrade(s, data);
    case MsgType::Trade:  // original 0x2F..0x34: relayed to the station in the message (net_messages.md)
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onTrade(s, data, nowMs);
    case MsgType::ReportPlayer:  // original 0x93 / 0x94
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onReportPlayer(s, data, nowMs, wallSeconds);
    case MsgType::ChatFind:  // original 0xB3
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onChatFind(s, data);
    case MsgType::ScoresRequest:  // original 0x23
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      if (data.size() != 2) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed scores request");
      return sendScores(s);
    case MsgType::CargoRequest:  // original 0x05
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      if (data.size() != 2)  // the type only
        return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed cargo request");
      return sendCargo(s);
    case MsgType::CargoState:  // original 0x04
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onCargoState(s, data, nowMs);
    case MsgType::Pickup:
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onPickup(s, data, nowMs);
    case MsgType::WeaponEnded:
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onWeaponEnded(s, data, nowMs);
    case MsgType::MineLay:
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onMineLay(s, data, nowMs);
    case MsgType::MineIgnite:
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      mines_.ignite(s.station);
      return;
    case MsgType::Bye:
      logout(s, wallSeconds);
      s.closing = true;
      dropQueue_.push_back(s.conn);
      return;
    default:
      // nothing else is defined yet; before login nothing but Hello/TimeRequest is accepted
      return reject(s, static_cast<int>(RejectReason::BadMessage), "unexpected message");
  }
}

// Checks as in the original server (version, free station, database) plus own ones (**assumption** A207:
// game mode, name rules, name already in game).
void Server::login(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  if (s.login) return reject(s, static_cast<int>(RejectReason::BadMessage), "login already running");
  auto h = decodeHello(data);
  if (!h) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed hello");
  if (h->magic != kProtocolMagic || h->version != kProtocolVersion)
    return reject(s, static_cast<int>(RejectReason::Version),
                  "protocol version " + std::to_string(kProtocolVersion) + " (OpenSARAC " OPENSARAC_VERSION ")");
  if (h->gameMode != cfg_.gameMode) return reject(s, static_cast<int>(RejectReason::BadMessage), "wrong game");
  // A213: the arena number names the game instance (Game_StartMode FUN_00475350 "..._%i"); this server is
  // the instance of cfg.arena - another number is another game
  if (h->arena != cfg_.arena) {
    ++refusedArena_;
    return reject(s, static_cast<int>(RejectReason::BadMessage), "wrong arena");
  }
  if (!validPlayerName(h->name)) return reject(s, static_cast<int>(RejectReason::BadName), "invalid name");
  auto free = std::find(stations_.begin(), stations_.end(), ConnId{0});
  if (free == stations_.end()) return reject(s, static_cast<int>(RejectReason::Full), "server full");
  // A303: too many wrong passwords from this address - not even a right one is taken until the window is over
  if (authFailures_.reached(s.address, nowMs, cfg_.authFailuresPerAddress, cfg_.authWindowMs)) {
    ++refusedAuthLimit_;
    return reject(s, static_cast<int>(RejectReason::TooManyAttempts), "too many attempts");
  }
  try {
    if (nameBusy(h->name)) return reject(s, static_cast<int>(RejectReason::NameInUse), "name in use");
    Session::Login l;
    l.name = h->name;
    l.sinceMs = nowMs;
    l.serverNonce = auth::randomKey();
    if (auto v = accounts_.find(h->name)) {
      l.verifier = *v;
    } else {  // a new name, or an agent from before the accounts: whoever comes first sets the password
      l.newAccount = true;
      l.verifier.salt = auth::randomSalt();
      l.verifier.iterations = static_cast<uint32_t>(cfg_.passwordIterations);
      if (newAccounts_.reached(s.address, nowMs, cfg_.newAccountsPerAddress, cfg_.authWindowMs)) {
        ++refusedAuthLimit_;
        return reject(s, static_cast<int>(RejectReason::TooManyAttempts), "too many new accounts");
      }
    }
    t_.send(s.conn, encode(AuthChallenge{l.newAccount, l.verifier.salt, l.verifier.iterations, l.serverNonce}),
            Delivery::Reliable);
    s.login = std::move(l);
  } catch (const db::Error&) {
    return reject(s, static_cast<int>(RejectReason::Database), "database error");
  }
}

bool Server::nameBusy(const std::string& name) {
  for (const auto& [c, o] : sessions_)
    if (o.loggedIn && o.player.name == name) return true;
  return players_.nameInGame(name);
}

// A303: the second half of the login - only a valid proof (or the first password of a name) leads to the agent
void Server::authReply(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeAuthReply(data);
  if (s.loggedIn || !s.login || !m || m->newAccount != s.login->newAccount)
    return reject(s, static_cast<int>(RejectReason::BadMessage), "unexpected login answer");
  Session::Login l = std::move(*s.login);
  s.login.reset();  // every challenge is good for one answer
  if (authFailures_.reached(s.address, nowMs, cfg_.authFailuresPerAddress, cfg_.authWindowMs)) {
    ++refusedAuthLimit_;
    return reject(s, static_cast<int>(RejectReason::TooManyAttempts), "too many attempts");
  }
  if (l.newAccount) {
    if (newAccounts_.reached(s.address, nowMs, cfg_.newAccountsPerAddress, cfg_.authWindowMs)) {
      ++refusedAuthLimit_;
      return reject(s, static_cast<int>(RejectReason::TooManyAttempts), "too many new accounts");
    }
    l.verifier.storedKey = m->proof;
    l.verifier.serverKey = m->serverKey;
  }
  const auth::Exchange x{l.name, m->clientNonce, l.serverNonce, l.verifier.salt, l.verifier.iterations};
  if (!l.newAccount && !auth::checkClientProof(l.verifier, x, m->proof)) {
    ++refusedPasswords_;
    authFailures_.add(s.address, nowMs, cfg_.authWindowMs);
    return reject(s, static_cast<int>(RejectReason::BadPassword), "wrong password");
  }
  // the world went on while the password was typed
  auto free = std::find(stations_.begin(), stations_.end(), ConnId{0});
  if (free == stations_.end()) return reject(s, static_cast<int>(RejectReason::Full), "server full");
  bool isNew = false;
  try {
    if (nameBusy(l.name)) return reject(s, static_cast<int>(RejectReason::NameInUse), "name in use");
    const auto now = accounts_.find(l.name);
    if (l.newAccount ? now.has_value() : !now || !auth::equal(now->storedKey, l.verifier.storedKey))
      return reject(s, static_cast<int>(RejectReason::BadPassword), "account changed, please try again");
    if (l.newAccount) {
      accounts_.create(l.name, l.verifier, lastWallS_);
      newAccounts_.add(s.address, nowMs, cfg_.authWindowMs);
    }
    auto p = players_.find(l.name, cfg_.gameMode);
    if (!p) {
      p = players_.create(l.name, l.name, cfg_.gameMode, 1);
      isNew = true;
    }
    p->inGame = true;
    players_.update(*p);
    s.player = *p;
    // the inventory of the record; a new record has the original start values (the original server: Account 0,
    // cargo " ", SaracType 0) - the start capital comes with the first city (onDestroyed)
    if (!inv::fromText(s.player.cargoSpace[0], s.items) || !game_.validCargo(s.player.saracType, s.items)) s.items.clear();
    {  // the ship's parts (CargoSpace2; " " = not known yet, the client's first report is taken, A258)
      Player probe;
      s.shipKnown = s.player.cargoSpace[1].find_first_not_of(' ') != std::string::npos &&
                    inv::shipFromText(s.player.cargoSpace[1], s.ship) &&
                    game_.playerOf(s.player.saracType, s.items, s.ship, probe);
      if (!s.shipKnown) s.ship.clear();
    }
    // A270: grants of the last session not yet in an accepted report (CargoSpace3, own use of the column)
    if (!inv::fromText(s.player.cargoSpace[2], s.granted)) s.granted.clear();
    if (cfg_.combat()) {  // A275: every combat game starts with a fresh agent (FrontEnd::startCombat)
      combatFresh(s.player.saracType, s.items, s.ship);
      s.shipKnown = true;
      s.granted.clear();
    }
    s.started = s.player.city != 0 || s.player.account != 0 || !s.items.empty();
    s.salaryMs = std::max<int64_t>(s.player.salaryTime, 0) * 1000;
    // known player: rank from the score table (net_messages.md "Bekannter Spieler", the original server)
    if (scores_.loaded()) s.player.rank = scores_.rankOf(uint32_t(std::max(s.player.score, 0)));
    // Player from the refineries he owns (the original keeps a counter, offline losses are not counted, A251)
    s.player.refineryCount = refineries_.ownedBy(s.player.index);
    // A276: the current city is a column of the record (CurrentCity) - who left in a city is still
    // in it until his first position report
    s.inCity = s.player.currentCity >= 1 && s.player.currentCity <= 6 ? s.player.currentCity : 0;
  } catch (const db::Error&) {
    return reject(s, static_cast<int>(RejectReason::Database), "database error");
  }
  // a new occupant of a station: nobody has been sent its state yet
  const auto newStation = static_cast<uint16_t>(free - stations_.begin() + 1);
  for (auto& [c, o] : sessions_) o.sent.erase(newStation);
  *free = s.conn;
  s.station = static_cast<uint16_t>(free - stations_.begin() + 1);
  s.loggedIn = true;
  mines_.attachOwner(s.player.index, s.station);  // his saved / earlier mines answer to Alt+Space again
  {  // A226: the record's counters with the login answer (FUN_004a2380), also in the combat games
    Welcome w{s.station, nowMs, isNew};
    if (!isNew) {
      w.kills = uint16_t(std::clamp<long long>(s.player.kills, 0, 0xFFFF));
      w.downed = uint16_t(std::clamp<long long>(s.player.downed, 0, 0xFFFF));
      w.crashes = uint16_t(std::clamp<long long>(s.player.crashes, 0, 0xFFFF));
    }
    w.serverProof = auth::serverProof(l.verifier.serverKey, x);
    t_.send(s.conn, encode(w), Delivery::Reliable);
  }
  t_.send(s.conn, encode(gameInfo(cfg_.gameMode, cfg_.arena)), Delivery::Reliable);
  t_.send(s.conn, encode(cityInfo()), Delivery::Reliable);  // original 0x0E with the login answer (the original server)
  if (!cfg_.combat()) t_.send(s.conn, encode(Score{s.player.score}), Delivery::Reliable);  // the stored score
  sendMissions(s);
  sendOfflineMoney(s);
  sendLoginBonus(s, lastWallS_);  // the original server (0x25 kind 3)
  if (!cfg_.combat()) {
    t_.send(s.conn, encode(warFlags()), Delivery::Reliable);  // the original server: 0x26
    outposts_.playerEnter(s.player.index, s.station);
    sendOutposts(s);  // the original server: 0x41 per outpost (+ 0x73)
    sendRefineries(s, lastWallS_);
    sendTransports(s, lastWallS_);  // the original server (the client asks with 0x68)
    // player (Players.UpgradeLicense) like the login data (FUN_004a2380 -> FUN_00516560)
    t_.send(s.conn, encode(UpgradeLicence{uint8_t(s.player.upgradeLicense & 0x3F)}), Delivery::Reliable);
    try {  // the original server (0x9E)
      net::Camera list;
      list.kind = 2;
      list.cameras = loadCameras(db_, s.player.index);
      t_.send(s.conn, encode(list), Delivery::Reliable);
    } catch (const db::Error&) {
    }
  }  // the client asks per refinery (0x4A) - OpenSARAC: all at once
  // player list: the newcomer gets everybody, everybody gets the newcomer
  for (size_t i = 0; i < stations_.size(); ++i)
    if (stations_[i] && stations_[i] != s.conn)
      if (const Session* o = station(static_cast<uint16_t>(i + 1)))
        t_.send(s.conn, encode(playerInfo(*o)),
                Delivery::Reliable);
  sendToAll(encode(playerInfo(s)));
  t_.send(s.conn, encodeStartInfoDone(), Delivery::Reliable);  // 0x8C: the end of the original server
}

// the original server: at most one report per 250 ms, older time stamps dropped, then the answer
// A276: back at sea - the original clears with exit code 2 (the original server case 2); here with
// the first position report after the city (the client reports only at sea), saved in CurrentCity
void Server::leftCity(Session& s) {
  s.inCity = 0;
  if (s.player.currentCity == 0) return;
  s.player.currentCity = 0;
  try {
    players_.update(s.player);
  } catch (const db::Error&) {
  }
}

// with the nearby stations. Own (A208): reports from the future and implausible moves are refused and
// answered with a Correction carrying the last accepted state.
// A282: a report against the client's own movement model (game/move_rules.h). Speeds: FUN_004bc190 for the
// server's copy of ship and cargo (its damage is at most the client's, so its engines are at least as good), x1.5 with
// an afterburner artifact installed; checked from the newest report at least MoveWindowMs old (or the oldest kept) with
// MoveTolerancePercent, MoveSlackCm and MovePushCm (one collision push). Not while towing / towed (the tow rule), docked
// or jumping. Position: not below the seabed (GroundSlackCm), not above the surface (FUN_004bc140: sea + 29500), the
// centre not inside a static object for two reports in a row (one may graze it, measured in moveHonest).
int Server::moveVerdict(Session& s, const net::SubState& m, int64_t nowMs) {
  const float x = float(m.pos[0]), y = float(m.pos[1]), z = float(m.pos[2]);
  if (y < game_.groundHeight(x, z) - float(cfg_.groundSlackCm)) return 2;
  if (y > game_.seaLevel() + 29500.0f + float(cfg_.groundSlackCm)) return 2;
  if (m.flags & SubState::Teleported) return 0;
  if (game_.insideObjectNet(x, y, z) && s.insideRun >= 1 && !s.dockedWith) return 3;
  const bool tow = s.towing || s.towedBy || nowMs - s.towEndedMs < cfg_.towReportSlackMs + 1000 ||
                   nowMs - s.towedSinceMs < cfg_.towReportSlackMs + 1000;
  if (tow || s.dockedWith || s.moveHist.empty()) return 0;
  const int cls = m.shipType;
  if (cls < 0 || cls >= int(game_.classes().size())) return 0;
  moveLimits(s, cls, nowMs);
  const Session::MovePoint* a = &s.moveHist.front();
  for (const Session::MovePoint& h : s.moveHist)
    if (h.t <= m.netTime - cfg_.moveWindowMs) a = &h;
  const move::Tolerance tol{cfg_.moveTolerancePercent, cfg_.moveSlackCm + cfg_.movePushCm};
  const double dx = wrapDelta(a->pos[0], m.pos[0]), dz = wrapDelta(a->pos[2], m.pos[2]);
  const double dy = double(m.pos[1]) - a->pos[1];
  return move::plausible(dx, dy, dz, m.netTime - a->t, s.moveVmax, s.moveVert, tol) ? 0 : 1;
}

// A289: the launch values of an entry from the server's inventory of the station (weapons::baseShot of
// the cartridge type with upgrade 2 = range / max speed of any installed launcher of it, upgrade 4 = guided); a type 1
// started by a tower the server fired: the tower's best values (FUN_00515a70: upgrade bit 4 -> 9000 / 40000, bit
// 0x10 guided)
WeaponLimits Server::weaponLimits(const Session& s, uint8_t type, bool tower) const {
  return weaponLimitsOf(s.items, game_.catalog(), type, tower);
}

void Server::weaponFlights(Session& s, net::SubState& m, int64_t nowMs) {
  const ShipInfo* si = mines_.ship(m.shipType);
  const int radius = si ? si->radius : 1000;
  const int vv[3] = {m.vel[0], m.vel[1], m.vel[2]};
  const int subSpeed = netSpeed(vv);
  const WeaponTolerance tol{cfg_.weaponLaunchSlackCm, cfg_.weaponLaunchMs, cfg_.weaponPosSlackCm,
                            cfg_.weaponSpeedSlack,    cfg_.weaponTurnSlackMrad, cfg_.weaponRangeSlackCm,
                            cfg_.weaponHoldSlackMs};
  if (m.flags & SubState::Teleported) s.weaponTracks.clear();
  std::erase_if(s.towerLaunches, [&](int64_t t) { return nowMs - t > cfg_.weaponTowerMs; });
  std::map<uint8_t, WeaponTrack> next;
  const size_t n0 = m.weapons.size();
  std::erase_if(m.weapons, [&](WeaponEntry& e) {
    auto it = s.weaponTracks.find(e.id);
    WeaponVerdict v;
    WeaponTrack tr;
    if (it != s.weaponTracks.end() && (it->second.type == e.type || (it->second.type == 0x0E && e.type == 0x0F))) {
      tr = it->second;
      v = weaponStep(tr, e, m.pos, radius, subSpeed, m.netTime, tol);
    } else {
      bool tower = false;
      WeaponLimits lim = weaponLimits(s, e.type, false);
      v = weaponLaunch(e, m.pos, radius, subSpeed, m.netTime, lim, tol, false, tr);
      if (v == WeaponVerdict::Launch && e.type == 1) {  // a tower the server fired at this station (TowerFire)
        const auto shots = std::count_if(s.towerShots.begin(), s.towerShots.end(), [&](const Session::TowerShot& t) {
          return nowMs - t.ms <= cfg_.weaponTowerMs;
        });
        if (int64_t(s.towerLaunches.size()) < shots) {
          tower = true;
          v = weaponLaunch(e, m.pos, radius, subSpeed, m.netTime, weaponLimits(s, e.type, true), tol, true, tr);
        }
      }
      if (v == WeaponVerdict::Ok && tower) s.towerLaunches.push_back(nowMs);
    }
    if (v != WeaponVerdict::Ok) {
      ++weaponVerdicts_[size_t(v)];
      return true;
    }
    e.maxSpeed = static_cast<uint16_t>(std::min<int>(e.maxSpeed, tr.lim.maxSpeed));  // the receivers' dead reckoning
    next[e.id] = tr;
    return false;
  });
  refusedWeaponFlights_ += static_cast<int>(n0 - m.weapons.size());
  s.weaponTracks.swap(next);
}

std::vector<RamTrace> Server::ramTraces(const Session& s) const {
  std::vector<RamTrace> out;
  for (const Session::MovePoint& h : s.moveHist) out.push_back({h.pos, h.vel, h.t});
  return out;
}

// the ship's speeds from the server's copy (afterburner artifact, plates / ducts, engine damage), at most once a second
void Server::moveLimits(Session& s, int cls, int64_t nowMs) {
  if (cls == s.moveClass && nowMs - s.moveLimitsMs < 1000) return;
  Player& p = s.limitsPlayer;  // also the ducts of the noise
  if (!game_.playerOf(cls, s.items, s.ship, p)) p = game_.emptyPlayer(cls);
  const bool ab = inv::artifactInstalled(s.items, game_.catalog(), CatalogItem::Artifact::Afterburner);
  const ShipClass& sc = game_.classes()[size_t(cls)];
  move::maxSpeeds(sc, p, game_.catalog(), ab, s.moveFwd, s.moveRev);
  s.moveVmax = std::max(s.moveFwd, s.moveRev);
  s.moveVert = move::maxVertSpeed(sc);
  s.moveClass = cls;
  s.moveLimitsMs = nowMs;
}

// A286: the reported throttle against the way the SARAC went - the client's speed integration with the
// higher throttle of two reports (move::SpeedBound) gives the farthest way; farther over MoveWindowMs (with the
// movement check's tolerance and push slack) = the throttle was reported too low. Not with a jump, towing or docked.
bool Server::throttleSuspect(Session& s, const net::SubState& m, int64_t nowMs) {
  const int cls = m.shipType;
  if (!s.hasState || (m.flags & SubState::Teleported) || cls < 0 || cls >= int(game_.classes().size())) {
    s.speedBound.reset();
    return false;
  }
  moveLimits(s, cls, nowMs);
  s.speedBound.step(m.netTime - s.state.netTime, s.state.throttlePct, m.throttlePct, s.moveFwd, s.moveRev);
  const bool tow = s.towing || s.towedBy || nowMs - s.towEndedMs < cfg_.towReportSlackMs + 1000 ||
                   nowMs - s.towedSinceMs < cfg_.towReportSlackMs + 1000;
  if (tow || s.dockedWith || s.moveHist.empty()) return false;
  const Session::MovePoint* a = &s.moveHist.front();
  for (const Session::MovePoint& h : s.moveHist)
    if (h.t <= m.netTime - cfg_.moveWindowMs) a = &h;
  const double d = std::hypot(wrapDelta(a->pos[0], m.pos[0]), wrapDelta(a->pos[2], m.pos[2]));
  const double allow = (s.speedBound.reach - a->reach) * (100.0 + cfg_.moveTolerancePercent) / 100.0 +
                       cfg_.moveSlackCm + cfg_.movePushCm;
  return d > allow;
}

// an accepted report: the window of reports (a jump starts it anew), the inside run and the last free position;
// the pressure damage (FUN_004bf650 every 20 ms: World::depthDamageRate, 6000 -> damageShip(6, 0)) from the depths of
// both reports - only when both lie in the same harmful band (the way between may cross a safe depth), at the lower
// rate; dealt as a server hit (station 0, type 10) through the damage book
void Server::moveAccepted(Session& s, const net::SubState& before, bool hadState, const net::SubState& m, int64_t nowMs) {
  if (!hadState || (m.flags & SubState::Teleported)) {
    s.moveHist.clear();
    s.insideRun = 0;
    s.hasFree = false;  // never back out of a wall to the place before a jump
    s.depthAcc = 0;
  }
  s.moveHist.push_back({{m.pos[0], m.pos[1], m.pos[2]}, m.netTime, s.speedBound.reach, {m.vel[0], m.vel[1], m.vel[2]}});
  while (s.moveHist.size() > 2 && s.moveHist[1].t <= m.netTime - cfg_.moveWindowMs) s.moveHist.pop_front();
  if (s.moveHist.size() > 64) s.moveHist.pop_front();
  if (game_.insideObjectNet(float(m.pos[0]), float(m.pos[1]), float(m.pos[2]))) {
    ++s.insideRun;
  } else {
    s.insideRun = 0;
    s.hasFree = true;
    s.freePos = {m.pos[0], m.pos[1], m.pos[2]};
  }
  if (!cfg_.checkMoves || !hadState || (m.flags & SubState::Teleported) || cfg_.combat() || s.destroyed ||
      (m.flags & SubState::Capsule))
    return;
  const auto depthOf = [&](int32_t y) { return std::max(500, int(game_.seaLevel() - float(y)) + 30000); };
  const int d1 = depthOf(before.pos[1]), d2 = depthOf(m.pos[1]);
  const bool shallow = d1 < 5000 && d2 < 5000, deep = d1 >= 5000 && d2 >= 5000;
  if (!shallow && !deep) return;
  const bool hull = inv::artifactInstalled(s.items, game_.catalog(), CatalogItem::Artifact::DeepHull) &&
                    !(m.flags & SubState::Damper);
  const int rate = std::min(GameData::depthDamageRate(d1, hull), GameData::depthDamageRate(d2, hull));
  if (rate <= 0) return;
  const int64_t ticks = std::clamp<int64_t>(m.netTime - before.netTime, 0, 1000) / 20;
  s.depthAcc += int(rate * ticks);
  std::vector<HitEntry> hits;
  while (s.depthAcc > 6000 && hits.size() < 8) {
    s.depthAcc -= 6000;
    hits.push_back({10, 0, 0, 6});
  }
  if (hits.empty()) return;
  depthHits_ += int(hits.size());
  deliverHits(s, 0, hits, nowMs);
}

int Server::moveLimit(const Session& s) const {
  return (s.towing || s.towedBy) ? std::max(1, cfg_.maxSpeedCmPerS * cfg_.towSpeedPercent / 100) : cfg_.maxSpeedCmPerS;
}

void Server::onSubState(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeSubState(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed state");
  const bool fromCity = s.inCity != 0;
  if (s.inCity) leftCity(s);  // A54: a position report means the station is at sea again
  if (s.hasState && nowMs - s.lastAcceptMs < kMinReportMs) return;  // too early: ignored, no answer (original)
  if (s.hasState && m->netTime <= s.state.netTime) return;           // older than the last one (original)
  if (s.hasState && (m->flags & SubState::Teleported) && !jumpAllowed(s, *m)) {
    m->flags &= ~SubState::Teleported;  // an unknown jump: the speed check decides
    ++refusedJumps_;
  }
  // A223: a tower and its towed one only at the towing speed (FUN_004bc190)
  const int vmax = moveLimit(s);
  if (m->netTime > nowMs + cfg_.futureSlackMs || (s.hasState && !plausibleMove(s.state, *m, vmax))) {
    if (s.hasState && vmax != cfg_.maxSpeedCmPerS && plausibleMove(s.state, *m, cfg_.maxSpeedCmPerS)) ++refusedTows_;
    else if (m->netTime > nowMs + cfg_.futureSlackMs) ++futureReports_;
    else ++refusedSpeed_;
    ++s.refused;
    if (s.hasState) t_.send(s.conn, encodeCorrection(s.state), Delivery::Reliable);
    return;
  }
  // A282: the ship's own speeds over a window of reports, the seabed and the surface, static objects
  if (const int why = s.hasState && cfg_.checkMoves ? moveVerdict(s, *m, nowMs) : 0) {
    ++refusedMoves_;
    if (why == 3) ++refusedInside_;
    ++s.refused;
    if (why == 3 && s.hasFree) std::copy(s.freePos.begin(), s.freePos.end(), s.state.pos);  // back out of the wall
    t_.send(s.conn, encodeCorrection(s.state), Delivery::Reliable);
    return;
  }
  // own (A215): weapons farther than the sight range from their submarine are dropped (the original
  // relays the stepInfo entries unchecked)
  const size_t nw = m->weapons.size();
  std::erase_if(m->weapons, [&](const WeaponEntry& e) { return sumDistance(e.pos, m->pos) > kSightRange; });
  droppedWeapons_ += static_cast<int>(nw - m->weapons.size());
  // A215: a new entry of the shock torpedo (0x13), the heavy torpedo (2), the harpoon (3) or the net package /
  // net (0x0E / 0x0F) needs that launcher installed in the server's inventory (the original relays unchecked); type 1
  // is also the player's refinery torpedo tower (FUN_00515a70) and stays free
  const size_t nl = m->weapons.size();
  std::erase_if(m->weapons, [&](const WeaponEntry& e) {
    const int ammo = inv::launcherAmmoFor(e.type);
    if (ammo < 0) return false;
    const bool known = s.hasState && std::any_of(s.state.weapons.begin(), s.state.weapons.end(), [&](const WeaponEntry& o) {
                         return o.id == e.id && (o.type == e.type || (o.type == 0x0E && e.type == 0x0F));
                       });
    return !known && !inv::launcherInstalled(s.items, game_.catalog(), ammo);
  });
  refusedWeapons_ += static_cast<int>(nl - m->weapons.size());
  // A289: every entry flies by the client's rules (game/weapon_rules.h) - start, speed, way, turn, range
  if (cfg_.checkWeapons) weaponFlights(s, *m, nowMs);
  // A286: the throttle bit ( != 0, the tow checks) follows the reported throttle
  if (((m->flags & SubState::Throttle) != 0) != (m->throttlePct != 0)) {
    m->flags ^= SubState::Throttle;
    ++correctedStates_;
  }
  // own (A241): the jammer (key J FUN_0045fdc0) does not exist in the combat games (mode 0x80)
  if ((m->flags & SubState::Jammer) && cfg_.combat()) {
    m->flags &= ~SubState::Jammer;
    ++correctedStates_;
  }
  // own (A220): the values the others' sonar and collision use are checked like the client computes them;
  // the noise (noiseCheck, after the life support), the capsule bit only after a destruction
  // own (A221): a new weapon entry, a new kingpin or a mine launch is a shot - the sonar artifact then
  // stays silent for 60000 ms (FUN_00407890); the quiet bit needs the artifact in the server's inventory
  for (const WeaponEntry& e : m->weapons)
    if (!s.hasState || std::none_of(s.state.weapons.begin(), s.state.weapons.end(),
                                    [&](const WeaponEntry& o) { return o.id == e.id && o.type == e.type; }))
      s.lastShotMs = nowMs;
  if (m->kingpin && (!s.hasState || !s.state.kingpin || s.state.kingpin->id != m->kingpin->id)) s.lastShotMs = nowMs;
  // A272: the other artifact bits (sight, copy, shield, blind, chaff) and the damper bit only with that
  // artifact installed in the server's inventory (FUN_00407840: no damper; sight 60000 ms after a shot, FUN_004078f0)
  {
    using AK = CatalogItem::Artifact;
    const int since = static_cast<int>(std::min<int64_t>(nowMs - s.lastShotMs + 1000, 1 << 30));
    const std::pair<uint32_t, AK> arts[] = {{SubState::Sight, AK::Sight}, {SubState::Copy, AK::Copy},
                                            {SubState::Shield, AK::Shield}, {SubState::Blind, AK::Blind},
                                            {SubState::Chaff, AK::Chaff}, {SubState::Damper, AK::Damper}};
    for (const auto& [bit, kind] : arts)
      if ((m->flags & bit) && !inv::artifactPossible(s.items, game_.catalog(), kind, since)) {
        m->flags &= ~bit;
        ++correctedStates_;
      }
  }
  if (m->flags & SubState::Quiet) {
    // the client's timer starts at its shot, the server sees it with the next report (up to kMinReportMs + transport)
    if (!inv::quietPossible(s.items, game_.catalog(), static_cast<int>(std::min<int64_t>(nowMs - s.lastShotMs + 1000, 1 << 30)))) {
      m->flags &= ~SubState::Quiet;
      ++correctedStates_;
    }  // its used time: artifactTick (every artifact)
  }
  if (m->flags & SubState::Teleported) {
    // A275: the arena respawn of a destroyed combat SARAC renews its start equipment (FUN_00532b90)
    if (cfg_.combat() && s.destroyed) s.combatRenewUntilMs = nowMs + salvage_.combatRenewMs;
    s.destroyed = false;
    s.forcedDestroyed = false;
  }
  if ((m->flags & SubState::Capsule) && !s.destroyed) {
    m->flags &= ~SubState::Capsule;
    ++correctedStates_;
  }
  // A272: the outpost gun bits (status byte bits 4..7) from the server's own state like
  // FUN_004c39f0 - the others' clients aim their outpost guns by them
  if (const uint32_t want = static_cast<uint32_t>(outpostGunBits(s, *m)) << 16; (m->flags & SubState::kGunFlags) != want) {
    m->flags = (m->flags & ~SubState::kGunFlags) | want;
    ++correctedStates_;
  }
  // A223: "towed by" (status bit 7) only within a pair the server knows; reported free = the towed one
  // unhooked itself (a throttle set, vtable); out of the cable's reach of its tower = the pair ends
  // A278: the honest client sets when it accepts (FUN_004c30f0) and sends the answer reliably, its
  // reports unreliably - a report from before the acceptance may come after the answer (still free: not an unhook),
  // and one from after it before the answer (towed by the asker: not a correction, the server's pair decides); likewise a
// report still naming the tower of a pair the server ended (release, city entry, logout) before the client heard of it
  if (m->towedBy != s.towedBy) {
    const Session* asker = m->towedBy ? sessionOf(m->towedBy) : nullptr;
    if (m->towedBy == 0 && m->netTime <= s.towedSinceMs + int64_t{cfg_.towReportSlackMs}) {
      m->towedBy = s.towedBy;
    } else if (m->towedBy == 0) {
      if (Session* a = sessionOf(s.towedBy); a && a->towing == s.station) a->towing = 0;
      s.towedBy = 0;
    } else {
      const bool ended = m->towedBy == s.towEndedBy && m->netTime <= s.towEndedMs + int64_t{cfg_.towReportSlackMs};
      if ((!asker || asker->towAsked != s.station) && !ended) ++correctedStates_;
      m->towedBy = s.towedBy;
    }
  }
  if (s.towedBy) {
    Session* a = sessionOf(s.towedBy);
    const ShipInfo* bi = mines_.ship(m->shipType);
    if (!a || !a->hasState || !bi || !towHolds(a->state, *m, *bi)) {
      ++refusedTows_;
      if (a && a->towing == s.station) a->towing = 0;
      t_.send(s.conn, encode(TowRelease{s.towedBy}), Delivery::Reliable);  // as if the tower unhooked (0x2D)
      s.towEndedBy = s.towedBy;
      s.towEndedMs = nowMs;
      s.towedBy = 0;
      m->towedBy = 0;
    }
  }
  // A249: the time at sea between accepted reports counts for the salary (full game, member of a main city;
  // the client's Salary_Pay FUN_004c4590 runs only then); gaps longer than kSalaryGapMs count as kSalaryGapMs
  if (s.hasState && !cfg_.combat() && s.player.city >= 1 && s.player.city <= 4)
    s.salaryMs += std::clamp<int64_t>(nowMs - s.lastAcceptMs, 0, kSalaryGapMs);
  lifeReport(s, *m, fromCity, nowMs);  // oxygen and energy of the server's copy
  artifactTick(s, *m, fromCity, nowMs);  // the artifacts' used time
  noiseCheck(s, *m, nowMs);              // the noise the others' sonar hears
  filterEscorts(s, *m, nowMs);  // stepInfo 0x40 only for boats attacking him
  moveAccepted(s, s.state, s.hasState, *m, nowMs);
  if (cfg_.checkCrashes && s.hasState && !fromCity && !(m->flags & SubState::Teleported))
    crashCheck(s, s.state, *m, nowMs);  // collision damage proven from the two reports
  s.state = *m;
  // A215: where each own weapon was last reported (for its end 0x0F); entries older than a minute go
  for (const WeaponEntry& e : m->weapons)
    s.weaponsSeen[uint16_t(e.type << 8 | e.id)] = {{e.pos[0], e.pos[1], e.pos[2]}, e.maxSpeed, nowMs};
  std::erase_if(s.weaponsSeen, [&](const auto& w) { return nowMs - w.second.atMs > kWeaponSeenMs; });
  // a docked SARAC stands still (FUN_004b66a0 ends its tick before the movement): moving away ends the pair
  if (s.dockedWith && sumDistance(s.state.pos, s.dockPos) > 2000) undockPair(s);
  s.hasState = true;
  ++s.stateVersion;
  s.lastAcceptMs = nowMs;
  if (cfg_.runPolice && !cfg_.combat()) policeTick(s, nowMs);  // the boats attacking him, their shots
  if (!s.towerSims.empty()) towerFlights(s, nowMs);  // the tower torpedoes up to this report
  // answer: nearby stations with a new state since the last transmission to this one
  std::vector<Candidate> cands;
  for (size_t i = 0; i < stations_.size(); ++i) {
    if (!stations_[i] || stations_[i] == s.conn) continue;
    auto it = sessions_.find(stations_[i]);
    if (it == sessions_.end() || !it->second.hasState) continue;
    const Session& o = it->second;
    const auto st = static_cast<uint16_t>(i + 1);
    auto sent = s.sent.find(st);
    Candidate c;
    c.station = st;
    c.pos = o.state.pos;
    c.newForReceiver = sent == s.sent.end() || sent->second.version != o.stateVersion;
    c.lastSentMs = sent == s.sent.end() ? 0 : sent->second.atMs;
    cands.push_back(c);
  }
  const int64_t dt = s.lastAnswerMs ? nowMs - s.lastAnswerMs : kMinReportMs;
  Sightings out;
  for (uint16_t st : selectVisible(s.state.pos, cands, answerBudget(dt, cfg_.bandwidthBytesPerSec))) {
    const Session* o = station(st);
    out.subs.push_back({st, o->state});
    s.sent[st] = {o->stateVersion, nowMs};
    if (s.weaponsShown.size() > kMaxWeaponsShown) s.weaponsShown.clear();  // ends that never came
    for (const WeaponEntry& e : o->state.weapons) s.weaponsShown.insert(uint32_t(st) << 16 | uint32_t(e.type) << 8 | e.id);
  }
  // the original server: the attacked players of the boats he observes, when he has not got their state yet
  for (int b = 0; b < 32 && !cfg_.combat(); ++b) {
    if (!(s.policeObserved >> b & 1)) continue;
    const uint16_t t = police_.at(b / 8 + 1, b % 8).target;
    const Session* o = t && t != s.station ? station(t) : nullptr;
    if (!o || !o->hasState || out.subs.size() >= kMaxSightings) continue;
    if (std::any_of(out.subs.begin(), out.subs.end(), [&](const Sighting& x) { return x.station == t; })) continue;
    if (auto it = s.sent.find(t); it != s.sent.end() && it->second.version == o->stateVersion) continue;
    out.subs.push_back({t, o->state});
    s.sent[t] = {o->stateVersion, nowMs};
  }
  s.lastAnswerMs = nowMs;
  t_.send(s.conn, encode(out), Delivery::Unreliable);
  sendMines(s);
}

// Own (decision **assumption** A216): the server owns the mines. A launch is accepted at the sender's submarine (within
// 3000 cm of its last state), at most one per 2000 ms (the launcher cool-down DAT_0061fe08); the friend tag is the
// player's city on the server, not a value of the client.
void Server::onMineLay(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeMineLay(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed mine");
  if (!s.hasState || !mines_.ready() || nowMs - s.lastMineMs < 2000 || m->damage == 0 ||
      sumDistance(m->pos, s.state.pos) > 3000) {
    ++refusedMines_;
    return;
  }
  s.lastMineMs = nowMs;
  s.lastShotMs = nowMs;  // a launch is a shot
  MineSim ms;
  ms.kind = m->kind;
  ms.pos = {float(m->pos[0]), float(m->pos[1]), float(m->pos[2])};
  const float yaw = unpackAngle(m->yaw);
  ms.dir = {std::sin(yaw), 0, std::cos(yaw)};
  ms.hspeed = std::min<int>(m->hspeed, cfg_.maxSpeedCmPerS);
  ms.damage = m->damage;
  ms.timer = m->kind == 2 ? 8000 : 10000;
  ms.manual = (m->flags & MineManual) != 0;
  ms.smart = (m->flags & MineSmart) != 0;
  ms.stealth = m->kind == 2 && (m->flags & MineStealth) != 0;
  ms.tag = s.player.city;
  mines_.lay(s.station, s.player.city, ms, s.player.index);
}

void Server::mineTick(int64_t nowMs, int64_t wallSeconds) {
  if (!mines_.ready()) return;
  if (mineClockMs_ < 0) mineClockMs_ = nowMs;
  std::vector<MineField::Ship> ships;
  for (ConnId c : stations_) {
    if (!c) continue;
    const Session& o = sessions_.at(c);
    if (!o.hasState || nowMs - o.lastAcceptMs >= 4000) continue;  // "fresh" like the proxies (4000 ms)
    ships.push_back({o.station, {float(o.state.pos[0]), float(o.state.pos[1]), float(o.state.pos[2])},
                     unpackAngle(o.state.yaw), unpackAngle(o.state.pitch), unpackAngle(o.state.roll), o.state.shipType,
                     o.player.city});
  }
  const auto war = [this](int a, int b) { return cityWar(a, b); };
  const auto atWar = [&](int owner, int a, int b) { return mineLayerAtWar(cfg_.gameMode, owner, a, b, war); };
  for (int k = 0; mineClockMs_ + 20 <= nowMs && k < 50; ++k) {  // 20 ms steps, at most 1 s per call
    mineClockMs_ += 20;
    mines_.step(ships, atWar);
  }
  if (mineClockMs_ + 20 <= nowMs) mineClockMs_ = nowMs;
  // damage like a relayed 0x06 batch from the layer; the victim applies it (Net_RecvDamage)
  for (const MineField::Hit& h : mines_.takeHits())
    if (const Session* v = station(h.victim))
      deliverHits(sessions_.at(v->conn), h.owner, {{uint8_t(h.type), uint8_t(h.origin), 0, uint8_t(h.amount)}}, nowMs);
  std::erase_if(blasts_, [&](const Blast& b) { return nowMs - b.ms > int64_t{policeRules_.blastSeconds} * 1000; });
  for (const MineField::Gone& g : mines_.takeGone()) {
    if (g.exploded)  // a 0x98 report of a police boat refers to it
      blasts_.push_back({g.id, {int32_t(std::lround(g.pos.x)), int32_t(std::lround(g.pos.y)), int32_t(std::lround(g.pos.z))},
                         g.damage, nowMs});
    const MineGone mg{g.id, {int32_t(std::lround(g.pos.x)), int32_t(std::lround(g.pos.y)), int32_t(std::lround(g.pos.z))},
                      g.exploded};
    // A259: mine damage at units (0xA0) and towers (0xA1) - the
    // original takes the damage a client reports for a mine at a unit or tower; the server owns the mines, so it deals
    // the blast itself (mineBlast at the distance to the unit on the ground, at most MaxHitDamage per blast)
    if (g.exploded && !cfg_.combat())
      for (int r = 0; r < refineries_.count(); ++r)
        for (int k = 0; k < int(refineries_.refinery(r).places.size()); ++k) {
          const RefineryPlace& p = refineries_.refinery(r).places[size_t(k)];
          if (p.level <= 0) continue;
          const double dx = wrapDelta(wrapWorld(float(p.x)), mg.pos[0]), dz = wrapDelta(wrapWorld(float(p.z)), mg.pos[2]);
          const double dy = double(mines_.groundAt(float(p.x), float(p.z))) - g.pos.y;
          const int dmg = std::min(mineBlast(g.damage, float(std::sqrt(dx * dx + dy * dy + dz * dz))), refRules_.maxHitDamage);
          if (dmg <= 0) continue;
          ++refineryMineHits_;
          applyRefineryDamage(r, k, dmg, nowMs, wallSeconds);
        }
    // A262: the original server (0xA2) the same way: the box within 2500 cm of the blast
    // (full below 1500, else a third, FUN_0051bd60; the platform's ground as its height), at most MaxHitDamage
    if (g.exploded && !cfg_.combat())
      for (int i = 0; i < outposts_.count(); ++i)
        for (int k = 0; k < int(outposts_.state(i).slots.size()); ++k) {
          if (!outposts_.state(i).slots[size_t(k)].box) continue;
          const OutpostPart& p = outposts_.layout(i).platforms[size_t(k)];
          const double dx = wrapDelta(wrapWorld(float(p.x)), mg.pos[0]), dz = wrapDelta(wrapWorld(float(p.z)), mg.pos[2]);
          const double dy = double(mines_.groundAt(float(p.x), float(p.z))) - g.pos.y;
          const int dmg = std::min(outpostBoxBlast(g.damage, float(std::sqrt(dx * dx + dy * dy + dz * dz))),
                                   outpostRules_.maxHitDamage);
          if (dmg <= 0) continue;
          ++outpostMineHits_;
          applyOutpostDamage(i, k, dmg, nullptr, nowMs);
        }
    // to everybody who knows the mine, and for the explosion picture to everybody within sight of it
    for (auto& [c, o] : sessions_) {
      const bool knew = o.minesKnown.erase(g.id) > 0;
      if (o.loggedIn && (knew || (g.exploded && o.hasState && sumDistance(mg.pos, o.state.pos) <= kSightRange)))
        t_.send(c, encode(mg), Delivery::Reliable);
    }
  }
}

// mines within sight of the station that are new to it or changed since (at most kMaxMineInfos per answer)
void Server::sendMines(Session& s) {
  MineList out;
  for (const MineField::Entry& e : mines_.mines()) {
    const int32_t p[3] = {int32_t(std::lround(e.m.pos.x)), int32_t(std::lround(e.m.pos.y)), int32_t(std::lround(e.m.pos.z))};
    if (sumDistance(p, s.state.pos) > kSightRange) continue;
    auto it = s.minesKnown.find(e.id);
    if (it != s.minesKnown.end() && it->second == e.version) continue;
    if (out.mines.size() >= kMaxMineInfos) break;
    uint8_t f = 0;
    if (e.m.manual) f |= MineManual;
    if (e.m.smart) f |= MineSmart;
    if (e.m.stealth) f |= MineStealth;
    if (e.m.fixed) f |= MineFixed;
    if (e.m.settled) f |= MineSettled;
    if (mineArmed(e.m)) f |= MineArmed;
    out.mines.push_back({e.id, e.owner, uint8_t(e.m.kind), {p[0], p[1], p[2]}, f});
    s.minesKnown[e.id] = e.version;
  }
  if (!out.mines.empty()) t_.send(s.conn, encode(out), Delivery::Reliable);
}

// A280: every mission message also goes into the receiver's copy of its list (Session::missions), with the
// client's rule (0x72 FUN_0047f140 / 0x74 FUN_0047f210)
static void noteMission(std::vector<sarac::CityMission>& list, int city, int ware, bool done, int32_t rest,
                        int32_t price) {
  if (done) sarac::removeMission(list, city, ware);
  else sarac::setMission(list, {city, ware, price, rest});
}

void Server::sendMissionEvents() {
  for (const MissionEvent& e : economy_.takeEvents())
    if (!cfg_.combat()) {  // the original server send only in the full game (+8 bit 7 clear)
      sendToAll(net::encode(net::CityMission{uint8_t(e.city), e.ware, uint8_t(e.done), e.rest, e.price}));
      for (ConnId c : stations_)
        if (auto it = sessions_.find(c); c && it != sessions_.end())
          noteMission(it->second.missions, e.city, e.ware, e.done, e.rest, e.price);
    }
}

void Server::sendMissions(Session& s) {
  if (cfg_.combat() || !economy_.loaded()) return;
  for (int c = 1; c <= CityEconomy::kMissionCities; ++c)
    for (const CityMissionState& m : economy_.city(c).missions)
      if (m.ware != 0) {
        t_.send(s.conn, net::encode(net::CityMission{uint8_t(c), m.ware, 0, m.rest, m.price}), Delivery::Reliable);
        noteMission(s.missions, c, m.ware, false, m.rest, m.price);
      }
}

void Server::sendToAll(const std::vector<uint8_t>& m) {
  for (ConnId c : stations_)
    if (c) t_.send(c, m, Delivery::Reliable);
}

net::TeamScores Server::teamScores() const {
  net::TeamScores t = teams_;
  for (auto& tm : t.team) tm.members = 0;
  // **assumption** A210: members = players of the team logged in now (original: +1 at each login up to a maximum)
  for (ConnId c : stations_) {
    if (!c) continue;
    auto it = sessions_.find(c);
    if (it != sessions_.end() && it->second.player.city >= 1 && it->second.player.city <= 4)
      ++t.team[it->second.player.city - 1].members;
  }
  return t;
}

// A215: the original 0x01 (FUN_004a33c0) sets = 0 on every copy of the leaving station; the next
// tick of a torpedo copy (FUN_00529840) explodes it where it flies (FUN_00549140(.., 1)). The mines are the server's
// (A216): those near the torpedoes of his last accepted report that have not ended go off once, at the place the copy
// has reached (reported place + direction * speed * time since the report, at most kWeaponLeftMs; **approximation**:
// the receivers tick their copies with the mean speed up to the maximum) - only within sight of his submarine.
void Server::ownerGoneWeapons(Session& s, int64_t nowMs) {
  if (!s.hasState || s.inCity) return;
  for (const WeaponEntry& e : s.state.weapons) {
    if (e.type != 1 && e.type != 2 && e.type != 0x13) continue;
    const auto seen = s.weaponsSeen.find(uint16_t(e.type << 8 | e.id));
    if (seen == s.weaponsSeen.end()) continue;  // ended (0x0F) since
    const auto w = net::toStep(e);
    const float t = float(std::clamp<int64_t>(nowMs - seen->second.atMs, 0, kWeaponLeftMs)) / 1000.0f;
    const float v = float(e.speed) * t;
    const int32_t at[3] = {int32_t(w.pos.x + w.dir.x * v), int32_t(w.pos.y + w.dir.y * v), int32_t(w.pos.z + w.dir.z * v)};
    if (sumDistance(at, s.state.pos) > kSightRange) continue;
    mines_.triggerNear({float(at[0]), float(at[1]), float(at[2])}, 500);
    ++goneWeaponBlasts_;
  }
  s.weaponsSeen.clear();
}

// Original 0x06: the server relays damage batches without deciding. Own (A210): both must be at sea and
// within sight of each other, else the batch is dropped.
void Server::onHits(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeHits(data, false);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed hits");
  const Session* target = station(m->station);
  if (!target || target == &s || !s.hasState || !target->hasState ||
      sumDistance(s.state.pos, target->state.pos) > kSightRange) {
    ++refusedHits_;
    return;
  }
  // own (A220): ramming (type 10) checked with the client's rules (game/ram_sim.h) on the last reports -
  // contact, the 3000-ms lock per pair, the damage the speeds allow (FUN_004bf6b0 with the face the
  // server finds), the face as the zone
  const ShipInfo* ri = mines_.ship(s.state.shipType);
  const ShipInfo* vi = mines_.ship(target->state.shipType);
  std::vector<HitEntry> entries;
  bool ramOpen = false, ramSeen = false;
  int ramLeft = 0, ramFaceZone = 0, ramGiven = 0;
  for (const HitEntry& e : m->entries) {
    // A215: the damage type of a torpedo is its - heavy 2, shock 0x13 (drains the target's energy,
    // FUN_004bf7b0 case 0x13); such an entry needs that launcher installed in the server's inventory of the shooter
    if ((e.kind == 2 || e.kind == 0x13) && !inv::launcherInstalled(s.items, game_.catalog(), inv::launcherAmmoFor(e.kind))) {
      ++refusedHits_;
      continue;
    }
    // A215: the harpoon ( = 3) hurts a SARAC only as the guided one (upgrade 4, FUN_00524860 -> the
    // guided torpedo tick); the plain harpoon (FUN_005231f0) damages animals only - so a type 3 entry needs a harpoon
    // launcher with upgrade 4 installed
    if (e.kind == 3 && !inv::launcherInstalled(s.items, game_.catalog(), inv::launcherAmmoFor(3), 4)) {
      ++refusedHits_;
      continue;
    }
    if (e.kind != 10) {
      entries.push_back(e);
      continue;
    }
    if (!ramSeen) {
      ramSeen = true;
      if (ri && vi) {
        // A288: the reports moved on to the hit's arrival, the highest speeds and the closest approach of
        // the reports within RamSpeedWindowMs (measured with real clients: selftest ramHonest)
        const RamTolerance tol{cfg_.ramContactSlackCm, cfg_.ramContactSpeedPercent, cfg_.ramImpactSlackCm,
                               cfg_.ramImpactSpeedPercent, cfg_.ramExtrapolateMs, cfg_.ramSpeedWindowMs};
        const std::vector<RamTrace> ha = ramTraces(s), hb = ramTraces(*target);
        const RamVerdict v = ramVerdict(s.state, *ri, target->state, *vi, nowMs, tol, &ha, &hb);
        const bool locked = s.ramLast == target->station && nowMs - s.ramLastMs < 3000;
        // the client sends nothing for a contact without damage, so the lock starts with an accepted entry
        ramOpen = v.contact && !locked && v.limit > 0;
        ramLeft = v.limit;
        ramFaceZone = v.face;
        if (ramOpen) {
          s.ramLast = target->station;
          s.ramLastMs = nowMs;
        }
      }
    }
    if (!ramOpen || ramLeft <= 0) {
      ++refusedHits_;
      continue;
    }
    HitEntry r = e;
    r.amount = static_cast<uint8_t>(std::min<int>(e.amount, ramLeft));
    r.value = static_cast<uint8_t>(ramFaceZone);
    if (r.amount < e.amount) ++refusedHits_;
    ramLeft -= r.amount;
    ramGiven += r.amount;
    entries.push_back(r);
  }
  // A292: the rammer's own damage (FUN_004b66a0 0x4b7552..: FUN_004bf6b0(impact, 1 / 2 by its point))
  // from the same impact: the damage to the victim's face (1 = front / 200, else / 50) gives impact >= 750 + that;
  // own >= (impact - 750) / 200. Towing, the own damage of the low points goes to the towed SARAC instead.
  if (ramGiven > 0 && cfg_.checkCrashes && !s.towing) {
    const int own = ramFaceZone == 1 ? ramGiven : ramGiven / 4;
    if (own > 0) expectEnv(s, 3, target->station & 0xFF, 1, own, nowMs);
  }
  if (entries.empty()) return;
  deliverHits(sessions_.at(target->conn), s.station, entries, nowMs);
}

// A281: every hit the server delivers is booked on its copy of the victim's ship and cargo (damage book):
// numbered (HitsTaken::seq), booked when the victim's cargo report confirms it (hitsApplied) or after hitAckMs. Only
// for a SARAC at sea (the client ignores hits off the sea / in the capsule: World::applyRemoteHit, main.cpp atSea).
void Server::deliverHits(Session& target, uint16_t from, const std::vector<HitEntry>& entries, int64_t nowMs) {
  Hits out{from, entries, target.hitSeq};
  if (target.hasState && !target.inCity && !target.destroyed && target.killDueMs < 0) {
    out.seq = ++target.hitSeq;
    for (const HitEntry& e : entries)
      target.pendingHits.push_back({out.seq, from, e.kind, e.value, e.amount, nowMs});
  }
  t_.send(target.conn, encode(out, true), Delivery::Reliable);
}

// books the pending hits up to seq upTo on the server's copy with the client's damage function (inv::applyDamage,
// World::damageShip) - with hitKlpPad extra KLP shares a lower bound of what the client must hold. A booked damage that
// destroys the SARAC (ShipSystems::destroyed, FUN_004bf7b0) expects its Destroyed within hitKillGraceMs.
bool Server::bookHits(Session& s, uint32_t upTo, int64_t nowMs) {
  if (s.pendingHits.empty() || s.pendingHits.front().seq > upTo) return false;
  Player p;
  const bool ok = game_.playerOf(s.player.saracType, s.items, s.ship, p);
  uint16_t last = 0;
  while (!s.pendingHits.empty() && s.pendingHits.front().seq <= upTo) {
    const Session::PendingHit h = s.pendingHits.front();
    s.pendingHits.erase(s.pendingHits.begin());
    if (!ok) continue;
    inv::applyDamage(p, game_.catalog(), h.amount, h.zone, h.kind, cfg_.hitKlpPad + int(s.granted.size()));
    last = h.from;
  }
  if (!ok) return false;
  s.items = inv::itemsOf(p);
  if (s.shipKnown) s.ship = inv::shipOf(p);
  if (p.ship.destroyed() && s.killDueMs < 0) {
    s.killDueMs = nowMs + cfg_.hitKillGraceMs;
    s.killShooter = last;
    s.lifeKill = false;
    s.pendingHits.clear();  // destroyed: later hits do not count (the client ignores them, World::applyRemoteHit)
  }
  return true;
}

// hits not confirmed within hitAckMs: booked by the server, its copy goes to the client; a SARAC the booked damage
// destroyed without its own Destroyed within hitKillGraceMs: destroyed by the server (KillNotice, the client follows)
void Server::hitTick(int64_t nowMs) {
  for (auto& [c, s] : sessions_) {
    if (!s.loggedIn || s.closing) continue;
    if (!s.pendingHits.empty() && nowMs - s.pendingHits.front().ms >= cfg_.hitAckMs) {
      uint32_t upTo = 0;
      for (const Session::PendingHit& h : s.pendingHits)
        if (nowMs - h.ms >= cfg_.hitAckMs) upTo = h.seq;
      if (bookHits(s, upTo, nowMs)) {
        ++refusedHitAcks_;
        saveCargo(s);
        sendCargo(s);
      }
    }
    if (s.killDueMs >= 0 && nowMs >= s.killDueMs) {
      s.killDueMs = -1;
      if (!s.hasState || s.destroyed) continue;
      ++forcedKills_;
      // out of oxygen = Net_SendDestroyed with damage type 0xB and no shooter (destroyedReport: 0x0E)
      net::Destroyed d = s.lifeKill ? destroyedReport(0, 0xB) : net::Destroyed{};
      if (s.lifeKill) ++oxygenKills_;
      else {
        d.shooter = s.killShooter;
        d.cause = CauseKilled;
      }
      s.lifeKill = false;
      bookDestroyed(s, d);
      s.forcedDestroyed = true;
    }
  }
}

// A285: oxygen and energy units of one kind (0 oxygen, 1 energy; ShipSystems::Tank) in the ship's tanks and
// the cargo's (a cargo tank with fill -1 is full)
static int lifeUnits(const Catalog& cat, const inv::Items& items, const inv::Ship* ship, int kind) {
  int u = 0;
  auto kindOf = [&](int id) {
    const CatalogItem* it = cat.find(id);
    return it ? ShipSystems::tankFromItem(*it).kind : -1;
  };
  if (ship)
    for (const inv::ShipPart& p : *ship)
      if (p.kind == 2 && kindOf(p.id) == kind) u += std::max(0, p.fill);
  for (const inv::Item& e : items)
    if (kindOf(e.id) == kind)
      if (const CatalogItem* it = cat.find(e.id)) u += e.fill < 0 ? it->fillMax : std::min(e.fill, it->fillMax);
  return u;
}

// A285: life support of the server's copy (CARGO_SPACE FUN_00415f30 every 20-ms tick of the player update,
// World::update -> LifeSupport::update) - the time since the last report at sea with that report's inputs, a lower
// bound of the client's consumption: the engine without its throttle share, no light, the installed artifacts, a
// running jammer (FUN_0041f3e0). Not in combat games (World: no life support), not in a city, not destroyed / in the
// capsule. Without energy (FUN_004077d0: == 0) the jammer, the artifact effects and the engine are off - the
// server drops those bits.
void Server::lifeReport(Session& s, SubState& m, bool fromCity, int64_t nowMs) {
  const bool suspect = cfg_.checkLife && throttleSuspect(s, m, nowMs);
  s.throttleBad = suspect;
  if (!cfg_.checkLife || cfg_.combat() || !s.started || !s.shipKnown || s.destroyed || (m.flags & SubState::Capsule) ||
      s.player.saracType < 0 || s.player.saracType >= game_.shipClasses()) {
    s.lifeMs = -1;
    s.lifePendingMs = 0;
    s.energyOut = false;
    return;
  }
  if (s.lifeMs >= 0 && !fromCity) s.lifePendingMs += std::clamp<int64_t>(nowMs - s.lifeMs, 0, cfg_.lifeGapMs);
  s.lifeMs = nowMs;
  if (suspect && !fromCity) {  // the time since the last report at full throttle with the engines on
    ++correctedThrottle_;
    s.lifeIn.engines = true;
    s.lifeIn.throttlePct = 100;
    lifeFlush(s, nowMs);
  }
  LifeSupport::Input in;
  in.engines = (m.flags & SubState::Engine) != 0;
  in.throttlePct = m.throttlePct;  // v47
  in.lightMode = m.light;
  in.docked = m.towedBy != 0;
  for (const inv::Item& e : s.items)
    if (const CatalogItem* it = e.state == 2 ? game_.catalog().find(e.id) : nullptr;
        it && it->artifact != CatalogItem::Artifact::None)
      ++in.artifacts;
  in.extraPerMin = (m.flags & SubState::Jammer) ? LifeSupport::kJammerPerMin : 0;
  // the time so far ran with the inputs of the last report; booked when they change or every second
  const bool same = in.engines == s.lifeIn.engines && in.docked == s.lifeIn.docked &&
                    in.throttlePct == s.lifeIn.throttlePct && in.lightMode == s.lifeIn.lightMode &&
                    in.artifacts == s.lifeIn.artifacts && in.extraPerMin == s.lifeIn.extraPerMin;
  if (!same || s.lifePendingMs >= 1000) lifeFlush(s, nowMs);
  s.lifeIn = in;
  constexpr uint32_t kPowered = SubState::Jammer | SubState::kArtifactFlags | SubState::Engine;
  if (s.energyOut && (m.flags & kPowered)) {
    m.flags &= ~kPowered;
    ++energyBits_;
  }
}

// A287: the used time of every installed artifact (World::updateArtifacts FUN_00407840: +20 ms per tick at
// sea while the SARAC has energy and is not destroyed - all kinds, also in combat games) - the time since the last
// report at sea (at most LifeGapMs, not over a city stay), without energy of the server's copy none. An
// artifact used up beyond ArtifactSlackMs goes (FUN_0040eaa0; the client removes it at its lifetime). Saved at most
// every ArtifactSaveMs.
void Server::artifactTick(Session& s, const net::SubState& m, bool fromCity, int64_t nowMs) {
  if (s.destroyed || (m.flags & SubState::Capsule)) {
    s.artMs = -1;
    return;
  }
  const int64_t dt = s.artMs >= 0 && !fromCity ? std::clamp<int64_t>(nowMs - s.artMs, 0, cfg_.lifeGapMs) : 0;
  s.artMs = nowMs;
  if (dt <= 0 || s.energyOut) return;
  const bool any = std::any_of(s.items.begin(), s.items.end(), [&](const inv::Item& e) {
    const CatalogItem* it = e.state == 2 ? game_.catalog().find(e.id) : nullptr;
    return it && it->artifact != CatalogItem::Artifact::None;
  });
  if (!any) return;
  s.artDirty = true;
  if (inv::useArtifacts(s.items, game_.catalog(), int(dt), cfg_.artifactSlackMs)) {
    ++artifactsExpired_;
    s.artDirty = false;
    s.artSavedMs = nowMs;
    saveCargo(s);
    return sendCargo(s);
  }
  if (nowMs - s.artSavedMs >= cfg_.artifactSaveMs) {
    s.artDirty = false;
    s.artSavedMs = nowMs;
    saveCargo(s);
  }
}

// A288: the noise (status byte, Player) the others' sonar hears, computed by the server with the
// client's rule (game/sensor_rules.h, FUN_004bfab0 / FUN_00415a10) from the reported throttle, silent running and
// relief sonar and its own copy of the ducts. Silent running (stopControls: throttle 0, engines off) only standing
// still on the throttle; the relief sonar not when silent, in the capsule or without energy (FUN_004be720); a throttle
// the way contradicts (throttleSuspect) counts as full. Without the game data: the class's range (A220).
void Server::noiseCheck(Session& s, net::SubState& m, int64_t nowMs) {
  const int cls = m.shipType;
  if (!cfg_.checkNoise || !game_.ready() || cls < 0 || cls >= int(game_.classes().size())) {
    if (const ShipInfo* si = mines_.ship(m.shipType)) {
      const auto [lo, hi] = noiseBounds(*si);
      const int n = std::clamp<int>(m.noise, lo, hi);
      if (n != m.noise) {
        m.noise = static_cast<uint8_t>(n);
        ++correctedStates_;
      }
    }
    return;
  }
  if ((m.flags & SubState::Silent) &&
      (m.throttlePct != 0 || (m.flags & (SubState::Engine | SubState::Capsule)) || s.throttleBad)) {
    m.flags &= ~SubState::Silent;
    ++correctedStates_;
  }
  if ((m.flags & SubState::Relief) && ((m.flags & (SubState::Silent | SubState::Capsule)) || s.energyOut)) {
    m.flags &= ~SubState::Relief;
    ++correctedStates_;
  }
  moveLimits(s, cls, nowMs);
  const int thr = s.throttleBad ? 100 : m.throttlePct;
  const SensorValues v = sensorValuesOf(game_.classes()[size_t(cls)], (m.flags & SubState::Silent) != 0, thr,
                                        (m.flags & SubState::Relief) != 0, &s.limitsPlayer.ship);
  const int n = std::clamp(v.noise, 0, 255);
  if (n != m.noise) {
    m.noise = static_cast<uint8_t>(n);
    ++correctedNoise_;
  }
}

// books the pending time on the server's copy (LifeSupport::update on a player built from it); out of oxygen
// (Player, the capsule FUN_004bb400) the station must report its destruction within HitKillGraceMs, else the
// server destroys it (hitTick, as a destroying hit)
void Server::lifeFlush(Session& s, int64_t nowMs) {
  if (s.lifePendingMs <= 0) return;
  const int64_t ms = s.lifePendingMs;
  s.lifePendingMs = 0;
  Player p;
  if (!game_.playerOf(s.player.saracType, s.items, s.ship, p)) return;
  const ShipClass& cls = game_.classes()[size_t(s.player.saracType)];
  const int o0 = s.life.oxygenUnits(p.ship), e0 = s.life.energyUnits(p.ship);
  for (int64_t left = ms; left > 0; left -= 1000) s.life.update(p.ship, cls, s.lifeIn, float(std::min<int64_t>(left, 1000)) / 1000.0f);
  if (s.life.oxygenUnits(p.ship) != o0 || s.life.energyUnits(p.ship) != e0) {
    s.ship = inv::shipOf(p);
    saveCargo(s);
  }
  s.energyOut = s.life.outOfEnergy(p.ship);
  if (s.life.outOfOxygen(p.ship) && s.killDueMs < 0 && s.hasState && !s.destroyed) {
    s.killDueMs = nowMs + cfg_.hitKillGraceMs;
    s.killShooter = 0;
    s.lifeKill = true;
  }
}

// a cargo report against the server's model: per kind at most the units of the server's copy plus its grants. More
// within LifeSlackUnits (the two models' accumulators started at different times - the server's unit went first):
// the tanks of that kind take the server's fills (lifeSynced, nothing goes back; the client follows with its own
// unit), or, moved meanwhile, -> 1 (the server's copy goes back); beyond -> 2 (refused). Fewer (the client used a unit
// the lower bound does not know yet: throttle, light, leaks, the satellite) -> taken, the server's accumulator of that
// kind starts again there.
int Server::lifeCheck(Session& s, inv::Items& items, inv::Ship& ship, bool hasShip, int64_t nowMs) {
  if (!cfg_.checkLife || cfg_.combat() || !s.started || !s.shipKnown) return 0;
  lifeFlush(s, nowMs);
  const Catalog& cat = game_.catalog();
  auto kindOf = [&](int id) {
    const CatalogItem* it = cat.find(id);
    return it ? ShipSystems::tankFromItem(*it).kind : -1;
  };
  int verdict = 0;
  for (int kind : {0, 1}) {
    const int have = lifeUnits(cat, s.items, &s.ship, kind) + lifeUnits(cat, s.granted, nullptr, kind);
    const int now = lifeUnits(cat, items, hasShip ? &ship : &s.ship, kind);
    if (now > have + cfg_.lifeSlackUnits) {
      verdict = 2;
    } else if (now > have) {
      if (hasShip)
        for (inv::ShipPart& p : ship)
          if (p.kind == 2 && kindOf(p.id) == kind)
            for (const inv::ShipPart& q : s.ship)
              if (q.kind == 2 && q.slot == p.slot && q.id == p.id) p.fill = std::min(p.fill, q.fill);
      for (inv::Item& e : items)
        if (kindOf(e.id) == kind)
          for (const inv::Item& q : s.items)
            if (q.bay == e.bay && q.id == e.id && q.fill >= 0) e.fill = e.fill < 0 ? q.fill : std::min(e.fill, q.fill);
      if (lifeUnits(cat, items, hasShip ? &ship : &s.ship, kind) > have) verdict = std::max(verdict, 1);
      else ++lifeSynced_;
    } else if (now < have) {
      kind == 0 ? s.life.restartOxygen() : s.life.restartEnergy();
    }
  }
  return verdict;
}

// Original 0x0F (FUN_004ac130): relayed to all. Own (A215): only to the stations within sight of the
// sender, with the sender's station filled in.
// Original 0x0F ProcessWeaponEnded: relayed to all others unchecked; the receivers' copies end (FUN_004a3290), a torpedo
// copy explodes and triggers the mines near it (FUN_00529840 -> FUN_00549140(.., 1)). Own (A215): only for a
// weapon of the sender the server saw in his reports (key type/id) within its possible flight since that report, or for
// an unreported one (ended between two reports) near his submarine; once per weapon. The mines go off here once (the
// server owns them, A216); relayed to the stations in sight and to those that got entries of this weapon.
void Server::onWeaponEnded(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeWeaponEnded(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed weapon end");
  if (!s.hasState) return;
  m->station = s.station;
  const uint16_t key = uint16_t(m->type << 8 | m->id);
  // package and net share the running number (FUN_005235d0 -> FUN_00523b00)
  auto seen = s.weaponsSeen.find(key);
  if (seen == s.weaponsSeen.end() && m->type == 0x0E) seen = s.weaponsSeen.find(uint16_t(0x0F << 8 | m->id));
  const int vmax = std::max(sarac::weapons::kProjectileSpeedUpgraded, cfg_.maxSpeedCmPerS);
  bool ok = false;
  if (seen != s.weaponsSeen.end()) {
    const int v = std::max(std::min<int>(seen->second.maxSpeed, sarac::weapons::kProjectileSpeedUpgraded),
                           cfg_.maxSpeedCmPerS);
    const int64_t dt = std::clamp<int64_t>(nowMs - seen->second.atMs + kStatusGapMs, 0, kWeaponSeenMs);
    ok = sumDistance(m->pos, seen->second.pos.data()) <= 2 * v * dt / 1000 + kWeaponEndSlack;
    if (ok && m->type != 0x0E) s.weaponsSeen.erase(seen);
  } else {
    const int64_t dt = std::clamp<int64_t>(nowMs - s.lastAcceptMs + kStatusGapMs, 0, 2 * kStatusGapMs);
    ok = sumDistance(m->pos, s.state.pos) <= 2 * vmax * dt / 1000 + kWeaponEndSlack;
  }
  if (!ok) {
    ++refusedWeaponEnds_;
    return;
  }
  // FUN_00549140 (500): a mine at the end point goes off; package, harpoon and net copies end without an explosion
  const bool torpedo = m->type == 1 || m->type == 2 || m->type == 0x13;
  if (torpedo && sumDistance(m->pos, s.state.pos) <= kSightRange)
    mines_.triggerNear({float(m->pos[0]), float(m->pos[1]), float(m->pos[2])}, 500);
  const auto out = encode(*m);
  const uint32_t shown = uint32_t(s.station) << 16 | uint32_t(m->type) << 8 | m->id;
  for (ConnId c : stations_) {
    if (!c || c == s.conn) continue;
    auto it = sessions_.find(c);
    if (it == sessions_.end() || !it->second.hasState) continue;
    const bool had = it->second.weaponsShown.erase(shown) > 0;
    if (had || sumDistance(s.state.pos, it->second.state.pos) <= kSightRange) t_.send(c, out, Delivery::Reliable);
  }
}

// Original 0x07 -> the original server: statistics per cause, notice to all. Own (A210): a shooter
// who is not logged in or not within sight of the victim gets no credit (counted as without shooter).
void Server::onDestroyed(Session& s, const std::vector<uint8_t>& data) {
  auto m = decodeDestroyed(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed exit code");
  // A281: the server already destroyed this SARAC (damage book) - its own late report is not booked again
  if (s.forcedDestroyed && m->cause >= CauseCrash) return;
  bookDestroyed(s, *m);
}

void Server::bookDestroyed(Session& s, const net::Destroyed& md) {
  const net::Destroyed* m = &md;
  Session* shooter = nullptr;
  if (m->shooter && m->shooter != s.station) {
    if (const Session* o = station(m->shooter))
      if (o->hasState && s.hasState && sumDistance(s.state.pos, o->state.pos) <= kSightRange)
        shooter = &sessions_.at(o->conn);
  }
  if (m->cause == CauseLeaveCity) s.player.city = 0;  // original: city membership cleared / set
  if (m->cause == CauseJoinCity && m->city >= 1 && m->city <= 4) {
    // a new agent's first city brings the start capital of State_SelectCityDone FUN_00476db0, computed here
    // from the server's member counts (the original client computed it from 0x0E and reported it with 0x04)
    if (cfg_.gameMode != kTeamCombat && cfg_.gameMode != kFreeForAll && s.player.city == 0 && s.player.account == 0 &&
        !s.started) {
      const CityInfo ci = cityInfo();
      s.player.account = startCapital(ci.members, m->city);
      s.started = true;
      s.player.city = m->city;
      // A259: the start equipment is the server's as well (FrontEnd::newAgent -> Cargo_AddDevToFixCargoNum
      // FUN_004188f0 with the rank of the server's points); from here on items appear only through the server
      Player p = game_.emptyPlayer(s.player.saracType);
      cargo::startEquipment(p, game_.catalog(), game_.vfs(), false, true,
                            rankFor(game_.ranks(), std::max<long long>(s.player.score, 0)) == 0);
      s.items = inv::itemsOf(p);
      s.ship = inv::shipOf(p);
      s.shipKnown = true;
      s.granted.clear();
      saveCargo(s);
      sendCargo(s);
    }
    s.player.city = m->city;
  }
  if (m->cause == CauseLeaveCity || m->cause == CauseJoinCity) {
    sendToAll(encode(playerInfo(s)));
    outpostPlayerChanged(s);  // the original server: 0x7B for his boxes
    try {
      players_.update(s.player);  // the member counts read the records
    } catch (const db::Error&) {
    }
    sendToAll(encode(cityInfo()));
  }
  // without a (valid) shooter the original counts the reporter as both stations; OpenSARAC (A210) books a kill or a
  // mutual destruction without a shooter as "downed" only, so nobody credits himself with a kill
  uint8_t cause = m->cause;
  if (!shooter && (cause == CauseKilled || cause == CauseMutual)) cause = CauseDowned;
  Session& first = shooter ? *shooter : s;
  Stats a{first.player.kills, first.player.downed, first.player.crashes}, b{s.player.kills, s.player.downed, s.player.crashes};
  applyExitCause(cause, a, shooter ? &b : nullptr, first.player.city - 1, s.player.city - 1,
                 cfg_.gameMode == kTeamCombat, teams_);
  auto store = [&](Session& x, const Stats& st) {
    x.player.kills = st.kills;
    x.player.downed = st.downed;
    x.player.crashes = st.crashes;
    try {
      players_.update(x.player);
    } catch (const db::Error&) {
      // kept in memory, saved again at logout
    }
  };
  store(first, a);
  if (shooter) store(s, b);
  // A275: FUN_004be760(1) - the beacon takes the points before the penalty of the destruction (the client
  // sets it free before the server's 0x91 arrives) and the last position
  if (m->cause >= CauseCrash) dropBeacon(s);
  if (m->cause >= CauseCrash) killScores(s, shooter);
  if (m->cause >= CauseCrash) {
    freePolice(s, lastNowMs_);
    animals_.freeStation(s.station);  // own (A264): his animals give up
    s.destroyedMs = lastNowMs_;  // a tower kill (0x8D) needs this
    s.destroyedCause = m->cause;
    s.hasState = false;  // destroyed: the next report starts anew (respawn)
    s.destroyed = true;  // the escape capsule may be reported (A220)
    s.pendingHits.clear();  // a destroyed SARAC takes no further damage
    s.killDueMs = -1;
    s.lifeKill = false;
    s.lifeMs = -1;  // no life support until the next report at sea
    s.lifePendingMs = 0;
    if (s.dockedWith) undockPair(s);
    endTow(s);  // Player_Destroyed FUN_004be760: FUN_004c3340 / vtable
  }
  KillNotice n{m->cause, s.station, shooter ? shooter->station : uint16_t(0), m->city, s.player.name,
               shooter ? shooter->player.name : std::string()};
  sendToAll(encode(n));
}

void Server::reject(Session& s, int reason, const std::string& text) {
  t_.send(s.conn, encode(Reject{static_cast<RejectReason>(reason), text}), Delivery::Reliable);
  s.closing = true;
  dropQueue_.push_back(s.conn);
}

Server::Session* Server::sessionOf(uint16_t st) {
  const Session* o = station(st);
  return o ? &sessions_.at(o->conn) : nullptr;
}

void Server::undockPair(Session& s) {
  std::erase_if(trades_, [&](const PendingTrade& t) { return t.from == s.station || t.to == s.station; });  // A243
  if (const uint16_t id = tradeRoomOf(s.station)) closeTradeRoom(id, 0);  // A242
  if (Session* p = sessionOf(s.dockedWith)) {
    if (p->dockedWith == s.station) {
      t_.send(p->conn, encode(DockRelease{s.station}), Delivery::Reliable);
      p->dockedWith = 0;
    }
  }
  t_.send(s.conn, encode(DockRelease{s.dockedWith}), Delivery::Reliable);
  s.dockedWith = 0;
}

// Original 0x1C (FUN_004ac420 from Player_DockToPlayer): relayed to the asked station. Own (A220): only with
// both docking devices out, no capsule, contact and the nose-to-nose pose the server computes from the asker's report;
// neither may be docked to somebody else.
void Server::onDockRequest(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeDockRequest(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed dock request");
  Session* t = sessionOf(m->station);
  const ShipInfo* ai = s.hasState ? mines_.ship(s.state.shipType) : nullptr;
  const ShipInfo* bi = t && t->hasState ? mines_.ship(t->state.shipType) : nullptr;
  if (!t || t == &s || !ai || !bi || s.dockedWith || (t->dockedWith && t->dockedWith != s.station) ||
      !dockPlausible(s.state, *ai, t->state, *bi, *m, cfg_.dockContactSlackCm, cfg_.dockPosSlackCm)) {
    ++refusedDocks_;
    return;
  }
  s.dockAsked = t->station;
  s.dockAskedMs = nowMs;
  std::copy(std::begin(m->pos), std::end(m->pos), s.dockAskedPos);
  DockRequest out = *m;
  out.station = s.station;
  t_.send(t->conn, encode(out), Delivery::Reliable);
}

// Original 0x1D (FUN_004ac480): only as the answer to a request of that station younger than 5000 ms (its wait 3000 ms
// plus the way there and back, A220) or within the docked pair; the pair is docked from now on
void Server::onDockAccept(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeDockAccept(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed dock accept");
  Session* a = sessionOf(m->station);
  const bool asked = a && a->dockAsked == s.station && nowMs - a->dockAskedMs <= 5000;
  const bool pair = a && a->dockedWith == s.station && s.dockedWith == a->station;
  if (!asked && !pair) {
    ++refusedDocks_;
    return;
  }
  if (asked) {
    a->dockAsked = 0;
    a->dockedWith = s.station;
    s.dockedWith = a->station;
    std::copy(std::begin(a->state.pos), std::end(a->state.pos), a->dockPos);
    std::copy(std::begin(a->dockAskedPos), std::end(a->dockAskedPos), s.dockPos);
  }
  t_.send(a->conn, encode(DockAccept{s.station}), Delivery::Reliable);
}

// Original 0xB8 (FUN_004ae570 from FUN_004c06e0): only within the docked pair
void Server::onDockRelease(Session& s, const std::vector<uint8_t>& data) {
  auto m = decodeDockRelease(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed dock release");
  Session* p = sessionOf(m->station);
  if (!p || s.dockedWith != p->station || p->dockedWith != s.station) {
    ++refusedDocks_;
    return;
  }
  s.dockedWith = 0;
  p->dockedWith = 0;
  std::erase_if(trades_, [&](const PendingTrade& t) { return t.from == s.station || t.to == s.station; });  // A243
  if (const uint16_t id = tradeRoomOf(s.station)) closeTradeRoom(id, 0);  // A242
  t_.send(p->conn, encode(DockRelease{s.station}), Delivery::Reliable);
}

// A223: the winch tow. Original 0xA7 / 0xA8 / 0xA9 relayed to one, 0x2D to all, unchecked;
// OpenSARAC checks the client's rules on the last accepted reports (server/ram_check.h) and keeps the pairs: a request
// only from a tower ready (FUN_004c3190) to a towable SARAC (FUN_00528cb0) within the kingpin's reach, neither docked,
// towing nor towed, 4000 ms after the tower's last release; a refused request is answered with 0xA9 at once.
void Server::onTowRequest(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeTowRequest(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed tow request");
  Session* t = sessionOf(m->station);
  const ShipInfo* bi = t && t->hasState ? mines_.ship(t->state.shipType) : nullptr;
  const bool combat = cfg_.gameMode == kTeamCombat || cfg_.gameMode == kFreeForAll;  // no winch (FUN_004604a0)
  if (!t || t == &s || !s.hasState || !bi || combat || s.destroyed || t->destroyed || s.dockedWith || t->dockedWith ||
      s.towing || s.towedBy || t->towing || t->towedBy || nowMs - s.towReleaseMs < 4000 || !towerReady(s.state) ||
      !towable(t->state) || !towReach(s.state, t->state, *bi)) {
    ++refusedTows_;
    t_.send(s.conn, encode(TowAnswer{m->station, false}), Delivery::Reliable);
    return;
  }
  s.towAsked = t->station;
  s.towAskedMs = nowMs;
  t_.send(t->conn, encode(TowRequest{s.station}), Delivery::Reliable);
}

// 0xA8 / 0xA9: only as the answer to a request of that station younger than 12000 ms (its wait 10000 ms + the way);
// accepted only if the answering one is still towable (FUN_004c30f0) - then the pair exists. An acceptance the server
// refuses unhooks the answering one again (0x2D from the asker).
void Server::onTowAnswer(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeTowAnswer(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed tow answer");
  Session* a = sessionOf(m->station);
  if (!a || a->towAsked != s.station || nowMs - a->towAskedMs > 12000) {
    ++refusedTows_;
    if (m->accept) t_.send(s.conn, encode(TowRelease{m->station}), Delivery::Reliable);
    return;
  }
  a->towAsked = 0;
  bool accept = m->accept;
  if (accept && (!s.hasState || !towable(s.state) || s.towing || s.towedBy || a->towing || a->towedBy ||
                 s.dockedWith || a->dockedWith)) {
    ++refusedTows_;
    accept = false;
    t_.send(s.conn, encode(TowRelease{a->station}), Delivery::Reliable);
  }
  if (accept) {
    a->towing = s.station;
    a->towScored = false;  // a new tow may bring its points once
    s.towedBy = a->station;
    s.towedSinceMs = nowMs;
  }
  t_.send(a->conn, encode(TowAnswer{s.station, accept}), Delivery::Reliable);
}

// 0x2D (FUN_004ac8c0 from FUN_004c3340): the sender unhooks its towed one (station); relayed to all others with the
// sender as the station (FUN_004a5120: the towed one unhooks, kingpin copies lose their target). Also without a pair
// (the towed one may have left first); the pause starts.
void Server::onTowRelease(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeTowRelease(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed tow release");
  Session* b = sessionOf(m->station);
  if (!b || b == &s) {
    ++refusedTows_;
    return;
  }
  if (s.towing == b->station) s.towing = 0;
  if (b->towedBy == s.station) {
    b->towedBy = 0;
    b->towEndedBy = s.station;
    b->towEndedMs = nowMs;
  }
  s.towAsked = 0;
  s.towReleaseMs = nowMs;
  for (auto& [c, o] : sessions_)
    if (o.loggedIn && &o != &s) t_.send(o.conn, encode(TowRelease{s.station}), Delivery::Reliable);
}

// A276: original 0x01 with exit code 3 (Game_ExitWorld FUN_00472530: docked into city byte 4 =;
// the original server case 3: current city = byte 4, then the message to
// all). Every receiver (FUN_004a33c0) towed by that station whose home is that city takes the penalty
// FUN_004c3920(0x1E if the home is at war with any city 1..6 (FUN_004bff90), else 0x1D, rank of the own points
//), then follows into the city (DAT_00603bfc = 0, FUN_00534950(city - 1)). Own: the sender must be at that city
// (full game, started); the server books the penalty itself and ends the tow pair; relayed to all others.
void Server::onCityEntered(Session& s, const std::vector<uint8_t>& data) {
  auto m = decodeCityEntered(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed city entry");
  const int city = m->city;
  if (cfg_.combat() || !s.started || !s.hasState || !nearCity(s, city)) {
    ++refusedCityEntries_;
    return;
  }
  Session* b = s.towing ? sessionOf(s.towing) : nullptr;
  if (b && b->towedBy == s.station) {
    if (b->player.city == city && scores_.loaded()) {
      bool war = false;
      for (int k = 1; k <= 6; ++k) war = war || cityWar(k, city);  // FUN_004c3760(k): city(k) + home
      addScore(*b, war ? 0x1E : 0x1D, scores_.rankOf(uint32_t(std::max(b->player.score, 0))), false);
    }
    ++towedIntoCity_;
    b->towedBy = 0;
    b->towEndedBy = s.station;
    b->towEndedMs = lastNowMs_;
    s.towing = 0;
    s.towAsked = 0;
  }
  // A215: exit code 3 is the original 0x01 at the receivers (FUN_004a33c0) - his torpedo copies explode
  ownerGoneWeapons(s, lastNowMs_);
  s.inCity = city;  // A54: the agents' room of this city uses the radio without the jammer
  s.player.currentCity = city;  // A276: the original server case 3 = city, column CurrentCity
  try {
    players_.update(s.player);
  } catch (const db::Error&) {
    // kept in memory, saved again at logout
  }
  for (auto& [c, o] : sessions_)
    if (o.loggedIn && !o.closing && &o != &s) t_.send(o.conn, encode(CityEntered{s.station, uint8_t(city)}), Delivery::Reliable);
}

void Server::endTow(Session& s) {
  if (s.towing) {
    if (Session* b = sessionOf(s.towing); b && b->towedBy == s.station) {
      b->towedBy = 0;
      b->towEndedBy = s.station;
      b->towEndedMs = lastNowMs_;
    }
    for (auto& [c, o] : sessions_)
      if (o.loggedIn && &o != &s) t_.send(o.conn, encode(TowRelease{s.station}), Delivery::Reliable);
    s.towing = 0;
  }
  if (s.towedBy) {
    if (Session* a = sessionOf(s.towedBy); a && a->towing == s.station) a->towing = 0;
    s.towedBy = 0;
  }
  s.towAsked = 0;
}

// A221: the inventory lives on the server like the original's CargoSpace / Account, but the
// server also checks every change with the game's rules (game/inventory.h): the cargo space of the class, known items,
// artifacts only from verified pickups and their used time never lower than the server's.
CityInfo Server::cityInfo() {
  CityInfo ci;
  try {
    const auto n = players_.membersPerCity(cfg_.gameMode);
    for (int c = 1; c <= 4; ++c) ci.members[c] = n[size_t(c)];
  } catch (const db::Error&) {
  }
  for (const auto& [c, o] : sessions_)
    if (o.loggedIn && o.player.city >= 1 && o.player.city <= 4) ++ci.online[o.player.city];
  return ci;
}

// the original server: to every other station with the channel in one of its six memories; channel 1 only
// to stations that know the sender, city channels by home city or descrambler (Radio::reaches). Own check like the
// client (Radio::maySend, FUN_0041cc80): channels the sender cannot talk on are refused (counted, not relayed).
// Descrambler state (0x3C) and the sender's jammer are checked since A241.
// A284: one bucket per player for what a human types (ChatSay, ChatPrivate, ChatFind, ReportPlayer); the
// original server relays without a limit, the original client sends only on an input
bool Server::chatAllowed(const Session& s) {
  if (chatBuckets_.size() > 4096) std::erase_if(chatBuckets_, [&](const auto& e) {  // full again: forgotten
    return lastNowMs_ - e.second.lastMs > int64_t(cfg_.chatBurst) * 60000 / cfg_.chatPerMinute;
  });
  if (chatBuckets_[s.player.name].take(lastNowMs_, cfg_.chatPerMinute, cfg_.chatBurst)) return true;
  ++refusedChatFlood_;
  return false;
}

void Server::onChatSay(Session& s, const std::vector<uint8_t>& data) {
  auto m = decodeChatSay(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed chat");
  if (!chatAllowed(s)) return;
  // own (A238): a private room (from 1001) only by its members; own (A241): a jammed sender only on channel 3
  // (World::radioCommit / Radio_BeginInput FUN_0041cc80 with DAT_00603b64); A54: not while in a city - the
  // agents' room (CHAT_CIT / CHAT_PIR, DAT_005dbd44 != 0) ignores the jammer (FUN_0041cc80: DAT_00603b64 && !DAT_005dbd44)
  if (!sarac::Radio::maySend(m->channel, s.player.city) || (m->channel > 1000 && !inRoom(m->channel, s.station)) ||
      (m->channel != 3 && !tradeRooms_.count(m->channel) && !s.inCity && chatJammed(s))) {  // A242: the trade dialog may
    ++refusedChat_;
    return;
  }
  const auto relay = encode(ChatRelay{m->channel, s.station, s.player.name, m->text});
  said_.push_back({s.station, s.player.name, m->channel, m->text, lastNowMs_});  // A239: checked by reports
  while (said_.size() > kHistoryMax || (!said_.empty() && lastNowMs_ - said_.front().atMs > kHistoryMs)) said_.pop_front();
  for (auto& [id, r] : sessions_) {
    if (&r == &s || !r.loggedIn || !r.station) continue;
    if (std::find(r.chatChannels.begin(), r.chatChannels.end(), m->channel) == r.chatChannels.end()) continue;
    if (m->channel > 1000 && !inRoom(m->channel, r.station)) continue;  // own (A238): room members only
    const bool knows = r.sent.count(s.station) != 0;
    if (!sarac::Radio::reaches(m->channel, s.player.city, r.player.city, knows, hasDescrambler(r))) continue;
    t_.send(r.conn, relay, Delivery::Reliable);
  }
}

// Original 0x93 / 0x94: the server stores what the client sends (name of the reported player and lines from the client)
// and writes the report when all packets are in (the original server).
// Own (anti-manipulation, A239): one report per kReportGapMs; the reported player is taken from the server's record of
// relayed messages (his station must have spoken there, his name is the server's); every quoted line "name : text"
// is compared with that record: a '>' line must be a message of the reported player, other lines of anybody;
// unconfirmed lines are written with '?' instead of ' ' / '>'; no confirmed '>' line -> refused (refusedReports)
void Server::onReportPlayer(Session& s, const std::vector<uint8_t>& data, int64_t nowMs, int64_t wallSeconds) {
  auto m = decodeReportPlayer(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed report");
  if (!chatAllowed(s)) return;
  if (nowMs - s.lastReportMs < kReportGapMs || m->station == s.station || m->lines.empty()) {
    ++refusedReports_;
    return;
  }
  std::string about;
  for (const Said& w : said_)
    if (w.station == m->station) about = w.name;  // the latest name of that station
  if (about.empty()) {
    ++refusedReports_;
    return;
  }
  auto said = [&](const std::string& line, bool reported) {
    for (const Said& w : said_)
      if ((!reported || (w.station == m->station && w.name == about)) && line == w.name + " : " + w.text) return true;
    return false;
  };
  std::vector<std::string> lines;
  bool confirmed = false;
  for (size_t i = 0; i < m->lines.size(); ++i) {
    const std::string& l = m->lines[i];
    if (i == 0 && (l.empty() || l[0] != '>')) {  // FUN_004e5810: the channel line "Kanal n \"name\"" first
      lines.push_back(l);
      continue;
    }
    const bool mark = !l.empty() && l[0] == '>';
    const std::string body = mark ? l.substr(1) : l;
    const bool ok = said(body, mark);
    confirmed = confirmed || (mark && ok);
    lines.push_back(ok ? l : "?" + body);  // written as "?..." (the file adds ' ' only to lines without '>')
  }
  if (!confirmed) {
    ++refusedReports_;
    return;
  }
  s.lastReportMs = nowMs;
  if (reports_.write(s.player.name, about, m->subject, lines, wallSeconds)) ++reportsWritten_;
}

// the original server: the stations in order, the asker skipped; the first with the name (strncmp 0x20)
// answers 0xB4 with its station when its memories 4 / 5 ( private room, trade room, set by 0x16) are
// free, else 0xB5 with 1; nobody: 0xB5 with 0
void Server::onChatFind(Session& s, const std::vector<uint8_t>& data) {
  auto m = decodeChatFind(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed chat find");
  if (!chatAllowed(s)) return;
  // own (anti-manipulation): in a combat game the search field takes no input (FUN_004e7b50: DAT_0063971c &
  // 0x80 -> 60 = 0), so button 61 stays grey and no 0xB3 can come from the client
  if (cfg_.combat()) {
    ++refusedChat_;
    return;
  }
  std::vector<const Session*> online;
  for (const auto& [id, x] : sessions_)
    if (x.loggedIn && x.station && &x != &s) online.push_back(&x);
  std::sort(online.begin(), online.end(), [](const Session* a, const Session* b) { return a->station < b->station; });
  for (const Session* x : online)
    if (x->player.name.compare(0, 32, m->name) == 0) {
      if (x->chatChannels[4] || x->chatChannels[5]) t_.send(s.conn, encode(ChatNotFound{1}), Delivery::Reliable);
      else t_.send(s.conn, encode(ChatFound{x->station}), Delivery::Reliable);
      return;
    }
  t_.send(s.conn, encode(ChatNotFound{0}), Delivery::Reliable);
}

// Original 0x16 stores any slot <= 5 / channel. Own (anti-manipulation, A238):
// memories 0..3 only below 1000 (the number input takes 3 digits, FUN_0041d440), memory 4 only 0 or a room the station
// is in (no listening to foreign private chats), memory 5 only its trade room (A242)
void Server::onChatChannel(Session& s, const std::vector<uint8_t>& data) {
  auto m = decodeChatChannel(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed chat channel");
  // A238 / A242: memory 4 only a private room of the station, memory 5 only its trade room (docked pair)
  const bool trade = tradeRooms_.count(m->channel) != 0;
  const bool ok = m->slot < 4    ? m->channel < 1000
                  : m->slot == 4 ? (m->channel == 0 || (inRoom(m->channel, s.station) && !trade))
                                 : (m->channel == 0 || (inRoom(m->channel, s.station) && trade));
  if (!ok) {
    ++refusedChat_;
    return;
  }
  s.chatChannels[m->slot] = m->channel;
}

// Own (anti-manipulation, A241), the client's rule DAT_00603b64 (FUN_0041f230): the own jammer runs, or a fresh report
// of another SARAC at sea with its jammer is closer than 100000 (FUN_00526660, 3D distance FUN_0054d600, wrapped)
bool Server::chatJammed(const Session& s) const {
  if (!s.hasState) return false;
  if (s.state.flags & SubState::Jammer) return true;
  for (const auto& [id, o] : sessions_) {
    if (&o == &s || !o.loggedIn || !o.hasState || !(o.state.flags & SubState::Jammer)) continue;
    if (lastNowMs_ - o.lastAcceptMs > kJamFreshMs) continue;
    const double dx = wrapDelta(s.state.pos[0], o.state.pos[0]), dy = double(o.state.pos[1]) - s.state.pos[1],
                 dz = wrapDelta(s.state.pos[2], o.state.pos[2]);
    if (std::sqrt(dx * dx + dy * dy + dz * dz) < 100000.0) return true;
  }
  return false;
}

// Original 0x3C stores the client's word. Own (A241): the server takes it
// from its own copy of the inventory - FUN_00416c60, an item of type 0x27 (RADIO_DESCRAMBLER) anywhere in the cargo
bool Server::hasDescrambler(const Session& s) const {
  for (const inv::Item& e : s.items)
    if (const CatalogItem* it = game_.catalog().find(e.id); it && it->keyword == "RADIO_DESCRAMBLER") return true;
  return false;
}

bool Server::inRoom(uint16_t room, uint16_t station) const {
  auto it = rooms_.find(room);
  return it != rooms_.end() && station != 0 &&
         std::find(it->second.begin(), it->second.end(), station) != it->second.end();
}

bool Server::takeInvite(uint16_t from, uint16_t to, uint16_t room, int64_t nowMs) {
  invites_.erase(std::remove_if(invites_.begin(), invites_.end(),
                                [&](const Invite& i) { return nowMs - i.atMs > kInviteMs; }),
                 invites_.end());
  for (auto it = invites_.begin(); it != invites_.end(); ++it)
    if (it->from == from && it->to == to && it->room == room) {
      invites_.erase(it);
      return true;
    }
  return false;
}

Server::Session* Server::sessionAt(uint16_t station) {
  for (auto& [id, x] : sessions_)
    if (x.loggedIn && x.station == station) return &x;
  return nullptr;
}

// the original server (full game, rooms of up to 8): the receiver must exist (else kind 1 back);
// kind 0 / 6 with a room: the sender joins (0xB1 of him to the members, of every member to him), then forwarded;
// without a room: a new one with both, kind 0 back to the sender (with the receiver's station) and to the receiver
// (with the sender's), 0xB1 each way; kind 3 (invitation): full room -> kind 4 back, else the sender's name added and
// forwarded; kind 5: out of the room (leaveRoom); kind 7: room deleted; every other kind forwarded with the sender's
// station. Before every kind (decomp 0x2b5f1..): receiver unknown -> kind 1 back; receiver's own jammer
// (the original server, status bit 7 here) -> kind 2 back with room 0 and nothing else happens. OpenSARAC
// keeps kind 5 out of this (its receiver field is the leaver himself, FUN_0041eab0: the original would answer a
// jammed leaver with kind 2 and keep him in the room).
// Own (anti-manipulation, A238; the original trusts the client): kind 0 / 2 only as the answer to an invitation the
// server forwarded (kind 3 from the receiver to the sender, same room, <= 15 s), joining a room only when the inviter
// is in it; kind 3 with a room only from a member; kind 5 only from a member; kinds 1 / 4 are server answers (refused,
// refusedPrivate). Kinds 6 / 7: the trade room of a docked pair (A242, see onTradeRoom)
void Server::onChatPrivate(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeChatPrivate(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed private chat");
  if (!chatAllowed(s)) return;
  auto send = [&](Session& to, const ChatPrivate& c) { t_.send(to.conn, encode(c), Delivery::Reliable); };
  auto member = [&](Session& to, const Session& who, bool joined) {
    t_.send(to.conn, encode(ChatMember{who.station, uint8_t(joined), who.player.name}), Delivery::Reliable);
  };
  auto add = [](std::array<uint16_t, 8>& r, uint16_t st) {
    for (uint16_t& x : r)
      if (x == 0) { x = st; break; }
  };
  auto refuse = [&] { ++refusedPrivate_; };
  if (m->kind == 1 || m->kind == 4) return refuse();
  if (m->kind == 6 || m->kind == 7) return onTradeRoom(s, *m);
  // A242: a trade room is neither joined, invited to nor left like a private room
  if (m->room != 0 && tradeRooms_.count(m->room)) return refuse();
  if (m->kind == 5) {  // the receiver field carries the leaver's own station (FUN_0041eab0); only the room counts
    if (!inRoom(m->room, s.station)) return refuse();
    leaveRoom(s, m->room);
    return;
  }
  Session* to = sessionAt(m->station);
  if (!to) return send(s, ChatPrivate{m->station, 1, 0, {}});
  if (to == &s) return refuse();
  if (to->hasState && (to->state.flags & SubState::Jammer)) return send(s, ChatPrivate{to->station, 2, 0, {}});
  auto room = rooms_.find(m->room);
  if (m->kind == 2) {  // refusal of an invitation (FUN_0041ebb0 kind 3 -> 2)
    if (!takeInvite(to->station, s.station, m->room, nowMs)) return refuse();
    return send(*to, ChatPrivate{s.station, 2, m->room, {}});
  }
  if (m->kind == 0) {
    if (!takeInvite(to->station, s.station, m->room, nowMs)) return refuse();
    if (m->room != 0 && !inRoom(m->room, to->station)) return refuse();
    if (m->room != 0) {
      if (room == rooms_.end()) return;
      for (uint16_t st : room->second)
        if (Session* x = st ? sessionAt(st) : nullptr) {
          member(*x, s, true);
          member(s, *x, true);
        }
      add(room->second, s.station);
      return send(*to, ChatPrivate{s.station, m->kind, m->room, {}});
    }
    lastRoom_ = lastRoom_ == -1 ? 0x3E9 : lastRoom_ + 1;
    std::array<uint16_t, 8> r{};
    add(r, s.station);
    add(r, to->station);
    rooms_[uint16_t(lastRoom_)] = r;
    send(s, ChatPrivate{to->station, m->kind, uint16_t(lastRoom_), {}});
    send(*to, ChatPrivate{s.station, m->kind, uint16_t(lastRoom_), {}});
    member(*to, s, true);
    member(s, *to, true);
    return;
  }
  if (m->kind == 3) {
    if (m->room != 0 && !inRoom(m->room, s.station)) return refuse();
    if (chatJammed(s)) return refuse();  // A241: Chat_OpenPrivate FUN_004e4b00 needs DAT_00603b64 == 0
    if (m->room != 0 && room != rooms_.end() &&
        std::count_if(room->second.begin(), room->second.end(), [](uint16_t x) { return x != 0; }) == kRoomSize)
      return send(s, ChatPrivate{m->station, 4, m->room, {}});  // full: kind 4 back, nothing forwarded
    invites_.push_back({s.station, to->station, m->room, nowMs});  // only invitations that were forwarded count
    return send(*to, ChatPrivate{s.station, 3, m->room, s.player.name});
  }
}

// Trade room of two docked SARACs (dialog 0x36 React6 FUN_004ed820; client FUN_0041ebb0 cases 6 / 7):
// - Player_DockRequested FUN_004c0130 (the asked one, after 0x1D) runs case 6 with room 0 locally -> 0x17 kind 6 room 0
//   to the partner; the original server treats 6 like 0: a new room with both, kind 6 with the room to both (each
//   with the other's station), 0xB1 each way; the receiver's own jammer -> kind 2 back (the original server, every kind)
// - Player_ToggleDockingDevice FUN_004bef40 (device in) sends kind 7 with the room to the partner and runs case 7
//   locally; the server deletes the room and forwards kind 7 (the client leaves memory 5)
// Own (anti-manipulation, A242; the original only needs the receiver): kind 6 only without a room and only within the
// docked pair the server holds (0x1C / 0x1D), neither in a trade room yet; kind 7 only by a member of a trade room.
// Undocking (0xB8, destruction, logout) deletes the room as well and sends kind 7 to the members still online.
void Server::onTradeRoom(Session& s, const ChatPrivate& m) {
  auto refuse = [&] { ++refusedPrivate_; };
  if (m.kind == 7) {
    if (!tradeRooms_.count(m.room) || !inRoom(m.room, s.station)) return refuse();
    closeTradeRoom(m.room, s.station);
    return;
  }
  Session* to = sessionAt(m.station);
  if (m.room != 0 || !to || to == &s || s.dockedWith != to->station || to->dockedWith != s.station ||
      tradeRoomOf(s.station) || tradeRoomOf(to->station))
    return refuse();
  if (to->hasState && (to->state.flags & SubState::Jammer)) {
    t_.send(s.conn, encode(ChatPrivate{to->station, 2, 0, {}}), Delivery::Reliable);
    return;
  }
  lastRoom_ = lastRoom_ == -1 ? 0x3E9 : lastRoom_ + 1;
  const uint16_t id = uint16_t(lastRoom_);
  rooms_[id] = {s.station, to->station, 0, 0, 0, 0, 0, 0};
  tradeRooms_.insert(id);
  t_.send(s.conn, encode(ChatPrivate{to->station, 6, id, {}}), Delivery::Reliable);
  t_.send(to->conn, encode(ChatPrivate{s.station, 6, id, {}}), Delivery::Reliable);
  t_.send(to->conn, encode(ChatMember{s.station, 1, s.player.name}), Delivery::Reliable);
  t_.send(s.conn, encode(ChatMember{to->station, 1, to->player.name}), Delivery::Reliable);
}

uint16_t Server::tradeRoomOf(uint16_t station) const {
  for (uint16_t id : tradeRooms_)
    if (inRoom(id, station)) return id;
  return 0;
}

// the room goes; kind 7 (with the leaver's station) to every other member online, memory 5 of all cleared. leaver 0
// (undocked by the server): every member gets it with the other one's station
void Server::closeTradeRoom(uint16_t id, uint16_t leaver) {
  auto room = rooms_.find(id);
  if (room == rooms_.end()) return;
  const auto members = room->second;
  for (uint16_t st : members)
    if (Session* x = st ? sessionAt(st) : nullptr) {
      if (x->chatChannels[5] == id) x->chatChannels[5] = 0;
      if (st == leaver) continue;
      uint16_t from = leaver;
      for (uint16_t o : members)
        if (!from && o && o != st) from = o;
      t_.send(x->conn, encode(ChatPrivate{from, 7, id, {}}), Delivery::Reliable);
    }
  rooms_.erase(room);
  tradeRooms_.erase(id);
}

// Original 0x2F..0x34 (trade of a docked pair, React6): relayed to the station in the message, unchecked - the
// clients move items and credits themselves. Own (anti-manipulation, A243):
// - only within the docked pair the server holds (0x1C / 0x1D)
// - offered / given items must be in the sender's inventory copy of the server and go out as the server has
//   them (fill, damage, upgrades, ...); credits 1..account; one give at a time per sender, answered within 12000 ms
//   (the sender's own timeout, FUN_004ed820 0x2EE1)
// - an answer only from the receiver of a pending give; "taken" moves the item / credits on the server: the item
//   leaves the sender's copy (so an artifact cannot come back with his next cargo report, mergeArtifacts) and counts
//   as picked up for the receiver; credits move between the accounts
void Server::onTrade(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeTrade(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed trade");
  auto refuse = [&] { ++refusedTrade_; };
  std::erase_if(trades_, [&](const PendingTrade& t) { return nowMs - t.ms > kTradeAnswerMs; });
  Session* to = sessionAt(m->station);
  if (!to || to == &s || s.dockedWith != to->station || to->dockedWith != s.station) return refuse();
  Trade out = *m;
  out.station = s.station;
  auto forward = [&] { t_.send(to->conn, encode(out), Delivery::Reliable); };
  switch (m->kind) {
    case 0:    // offer item
    case 3: {  // give item
      const inv::Item want{m->item.bay, m->item.id, m->item.state, m->item.fill, m->item.ammo, m->item.damage,
                           m->item.upgrades, m->item.packed};
      auto it = std::find_if(s.items.begin(), s.items.end(), [&](const inv::Item& e) { return e == want; });
      if (it == s.items.end())  // any bay: the client may have moved it since its last cargo report
        it = std::find_if(s.items.begin(), s.items.end(), [&](const inv::Item& e) {
          return e.id == want.id && e.fill == want.fill && e.ammo == want.ammo && e.damage == want.damage &&
                 e.upgrades == want.upgrades && e.packed == want.packed;
        });
      if (it == s.items.end()) return refuse();
      if (m->kind == 3) {
        if (std::any_of(trades_.begin(), trades_.end(), [&](const PendingTrade& t) { return t.from == s.station; }))
          return refuse();
        trades_.push_back({s.station, to->station, false, 0, *it, nowMs});
      }
      out.amount = 0;
      out.item = toCargo(0, 0, {*it}).items[0];
      return forward();
    }
    case 1:    // offer credits
    case 4:    // give credits
      if (m->amount <= 0 || m->amount > s.player.account) return refuse();
      if (m->kind == 4) {
        if (std::any_of(trades_.begin(), trades_.end(), [&](const PendingTrade& t) { return t.from == s.station; }))
          return refuse();
        trades_.push_back({s.station, to->station, true, m->amount, {}, nowMs});
      }
      out.item = {};
      return forward();
    case 2:
      out.amount = 0;
      out.item = {};
      return forward();
    default: {  // 5: answer of the receiver
      auto p = std::find_if(trades_.begin(), trades_.end(),
                            [&](const PendingTrade& t) { return t.from == to->station && t.to == s.station; });
      const bool item = m->answer == 1, credits = m->answer == 4, no = m->answer == 2 || m->answer == 8;
      if (p == trades_.end() || (!item && !credits && !no) || (item && p->credits) || (credits && !p->credits))
        return refuse();
      if (item) {
        auto it = std::find(to->items.begin(), to->items.end(), p->item);
        if (it != to->items.end()) to->items.erase(it);
        grant(s, p->item);  // handed out by the server
        saveCargo(*to);
      } else if (credits) {
        to->player.account -= p->amount;
        s.player.account += p->amount;
        saveCargo(*to);
        saveCargo(s);
      }
      trades_.erase(p);
      out.amount = 0;
      out.item = {};
      ++tradesDone_;
      return forward();
    }
  }
}

// kind 5 / the original server: the station leaves; one member left -> he gets kind 5 (and leaves as well,
// FUN_0041ebb0) plus 0xB2; none -> the room is deleted; more -> 0xB2 to each
void Server::leaveRoom(Session& s, uint16_t roomId) {
  auto room = rooms_.find(roomId);
  if (room == rooms_.end()) return;
  for (uint16_t& x : room->second)
    if (x == s.station) { x = 0; break; }
  if (s.chatChannels[4] == roomId) s.chatChannels[4] = 0;  // own (A238): no more listening after leaving
  std::vector<Session*> rest;
  for (uint16_t st : room->second)
    if (Session* x = st ? sessionAt(st) : nullptr) rest.push_back(x);
  const int count = int(std::count_if(room->second.begin(), room->second.end(), [](uint16_t x) { return x != 0; }));
  const auto left = encode(ChatMember{s.station, 0, s.player.name});
  if (count == 0) {
    rooms_.erase(room);
    return;
  }
  if (count == 1) {
    for (Session* x : rest) {
      t_.send(x->conn, encode(ChatPrivate{s.station, 5, roomId, {}}), Delivery::Reliable);
      t_.send(x->conn, left, Delivery::Reliable);
    }
    return;
  }
  for (Session* x : rest) t_.send(x->conn, left, Delivery::Reliable);
}

// the original server: up to ten picks over the stations online, each the highest score not above the
// previous pick (on equal scores the higher station wins, `<=`), no station twice; the asker is counted in the ten but
// not sent (the client has its own entry)
void Server::sendScores(Session& s) {
  std::vector<const Session*> online;
  for (const auto& [id, x] : sessions_)
    if (x.loggedIn && x.station) online.push_back(&x);
  std::sort(online.begin(), online.end(), [](const Session* a, const Session* b) { return a->station < b->station; });
  std::vector<const Session*> picked;
  long long ceiling = std::numeric_limits<long long>::max();
  for (int k = 0; k < 10; ++k) {
    const Session* best = nullptr;
    long long bestScore = std::numeric_limits<long long>::min();
    for (const Session* x : online) {
      const long long sc = x->player.score;
      if (sc > ceiling || std::find(picked.begin(), picked.end(), x) != picked.end()) continue;
      if (!best || bestScore <= sc) { best = x; bestScore = sc; }
    }
    if (!best) break;
    picked.push_back(best);
    ceiling = bestScore;
  }
  ScoreList l;
  for (const Session* x : picked)
    if (x != &s)
      l.entries.push_back({x->player.name, uint8_t(x->player.rank), uint16_t(x->player.kills),
                           uint16_t(x->player.downed), uint16_t(x->player.crashes), int32_t(x->player.score)});
  t_.send(s.conn, encode(l), Delivery::Reliable);
}

void Server::sendCargo(Session& s) {
  CargoState m = toCargo(s.player.account, s.player.saracType, s.items, s.ship);
  m.hasShip = s.shipKnown;
  t_.send(s.conn, encode(m), Delivery::Reliable);
}

// A270: an item handed out by the server (city purchase, pickup, trade, salvage, catch); it is written to
// the database with the cargo so that a restart or a new login before the client's next report does not lose it
void Server::grant(Session& s, const inv::Item& item) {
  s.granted.push_back(item);
  saveCargo(s);
}

void Server::saveCargo(Session& s) {
  std::array<std::string, 4> cargo = s.player.cargoSpace;
  cargo[0] = inv::toText(s.items);
  if (cargo[0].empty()) cargo[0] = " ";  // the original's empty value
  if (s.shipKnown) cargo[1] = inv::shipText(s.ship) + ";";  // ";" = known, no parts (" " = unknown)
  // own (A270): the grants not yet taken by an accepted report - a restart / new login keeps them
  cargo[2] = inv::toText(s.granted);
  if (cargo[2].empty()) cargo[2] = " ";
  s.player.cargoSpace = cargo;
  try {
    players_.updateCargo(s.player.index, s.player.account, cargo);
  } catch (const db::Error&) {
    // kept in the session; the next accepted change or the logout writes it again
  }
}

void Server::onCargoState(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeCargoState(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed cargo");
  inv::Items items = fromCargo(*m);
  bool fixed = false;
  // an agent without his first city has no credits yet (the start capital is the server's)
  const bool early = !s.started && m->credits != s.player.account && cfg_.gameMode != kTeamCombat &&
                     cfg_.gameMode != kFreeForAll;
  inv::Ship ship = m->hasShip ? fromShipEntries(m->ship) : s.ship;
  // A281: the hits this report confirms are booked on the server's copy first; the report must hold at
  // least that damage on every part (repair artifact excepted, it repairs at sea) - else the server's copy goes back
  // likewise after environment hits the client reported (EnvHit, booked at once)
  const bool hitsBooked = bookHits(s, std::min(m->hitsApplied, s.hitSeq), nowMs);
  const bool envDue = std::exchange(s.envCheckDue, false);
  if ((hitsBooked || envDue) && m->shipClass == s.player.saracType && !repairArtifact(items)) {
    const inv::Ship noShip;
    const bool kept = inv::damageKept(game_.catalog(), s.items, s.shipKnown ? s.ship : noShip, s.granted, items,
                                      s.shipKnown ? ship : noShip) &&
                      (!m->hasShip || !s.shipKnown || shipPartsOk(s, items, ship));
    if (!kept) {
      ++refusedDamage_;
      saveCargo(s);
      return sendCargo(s);
    }
  }
  Player probe;
  std::vector<int> pickedIds;
  for (const inv::Item& g : s.granted) pickedIds.push_back(g.id);
  if (early || m->credits < 0 || !game_.validCargo(m->shipClass, items) ||
      (m->hasShip && !game_.playerOf(m->shipClass, items, ship, probe)) ||
      !inv::mergeArtifacts(s.items, pickedIds, items, game_.catalog(), &fixed, cfg_.artifactSlackMs)) {
    ++refusedCargo_;
    return sendCargo(s);  // the server's copy goes back and replaces the client's
  }
  if (fixed) ++artifactsRaised_;  // farther behind the server's used time than ArtifactSlackMs
  if (cfg_.combat()) return onCombatCargo(s, *m, std::move(items), std::move(ship), fixed, nowMs);
  // A259: in the full game an item appears only through the server - its copy plus what it handed out
  // since (city purchase, pickup, trade, salvage); more objects, contents or upgrades of a kind than that: refused,
  // the server's copy goes back (the grants stay for the next report). A ship class change brings the shipyard's
  // copy (Purchase), so a report of the other class is checked below.
  // (an older record without known ship parts: the parts are left out on both sides until the first report with them)
  const bool conserve = !cfg_.combat() && s.started && m->shipClass == s.player.saracType;
  const inv::Ship noShip;
  const inv::Ship& shipBefore = s.shipKnown ? s.ship : noShip;
  const inv::Ship& shipNow = s.shipKnown ? (m->hasShip ? ship : s.ship) : noShip;
  if (conserve && !inv::conserved(game_.catalog(), s.items, shipBefore, s.granted, items, shipNow)) {
    ++refusedItems_;
    return sendCargo(s);
  }
  // A275: a beacon keeps its points / home / expulsion bits (they decide the points of its sale)
  if (conserve && !inv::beaconsKept(game_.catalog(), s.items, s.granted, items)) {
    ++refusedItems_;
    return sendCargo(s);
  }
  // A285: oxygen and energy at most what the server's model left (tanks of the ship and the cargo)
  if (const int lv = conserve ? lifeCheck(s, items, ship, m->hasShip, nowMs) : 0) {
    ++(lv == 2 ? refusedLife_ : lifeResent_);
    return sendCargo(s);
  }
  // A271: the damage of cargo items / plates / tanks goes down only in the dry dock (Purchase sets the copy)
  // or with a repair artifact in the cargo (REPAIR_ARTIFACT FUN_00430110, as shipPartsOk)
  if (conserve && !repairArtifact(items) &&
      !inv::damageKept(game_.catalog(), s.items, shipBefore, s.granted, items, shipNow)) {
    ++refusedItems_;
    return sendCargo(s);
  }
  // A258: in the full game the account is the server's - every change comes with a message the server
  // prices itself (city trade, refinery, dock / shipyard / teleporter, licence, transfer, salary, trade, refinery
  // payouts); a report with other credits keeps the server's value and gets it back. The ship class changes only with
  // a shipyard purchase (combat games: onCombatCargo).
  bool wrong = false;
  if (!cfg_.combat() && s.started) {
    if (m->credits != s.player.account) wrong = true;
    if (m->shipClass != s.player.saracType) wrong = true;
  }
  // the ship's parts: a known part (kind, slot, id) never loses damage without the dock (repair artifact excepted)
  if (m->hasShip && s.shipKnown && !shipPartsOk(s, items, ship)) wrong = true;
  if (wrong) {
    ++refusedCredits_;
    if (m->hasShip && s.shipKnown && !shipPartsOk(s, items, ship)) ship = s.ship;
    if (!cfg_.combat() && s.started && m->shipClass != s.player.saracType) {
      s.granted.clear();
      saveCargo(s);
      return sendCargo(s);  // the items belong to the other class's cargo space
    }
  }
  if (conserve) noteLost(s, s.items, shipBefore, items, shipNow, nowMs);
  s.items = std::move(items);
  s.granted.clear();
  if (cfg_.combat() || !s.started) {
    s.player.account = m->credits;
    s.player.saracType = m->shipClass;
  }
  if (m->hasShip || s.shipKnown) {
    s.ship = std::move(ship);
    s.shipKnown = true;
  }
  saveCargo(s);
  if (fixed || wrong) sendCargo(s);  // an artifact's used time was raised / the server's credits and parts
}

// A275: a combat game starts with a fresh agent (FrontEnd::startCombat -> newAgent: empty player of the
// class + Cargo_StartEquipment FUN_004169f0(1) for combat) - the shipyard's free choice (CSARAC.DLG) only converts it
void Server::combatFresh(int shipClass, inv::Items& items, inv::Ship& ship) const {
  Player p = game_.emptyPlayer(shipClass);
  cargo::startEquipment(p, game_.catalog(), game_.vfs(), true, false, false);
  items = inv::itemsOf(p);
  ship = inv::shipOf(p);
}

// the arena respawn (Movers_Tick FUN_00533d40 -> FUN_00532b90 -> FUN_004169f0(1)) on the server's copy: layer-1 tanks
// renewed, the light launcher back if its bay is empty, everything repaired (World::combatTick)
void Server::combatRenewed(const Session& s, inv::Items& items, inv::Ship& ship) const {
  Player p;
  if (!game_.playerOf(s.player.saracType, s.items, s.ship, p)) return combatFresh(s.player.saracType, items, ship);
  cargo::startEquipment(p, game_.catalog(), game_.vfs(), true, false, false);
  items = inv::itemsOf(p);
  ship = inv::shipOf(p);
}

// A275: the cargo of a combat game. The original server takes 0x04 as reported (the original server
// stores account and cargo unchecked); OpenSARAC: there is nothing to buy in an arena, so
//  - the ship class is chosen freely only before the first position report (CSARAC.DLG, Combat_ChooseSarac
//    FUN_0047a4d0) - the cargo is then the fresh agent of that class; later class changes are refused,
//  - objects only from the server's copy (plus its grants: pickups, trades) or, after the arena respawn, from the
//    renewed start equipment; damage goes down only with that renewal or a repair artifact,
//  - credits are never taken from the report (no credit transactions in combat games) - the server's account goes back.
void Server::onCombatCargo(Session& s, const net::CargoState& m, inv::Items items, inv::Ship ship, bool fixed,
                           int64_t nowMs) {
  const Catalog& cat = game_.catalog();
  const bool choosing = !s.hasState;
  if (!choosing && m.shipClass != s.player.saracType) {
    ++refusedItems_;
    return sendCargo(s);
  }
  inv::Items baseItems = s.items;
  inv::Ship baseShip = s.ship;
  if (choosing) combatFresh(m.shipClass, baseItems, baseShip);
  auto fits = [&](const inv::Items& bi, const inv::Ship& bs) {
    return inv::conserved(cat, bi, bs, s.granted, items, ship) &&
           (repairArtifact(items) || inv::damageKept(cat, bi, bs, s.granted, items, ship));
  };
  bool ok = fits(baseItems, baseShip);
  if (!ok && !choosing && (s.destroyed || nowMs <= s.combatRenewUntilMs)) {
    combatRenewed(s, baseItems, baseShip);
    ok = fits(baseItems, baseShip);
  }
  if (!ok) {
    ++refusedItems_;
    return sendCargo(s);
  }
  s.items = std::move(items);
  s.ship = std::move(ship);
  s.shipKnown = true;
  s.granted.clear();
  s.player.saracType = m.shipClass;
  saveCargo(s);
  if (fixed || m.credits != s.player.account) sendCargo(s);  // the server's credits (and artifact times) go back
}

// damage of the ship's parts goes down only in the dock or the shipyard (Purchase) or with a repair artifact
// in the cargo (REPAIR_ARTIFACT, FUN_00430110); plates / tanks moved to another slot or from the cargo count as new
bool Server::repairArtifact(const inv::Items& items) const {
  for (const inv::Item& e : items)
    if (const CatalogItem* it = game_.catalog().find(e.id); it && it->artifact == CatalogItem::Artifact::Repair) return true;
  return false;
}

bool Server::cityWar(int a, int b) const {
  return economy_.loaded() && a >= 1 && a <= CityEconomy::kCities && b >= 1 && b <= 6 && economy_.city(a).war[size_t(b - 1)];
}

int Server::beaconItem() const {
  for (const CatalogItem& it : game_.catalog().items)
    if (cargo::isBeacon(it)) return it.id;
  return -1;
}

// A275: Player_Destroyed FUN_004be760(1) in the full game (DAT_0063971c == 1) sets a BEACON free 100 cm below
// the SARAC (FUN_005596c0 -> FUN_00521ab0) with the player's points, home city and expulsion bits
//. The client makes it in its own world; the server keeps it as a deposit with its own values (points, home,
// CityFlags) so that whoever catches it gets those, and shows it to the others within sight.
void Server::dropBeacon(Session& s) {
  const int id = beaconItem();
  if (id < 0 || cfg_.combat() || !s.started || !s.hasState) return;
  inv::Item b{0, id, 0, -1, -1, std::max(s.player.score, 0), 0,
              std::clamp(s.player.city, 0, 0xFF) | ((s.player.cityFlags & 0x3F) << 8)};
  std::array<int32_t, 3> at{s.state.pos[0], s.state.pos[1] - 100, s.state.pos[2]};
  std::vector<uint32_t> dropped;
  const Deposits::Entry& d = deposits_.add(s.player.name, b, at, lastWallS_, salvage_.lostKept, &dropped);
  s.depositsKnown.insert(d.id);  // the victim has his own (A267: own drop vs. the server's place)
  sendDeposit(d, 0, &s);
  for (uint32_t gone : dropped) {
    Deposits::Entry e;
    e.id = gone;
    sendDeposit(e, 1, nullptr);
  }
  ++beaconsDropped_;
}

// A275: Shop_Handler FUN_004f1320 on the sale of a beacon (type 9, price 0): its home city at war
// with the docked city -> event 4 (BeaconPrize); its home = the docked city -> 3, or 2 when that city is at war with
// anybody (FUN_00422560); index = rank of the points stored in it (FUN_005598a0). Computed from the server's copy
// of the beacon (beaconsKept) instead of the client's 0x90.
void Server::beaconSold(Session& s, const inv::Item& beacon, int city) {
  const int home = beacon.packed & 0xFF;
  int ev = -1;
  if (cityWar(home, city) || cityWar(city, home)) {
    ev = 4;
  } else if (home == city) {
    bool war = false;
    for (int c = 1; c <= 6; ++c) war = war || cityWar(city, c);
    ev = war ? 2 : 3;
  }
  if (ev < 0) return;
  addScore(s, ev, scores_.rankOf(uint32_t(std::max(beacon.damage, 0))), false);
  ++beaconScores_;
}

bool Server::shipPartsOk(const Session& s, const inv::Items& items, const inv::Ship& ship) const {
  if (repairArtifact(items)) return true;
  for (const inv::ShipPart& was : s.ship) {
    const auto now = std::find_if(ship.begin(), ship.end(), [&](const inv::ShipPart& e) {
      return e.kind == was.kind && e.slot == was.slot && (e.kind == 0 || e.id == was.id);
    });
    if (was.kind == 0 && now == ship.end()) return false;  // a device reported repaired
    if (now != ship.end() && now->damage < was.damage) return false;
  }
  return true;
}

// A259: objects of the server's copy plus the grants that are missing in the accepted report left the cargo
// without a server action (thrown overboard in the dock, a catch without room, used up); they are remembered at the
// last reported place so that a carcass caught there again can be granted (SalvageRules: LostKept, LostSeconds)
void Server::noteLost(Session& s, const inv::Items& known, const inv::Ship& knownShip, const inv::Items& incoming,
                      const inv::Ship& incomingShip, int64_t nowMs) {
  const Catalog& cat = game_.catalog();
  std::map<int, int> now;
  for (const inv::Item& e : incoming) ++now[e.id];
  for (const inv::ShipPart& p : incomingShip)
    if (p.kind != 0) ++now[p.id];
  inv::Items pool = known;
  for (const inv::ShipPart& p : knownShip)
    if (p.kind != 0) pool.push_back({0, p.id, 0, p.kind == 2 ? p.fill : -1, -1, p.damage, p.upgrades, 0});
  pool.insert(pool.end(), s.granted.begin(), s.granted.end());
  for (const inv::Item& e : pool) {
    const CatalogItem* it = cat.find(e.id);
    if (!it || it->artifact != CatalogItem::Artifact::None) continue;
    if (now[e.id] > 0) {
      --now[e.id];
      continue;
    }
    // A267: a deposit for everybody (original 0x18 +1 when it lands), the others within sight see it
    std::array<int32_t, 3> at{};
    for (int k = 0; k < 3; ++k) at[size_t(k)] = s.hasState ? s.state.pos[k] : 0;
    std::vector<uint32_t> dropped;
    // A271: a packed good goes overboard as one refined container (client drydock id 238: type 152,
    // refined.ob, DAT_00603700) - caught, the cargo gets that container, so the deposit is the container
    inv::Item lost = e;
    if (e.packed && !cargo::isBeacon(*it)) lost = {0, transRules_.wreckItem, 0, -1, -1, e.damage, 0, 0};  // beacon: home
    const Deposits::Entry& d = deposits_.add(s.player.name, lost, at, lastWallS_, salvage_.lostKept, &dropped);
    s.depositsKnown.insert(d.id);
    sendDeposit(d, 0, &s);
    for (uint32_t id : dropped) {
      Deposits::Entry gone;
      gone.id = id;
      sendDeposit(gone, 1, nullptr);
    }
  }
  (void)nowMs;
}

// A279: a beacon's points, home and expulsion bits go with it (Player_Destroyed FUN_005596c0 gives them to
// the object; the catcher's client stores them in the cargo attributes, World::collect) - else the caught beacon would
// differ from the server's copy (beaconsKept) and every honest report with it would be refused
net::Deposit Server::depositMessage(const Deposits::Entry& e, uint8_t kind) const {
  Deposit m{kind, e.id, uint16_t(std::clamp(e.item.id, 0, 65535)), e.pos};
  if (const CatalogItem* it = game_.catalog().find(e.item.id); kind == 0 && it && cargo::isBeacon(*it)) {
    m.points = std::max(e.item.damage, 0);
    m.home = uint16_t(std::clamp(e.item.packed, 0, 0xFFFF));
  }
  return m;
}

void Server::sendDeposit(const Deposits::Entry& e, uint8_t kind, const Session* skip) {
  Deposit m = depositMessage(e, kind);
  const auto out = encode(m);
  for (auto& [c, o] : sessions_) {
    if (&o == skip || !o.loggedIn) continue;
    if (kind == 1) {  // gone: to everybody who has it
      if (o.depositsKnown.erase(e.id)) t_.send(c, out, Delivery::Reliable);
      continue;
    }
    if (o.hasState && sumDistance(e.pos.data(), o.state.pos) <= kSightRange && o.depositsKnown.insert(e.id).second)
      t_.send(c, out, Delivery::Reliable);
  }
}

void Server::sendDepositsNear(Session& s, const int32_t pos[3]) {
  for (const Deposits::Entry& e : deposits_.all())
    if (sumDistance(e.pos.data(), pos) <= kSightRange && s.depositsKnown.insert(e.id).second)
      t_.send(s.conn, encode(depositMessage(e, 0)), Delivery::Reliable);
}

void Server::saveDepositsNow() {
  if (deposits_.changes() == depositsSaved_) return;
  try {
    saveDeposits(db_, deposits_);
    depositsSaved_ = deposits_.changes();
  } catch (const db::Error&) {
  }
}

void Server::onPickup(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodePickup(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed pickup");
  const Catalog& cat = game_.catalog();
  if (m->key < 0) {
    // A259: a carcass / salvage object of the client's world - granted as a known loss near its place
    // (goods: one caught object = kCaughtGoodsFill of the lost contents) or as an animal carcass within the limit
    const CatalogItem* it = cat.find(m->item);
    if (!s.hasState || !it || it->artifact != CatalogItem::Artifact::None) {
      ++refusedPickups_;
      return;
    }
    const bool goods = it->refill == Refill::Goods;
    // A267: any player's deposit, the nearest one of this item within SalvageReach
    for (uint32_t id : deposits_.expire(lastWallS_, salvage_.lostSeconds)) {
      Deposits::Entry gone;
      gone.id = id;
      sendDeposit(gone, 1, nullptr);
    }
    Deposits::Entry* l = nullptr;
    int64_t best = int64_t{salvage_.salvageReach} + 1;
    for (Deposits::Entry& e : deposits_.all())
      if (e.item.id == m->item)
        if (const int64_t dd = sumDistance(e.pos.data(), s.state.pos); dd < best) {
          best = dd;
          l = &e;
        }
    if (l) {
      inv::Item g = l->item;
      g.bay = 0;
      bool gone = true;
      if (goods) {
        const int have = l->item.fill < 0 ? it->fillMax : l->item.fill;
        g.fill = std::min(have, cargo::kCaughtGoodsFill);
        g.upgrades = 0;
        l->item.fill = have - g.fill;
        gone = l->item.fill <= 0;
        deposits_.touch();
      }
      if (gone) {
        const Deposits::Entry e = *l;
        deposits_.remove(e.id);
        s.depositsKnown.erase(e.id);
        sendDeposit(e, 1, nullptr);
      }
      grant(s, g);
      return;
    }
    // A260: a container of a destroyed transport ship near the destroyer's place
    deposits_.expirePools(lastWallS_, salvage_.lostSeconds);
    if (deposits_.takeFromPool(0, m->item, s.state.pos, transRules_.reach)) {
      grant(s, {0, m->item, 0, goods ? cargo::kCaughtGoodsFill : -1, -1, 0, 0, 0});
      return;
    }
    // A271: the meat of an animal whose kill the server accepted (0x13), near its place
    if (salvage_.carcass(m->item) && deposits_.takeFromPool(1, m->item, s.state.pos, salvage_.salvageReach)) {
      grant(s, {0, m->item, 0, goods ? cargo::kCaughtGoodsFill : -1, -1, 0, 0, 0});
      return;
    }
    if (salvage_.carcass(m->item)) {  // fallback without a known kill (CarcassPerMinute, 0 = off)
      if (nowMs - s.carcassMinuteMs >= 60000) {
        s.carcassMinuteMs = nowMs;
        s.carcassCount = 0;
      }
      if (s.carcassCount < salvage_.carcassPerMinute) {
        ++s.carcassCount;
        grant(s, {0, m->item, 0, goods ? cargo::kCaughtGoodsFill : -1, -1, 0, 0, 0});
        return;
      }
    }
    ++refusedPickups_;
    return;
  }
  // own (A221): the object exists at this key (deterministic placement), lies within reach of the last accepted report
  // (beam: at most 4000 above the ground, FUN_00534ba0, plus the way since the report) and was not taken by this player
  // while he stayed near it (the client forgets taken objects when their cell leaves the sight, World::update)
  // A265: taken for every player until its goods grow again (TERRAIN facet change array, the original server)
  constexpr int64_t kReach = 8000;
  int id = -1;
  float p[3];
  if (!s.hasState || !game_.spawn(m->key, id, p) || taken_.taken(m->key, lastWallS_, restoreSeconds(id))) {
    ++refusedPickups_;
    return;
  }
  const std::array<int32_t, 3> at{wrapWorld(p[0]), static_cast<int32_t>(std::lround(p[1])), wrapWorld(p[2])};
  if (sumDistance(at.data(), s.state.pos) > kReach) {
    ++refusedPickups_;
    return;
  }
  s.taken[m->key] = at;
  taken_.take(m->key, lastWallS_);
  {  // own (A265): the others take it out of their cell at once (the original only with the next 0x19)
    TerrainCells one;
    one.keys.push_back(m->key);
    const auto msg = encode(one);
    for (auto& [c, o] : sessions_)
      if (o.loggedIn && &o != &s) t_.send(c, msg, Delivery::Reliable);
  }
  // the caught object: goods with the fill of FUN_0042d6b0 (cargo::addCaught), others full (-1)
  const CatalogItem* it = cat.find(id);
  grant(s, {0, id, 0, it && it->refill == Refill::Goods ? cargo::kCaughtGoodsFill : -1, -1, 0, 0, 0});
}

void Server::logout(Session& s, int64_t wallSeconds) {
  if (!s.loggedIn) return;
  if (s.dockedWith) undockPair(s);
  endTow(s);
  if (s.chatChannels[4]) leaveRoom(s, s.chatChannels[4]);
  if (const uint16_t id = tradeRoomOf(s.station)) closeTradeRoom(id, s.station);  // A242
  invites_.erase(std::remove_if(invites_.begin(), invites_.end(),
                                [&](const Invite& i) { return i.from == s.station || i.to == s.station; }),
                 invites_.end());
  ownerGoneWeapons(s, lastNowMs_);
  // A281: leaving does not escape the hits taken - the unconfirmed ones are booked before the cargo is saved
  if (!s.pendingHits.empty()) bookHits(s, s.pendingHits.back().seq, lastNowMs_);
  s.loggedIn = false;
  if (s.station && s.station <= stations_.size()) stations_[s.station - 1u] = 0;
  if (s.station) sendToAll(encode(PlayerInfo{s.station, 0, 0, 0, {}}));
  mines_.detachOwner(s.station);  // the mines stay; a later occupant of the station must not own them
  outposts_.playerExit(s.station);
  freePolice(s, lastNowMs_);        // the boats attacking him return
  animals_.freeStation(s.station);  // own (A264): the animals attacking him are free again
  s.station = 0;
  s.player.inGame = false;
  s.player.lastExitTime = wallSeconds;
  s.player.salaryTime = s.salaryMs / 1000;
  try {
    players_.update(s.player);
    saveCargo(s);
  } catch (const db::Error&) {
    // the record stays "in game" until the next server start resets it (UpdateAllPlayersNotInAGame)
  }
}

// the original server: city byte > 6 -> "GetCity" event log + InvalidNetworkMessage; else 0x1F with
// the four buy / sell values of that city to the asking client only. Read-only: nothing to forge but
// the city number (OpenSARAC: 1..6, the original also took 0).
void Server::onCityPrices(Session& s, const std::vector<uint8_t>& data) {
  const auto m = net::decodeCityPricesRequest(data);
  if (!m || m->city < 1 || m->city > CityEconomy::kCities) {
    ++refusedPrices_;
    return;
  }
  const CityState& c = economy_.city(m->city);
  net::CityPrices out;
  out.city = m->city;
  out.buy = c.buy;
  out.sell = c.sell;
  t_.send(s.conn, net::encode(out), Delivery::Reliable);
  // A279: the client takes every answer as its table (FUN_004a45a0, main.cpp setEconomy)
  s.prices.city = m->city;
  s.prices.low = c.buy;
  s.prices.high = c.sell;
  s.prices.valid = true;
  s.pricesSent = true;
}

// A279: the table the client prices with - its last 0x1F; without one it asks for its home city's (last
// home, else 1) before a refinery's department opens (main.cpp)
EconomyTable Server::clientPrices(const Session& s) const {
  if (s.pricesSent) return s.prices;
  auto ok = [](int c) { return c >= 1 && c <= CityEconomy::kCities; };
  const int c = ok(s.player.city) ? s.player.city : ok(s.player.lastCity) ? s.player.lastCity : 1;
  EconomyTable t;
  t.city = c;
  t.low = economy_.city(c).buy;
  t.high = economy_.city(c).sell;
  t.valid = true;
  return t;
}

// the original server: the original adds the client's component amounts to the city's stocks
// (sold) or takes them away (bought), counts the ware against the city's missions and pays refinery shares - all as
// reported. Own checks (anti-manipulation, **assumption** A247), the stocks change by the server's own amounts:
// - a full game, the player started and his last accepted report inside the city's area plus kCityReach;
// - the item known and tradeable (no artifact: they are found, never traded);
// - cargo bay (slot >= 0): the server's copy holds this item at that bay with the reported fill / ammo; the parts,
//   the contents and the price are computed from that copy (Shop::bayParts / bayValue / bayRefillPrice) with the
//   city's current or previous prices (the client refreshes them every 30 s); the copy then loses the item (sold) or
//   is filled up (refilled) until the client's next cargo report;
// - ship slot (plate / tank, slot -1; not part of the server's inventory): parts from the reported fill, the price at
//   most the value of an undamaged one;
// - bought: parts = buyParts, price = buyPrice at home or abroad, enough credits on the account.
// Refused: nothing changes (refusedCityTrades). priced with the city's missions, sold goods count against
// them with the server's amount (A248). Refinery shares follow with the refineries.
void Server::onCityTrade(Session& s, const std::vector<uint8_t>& data) {
  const auto m = net::decodeCityTrade(data);
  auto refuse = [&] { ++refusedCityTrades_; };
  if (!m || !s.started || cfg_.gameMode == kTeamCombat || cfg_.gameMode == kFreeForAll) return refuse();
  // at an outpost (byte 3 bits 4..7 = outpost + 1) its owner's prices, the SARAC at the outpost
  const int outpost = int(m->outpost) - 1;
  if (outpost >= 0) {
    if (outpost >= outposts_.count() || outposts_.state(outpost).owner != m->city || !nearOutpost(s, outpost))
      return refuse();
  } else if (!nearCity(s, m->city)) {
    return refuse();
  }
  const Catalog& cat = game_.catalog();
  const CatalogItem* it = cat.find(m->item);
  if (!it || it->noData || it->artifact != CatalogItem::Artifact::None) return refuse();
  const CityState& c = economy_.city(m->city);
  EconomyTable now, before;
  now.city = before.city = m->city;
  now.low = c.buy;
  now.high = c.sell;
  before.low = c.prevBuy;
  before.high = c.prevSell;
  std::array<int, 4> parts{};
  int amount = 0;
  bool priceOk = false;
  // the client prices goods with a mission of this city at the mission price (FUN_0047f120): the running mission, one
  // ended since the last check (the client may not have had the 0x74 yet) or none (nor the 0x72 yet) are accepted
  std::vector<std::vector<sarac::CityMission>> missionSets = {{}};
  for (const auto* list : {&c.missions, &c.ended})
    for (const CityMissionState& ms : *list)
      if (ms.ware != 0 && ms.ware == m->item) missionSets.push_back({sarac::CityMission{m->city, ms.ware, ms.price, ms.rest}});
  auto anyTable = [&](const std::function<bool()>& f) {
    for (const EconomyTable* t : {&now, &before})
      for (const auto& set : missionSets) {
        ScopedEconomy e(*t);
        ScopedMissions ms(set);
        if (f()) return true;
      }
    return false;
  };
  inv::Item* own = nullptr;
  inv::ShipPart* shipPart = nullptr;
  if (m->kind == 0) {  // bought
    parts = buyParts(*it);
    amount = it->fillMax > 0 ? it->fillMax : 0;
    priceOk = anyTable([&] { return m->price == buyPrice(*it, false) || m->price == buyPrice(*it, true); }) &&
              m->price <= s.player.account;
  } else if (m->slot >= 0) {  // sold / refilled from a cargo bay
    for (inv::Item& e : s.items)
      if (e.bay == m->slot) own = &e;
    if (!own || own->id != m->item || own->fill != m->fill || own->ammo != m->ammo) return refuse();
    Player p = game_.emptyPlayer(s.player.saracType);
    if (!inv::apply(p, cat, s.items)) return refuse();
    Shop shop(cat, p);
    parts = shop.bayParts(m->slot, m->kind);
    const int f = cargo::fill(p, cat, m->slot);
    amount = m->kind == 1 ? (it->fillMax > 0 ? f : 0) : it->fillMax - f;
    priceOk = anyTable([&] {
      if (m->kind == 1) return m->price == shop.bayValue(m->slot);
      for (bool abroad : {false, true}) {
        shop.setCity(m->city, abroad);
        if (m->price == shop.bayRefillPrice(m->slot)) return true;
      }
      return false;
    });
  } else {  // a plate or tank of the ship
    const bool tank = ShipSystems::tankFromItem(*it).kind >= 0;
    if (!tank && ShipSystems::armorFromItem(*it).type < 0) return refuse();
    if (m->fill < -1 || (tank && m->fill > it->fillMax)) return refuse();
    // A275: with the server's view of the ship (A258) the part must be there - a plate / tank of this item
    // (and fill) whose price with its own damage is the reported one (FUN_0042b270: repair cost deducted); sold, it
    // leaves the server's ship, refilled its fill becomes full. Without that view (an old record): as before, at most
    // the new value.
    if (s.shipKnown) {
      for (inv::ShipPart& p : s.ship) {
        if (p.id != m->item || p.kind != (tank ? 2 : 1) || (tank && p.fill != m->fill)) continue;
        if (m->kind == 1 && !anyTable([&] { return m->price == sellPrice(*it, tank ? p.fill : -1, p.damage); })) continue;
        shipPart = &p;
        break;
      }
      if (!shipPart) return refuse();
    }
    if (m->kind == 1) {
      parts = sellParts(*it, tank ? m->fill : -1);
      amount = tank ? m->fill : 0;
      priceOk = m->price >= 0 && anyTable([&] { return m->price <= sellPrice(*it, tank ? m->fill : -1, 0); });
    } else {
      if (!tank) return refuse();
      parts = refillParts(*it, m->fill);
      amount = it->fillMax - std::max(m->fill, 0);
      priceOk = anyTable([&] {
        return m->price == refillPrice(*it, m->fill, false) || m->price == refillPrice(*it, m->fill, true);
      });
    }
  }
  if (!priceOk || m->amount != amount) return refuse();
  for (int k = 0; k < 4; ++k)
    if (m->parts[size_t(k)] != parts[size_t(k)]) return refuse();
  // sold goods count against the city's missions for them (the original server: byte 0x15 ware, 16-bit amount)
  // points: mission goods of this city sold (FUN_004f1320 -> FUN_0047f0e0 -> 0x1A with the amount)
  const bool missionGoods = m->kind == 1 && missionSets.size() > 1;
  economy_.trade(m->city, m->kind == 1, parts, m->item, amount);
  ++cityTrades_;
  sendMissionEvents();  // a fulfilled mission: 0x74 to all
  if (missionGoods) addScore(s, 0x1A, amount, false);
  // the server's view until the client's cargo report (A221: that report still sets the account)
  s.player.account += m->kind == 1 ? m->price : -m->price;
  // A275: a sold beacon brings the points of FUN_004f1320 from the server's copy of it
  if (own && m->kind == 1)
    if (const CatalogItem* bi = cat.find(own->id); bi && cargo::isBeacon(*bi)) beaconSold(s, *own, m->city);
  if (own && m->kind == 1) std::erase_if(s.items, [&](const inv::Item& e) { return e.bay == m->slot; });
  if (shipPart) {  // the server's ship follows the sale / refill
    if (m->kind == 1) {
      const inv::ShipPart gone = *shipPart;
      std::erase_if(s.ship, [&](const inv::ShipPart& p) { return p == gone; });
    } else {
      shipPart->fill = it->fillMax;
    }
  }
  if (m->kind == 0) grant(s, {0, m->item, 0, -1, -1, 0, 0, 0});  // bought: new and full
  if (own && m->kind == 2) own->fill = -1;
  // the original server: at an outpost every box whose player is online earns round(price * remote structure bonus
  // of his rank (score table) / 1000), paid with his salary (the original server)
  if (outpost >= 0 && scores_.loaded()) {
    bool earned = false;
    for (OutpostSlot& k : outposts_.state(outpost).slots)
      if (k.station && k.box) {
        k.income += std::llround(double(m->price) * (double(scores_.rank(k.rank).values[6]) / 1000.0));
        earned = true;
      }
    if (earned) {
      outposts_.changed();
      saveOutpost(outpost);
    }
  }
}

// the original server: salary = hourly salary of the rank (score table) * the hours of the
// message + the outposts' accrued income of the player; answer 0x25 kind 5. The original pays any number of hours the
// client asks for. Own (A249): the server counts the time at sea itself (Session::salaryMs, accepted reports); at most
// that many full hours (plus kSalaryGrace for the difference of the clocks) are paid and taken off; the rank comes from
// the server's score (the original server), the money goes to the server's account. Refused: refusedSalary, no answer.
void Server::onSalary(Session& s, const std::vector<uint8_t>& data) {
  constexpr int64_t kHourMs = 3600 * 1000, kSalaryGrace = 60 * 1000;
  const auto m = decodeSalaryRequest(data);
  if (!m || m->hours == 0 || cfg_.combat() || s.player.city < 1 || s.player.city > 4 || !scores_.loaded()) {
    ++refusedSalary_;
    return;
  }
  const int64_t have = (s.salaryMs + kSalaryGrace) / kHourMs;
  if (int64_t{m->hours} > have) {
    ++refusedSalary_;
    return;
  }
  s.salaryMs = std::max<int64_t>(s.salaryMs - int64_t{m->hours} * kHourMs, 0);
  const int rank = scores_.rankOf(uint32_t(std::max(s.player.score, 0)));
  // + the outposts' income (12 outposts x 8 boxes of this player, set to 0)
  const int64_t income = outposts_.takeIncome(s.player.index);
  if (income) saveOutpost(-1);
  const int64_t pay = int64_t{scores_.rank(rank).salary()} * m->hours + income;
  const int32_t amount = int32_t(std::min<int64_t>(pay, INT32_MAX));
  s.player.account += amount;
  t_.send(s.conn, encode(Money{0x25, 5, amount, 0, {}}), Delivery::Reliable);
}

// at the login, like the original server: every MoneyTransactions row of the
// player as 0xA5 (type, amount, time, name), then the rows are deleted. Own (A249): the server books the amounts on
// its account (the original client adds them to its own, which then reports it).
void Server::sendOfflineMoney(Session& s) {
  try {
    const auto rows = players_.moneyTransactions(s.player.index);
    if (rows.empty()) return;
    PlayerRecord p = s.player;
    for (const MoneyTransaction& t : rows) p.account += t.amount;
    {  // booked and deleted together, then sent: nothing is paid twice
      db::Transaction tr(db_);
      players_.deleteMoneyTransactions(s.player.index);
      players_.update(p);
      tr.commit();
    }
    s.player = p;
    for (const MoneyTransaction& t : rows)
      t_.send(s.conn, encode(Money{0xA5, uint8_t(t.type), t.amount, t.time, t.name.substr(0, 32)}), Delivery::Reliable);
  } catch (const db::Error&) {
    // stays in the table: delivered at the next login
  }
}

// the original server (asm Linux): expel (full game) -> expelled bit of the home city,
// home -> last home, home 0; points = the original server (combat games / 5); kill events (< 4, 8, 9, 10) of a recruit
// 2nd class (index 0) count nothing unless one is one oneself; event 8 as a recruit 2nd class *adds* a tenth of the
// score (unsigned division, asm); score >= 0; 0x91 with the score to the player; rank = the original server; rank or
// home changed -> player info to all (the original server).
void Server::addScore(Session& s, int event, int index, bool expel) {
  if (!scores_.loaded()) return;
  const int rank0 = s.player.rank, city0 = s.player.city;
  const bool full = !cfg_.combat();
  if (expel && full) expelFromHome(s.player);  // homes 1..6 like the original (A276)
  int64_t pts = scores_.scoreByAction(event, index);
  if (!full) pts /= 5;
  if ((event < 4 || event == 8 || event == 9 || event == 10) && index == 0 && s.player.rank != 0)
    pts = 0;
  else if (event == 8 && s.player.rank == 0)
    pts = uint32_t(s.player.score) / 10;
  s.player.score = int(std::clamp<int64_t>(int64_t{s.player.score} + pts, 0, INT32_MAX));
  t_.send(s.conn, encode(Score{s.player.score}), Delivery::Reliable);
  s.player.rank = scores_.rankOf(uint32_t(s.player.score));
  if (s.player.rank != rank0 || s.player.city != city0) {
    sendToAll(encode(playerInfo(s)));
    outpostPlayerChanged(s);  // the original server: 0x7B for his boxes
    if (s.player.city != city0) sendToAll(encode(cityInfo()));
  }
  try {
    players_.update(s.player);
  } catch (const db::Error&) {
    // kept in memory, saved again at logout
  }
}

// A250: the points of a destruction come from the server's own view of it (onDestroyed: the shooter only
// when he was within sight) instead of the clients' 0x90:
// - victim (Net_SendDestroyed FUN_004ab7e0): own rank, event 9 in the combat games or when his home city is at war
//   with the shooter's city, else 10;
// - shooter (FUN_004c3b20, victim's rank): free for all 0; team combat same team 8 else 0; full game: home 1..4 -> same
//   city 8 with expel, at war with / expelled from the victim's city 0, else 1; pirate home (> 4) 0; no home ->
//   expelled from the victim's city 0, else 1.
void Server::killScores(Session& victim, Session* shooter) {
  auto atWar = [&](int a, int b) {
    return economy_.loaded() && a >= 1 && a <= CityEconomy::kCities && b >= 1 && b <= 6 &&
           economy_.city(a).war[size_t(b - 1)];
  };
  auto banned = [](const Session& x, int c) { return c >= 1 && c <= 4 && ((x.player.cityFlags >> (c - 1)) & 1); };
  const int vrank = victim.player.rank, vcity = victim.player.city;
  const bool war = shooter && atWar(vcity, shooter->player.city);
  addScore(victim, cfg_.combat() || war ? 9 : 10, vrank, false);
  if (!shooter || shooter == &victim) return;
  const int home = shooter->player.city;
  int event = 1;
  bool expel = false;
  if (cfg_.gameMode == kFreeForAll) event = 0;
  else if (cfg_.gameMode == kTeamCombat) event = home == vcity ? 8 : 0;
  else if (home >= 1 && home <= 4) {
    if (home == vcity) { event = 8; expel = true; }
    else event = atWar(home, vcity) || banned(*shooter, vcity) ? 0 : 1;
  } else if (home > 4) event = 0;
  else event = banned(*shooter, vcity) ? 0 : 1;
  addScore(*shooter, event, vrank, expel);
}

// the original server: the original applies every event the client reports. Own (A250):
// the destruction events (0, 1, 8, 9, 10) and mission goods (0x1A) are computed by the server itself (killScores,
// onCityTrade) and refused here, like the refinery unit events 0xB..0xE (onRefineryBox /
// applyRefineryDamage), the beacon, Maat, outpost and transport events (computed where they happen) and the towed one's
// penalty 0x1D / 0x1E (onCityEntered); towing 0x1B / 0x1C is checked below. Nothing else is left (> 0x1E: no points).
void Server::onScoreEvent(Session& s, const std::vector<uint8_t>& data) {
  const auto m = decodeScoreEvent(data);
  if (!m || !s.started || !scores_.loaded()) {
    ++refusedScores_;
    return;
  }
  const int e = m->event;
  // A275: towing points FUN_004bffc0 - entering a city gate (FUN_00421cb0) while towing a SARAC whose
  // home is that city: 0x1C when the city is at war with anybody (FUN_00422540 for cities 1..6), else 0x1B, index
  // = the towed one's rank. Checked against the server's tow pair, the towed player's home / rank, the
  // reporter at that city and the war table; once per tow.
  if (e == 0x1B || e == 0x1C) {
    Session* t = sessionOf(s.towing);
    const int c = t ? t->player.city : 0;
    bool war = false;
    for (int k = 1; k <= 6; ++k) war = war || cityWar(k, c);
    if (!t || t->towedBy != s.station || s.towScored || cfg_.combat() || c < 1 || c > 6 || !nearCity(s, c) ||
        m->index != t->player.rank || e != (war ? 0x1C : 0x1B)) {
      ++refusedScores_;
      return;
    }
    s.towScored = true;
    ++towScores_;
    return addScore(s, e, m->index, false);
  }
  // A276: the refinery unit events 0xB..0xE are the server's too (onRefineryBox, applyRefineryDamage)
  // the towed one's penalty 0x1D / 0x1E as well (onCityEntered): every event the server computes is refused here
  const bool serverSide = e < 8 || e == 8 || e == 9 || e == 10 || (e >= 0xB && e <= 0x1A) || e == 0x1D || e == 0x1E;
  if (serverSide || scores_.scoreByAction(e, m->index) > 0) {
    ++refusedScores_;
    return;
  }
  addScore(s, e, m->index, m->expel);
}

// the damage the client dealt itself (EnvHit), booked on the server's copy like a confirmed hit (inv::applyDamage);
// the next cargo report must hold it
void Server::bookOwnDamage(Session& s, int amount, int zone, int kind, int64_t nowMs) {
  Player p;
  if (!game_.playerOf(s.player.saracType, s.items, s.ship, p)) return;
  inv::applyDamage(p, game_.catalog(), amount, zone, kind, cfg_.hitKlpPad + int(s.granted.size()));
  s.items = inv::itemsOf(p);
  if (s.shipKnown) s.ship = inv::shipOf(p);
  if (p.ship.destroyed() && s.killDueMs < 0) {  // FUN_004bf7b0: the client destroys itself and reports it (else the server does)
    s.killDueMs = nowMs + cfg_.hitKillGraceMs;
    s.killShooter = 0;
    s.lifeKill = false;
    s.pendingHits.clear();
  }
  s.envCheckDue = true;
  saveCargo(s);
}

// A292: a collision damage the server proved - matched with the client's report (EnvHit) of the same
// source (own ram: same station) if it came already, else expected until EnvHitAckMs
void Server::expectEnv(Session& s, int source, int ref, int zone, int amount, int64_t nowMs) {
  ++crashesProven_;
  if (source == 4) s.lastGroundMs = std::max(s.lastGroundMs, nowMs);
  for (auto it = s.envReports.begin(); it != s.envReports.end(); ++it)
    if (it->source == source && (source != 3 || it->refinery == ref) && nowMs - it->ms <= 2 * cfg_.envHitAckMs) {
      if (amount > it->amount) {
        ++crashShortfalls_;
        bookOwnDamage(s, amount - it->amount, zone, 10, nowMs);
      }
      ++crashesConfirmed_;
      s.envReports.erase(it);
      return;
    }
  s.envExpects.push_back({source, ref, zone, amount, nowMs + cfg_.envHitAckMs});
}

// proven collision damage nobody reported: delivered as a hit from station 0 (type 10, the damage book)
void Server::envTick(Session& s, int64_t nowMs) {
  for (auto it = s.envExpects.begin(); it != s.envExpects.end();) {
    if (nowMs >= it->dueMs) {
      ++crashesForced_;
      deliverHits(s, 0, {HitEntry{10, 0, uint8_t(it->zone), uint8_t(std::clamp(it->amount, 0, 255))}}, nowMs);
      it = s.envExpects.erase(it);
    } else {
      ++it;
    }
  }
}

// A292: collision damage proven from the last two accepted reports (server/crash_check.h) - not while
// towing / towed / docked, in a city, out of energy, after an animal contact or with police boats attacking (they
// stop a SARAC too), or with another SARAC near
void Server::crashCheck(Session& s, const net::SubState& before, const net::SubState& m, int64_t nowMs) {
  if (s.towing || s.towedBy || s.dockedWith || s.inCity || s.destroyed || s.energyOut || cfg_.combat() ||
      nowMs - s.animalMs < 3000 || nowMs - s.towEndedMs < 3000 || s.visiting >= 0)
    return;
  const ShipInfo* si = mines_.ship(m.shipType);
  if (!si || before.shipType != m.shipType || m.shipType >= game_.classes().size()) return;
  for (const auto& [c, v] : sessions_)
    if (&v != &s && v.loggedIn && v.hasState && !v.inCity && sumDistance(v.state.pos, m.pos) < 6000) return;
  for (int city = 1; city <= 4; ++city)
    for (int b = 0; b < 8; ++b)
      if (police_.at(city, b).target == s.station) return;
  CrashTolerance tol{cfg_.crashStopSlack, cfg_.crashContactCm, cfg_.crashGapMs, cfg_.crashVelChange, cfg_.crashGroundCm};
  CrashEnv env;
  env.solid = [&](const Vec3& p) { return game_.insideObjectNet(p.x, p.y, p.z); };
  env.ground = [&](float x, float z) { return game_.groundHeight(x, z); };
  env.normal = [&](float x, float z) { return game_.groundNormal(x, z); };
  auto rep = [](const net::SubState& x) {
    CrashReport r;
    r.pos = {x.pos[0], x.pos[1], x.pos[2]};
    r.vel = {x.vel[0], x.vel[1], x.vel[2]};
    r.yaw = unpackAngle(x.yaw);
    r.pitch = unpackAngle(x.pitch);
    r.roll = unpackAngle(x.roll);
    r.t = x.netTime;
    r.flags = x.flags;
    return r;
  };
  const CrashReport a = rep(before), b = rep(m);
  moveLimits(s, m.shipType, nowMs);
  const int vmax = std::max(s.moveFwd, s.moveVmax), vrev = std::max(s.moveRev, 1);
  if (const int d = objectCrashLower(a, b, si->box, vmax, vrev, env, tol); d > 0) expectEnv(s, 2, 0, 1, d, nowMs);
  if (const int d = groundCrashLower(a, b, si->box, env, tol, s.lastGroundMs); d > 0)
    expectEnv(s, 4, 0, 4, d, nowMs);
}

// ---- A293: the police run by the server ----

const PoliceBoat* Server::policeGeo(int boat) const {
  if (policeGeo_.empty()) {
    policeGeo_.resize(32);
    for (int i = 0; i < 32; ++i)
      if (!game_.policeBoat(i, policeGeo_[size_t(i)])) {
        policeGeo_.clear();
        return nullptr;
      }
  }
  return boat >= 0 && boat < 32 ? &policeGeo_[size_t(boat)] : nullptr;
}

namespace {
// a net position inside the world (0..kWorldSize): reports outside it (forged / garbage) take no part in the police
bool netInWorld(const int32_t p[3]) { return p[0] >= 0 && p[0] < kWorldSize && p[2] >= 0 && p[2] < kWorldSize; }
Vec3 worldOfNet(const int32_t p[3]) {
  const int32_t h = kWorldSize / 2;
  return Vec3{float(p[0] >= h ? p[0] - kWorldSize : p[0]), float(p[1]), float(p[2] >= h ? p[2] - kWorldSize : p[2])};
}
}  // namespace

// FUN_0046f530 / FUN_00470c00 as far as the server surely knows them: an enemy of the boat's city (attacked it - a
// hit the server accepted, banned there without being at home or carrying its beacon), not destroyed / capsule /
// towing / towed / docked / in a city, no sight artefact (the cloak needs it), at most kPoliceMaxAbove - margin above
// the ground and inside the boat's sector even PoliceSectorMarginCm away. **approximation**: wars are left out (the
// single player has none; online they only add attacks).
bool Server::policeAggroSure(const Session& s, int boat) const {
  if (cfg_.combat() || !s.hasState || s.destroyed || s.inCity || s.towing || s.towedBy || s.dockedWith) return false;
  if (s.state.flags & (SubState::Capsule | SubState::Sight)) return false;
  const PoliceBoat* b = policeGeo(boat);
  if (!b || !netInWorld(s.state.pos)) return false;
  const int c = boat / 8 + 1;
  bool enemy = (s.policeAttacker >> (c - 1)) & 1;
  if (!enemy && s.player.city != c && ((s.player.cityFlags >> (c - 1)) & 1)) {
    Player p = game_.emptyPlayer(s.player.saracType);
    enemy = !(inv::apply(p, game_.catalog(), s.items) && (cargo::beaconCityMask(p, game_.catalog()) >> (c - 1) & 1));
  }
  if (!enemy) return false;
  const Vec3 v = worldOfNet(s.state.pos);
  const float m = float(cfg_.policeSectorMarginCm);
  if (v.y - game_.groundHeight(v.x, v.z) > kPoliceMaxAbove - m) return false;
  for (const Vec3& d : {Vec3{0, 0, 0}, Vec3{m, 0, 0}, Vec3{-m, 0, 0}, Vec3{0, 0, m}, Vec3{0, 0, -m}})
    if (!b->inSector(v + d)) return false;
  return true;
}

void Server::startChase(Session& s, int boat, const int32_t pos[3], const int16_t dir[3]) {
  const PoliceBoat* g = policeGeo(boat);
  if (!g || !netInWorld(pos)) return;
  std::erase_if(s.policeChases, [&](const PoliceChase& c) { return c.boat == boat; });
  PoliceChase c;
  c.boat = boat;
  c.b = *g;
  c.b.pos = worldOfNet(pos);
  Vec3 d{dir[0] / 1024.0f, dir[1] / 1024.0f, dir[2] / 1024.0f};
  const float l = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
  c.b.dir = l > 0.1f ? d * (1.0f / l) : Vec3{0, 0, 1};
  c.b.state = 2;
  c.b.pitch = std::asin(std::clamp(c.b.dir.y, -1.0f, 1.0f));
  c.b.lastShotMs = -1e12;
  c.b.aiming = false;
  c.t = s.hasState ? s.state.netTime : 0;
  s.policeChases.push_back(c);
}

// after each accepted report: the server's boats attacking him follow it and shoot (PoliceFire, a flight of its own);
// an attack the client's rule surely calls for starts after PoliceStartGraceMs without his 0x29; the attacker bits
// end where he is near none of the city's boats (FUN_00491a20)
void Server::policeTick(Session& s, int64_t nowMs) {
  if (!policeGeo(0) || s.destroyed || s.inCity || !netInWorld(s.state.pos)) return;
  std::erase_if(s.policeChases, [&](const PoliceChase& c) {
    const PoliceRecord& r = police_.at(c.boat / 8 + 1, c.boat % 8);
    return r.state != 2 || r.target != s.station;
  });
  for (int bi = 0; bi < 32; ++bi) {  // attacks without a copy (a restart): from the record
    const PoliceRecord& r = police_.at(bi / 8 + 1, bi % 8);
    if (r.state == 2 && r.target == s.station &&
        std::none_of(s.policeChases.begin(), s.policeChases.end(), [&](const PoliceChase& c) { return c.boat == bi; }))
      startChase(s, bi, r.pos, r.dir);
  }
  std::vector<VictimPoint> trace;
  for (const Session::MovePoint& h : s.moveHist) trace.push_back({h.pos, h.t});
  const TowerTolerance tol = towerTolerance();
  const auto chase = [&](PoliceBoat& b, const Vec3& v) { game_.policeChase(b, v); };
  for (PoliceChase& c : s.policeChases) {
    const bool inFlight = std::any_of(s.towerSims.begin(), s.towerSims.end(), [&](const sarac::server::TowerShot& t) {
      return t.police == c.boat && t.result == TowerResult::Flying;
    });
    Vec3 fp, fd;
    int64_t ft = 0;
    if (!policeChaseAdvance(c, trace, inFlight, chase, tol.maxGapMs, fp, fd, ft)) continue;
    PoliceFire m;
    m.city = uint8_t(c.boat / 8 + 1);
    m.boat = uint8_t(c.boat % 8);
    m.target = s.station;
    m.pos[0] = wrapWorld(fp.x);
    m.pos[1] = int32_t(std::lround(fp.y));
    m.pos[2] = wrapWorld(fp.z);
    for (int k = 0; k < 3; ++k)
      m.dir[k] = int16_t(std::lround((k == 0 ? fd.x : k == 1 ? fd.y : fd.z) * 1024));
    t_.send(s.conn, encode(m), Delivery::Reliable);
    ++policeShotsFired_;
    s.policeShots.push_back({c.boat, nowMs});
    if (cfg_.checkTowerHits) {
      PoliceBoat at = c.b;
      at.pos = fp;
      at.dir = fd;
      s.towerSims.push_back(policeShot(c.boat, at, nowMs, tol));
    }
  }
  const Vec3 v = worldOfNet(s.state.pos);
  for (int c = 0; c < 4; ++c) {  // FUN_00491a20: near none of the city's boats -> the attacker flag ends
    bool near = false;
    for (int n = 0; n < 8 && !near; ++n) near = policeGeo(c * 8 + n)->nearZone(v);
    if (!near) s.policeAttacker &= uint8_t(~(1u << c));
  }
  for (int bi = 0; bi < 32; ++bi) {
    PoliceRecord& r = police_.at(bi / 8 + 1, bi % 8);
    int64_t& due = s.policeDueMs[size_t(bi)];
    const bool free = r.state != 2 && !(r.state == 4 && nowMs - r.time < 60000) && (s.policeObserved >> bi & 1);
    if (!free || !policeAggroSure(s, bi)) {
      due = -1;
      continue;
    }
    if (due < 0) due = nowMs;
    if (nowMs - due < cfg_.policeStartGraceMs) continue;
    // the client should have reported the attack (0x29) - the server starts it on the boat's patrol line next to
    // him (**approximation**: the patrol place of the client's clock is not known), heading at him
    due = -1;
    const PoliceBoat& g = *policeGeo(bi);
    float u = 0, w = 0;
    g.toLocal(v.x, v.z, u, w);
    Vec3 at = g.toWorld(std::clamp(u, -g.len / 2, g.len / 2), g.offset);
    at.y = game_.groundHeight(at.x, at.z) + 500;
    Vec3 d = v - at;
    const float dl = std::sqrt(d.x * d.x + d.z * d.z);
    d = dl > 1 ? Vec3{d.x / dl, 0, d.z / dl} : Vec3{0, 0, 1};
    r.state = 2;
    r.target = s.station;
    r.pos[0] = wrapWorld(at.x);
    r.pos[1] = int32_t(std::lround(at.y));
    r.pos[2] = wrapWorld(at.z);
    r.dir[0] = int16_t(std::lround(d.x * 1024));
    r.dir[1] = 0;
    r.dir[2] = int16_t(std::lround(d.z * 1024));
    r.time = nowMs;
    police_.changed();
    ++policeForcedStarts_;
    sendToObservers(bi / 8 + 1, bi % 8, encode(policeState(bi / 8 + 1, bi % 8, 0)), &s, true);
    startChase(s, bi, r.pos, r.dir);
  }
}

// ---- A291: tower torpedoes flown by the server, environment hits of the clients ----

// EnvHit: the client's world dealt damage to its own SARAC (source 1: a tower torpedo of refinery ref). Taken only for
// a shot the server fired at this station within TowerKillSeconds, once per shot, with that shot's damage and type
// 0x11; booked on the server's copy at once (inv::applyDamage, like a confirmed hit) - the next cargo report must
// hold it. A sure hit of the server's flight is matched by it.
void Server::onEnvHit(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeEnvHit(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed environment hit");
  if (m->source >= 2 && m->source <= 4) {
    // A292: collision damage (2 object, 3 own ram damage at station ref, 4 ground) - type 10, the zone of
    // the client's hit (objects / ram: 1 or 2 by the point, ground 4); booked at once (it only costs the sender),
    // matched with a damage the server proved (a shortfall is booked on top)
    const bool zoneOk = m->source == 4 ? m->zone == 4 : (m->zone == 1 || m->zone == 2);
    if (!s.hasState || s.destroyed || s.inCity || s.killDueMs >= 0 || m->kind != 10 || !zoneOk || m->amount == 0) {
      ++refusedEnvHits_;
      return;
    }
    bookOwnDamage(s, m->amount, m->zone, m->kind, nowMs);
    ++envHitsBooked_;
    if (m->source == 4) s.lastGroundMs = nowMs;
    std::erase_if(s.envReports, [&](const Session::EnvReport& e) { return e.source != 1 && nowMs - e.ms > 2 * cfg_.envHitAckMs; });
    for (auto it = s.envExpects.begin(); it != s.envExpects.end(); ++it)
      if (it->source == m->source && (m->source != 3 || it->ref == m->ref)) {
        if (it->amount > m->amount) {
          ++crashShortfalls_;
          bookOwnDamage(s, it->amount - m->amount, it->zone, 10, nowMs);
        }
        ++crashesConfirmed_;
        s.envExpects.erase(it);
        return;
      }
    s.envReports.push_back({m->ref, nowMs, m->source, m->amount});
    return;
  }
  if (m->source == 5) {
    // A293: a police torpedo (ref = boat (city - 1) * 8 + n): a shot of that boat at him within
    // PoliceHitWindowMs, once per shot, type 2, damage 100; booked and matched with the server's flight
    const int64_t pw = cfg_.policeHitWindowMs;
    std::erase_if(s.policeShots, [&](const Session::PoliceShotRec& e) { return nowMs - e.ms > pw; });
    std::erase_if(s.policeUsed, [&](const Session::PoliceShotRec& e) { return nowMs - e.ms > pw; });
    std::erase_if(s.envReports, [&](const Session::EnvReport& e) { return e.source == 5 && nowMs - e.ms > pw; });
    const int b = m->ref;
    const auto shots = std::count_if(s.policeShots.begin(), s.policeShots.end(), [&](const auto& e) { return e.boat == b; });
    const auto used = std::count_if(s.policeUsed.begin(), s.policeUsed.end(), [&](const auto& e) { return e.boat == b; });
    const bool ok = !cfg_.combat() && s.hasState && !s.destroyed && !s.inCity && s.killDueMs < 0 && b < 32 &&
                    m->kind == kPoliceTorpedoType && m->zone <= 6 && m->amount == kPoliceTorpedoDamage && shots > used;
    if (!ok) {
      ++refusedEnvHits_;
      return;
    }
    bookOwnDamage(s, m->amount, m->zone, m->kind, nowMs);
    ++envHitsBooked_;
    s.policeUsed.push_back({b, nowMs});
    for (auto it = s.towerSims.begin(); it != s.towerSims.end(); ++it)
      if (it->police == b && it->result == TowerResult::Hit) {
        s.towerSims.erase(it);
        ++policeHitsConfirmed_;
        return;
      }
    s.envReports.push_back({b, nowMs, 5, m->amount});
    return;
  }
  const int64_t window = int64_t{refRules_.towerKillSeconds} * 1000;
  std::erase_if(s.envUsed, [&](const Session::EnvReport& e) { return nowMs - e.ms > window; });
  std::erase_if(s.envReports, [&](const Session::EnvReport& e) { return e.source == 1 && nowMs - e.ms > window; });
  const int r = m->ref;
  int shots = 0, damage = -1;
  for (const Session::TowerShot& t : s.towerShots)
    if (t.refinery == r && nowMs - t.ms <= window) {
      ++shots;
      damage = t.damage;
    }
  const auto used = std::count_if(s.envUsed.begin(), s.envUsed.end(), [&](const Session::EnvReport& e) { return e.refinery == r; });
  const bool ok = !cfg_.combat() && m->source == 1 && s.hasState && !s.destroyed && !s.inCity && s.killDueMs < 0 &&
                  m->kind == 0x11 && m->zone <= 6 && shots > used && m->amount == damage;
  if (!ok) {
    ++refusedEnvHits_;
    return;
  }
  bookOwnDamage(s, m->amount, m->zone, m->kind, nowMs);
  ++envHitsBooked_;
  s.envUsed.push_back({r, nowMs});
  // a sure hit of the server's flight waiting for this report
  for (auto it = s.towerSims.begin(); it != s.towerSims.end(); ++it)
    if (it->refinery == r && it->result == TowerResult::Hit) {
      s.towerSims.erase(it);
      ++towerHitsConfirmed_;
      return;
    }
  s.envReports.push_back({r, nowMs});
}

// the flights of the tower torpedoes at s up to its newest accepted report
void Server::towerFlights(Session& s, int64_t nowMs) {
  const ShipInfo* si = mines_.ship(s.state.shipType);
  if (!si || s.destroyed || s.inCity || (s.state.flags & SubState::Capsule)) {
    towerSimUnsure_ += int(s.towerSims.size());
    s.towerSims.clear();
    return;
  }
  std::vector<VictimPoint> trace;
  for (const Session::MovePoint& h : s.moveHist) trace.push_back({h.pos, h.t});
  const TowerTolerance tol = towerTolerance();
  TowerEnv env;
  env.launch = [&](int r, int k, int up, const Vec3& target, torpedo_sim::Flight& f, int& dmg) {
    return game_.towerLaunch(r, k, up, target, f, dmg);
  };
  env.probe = [&](const torpedo_sim::Flight& f, Vec3 pts[10], bool obj[10], bool& ground) {
    return game_.torpedoProbe(f, pts, obj, ground);
  };
  env.chase = [&](PoliceBoat& b, const Vec3& v) { game_.policeChase(b, v); };
  env.othersNear = [&](const Vec3& p) {
    const int32_t q[3] = {wrapWorld(p.x), int32_t(std::lround(p.y)), wrapWorld(p.z)};
    for (const auto& [c, v] : sessions_)
      if (&v != &s && v.loggedIn && v.hasState && !v.destroyed && !v.inCity && sumDistance(v.state.pos, q) < tol.othersCm)
        return true;
    return false;
  };
  const float yaw = unpackAngle(s.state.yaw), pitch = unpackAngle(s.state.pitch), roll = unpackAngle(s.state.roll);
  // a decoy of the victim (WeaponEffect kind 0, BURST_EMITTER) after the shot may draw the torpedo
  for (auto it = s.towerSims.begin(); it != s.towerSims.end();) {
    sarac::server::TowerShot& t = *it;
    if (t.result == TowerResult::Flying && s.effectMs[0] >= t.fireMs) t.result = TowerResult::Unsure;
    const TowerResult before = t.result;
    towerAdvance(t, trace, yaw, pitch, roll, s.state.flags, *si, env, tol);
    if (t.result == TowerResult::Hit && before != TowerResult::Hit) {
      const bool pol = t.police >= 0;  // a police shot (EnvHit 5, ref = boat)
      ++(pol ? policeSureHits_ : towerSureHits_);
      t.sureMs = nowMs;
      auto rep = std::find_if(s.envReports.begin(), s.envReports.end(), [&](const Session::EnvReport& e) {
        return pol ? e.source == 5 && e.refinery == t.police : e.source == 1 && e.refinery == t.refinery;
      });
      if (rep != s.envReports.end()) {  // the victim reported it already
        s.envReports.erase(rep);
        ++(pol ? policeHitsConfirmed_ : towerHitsConfirmed_);
        it = s.towerSims.erase(it);
        continue;
      }
    }
    if (t.result == TowerResult::Miss || t.result == TowerResult::Unsure) {
      ++(t.result == TowerResult::Miss ? towerSimMisses_ : towerSimUnsure_);
      it = s.towerSims.erase(it);
      continue;
    }
    ++it;
  }
}

// a sure hit not reported within TowerHitAckMs: the server delivers it (a hit from station 0, type 0x11, origin
// torpedo / guided torpedo) through the damage book - the client applies it (World::applyRemoteHit); flights without a
// report for a minute end
void Server::towerHitTick(Session& s, int64_t nowMs) {
  for (auto it = s.towerSims.begin(); it != s.towerSims.end();) {
    if (it->result == TowerResult::Hit && it->sureMs >= 0 && nowMs - it->sureMs >= cfg_.towerHitAckMs) {
      const bool pol = it->police >= 0;  // a police torpedo hits with type 2 (heavy.ob)
      ++(pol ? policeHitsForced_ : towerHitsForced_);
      deliverHits(s, 0, {HitEntry{uint8_t(pol ? kPoliceTorpedoType : 0x11), uint8_t(it->guided ? 2 : 1), uint8_t(it->face),
                                  uint8_t(it->damage)}}, nowMs);
      it = s.towerSims.erase(it);
    } else if (nowMs - it->fireMs > 60000) {
      ++towerSimUnsure_;
      it = s.towerSims.erase(it);
    } else {
      ++it;
    }
  }
}

// ---- refineries (the original server*) ----

int64_t Server::placeDistance(int r, int place, const int32_t pos[3]) const {
  const RefineryPlace& p = refineries_.refinery(r).places[size_t(place)];
  return std::abs(int64_t{wrapDelta(wrapWorld(float(p.x)), pos[0])}) +
         std::abs(int64_t{wrapDelta(wrapWorld(float(p.z)), pos[2])});
}

RefineryState Server::refineryState(int r, uint32_t player, int64_t wallSeconds) const {
  // the original server: per receiver (byte 4 bit 7 = his), owner city, units, owner name
  RefineryState m;
  m.refinery = uint8_t(r);
  m.owner = uint8_t(refineries_.stateFor(r, player));
  const RefineryOwner& o = refineries_.owner(r);
  m.city = uint8_t(std::clamp(o.city, 0, 6));
  m.name = o.cityOwned ? std::string() : o.name.substr(0, 32);
  m.refName = o.refName.substr(0, 32);  // the original server
  if (m.owner == 1) {  // only the owner sees the account and the automatic transport
    m.account = int32_t(std::clamp<int64_t>(o.account, 0, 0x7FFFFFFF));
    m.autoTransport = o.autoTransport ? 1 : 0;
  }
  for (const RefineryPlace& p : refineries_.refinery(r).places) {
    RefineryState::Place q;
    q.level = uint8_t(std::clamp(p.level, 0, 5));
    q.damage = uint32_t(std::max(p.damage, 0));
    q.ageS = p.level ? uint32_t(std::clamp<int64_t>(wallSeconds - p.placedS, 0, 0x7FFFFFFF)) : 0;
    m.places.push_back(q);
  }
  return m;
}

void Server::sendRefineries(Session& s, int64_t wallSeconds) {
  for (int r = 0; r < refineries_.count(); ++r) {
    t_.send(s.conn, encode(refineryState(r, s.player.index, wallSeconds)), Delivery::Reliable);
    // the original server: 0x48 (regulators, stock) per own refinery, then 0x49
    if (!refineries_.owner(r).cityOwned && refineries_.owner(r).player == s.player.index) {
      sendStock(s, r);
      RefineryUpgradePrices up;  // the own prices for the factory rows
      up.refinery = uint8_t(r);
      for (int i = 0; i < 6; ++i) up.prices[size_t(i)] = std::clamp(refineries_.owner(r).upgradePrices[size_t(i)], 0, kMaxUpgradePrice);
      t_.send(s.conn, encode(up), Delivery::Reliable);
    }
  }
}

void Server::refineryChanged(int r, int64_t wallSeconds) {
  try {
    saveRefineries(db_, refineries_, r);
  } catch (const db::Error&) {
  }
  // 0x51 / 0x54 to all (the original server); the owner bit is per receiver
  for (auto& [c, o] : sessions_)
    if (o.loggedIn && !o.closing) t_.send(o.conn, encode(refineryState(r, o.player.index, wallSeconds)), Delivery::Reliable);
  sendSellInfo(r);  // after account / owner changes, like the original server
}

void Server::onRefineryBox(Session& s, const std::vector<uint8_t>& data, int64_t nowMs, int64_t wallSeconds) {
  auto m = decodeRefineryBox(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed refinery box");
  // refusal 0x50 / 0x52 to the sender: its client drops the unit into the sea
  auto refuse = [&] {
    ++refusedRefinery_;
    RefineryBox a = *m;
    a.refused = true;
    t_.send(s.conn, encode(a), Delivery::Reliable);
  };
  const int r = m->refinery, k = m->place, level = m->level;
  // FULL_GAME handlers only (no refineries in the combat games); GetNumber / GetPlatformNumber in range
  if (cfg_.combat() || !s.started || !s.hasState || m->refused || r >= refineries_.count() ||
      k >= int(refineries_.refinery(r).places.size()))
    return refuse();
  const bool tower = refineries_.refinery(r).places[size_t(k)].torpedo;
  // A251: launched only when stopped (placeRefineryBox / placeTorpedoTower `stopped`, text 140)
  if (m->stage == 0 && std::hypot(double(s.state.vel[0]), double(s.state.vel[2])) > refRules_.boxStoppedSpeed)
    return refuse();
  const int64_t flightMs = int64_t{refRules_.boxFlightSeconds} * 1000;
  std::erase_if(s.boxFlights, [&](const Session::BoxFlight& f) { return nowMs - f.ms > flightMs; });
  if (tower) {
    // 0x55 (refused 0x56: a foreign owner, a tower on the platform); own (A254): the
    // client's rules (placeTorpedoTower: own refinery), the platform within reach, the tower device in the server's
    // inventory. 0x57: platform still free, the damage from the server's device
    if (m->stage == 0) {
      if (refineries_.checkTower(r, k, s.player.index) != 0 || placeDistance(r, k, s.state.pos) > refRules_.boxReach)
        return refuse();
      auto it = std::find_if(s.items.begin(), s.items.end(), [&](const inv::Item& i) {
        const CatalogItem* c = game_.catalog().find(i.id);
        return c && c->keyword == "WEAPON_TORPEDO_TOWER";
      });
      if (it == s.items.end()) return refuse();
      s.boxFlights.push_back({r, k, 0, it->damage / 10000, nowMs});  // useTorpedoTower: ( / 10000) * 150 / 150
      s.items.erase(it);
      saveCargo(s);
      return;
    }
    auto f = std::find_if(s.boxFlights.begin(), s.boxFlights.end(),
                          [&](const Session::BoxFlight& b) { return b.refinery == r && b.place == k && b.level == 0; });
    if (f == s.boxFlights.end()) return refuse();
    const int pts = f->damage;
    s.boxFlights.erase(f);
    if (!refineries_.setTower(r, k, pts, s.player.index)) return refuse();
    refineryChanged(r, wallSeconds);
    return;
  }
  if (m->stage == 0) {
    // 0x4F: the client's rules (FUN_00511590 / the original server: foreign owner, level present, place used,
    // level 1 first), own (A251): the place within the beam's reach, the unit in the server's inventory
    if (refineries_.check(r, k, level, s.player.index) != 0 || placeDistance(r, k, s.state.pos) > refRules_.boxReach)
      return refuse();
    const std::string key = "REFINERY_BOX_" + std::to_string(level);
    auto it = std::find_if(s.items.begin(), s.items.end(), [&](const inv::Item& i) {
      const CatalogItem* c = game_.catalog().find(i.id);
      return c && c->keyword == key;
    });
    if (it == s.items.end()) return refuse();
    s.boxFlights.push_back({r, k, level, it->damage, nowMs});
    s.items.erase(it);
    saveCargo(s);
    return;
  }
  // 0x51: only a unit this player launched to this place
  auto f = std::find_if(s.boxFlights.begin(), s.boxFlights.end(), [&](const Session::BoxFlight& b) {
    return b.refinery == r && b.place == k && b.level == level;
  });
  if (f == s.boxFlights.end()) return refuse();
  const int damage = f->damage;
  s.boxFlights.erase(f);
  const RefineryOwner who{s.player.index, s.player.name, s.player.city, false};
  bool claimed = false;
  if (refineries_.setBox(r, k, level, damage, who, wallSeconds, &claimed) != 0) return refuse();
  if (claimed) {  // the original server, Player += 1, CITY += 1 and the war by supremacy
    s.player.refineryCount = refineries_.ownedBy(s.player.index);
    players_.update(s.player);
    supremacy(who.city, refineries_.activeCount(), true);
  }
  refineryChanged(r, wallSeconds);
  // A276: FUN_004a6870 at the sender of 0x51 (confirmation, bit 7 of byte 0x0B): event 0xB, index = level - 1
  addScore(s, 0xB, level - 1, false);
  ++refineryScores_;
}

void Server::onRefineryDamage(Session& s, const std::vector<uint8_t>& data, int64_t nowMs, int64_t wallSeconds) {
  auto m = decodeRefineryDamage(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed refinery damage");
  const int r = m->refinery, k = m->place;
  // the original server: damage <= 130, a unit on the place; own (A251): a launch of the shooter not long ago,
  // at most one hit per unit place and launch, the place within the shooter's sight
  bool ok = !cfg_.combat() && s.started && s.hasState && m->damage <= refRules_.maxHitDamage && r < refineries_.count() &&
            k < int(refineries_.refinery(r).places.size());
  if (ok) {
    const RefineryPlace& p = refineries_.refinery(r).places[size_t(k)];
    ok = p.level > 0 && nowMs - s.lastShotMs <= int64_t{refRules_.hitAfterShotSeconds} * 1000 &&
         placeDistance(r, k, s.state.pos) <= refRules_.hitReach;
  }
  if (ok && s.hitShotMs != s.lastShotMs) {
    s.hitShotMs = s.lastShotMs;
    s.hitsOnShot = 0;
  }
  if (!ok || ++s.hitsOnShot > refRules_.hitsPerShot) {
    ++refusedRefinery_;
    return;
  }
  s.attacked[r] = nowMs;  // refinery (FUN_005128b0): its towers shoot at the attacker
  applyRefineryDamage(r, k, m->damage, nowMs, wallSeconds, &s);
}

void Server::applyRefineryDamage(int r, int k, int damage, int64_t nowMs, int64_t wallSeconds, Session* shooter) {
  const RefineryPlace& hit = refineries_.refinery(r).places[size_t(k)];
  const int maxPoints = hit.torpedo ? refRules_.maxTowerDamage : refRules_.maxBoxDamage[size_t(hit.level - 1)];
  // A276: the units and the owner before the hit, for the destroyer's points (FUN_004a6ab0 reads its own
  // copy of the refinery before it removes the unit). Towers are not units (0x5A, no points); mine hits (shooter null,
  // 0x54 bit 0x40) give none.
  const bool unit = !hit.torpedo;
  const int hitLevel = hit.level;
  std::vector<int> levels;
  if (unit && hitLevel == 1)
    for (const RefineryPlace& p : refineries_.refinery(r).places)
      if (!p.torpedo && p.level > 0) levels.push_back(p.level);
  if (unit && hitLevel > 1) levels.push_back(hitLevel);
  const RefineryOwner owner0 = refineries_.owner(r);
  RefineryOwner lost;
  const int res = refineries_.addDamage(r, k, damage, maxPoints, &lost);
  if (res == 2 && unit && shooter && scores_.loaded()) {
    const int home = shooter->player.city;
    const bool own = !owner0.cityOwned && owner0.player && owner0.player == shooter->player.index;
    const int ownerCity = !owner0.player && !owner0.cityOwned ? -1 : own ? home : owner0.city;
    const bool war = cityWar(ownerCity, home);
    const bool banned = ownerCity >= 1 && ownerCity <= 4 && ((shooter->player.cityFlags >> (ownerCity - 1)) & 1);
    const int ev = sarac::refineryBoxPoints(ownerCity, home, war, banned);
    const bool expel = ownerCity >= 0 && sarac::refineryLossExpels(owner0.cityOwned, own, ownerCity, home);
    if (ev >= 0)
      for (size_t i = 0; i < levels.size(); ++i) {
        addScore(*shooter, ev, levels[i] - 1, expel && i + 1 == levels.size());  // FUN_004bfd10 after the points
        ++refineryScores_;
      }
  }
  refineryAlarm(r, nowMs);
  if (lost.player) {  // the owner's counter (Player -= 1) and the refinery account goes to him
    bool online = false;
    for (auto& [c, o] : sessions_)
      if (o.loggedIn && o.player.index == lost.player) {
        // online the original leaves it to his client (FUN_005148d0: Player +=); OpenSARAC books it on the
        // server as well (the client's next cargo report carries the same credits, A253)
        online = true;
        o.player.refineryCount = refineries_.ownedBy(o.player.index);
        o.player.account += int(std::min<int64_t>(lost.account, 0x7FFFFFFF));
        players_.update(o.player);
        saveCargo(o);
      }
    if (!online && lost.account > 0) {
      try {
        if (auto rec = players_.byIndex(lost.player))
          players_.updateCargo(rec->index, rec->account + int(std::min<int64_t>(lost.account, 0x7FFFFFFF)), rec->cargoSpace);
      } catch (const db::Error&) {
      }
    }
    // CITY -= 1, then the test with the refinery still counted as active (the original server comes later)
    supremacy(lost.city, refineries_.activeCount() + 1, false);
  }
  refineryChanged(r, wallSeconds);
}

WarFlags Server::warFlags() const {
  WarFlags m;
  for (int c = 1; c <= 6; ++c)
    for (int k = 0; k < 6; ++k) m.war[size_t(c - 1)][size_t(k)] = economy_.city(c).war[size_t(k)] ? 1 : 0;
  return m;
}

// CITY is the number of logged-in players whose home is this city - set 0 in the original server,
// +1 in the original server (home != 0, at most the registered players), on a move and -1 on an expel; the
// original server takes it as the
// consumption factor: stock -= round(stock * ( * MaxXCityUsed) / 10000). OpenSARAC counts the sessions before
// every price tick (**approximation** A245: the same number without the original's running counter)
void Server::countCityPlayers() {
  if (!economy_.loaded() || cfg_.combat()) return;
  std::array<uint32_t, CityEconomy::kCities> n{};
  for (const auto& [c, o] : sessions_)
    if (o.loggedIn && o.player.city >= 1 && o.player.city <= CityEconomy::kCities) ++n[size_t(o.player.city - 1)];
  for (int c = 1; c <= CityEconomy::kCities; ++c) economy_.city(c).usage = n[size_t(c - 1)];
}

void Server::supremacy(int city, int active, bool war) {
  // the original server accepts the main cities 1..4 only
  if (city < 1 || city > 4) return;
  const int n = refineries_.cityCount(city);
  if (!(active / 2 <= n && n > 3)) return;
  for (int other = 1; other <= 4; ++other)
    if (other != city) {
      economy_.city(city).war[size_t(other - 1)] = war;
      economy_.city(other).war[size_t(city - 1)] = war;
    }
  economy_.changed();
  saveEconomy();
  sendToAll(encode(warFlags()));
}

void Server::onRefineryAccount(Session& s, const std::vector<uint8_t>& data, int64_t wallSeconds) {
  auto m = decodeRefineryAccount(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed refinery account");
  // the original server: refused (0x5C) when the account would become negative. Own (A253): only the owner (the
  // original lets anybody), a deposit only from the credits the server knows, the change booked on his credits too
  const int r = m->refinery;
  const int64_t change = m->amount;
  bool ok = m->kind == 0 && !cfg_.combat() && s.started && r < refineries_.count();
  if (ok) {
    const RefineryOwner& o = refineries_.owner(r);
    ok = !o.cityOwned && o.player == s.player.index && (change <= 0 || change <= int64_t{s.player.account}) &&
         -change <= int64_t{0x7FFFFFFF} - std::max(s.player.account, 0);
  }
  if (!ok || !refineries_.changeAccount(r, change)) {
    ++refusedRefinery_;
    t_.send(s.conn, encode(RefineryAccount{m->refinery, 2, m->amount}), Delivery::Reliable);
    return;
  }
  s.player.account -= int(change);
  saveCargo(s);
  t_.send(s.conn, encode(RefineryAccount{m->refinery, 1, int32_t(refineries_.owner(r).account)}), Delivery::Reliable);
  refineryChanged(r, wallSeconds);  // the account to the owner (0x5E to the visitors: with the customer trade)
  autoTransport(r, &s, wallSeconds);  // the original server above 0x53C9
}

int Server::repairRate(const std::string& keyword) const {
  for (const CatalogItem& it : game_.catalog().items)
    if (it.keyword == keyword) return it.numbers.empty() ? 0 : it.numbers[0];
  return 0;
}

void Server::onRefineryRepair(Session& s, const std::vector<uint8_t>& data, int64_t wallSeconds) {
  auto m = decodeRefineryRepair(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed refinery repair");
  // the original server: refused (0x65 / 0x67) for a foreign owner or nothing on the place; own
  // (A254): only the owner, only a damaged unit / tower, and the repair price of the client (boxRepairPrice /
  // towerRepairPrice with the device's repair rate) is taken from the credits the server knows
  const int r = m->refinery, k = m->place;
  bool ok = m->kind == 0 && !cfg_.combat() && s.started && r < refineries_.count() &&
            k < int(refineries_.refinery(r).places.size());
  int price = 0;
  if (ok) {
    const RefineryOwner& o = refineries_.owner(r);
    const RefineryPlace& p = refineries_.refinery(r).places[size_t(k)];
    ok = !o.cityOwned && o.player == s.player.index && p.level > 0 && p.damage > 0;
    if (ok)
      price = p.torpedo ? towerRepairPrice(p, repairRate("WEAPON_TORPEDO_TOWER"))
                        : boxRepairPrice(p, repairRate("REFINERY_BOX_" + std::to_string(p.level)));
    ok = ok && price >= 0 && price <= s.player.account;
  }
  if (!ok || !refineries_.repair(r, k)) {
    ++refusedRefinery_;
    t_.send(s.conn, encode(RefineryRepair{m->refinery, m->place, 2}), Delivery::Reliable);
    return;
  }
  s.player.account -= price;
  saveCargo(s);
  t_.send(s.conn, encode(RefineryRepair{m->refinery, m->place, 1}), Delivery::Reliable);
  refineryChanged(r, wallSeconds);  // the repaired place to all (the original server)
}

void Server::refineryAlarm(int r, int64_t nowMs) {
  // the original server: 110 s after the last one, a refinery with an owner city
  // ( & 0x3F without bit 0x40, A254: a city's refinery or one of a player with a home city) -> 0x8E to all
  const RefineryOwner& o = refineries_.owner(r);
  if (o.city <= 0 || (!o.player && !o.cityOwned)) return;
  if (refineryAlarmMs_.size() < size_t(refineries_.count())) refineryAlarmMs_.resize(size_t(refineries_.count()), INT64_MIN);
  int64_t& last = refineryAlarmMs_[size_t(r)];
  if (last != INT64_MIN && nowMs - last <= int64_t{refRules_.alarmSeconds} * 1000) return;
  last = nowMs;
  sendToAll(encode(RefineryAlarm{uint8_t(r)}));
}

void Server::onRefineryOwnerAction(Session& s, const std::vector<uint8_t>& data, int64_t wallSeconds) {
  auto m = decodeRefineryOwnerAction(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed refinery owner action");
  const int r = m->refinery;
  // the original server: only the owner ( station == sender); own (A255): the sale
  // with the client's rule canSellToCity (level > 3, a city of the refinery's OwnCity mask = the home city), the price
  // (cityPrice) and the refinery account booked on the server's credits
  bool ok = !cfg_.combat() && s.started && r < refineries_.count() && !refineries_.owner(r).cityOwned &&
            refineries_.owner(r).player == s.player.index;
  if (ok && m->action == 0) {
    Refinery view = refineries_.refinery(r);
    view.state = 1;
    ok = canSellToCity(view, s.player.city, wallSeconds);
  }
  if (!ok) {
    ++refusedRefinery_;
    return;
  }
  if (m->action == 1) {
    refineries_.setAutoTransport(r, m->value != 0);
    refineryChanged(r, wallSeconds);
    autoTransport(r, &s, wallSeconds);  // the original server above 0x53C9
    return;
  }
  if (m->action == 2) {  // automatic production on / off
    refineries_.setAutoProduction(r, m->value != 0);
    autoProduce(r);
    try {
      saveRefineries(db_, refineries_, r);
    } catch (const db::Error&) {
    }
    sendStock(s, r);
    sendSellInfo(r);
    return;
  }
  const int64_t price = cityPrice(refineries_.refinery(r), game_.catalog());
  RefineryOwner was;
  refineries_.saleToCity(r, &was);
  s.player.account = int(std::min<int64_t>(int64_t{s.player.account} + price + was.account, 0x7FFFFFFF));
  s.player.refineryCount = refineries_.ownedBy(s.player.index);
  players_.update(s.player);
  saveCargo(s);
  refineryChanged(r, wallSeconds);  // 0x4E to all around: the refinery belongs to the city now
}

void Server::onRefineryPost(Session& s, const std::vector<uint8_t>& data, int64_t nowMs, int64_t wallSeconds) {
  auto m = decodeRefineryPost(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed refinery post");
  const int r = m->refinery;
  // the original server (anybody, with the station's name); own (A255): the owner or a SARAC
  // at the refinery (BoxReach of a place), printable text, at most one line per MailboxSeconds
  std::string text;
  for (char c : m->text)
    if (static_cast<unsigned char>(c) >= 0x20) text += c;
  bool ok = !cfg_.combat() && s.started && r < refineries_.count() && !text.empty() &&
            (s.lastPostMs == INT64_MIN || nowMs - s.lastPostMs >= int64_t{refRules_.mailboxSeconds} * 1000);
  if (ok && refineries_.owner(r).player != s.player.index) {
    bool near = false;
    for (int k = 0; k < int(refineries_.refinery(r).places.size()) && s.hasState && !near; ++k)
      near = placeDistance(r, k, s.state.pos) <= refRules_.boxReach;
    ok = near;
  }
  if (!ok) {
    ++refusedRefinery_;
    return;
  }
  s.lastPostMs = nowMs;
  refineries_.addNote(r, {wallSeconds, s.player.name.substr(0, 32), text}, refRules_.mailboxLines);
  try {
    saveRefineries(db_, refineries_, r);
  } catch (const db::Error&) {
  }
  for (auto& [c, o] : sessions_)  // the owner's open mailbox (0x63, like the original's event 0x30)
    if (o.loggedIn && o.player.index == refineries_.owner(r).player && refineries_.owner(r).player) sendMailbox(o, r);
}

void Server::sendMailbox(Session& s, int r) {
  RefineryMailbox mb;
  mb.refinery = uint8_t(r);
  for (const RefineryNote& n : refineries_.mailbox(r)) mb.lines.push_back({n.time, n.name, n.text});
  t_.send(s.conn, encode(mb), Delivery::Reliable);
}

void Server::onRefineryMailbox(Session& s, const std::vector<uint8_t>& data) {
  auto m = decodeRefineryMailbox(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed refinery mailbox");
  // the original server answers anybody; own (A255): only the owner reads his mailbox
  if (!m->request || cfg_.combat() || m->refinery >= refineries_.count() || refineries_.owner(m->refinery).cityOwned ||
      refineries_.owner(m->refinery).player != s.player.index) {
    ++refusedRefinery_;
    return;
  }
  sendMailbox(s, m->refinery);
}

void Server::onRefineryReport(Session& s, const std::vector<uint8_t>& data, int64_t wallSeconds) {
  auto m = decodeRefineryReport(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed refinery report");
  const int r = m->refinery;
  // the original server stores any line; own (A255): only the owner, at least one line, and
  // every line taken from the server's own mailbox by its time (the client cannot forge the reported text)
  bool ok = !cfg_.combat() && r < refineries_.count() && !refineries_.owner(r).cityOwned &&
            refineries_.owner(r).player == s.player.index && !m->times.empty();
  std::vector<std::pair<int64_t, std::string>> lines;
  for (int64_t t : m->times) {
    if (!ok) break;
    const auto& mb = refineries_.mailbox(r);
    auto it = std::find_if(mb.begin(), mb.end(), [&](const RefineryNote& n) { return n.time == t; });
    ok = it != mb.end();
    if (ok) lines.push_back({it->time, it->name + ": " + it->text});
  }
  if (!ok) {
    ++refusedRefinery_;
    return;
  }
  const Refinery& rf = refineries_.refinery(r);
  const std::string name = rf.name.empty() ? "Refinery " + std::to_string(r) : rf.name;
  if (reports_.writeRefinery(s.player.name, name, m->subject, lines, wallSeconds)) ++reportsWritten_;
}

int64_t Server::centreDistance(int r, const int32_t pos[3]) const {
  const Refinery& rf = refineries_.refinery(r);
  return std::abs(int64_t{wrapDelta(wrapWorld(float(rf.x)), pos[0])}) +
         std::abs(int64_t{wrapDelta(wrapWorld(float(rf.z)), pos[2])});
}

void Server::sendStock(Session& s, int r) {
  RefineryStock m;
  m.refinery = uint8_t(r);
  const RefineryEconomy& e = refineries_.stockOf(r);
  m.total = e.totalUnits();
  for (int i = 0; i < 4; ++i) m.regulators[i] = int16_t(refineries_.owner(r).regulators[size_t(i)]);
  m.goods = e.goods;
  m.autoProduction = refineries_.owner(r).autoProduction ? 1 : 0;
  for (int i = 0; i < 4; ++i) m.points[i] = e.points[i];
  for (const RefineryOrder& o : e.queue) m.queue.push_back({o.itemId, o.count, o.mask});
  for (const RefineryOrder& o : e.produced) m.produced.push_back({o.itemId, o.count, o.mask});
  t_.send(s.conn, encode(m), Delivery::Reliable);
}

void Server::sendSellInfo(int r) {
  // the original server: account, regulators, stock to every visitor but the owner
  const RefineryOwner& o = refineries_.owner(r);
  RefinerySellInfo m;
  m.refinery = uint8_t(r);
  m.cityOwned = o.cityOwned ? 1 : 0;
  m.account = o.cityOwned ? 0 : int32_t(std::clamp<int64_t>(o.account, 0, 0x7FFFFFFF));
  m.total = refineries_.stockOf(r).totalUnits();
  for (int i = 0; i < 4; ++i) m.regulators[i] = o.cityOwned ? 0 : int16_t(o.regulators[size_t(i)]);
  for (const RefineryOrder& p : refineries_.stockOf(r).produced) m.produced.push_back({p.itemId, p.count, p.mask});  // 0x86
  const auto bytes = encode(m);
  for (auto& [c, v] : sessions_)
    if (v.loggedIn && !v.closing && v.visiting == r && (o.cityOwned || v.player.index != o.player))
      t_.send(v.conn, bytes, Delivery::Reliable);
  sendUpgradePrices(r);  // 0x83 with the visit (0x86 carries them in the original)
}

void Server::onRefineryVisit(Session& s, const std::vector<uint8_t>& data) {
  auto m = decodeRefineryVisit(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed refinery visit");
  const int r = m->refinery;
  if (!m->in) {  // the original server byte 4 = 0: the station leaves the visitors
    if (s.visiting == r) s.visiting = -1;
    return;
  }
  // byte 4 = 1: a free one of the four visitor places, then 0x5E (and 0x86 with the factory) to him. Own (A256): an
  // owned refinery (a player's or a city's), at its centre (VisitReach)
  int visitors = 0;
  for (auto& [c, v] : sessions_)
    if (v.loggedIn && v.visiting == r && &v != &s) ++visitors;
  const bool ok = !cfg_.combat() && s.started && s.hasState && r < refineries_.count() &&
                  (refineries_.owner(r).cityOwned || refineries_.owner(r).player) &&
                  visitors < refRules_.maxVisitors && centreDistance(r, s.state.pos) <= refRules_.visitReach;
  if (!ok) {
    ++refusedRefinery_;
    return;
  }
  s.visiting = r;
  sendSellInfo(r);
}

void Server::onRefineryRegulators(Session& s, const std::vector<uint8_t>& data) {
  auto m = decodeRefineryRegulators(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed refinery regulators");
  const int r = m->refinery;
  // the original server takes them from anybody; own (A256): only the owner, -100..999 (decoder)
  if (cfg_.combat() || r >= refineries_.count() || refineries_.owner(r).cityOwned ||
      refineries_.owner(r).player != s.player.index) {
    ++refusedRefinery_;
    return;
  }
  refineries_.setRegulators(r, {m->regulators[0], m->regulators[1], m->regulators[2], m->regulators[3]});
  try {
    saveRefineries(db_, refineries_, r);
  } catch (const db::Error&) {
  }
  sendSellInfo(r);
}

void Server::onRefineryStock(Session& s, const std::vector<uint8_t>& data) {
  auto m = decodeRefineryStock(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed refinery stock");
  // the original server answers anybody; own (A256): only the owner sees the stock
  if (!m->request || cfg_.combat() || m->refinery >= refineries_.count() || refineries_.owner(m->refinery).cityOwned ||
      refineries_.owner(m->refinery).player != s.player.index) {
    ++refusedRefinery_;
    return;
  }
  sendStock(s, m->refinery);
}

void Server::onRefineryGoods(Session& s, const std::vector<uint8_t>& data, int64_t wallSeconds) {
  auto m = decodeRefineryGoods(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed refinery goods");
  const int r = m->refinery;
  // the original server take amount and payment from the client. Own (A256): the server repeats
  // the action on its copy of the cargo with the client's functions (reftrade), so the units come from the server's
  // containers and the price from its account and regulators; the owner works at the refinery (VisitReach), a
  // customer must have docked (0x79)
  const Catalog& cat = game_.catalog();
  bool ok = !cfg_.combat() && s.started && s.hasState && r < refineries_.count();
  Player p = game_.emptyPlayer(s.player.saracType);
  ok = ok && inv::apply(p, cat, s.items);
  p.credits = s.player.account;
  const RefineryOwner o = ok ? refineries_.owner(r) : RefineryOwner{};
  const bool own = ok && !o.cityOwned && o.player && o.player == s.player.index;
  const int level = ok ? refineries_.refinery(r).activeLevel(wallSeconds) : 0;
  const int bays = int(p.cargo.size());
  // cargo actions of the owner at the refinery; producing works from the remote screens as well (FUN_004f6c90)
  if (ok && (m->op <= 2 || m->op == 5)) ok = own && centreDistance(r, s.state.pos) <= refRules_.visitReach;
  if (ok && m->op == 4) ok = own;
  // the customer screen exists only after the server answered his visit (DAT_006427fc, 0x86
  // FUN_004a8640) and while he is docked there - a visit announced once does not allow trading from afar
  if (ok && (m->op == 3 || m->op == 6))
    ok = s.visiting == r && centreDistance(r, s.state.pos) <= refRules_.visitReach;
  if (ok && (m->op == 0 || m->op == 2 || m->op == 3)) ok = m->bay < bays && p.cargo[m->bay] >= 0;
  if (ok && (m->op == 5 || m->op == 6)) ok = m->field >= 0 && m->field < bays && p.cargo[size_t(m->field)] < 0;
  bool changedAccount = false;
  // A279: the customer's prices are the client's (its table and missions), not the process-wide ones of the
  // server (the single player's table and start mission)
  ScopedEconomy pricesOfClient(clientPrices(s));
  ScopedMissions missionsOfClient(clientMissions(s));
  if (ok) {
    RefineryEconomy& e = refineries_.stock(r);
    switch (m->op) {
      case 0: {  // owner: FUN_00508b10 button 204 (refineryAccepts at the effective level, clipped to the capacity)
        const CatalogItem* it = cat.find(p.cargo[m->bay]);
        ok = it && refineryAccepts(*it, false, false, level) && reftrade::put(p, cat, e, m->bay, m->all != 0) > 0;
        break;
      }
      case 1: {  // owner: button 203 at the selected empty field
        size_t entry = e.goods.size();
        for (size_t i = 0; i < e.goods.size(); ++i)
          if (e.goods[i].first == m->item) entry = i;
        ok = entry < e.goods.size() && m->field >= 0 && m->field < bays && p.cargo[size_t(m->field)] < 0 &&
             reftrade::get(p, cat, e, entry, m->field);
        break;
      }
      case 2:  // owner: button 205 (a packed container from the entry of its kind)
        ok = reftrade::fill(p, cat, e, m->bay);
        break;
      case 4:  // owner: factory "produce" (FUN_00518090; the client sends 0x85 with the result)
        ok = !e.queue.empty();
        if (ok) e.produce(cat);
        break;
      case 5:  // owner: storage FUN_0050b0a0 button 203 (0x87 without payment)
        ok = reftrade::takeProduced(p, cat, e, m->item, m->field);
        break;
      case 6: {  // customer: rfcus24 button 203 (0x87: the original server, account += price)
        ok = s.visiting == r && !own && (o.cityOwned || o.player);
        if (!ok) break;
        long acc = long(o.account);
        // + the upgrades at the refinery's prices (FUN_0042a040, 0x83)
        ok = reftrade::buyFromRefinery(p, cat, e, m->item, 0, o.cityOwned ? nullptr : &acc, m->field, &o.upgradePrices) == 0;
        if (ok && !o.cityOwned) changedAccount = refineries_.changeAccount(r, int64_t{acc} - o.account);
        break;
      }
      default: {  // customer: rfcus24 button 204, docked, a refinery of another owner
        const CatalogItem* it = cat.find(p.cargo[m->bay]);
        ok = s.visiting == r && !own && (o.cityOwned || o.player) && it;
        if (!ok) break;
        const int k = reftrade::regulatorIndex(*it);
        long acc = long(o.account);
        const long price = reftrade::sellToRefinery(p, cat, m->bay, m->all != 0, o.cityOwned,
                                                    k >= 0 ? o.regulators[size_t(k)] : 0, &acc, level, &e);
        ok = price >= 0;
        if (ok && !o.cityOwned) changedAccount = refineries_.changeAccount(r, int64_t{acc} - o.account);
        break;
      }
    }
  }
  if (!ok) {
    ++refusedRefinery_;
    sendCargo(s);  // the server's copy goes back
    if (r < refineries_.count() && own) sendStock(s, r);
    else if (r < refineries_.count() && s.visiting == r) sendSellInfo(r);
    return;
  }
  s.items = inv::itemsOf(p);
  s.player.account = p.credits;
  saveCargo(s);
  if (m->op == 0 || m->op == 3 || m->op == 6) autoProduce(r);  // the original server after Put / TakeOne
  try {
    saveRefineries(db_, refineries_, r);
  } catch (const db::Error&) {
  }
  // the answer to the sender and the owner (the original server), 0x5E to the visitors
  for (auto& [c, v] : sessions_)
    if (v.loggedIn && !v.closing && !o.cityOwned && o.player && v.player.index == o.player) sendStock(v, r);
  if (changedAccount)
    for (auto& [c, v] : sessions_)  // the owner's account display (RefineryState, only he sees it)
      if (v.loggedIn && !v.closing && v.player.index == o.player)
        t_.send(v.conn, encode(refineryState(r, v.player.index, wallSeconds)), Delivery::Reliable);
  sendSellInfo(r);
  if (m->op == 0 || m->op == 3) autoTransport(r, &s, wallSeconds);
}

bool Server::autoProduce(int r) {
  if (r < 0 || r >= refineries_.count() || !refineries_.owner(r).autoProduction || refineries_.stockOf(r).queue.empty())
    return false;
  return refineries_.stock(r).produce(game_.catalog());  // own (A257): the client's rule FUN_00518090
}

void Server::onRefineryQueue(Session& s, const std::vector<uint8_t>& data) {
  auto m = decodeRefineryQueue(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed refinery queue");
  const int r = m->refinery;
  // the original server: only the owner; own (A257): the client's rules of the factory screen - a
  // producible device (FUN_004184a0), at most 72 - store pieces per order (FUN_00511150), the upgrade levels of the
  // device and the player's licences (FUN_004f6c90 check boxes 651..655)
  bool ok = !cfg_.combat() && r < refineries_.count() && !refineries_.owner(r).cityOwned &&
            refineries_.owner(r).player == s.player.index;
  const Catalog& cat = game_.catalog();
  std::vector<RefineryOrder> queue;
  if (ok) {
    const auto made = reftrade::producible(cat);
    const int stored = refineries_.stockOf(r).producedCount();
    for (const FactoryEntry& f : m->orders) {
      const CatalogItem* it = cat.find(f.item);
      ok = ok && it && std::find(made.begin(), made.end(), it) != made.end() &&
           stored + f.count <= RefineryEconomy::kMaxProduced &&
           (f.mask & ~(reftrade::factoryUpgradeLevels(cat, *it) & s.player.upgradeLicense)) == 0;
      queue.push_back({f.item, f.count, f.mask});
    }
  }
  if (!ok) {
    ++refusedRefinery_;
    if (r < refineries_.count() && refineries_.owner(r).player == s.player.index) sendStock(s, r);
    return;
  }
  refineries_.stock(r).queue = std::move(queue);
  autoProduce(r);
  try {
    saveRefineries(db_, refineries_, r);
  } catch (const db::Error&) {
  }
  sendStock(s, r);
  sendSellInfo(r);
}

void Server::onUpgradeLicence(Session& s, const std::vector<uint8_t>& data) {
  auto m = decodeUpgradeLicence(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed upgrade licence");
  // the original server takes the byte; own (A257): licences are bought, never given back (the server keeps every
  // bit it knows), only by a started agent
  // A258: each new licence costs licencePrice (FUN_004f67f0) in a city that offers it (kUpgradeLevels mask,
  // the last report in the city's area), paid from the server's account
  const int added = m->bits & ~s.player.upgradeLicense;
  int64_t price = 0;
  const bool keeps = (m->bits & s.player.upgradeLicense) == s.player.upgradeLicense;
  bool ok = s.started && !cfg_.combat() && keeps;
  if (ok && added) {
    ok = m->city >= 1 && nearCity(s, m->city);
    for (int i = 0; i < 6 && ok; ++i)
      if (added >> i & 1) {
        ok = (kUpgradeLevels[i].cityMask >> (m->city - 1)) & 1;
        price += licencePrice(i, m->city == s.player.city);
      }
    ok = ok && price <= s.player.account;
  }
  if (!ok) {
    if (!keeps) ++refusedRefinery_;  // a licence given back (A257)
    else ++refusedPurchases_;        // no city offering it here / not enough credits (A258)
    t_.send(s.conn, encode(UpgradeLicence{uint8_t(s.player.upgradeLicense & 0x3F)}), Delivery::Reliable);
    sendCargo(s);
    return;
  }
  s.player.account -= int(price);
  if (added) saveCargo(s);
  s.player.upgradeLicense = m->bits;
  try {
    players_.update(s.player);
  } catch (const db::Error&) {
  }
}

void Server::onCamera(Session& s, const std::vector<uint8_t>& data, int64_t wallSeconds) {
  auto m = decodeCamera(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed camera");
  // the original server store what the client sends. Own (A257): a printable name, set only at the
  // own SARAC (CameraReach of the last reported position), a new name (FUN_004d60b0 refreshes an existing one
  // locally), at most MaxCameras; delete only an existing one; the server sets lTime.
  bool ok = m->kind < 2 && !cfg_.combat() && s.started;
  std::vector<CameraEntry> list;
  CameraEntry e = ok ? m->cameras[0] : CameraEntry{};
  for (char c : e.name) ok = ok && static_cast<unsigned char>(c) >= 0x20;
  ok = ok && !e.name.empty();
  if (ok) {
    try {
      list = loadCameras(db_, s.player.index);
    } catch (const db::Error&) {
      ok = false;
    }
  }
  const auto it = std::find_if(list.begin(), list.end(), [&](const CameraEntry& c) { return c.name == e.name; });
  if (ok && m->kind == 0) {
    const int32_t pos[3] = {wrapWorld(float(e.x)), e.y, wrapWorld(float(e.z))};
    ok = s.hasState && it == list.end() && int(list.size()) < camRules_.maxCameras &&
         std::abs(int64_t{wrapDelta(pos[0], s.state.pos[0])}) + std::abs(int64_t{wrapDelta(pos[2], s.state.pos[2])}) <=
             camRules_.cameraReach;
    e.time = wallSeconds;
    if (ok) list.push_back(e);
  } else if (ok) {
    ok = it != list.end();
    if (ok) list.erase(it);
  }
  if (!ok) {
    ++refusedCameras_;
    return;
  }
  try {
    saveCameras(db_, s.player.index, list);
  } catch (const db::Error&) {
  }
}

// Before the first position report of a session the client is still in the city it starts in (FrontEnd: the home city
// 1..4, without one Gabriel or Demeter) and has nothing to report: it trades, buys and asks for a free gate there.
// **own addition** A305
bool Server::nearCity(const Session& s, int city) const {
  if (s.hasState) return nearCityAt(s.state.pos, city);
  const int home = s.player.city;
  return home >= 1 && home <= 4 ? city == home : city == 2 || city == 4;
}

bool Server::nearCityAt(const int32_t pos[3], int city) const {
  constexpr int32_t kCityReach = 40000;  // own: the docking gates lie inside the area (A247)
  int ax = 0, az = 0, aw = 0, ad = 0;
  if (!game_.cityArea(city, ax, az, aw, ad)) return false;
  return std::abs(wrapDelta(wrapWorld(float(ax + aw / 2)), pos[0])) <= aw / 2 + kCityReach &&
         std::abs(wrapDelta(wrapWorld(float(az + ad / 2)), pos[2])) <= ad / 2 + kCityReach;
}

// own, A259: a report with the jump bit (Teleported, set by the client for a move faster than it can sail:
// teleporter, dock exit, capsule) skips the speed check only after a jump the server knows: the capsule after a
// destruction, the target of a paid teleporter (Purchase kind 5, JumpReachCm), or the gate of the city / refinery the
// SARAC was at (leaving the city or the dock where it entered). Otherwise the move is checked like any other.
bool Server::jumpAllowed(Session& s, const SubState& to) {
  if (!cfg_.checkJumps || cfg_.combat() || s.destroyed) return true;  // combat: the arena respawn (FUN_00532b90)
  if (s.jumpPaid) {
    const int64_t d = std::abs(int64_t{wrapDelta(s.jumpTo[0], to.pos[0])}) + std::abs(int64_t{wrapDelta(s.jumpTo[1], to.pos[2])});
    if (d <= cfg_.jumpReachCm) {
      s.jumpPaid = false;
      return true;
    }
  }
  for (int c = 1; c <= CityEconomy::kCities; ++c)
    if (nearCityAt(s.state.pos, c) && nearCityAt(to.pos, c)) return true;
  for (int r = 0; r < refineries_.count(); ++r)
    if (centreDistance(r, s.state.pos) <= refRules_.visitReach && centreDistance(r, to.pos) <= refRules_.visitReach)
      return true;
  return false;
}

// own, A258: the dry dock (FUN_004f4e30 224 / 225 / 226), the shipyard (FUN_004ca3f0 buy) and the
// teleporter (FUN_004db770) change the account on the client only in the original. The server repeats the action on
// its copy of the cargo and the ship (the client sent the state before it) with the client's own code (DryDock::perform,
// ShipYard::buyClass, teleportLine) and takes the price: dock in a city (SEL_CITY, last report in its area) or at a
// refinery (city 0, VisitReach of its centre), shipyard only in the home city (pirate cities: both > 4), rank from the
// server's points, teleporter height checks with the server's terrain and the price from the last report. Refused: no
// change, the server's state goes back (refusedPurchases).
void Server::onPurchase(Session& s, const std::vector<uint8_t>& data) {
  const auto m = decodePurchase(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed purchase");
  auto refuse = [&] {
    ++refusedPurchases_;
    sendCargo(s);
  };
  Player p;
  if (cfg_.combat() || !s.started || (!s.hasState && (m->city == 0 || m->kind > 4)) || !s.shipKnown ||
      !game_.playerOf(s.player.saracType, s.items, s.ship, p))
    return refuse();
  // A279: the departments price with the client's table and missions (the city's 0x1F it got on entering)
  ScopedEconomy pricesOfClient(clientPrices(s));
  ScopedMissions missionsOfClient(clientMissions(s));
  p.credits = s.player.account;
  p.points = std::max(s.player.score, 0);
  p.capsule = (s.state.flags & SubState::Capsule) != 0;
  const bool home = m->city != 0 && m->city == s.player.city;
  if (m->kind <= 4) {
    bool at = m->city != 0 && nearCity(s, m->city);
    if (m->city == 0 && m->kind <= 3)  // refinery dry dock
      for (int r = 0; r < refineries_.count() && !at; ++r) at = centreDistance(r, s.state.pos) <= refRules_.visitReach;
    if (!at) return refuse();
  }
  if (m->kind <= 3) {
    DryDock dd(game_.catalog(), p);
    dd.setPlace(!home, m->city);
    dd.selectSlot(m->slot);
    if (dd.perform(m->kind, m->level) != 0) return refuse();
  } else if (m->kind == 4) {
    // FrontEnd::shipyardHere: home city, or home and city both pirate cities
    if (!(home || (s.player.city > 4 && m->city > 4))) return refuse();
    ShipYard yard(game_.vfs(), game_.catalog(), p, game_.classes(), game_.ranks());
    yard.setPlace(!home);
    if (!yard.buyClass(m->level)) return refuse();
  } else {
    const float g = game_.groundHeight(float(m->x), float(m->z));
    if (teleportHeightCheck(game_.seaLevel(), g, m->level) != 0) return refuse();
    const TeleportLine tl = teleportLine(s.state.pos[0], s.state.pos[1], s.state.pos[2], wrapWorld(float(m->x)),
                                         wrapWorld(float(m->z)), int(g), m->level, kWorldSize, kWorldSize);
    if (p.credits < tl.cost) return refuse();
    p.credits -= tl.cost;
    s.jumpPaid = true;  // the next jump report may land there
    s.jumpTo[0] = wrapWorld(float(m->x));
    s.jumpTo[1] = wrapWorld(float(m->z));
  }
  s.items = inv::itemsOf(p);
  s.ship = inv::shipOf(p);
  s.player.account = p.credits;
  s.player.saracType = p.shipClass;
  ++purchases_;
  saveCargo(s);
  try {
    players_.update(s.player);
  } catch (const db::Error&) {
  }
}

// the original server: byte 3 <= 1, int32 amount, name 0x20 of the receiver. Online -> echo to the
// sender (FUN_004a49a0 kind 1, own station: account -= amount) and 0x25 kind 1 with the sender's name to the receiver
// (account += amount); offline -> MoneyTransactions row (type 1) by name, echo; unknown name -> 0x24 with the name
// (FUN_004efb10: text 607). The original takes any amount; own (A258): 0 < amount <= the server's account, not the own
// name, full game and started; the server books both accounts.
void Server::onMoneyTransfer(Session& s, const std::vector<uint8_t>& data, int64_t wallSeconds) {
  const auto m = decodeMoneyTransfer(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed transfer");
  if (cfg_.combat() || !s.started || m->result != 0 || m->amount <= 0 || m->amount > s.player.account ||
      m->name.empty() || m->name == s.player.name) {
    ++refusedTransfers_;
    return sendCargo(s);
  }
  Session* to = nullptr;
  for (auto& [c, x] : sessions_)
    if (x.loggedIn && x.player.name == m->name && &x != &s) to = &x;
  if (to) {
    s.player.account -= m->amount;
    to->player.account += m->amount;
    saveCargo(s);
    saveCargo(*to);
    t_.send(to->conn, encode(MoneyTransfer{1, m->amount, s.player.name.substr(0, 32)}), Delivery::Reliable);
  } else {
    std::optional<PlayerRecord> rec;
    try {
      rec = players_.find(m->name, cfg_.gameMode);
    } catch (const db::Error&) {
    }
    if (!rec || rec->index == s.player.index) {
      t_.send(s.conn, encode(MoneyTransfer{2, m->amount, m->name}), Delivery::Reliable);
      return;
    }
    try {
      db::Transaction tr(db_);
      players_.addMoneyTransaction(MoneyTransaction{rec->index, 1, m->amount, wallSeconds, s.player.name});
      s.player.account -= m->amount;
      players_.updateCargo(s.player.index, s.player.account, s.player.cargoSpace);
      tr.commit();
    } catch (const db::Error&) {
      ++refusedTransfers_;
      return sendCargo(s);
    }
  }
  t_.send(s.conn, encode(MoneyTransfer{0, m->amount, m->name}), Delivery::Reliable);
}

// ---- transport ships (as in the original server; A260) ----

// distance (|dx| + |dz|, wrapping) of pos from the straight way refinery r -> centre of city `city`
int64_t Server::routeDistance(int r, int city, const int32_t pos[3]) const {
  const Refinery& rf = refineries_.refinery(r);
  int ax = 0, az = 0, aw = 0, ad = 0;
  const int32_t a[2] = {wrapWorld(float(rf.x)), wrapWorld(float(rf.z))};
  const double px = wrapDelta(a[0], pos[0]), pz = wrapDelta(a[1], pos[2]);
  if (!game_.cityArea(city, ax, az, aw, ad)) return std::abs(int64_t(px)) + std::abs(int64_t(pz));
  const double bx = wrapDelta(a[0], wrapWorld(float(ax + aw / 2))), bz = wrapDelta(a[1], wrapWorld(float(az + ad / 2)));
  const double l2 = bx * bx + bz * bz;
  const double t = l2 > 0 ? std::clamp((px * bx + pz * bz) / l2, 0.0, 1.0) : 0.0;
  return std::llround(std::abs(px - t * bx) + std::abs(pz - t * bz));
}

// own estimate of ONE_TRANSPORT until the orderer's client reports the way of its route (FUN_00552530)
int32_t Server::transportEstimateMs(int r, int city) const {
  const Refinery& rf = refineries_.refinery(r);
  int ax = 0, az = 0, aw = 0, ad = 0;
  if (!game_.cityArea(city, ax, az, aw, ad)) return transRules_.fixedMs;
  const int32_t ra[2] = {wrapWorld(float(rf.x)), wrapWorld(float(rf.z))};
  const double dx = wrapDelta(ra[0], wrapWorld(float(ax + aw / 2))), dz = wrapDelta(ra[1], wrapWorld(float(az + ad / 2)));
  return int32_t(transRules_.fixedMs + std::hypot(dx, dz) * 1000.0 / transRules_.speed);
}

net::TransportInfo Server::transportInfo(const ShipTransport& t, uint8_t kind, uint32_t receiver, int64_t wallSeconds) const {
  net::TransportInfo m;
  m.kind = kind;
  m.id = t.id;
  m.refinery = uint8_t(t.refinery);
  m.city = uint8_t(t.city);
  // byte 9 of 0x6A / 0x69: 0x20 automatic, 0x40 to the owner, 0x80 a city's refinery
  m.flags = uint8_t((t.automatic ? 0x20 : 0) | (!t.cityOwned && t.owner && t.owner == receiver ? 0x40 : 0) |
                    (t.cityOwned ? 0x80 : 0));
  m.ageMs = uint32_t(std::clamp<int64_t>((wallSeconds - t.start) * 1000, 0, int64_t{UINT32_MAX}));
  m.name = t.name;
  return m;
}

void Server::sendTransportsToAll(const ShipTransport& t, uint8_t kind, int64_t wallSeconds) {
  for (auto& [c, o] : sessions_)
    if (o.loggedIn && !o.closing)
      t_.send(o.conn, encode(transportInfo(t, kind, o.player.index, wallSeconds)), Delivery::Reliable);
}

void Server::sendTransports(Session& s, int64_t wallSeconds) {
  if (cfg_.combat()) return;
  transportTick(wallSeconds);  // the original server: arrived ones are paid first
  for (const ShipTransport& t : transports_.all())
    t_.send(s.conn, encode(transportInfo(t, 1, s.player.index, wallSeconds)), Delivery::Reliable);
}

void Server::saveTransportList() {
  if (transports_.changes() == transportsSaved_) return;
  try {
    saveTransports(db_, transports_);
    transportsSaved_ = transports_.changes();
  } catch (const db::Error&) {
    // tried again with the next change / check
  }
}

// the original server: the raw goods and their total go onto the ship, the
// refinery is empty; 0x6A to all (0x40 to the owner), 0x6E to the asker, 0x5E to the visitors, the refinery saved.
// Automatic: city = the refinery's city, price RefineryTransport (own) from the refinery account (a city's refinery
// pays nothing), too little -> no transport. Manual (own, A260): the owner pays from the credits the server keeps,
// the client's price (transportPrice: the home city 7500, another 10000; the original server takes nothing).
bool Server::startTransport(Session* asker, int r, int city, bool automatic, int64_t wallSeconds) {
  const RefineryOwner o = refineries_.owner(r);
  const RefineryEconomy& e = refineries_.stockOf(r);
  if (e.goods.empty() || city < 1 || city > 4) return false;
  if (automatic && !o.cityOwned) {
    if (o.account < economy_.params.transportOwn || !refineries_.changeAccount(r, -int64_t{economy_.params.transportOwn}))
      return false;
  } else if (!automatic) {
    if (!asker) return false;
    const int price = city == asker->player.city ? economy_.params.transportOwn : economy_.params.transportOther;
    if (asker->player.account < price) return false;
    asker->player.account -= price;
    saveCargo(*asker);
    sendCargo(*asker);
  }
  ShipTransport t;
  t.refinery = r;
  t.city = city;
  t.automatic = automatic;
  t.cityOwned = o.cityOwned;
  t.owner = o.cityOwned ? 0 : o.player;
  t.name = o.name;
  t.start = wallSeconds;
  t.wayMs = transportEstimateMs(r, city);
  RefineryEconomy& st = refineries_.stock(r);
  t.goods = st.goods;
  st.goods.clear();
  t.asker = asker ? asker->station : 0;
  const ShipTransport& added = transports_.add(std::move(t));
  saveTransportList();
  try {
    saveRefineries(db_, refineries_, r);
  } catch (const db::Error&) {
  }
  sendTransportsToAll(added, 0, wallSeconds);
  if (asker) t_.send(asker->conn, encode(transportInfo(added, 2, asker->player.index, wallSeconds)), Delivery::Reliable);
  for (auto& [c, v] : sessions_)  // the owner's stock display (empty now) and account
    if (v.loggedIn && !v.closing && !o.cityOwned && o.player && v.player.index == o.player) {
      sendStock(v, r);
      t_.send(v.conn, encode(refineryState(r, v.player.index, wallSeconds)), Delivery::Reliable);
    }
  sendSellInfo(r);
  return true;
}

// the original server after a change of the stock: automatic on and
// more than 0x53C9 units in stock
void Server::autoTransport(int r, Session* asker, int64_t wallSeconds) {
  if (cfg_.combat() || r < 0 || r >= refineries_.count()) return;
  const RefineryOwner& o = refineries_.owner(r);
  if (!o.autoTransport || (!o.cityOwned && !o.player) || refineries_.stockOf(r).totalUnits() < transRules_.autoAmount)
    return;
  startTransport(asker, r, o.city, true, wallSeconds);
}

// the original server: the city pays the owner (0x25 kind 4 online, a MoneyTransactions row offline); a
// city's refinery gets nothing. The goods count against the city's missions (0x74 when fulfilled).
void Server::transportArrived(uint16_t id, int64_t wallSeconds) {
  ShipTransport* p = transports_.find(id);
  if (!p) return;
  const ShipTransport t = *p;
  transports_.remove(id);
  saveTransportList();
  ++transportsArrived_;
  const int64_t money = economy_.loaded() ? economy_.transportRevenue(t.city, t.goods) : 0;
  sendMissionEvents();
  if (money <= 0 || t.cityOwned || !t.owner) return;
  const int32_t amount = int32_t(std::min<int64_t>(money, INT32_MAX));
  transportRevenue_ += amount;
  for (auto& [c, o] : sessions_)
    if (o.loggedIn && !o.closing && o.player.index == t.owner) {
      o.player.account = int32_t(std::min<int64_t>(int64_t{o.player.account} + amount, INT32_MAX));
      saveCargo(o);
      t_.send(o.conn, encode(Money{0x25, 4, amount, 0, {}}), Delivery::Reliable);
      return;
    }
  try {
    players_.addMoneyTransaction(MoneyTransaction{t.owner, 4, amount, wallSeconds, {}});
  } catch (const db::Error&) {
  }
}

// the original server (every 900 s and with 0x68): a ship whose way time is over arrives. OpenSARAC checks
// every tick (own, A260).
void Server::transportTick(int64_t wallSeconds) {
  if (cfg_.combat()) return;
  std::vector<uint16_t> done;
  for (const ShipTransport& t : transports_.all())
    if ((wallSeconds - t.start) * 1000 > t.wayMs) done.push_back(t.id);
  for (uint16_t id : done) transportArrived(id, wallSeconds);
}

// the original server at the damage limit (MaxTransportDamage): 0x6C to all,
// 0x78 with the cargo to the reporter (his client drops it), the ship gone. Own (A260): the containers can be caught
// near the reporter (wrecks_), the points of the destroyer from the server (FUN_004c3da0 events 0x15..0x17).
void Server::transportDestroyed(Session& s, uint16_t id, int64_t wallSeconds) {
  ShipTransport* p = transports_.find(id);
  if (!p) return;
  const ShipTransport t = *p;
  transports_.remove(id);
  saveTransportList();
  for (auto& [c, o] : sessions_)
    if (o.loggedIn && !o.closing && &o != &s) t_.send(o.conn, encode(transportInfo(t, 4, o.player.index, wallSeconds)), Delivery::Reliable);
  net::TransportInfo drop = transportInfo(t, 5, s.player.index, wallSeconds);
  drop.goods = t.goods;
  t_.send(s.conn, encode(drop), Delivery::Reliable);
  // FUN_00510aa0: one container per fillMax units of every goods entry (the client's damageTransport)
  int count = 0;
  for (const auto& [gid, units] : t.goods)
    if (const CatalogItem* it = game_.catalog().find(gid); it && it->fillMax > 0) count += (units + it->fillMax - 1) / it->fillMax;
  if (count > 0) {
    Deposits::Pool w;
    std::copy(s.state.pos, s.state.pos + 3, w.pos.begin());
    w.item = transRules_.wreckItem;
    w.count = count;
    w.atS = wallSeconds;
    deposits_.addPool(w);  // A271: stored with the deposits
  }
  // FUN_004c3da0(target city): a transport of the own home city 0x15; else at war with it / expelled 0x16, else 0x17;
  // pirates (home > 4) 0x16
  if (!scores_.loaded()) return;
  const int home = s.player.city;
  auto war = [&](int a, int b) {
    return economy_.loaded() && a >= 1 && a <= CityEconomy::kCities && b >= 1 && b <= 6 && economy_.city(a).war[size_t(b - 1)];
  };
  const bool banned = t.city >= 1 && t.city <= 4 && ((s.player.cityFlags >> (t.city - 1)) & 1);
  int event = 0x17;
  if (home >= 1 && home <= 4) event = home == t.city ? 0x15 : (war(home, t.city) || banned ? 0x16 : 0x17);
  else if (home > 4) event = 0x16;
  else event = banned ? 0x16 : 0x17;
  addScore(s, event, 0, false);
}

void Server::onTransportReport(Session& s, const std::vector<uint8_t>& data, int64_t nowMs, int64_t wallSeconds) {
  const auto m = decodeTransportReport(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed transport report");
  bool ok = !cfg_.combat() && s.started && s.hasState;
  ShipTransport* t = m->kind >= 1 && m->kind <= 4 ? transports_.find(m->id) : nullptr;
  if (ok && m->kind >= 1 && m->kind <= 4) ok = t != nullptr;
  if (!ok) {
    ++refusedTransports_;
    return;
  }
  switch (m->kind) {
    case 0: {  // the original server: GetRefinery <= 0x45, GetCity <= 4
      // own (A260): the owner at his refinery (the hub of the docked refinery), a player's refinery, not at war with
      // the target city (the client's FUN_00552c10: FUN_004c3760)
      const int r = m->refinery, city = m->city;
      const bool war = economy_.loaded() && s.player.city >= 1 && s.player.city <= 6 && city >= 1 && city <= 4 &&
                       economy_.city(s.player.city).war[size_t(city - 1)];
      // and the effective level FUN_00516ce0(1) > 0 (Transport_CanCall FUN_00552c10)
      ok = r < refineries_.count() && city >= 1 && city <= 4 && !refineries_.owner(r).cityOwned &&
           refineries_.owner(r).player == s.player.index && centreDistance(r, s.state.pos) <= refRules_.visitReach &&
           refineries_.refinery(r).activeLevel(wallSeconds) > 0 && !war && startTransport(&s, r, city, false, wallSeconds);
      break;
    }
    case 1:  // the original server: = the client's value; own: once, from the asker, clamped
      ok = t->asker == s.station && !t->wayReported && m->value > 0;
      if (ok) {
        const int32_t est = transportEstimateMs(t->refinery, t->city);
        t->wayMs = std::clamp<int32_t>(m->value, int32_t(int64_t{est} * transRules_.wayMinPercent / 100),
                                       int32_t(int64_t{est} * transRules_.wayMaxPercent / 100));
        t->wayReported = true;
        transports_.changed();
        saveTransportList();
      }
      break;
    case 2:
    case 3: {  // the original server (GetDamage <= 0x2D, the mine once per ship)
      // own (A260): the reporter near the route; a hit needs an own launch not long ago (HitsPerShot per launch);
      // a mine is one of the server's, near the reporter - the server sets it off and takes its damage
      ok = routeDistance(t->refinery, t->city, s.state.pos) <= transRules_.reach;
      int damage = 0;
      if (ok && m->kind == 2) {
        if (s.transportShotMs != s.lastShotMs) {
          s.transportShotMs = s.lastShotMs;
          s.transportHits = 0;
        }
        ok = m->value > 0 && m->value <= transRules_.maxHit &&
             nowMs - s.lastShotMs <= int64_t{refRules_.hitAfterShotSeconds} * 1000 && ++s.transportHits <= refRules_.hitsPerShot;
        damage = m->value;
      } else if (ok) {
        const MineField::Entry* mine = nullptr;
        for (const MineField::Entry& e : mines_.mines())
          if (e.id == m->mine) mine = &e;
        ok = mine != nullptr;
        if (ok) {
          // |dx| + |dz| like the route: the ship flies high above a mine on the ground
          ok = std::abs(int64_t{wrapDelta(wrapWorld(mine->m.pos.x), s.state.pos[0])}) +
                       std::abs(int64_t{wrapDelta(wrapWorld(mine->m.pos.z), s.state.pos[2])}) <=
                   transRules_.reach &&
               mines_.fuse(m->mine);
          damage = std::min(mine ? mine->m.damage : 0, transRules_.maxMineDamage);
        }
      }
      if (!ok) break;
      if (t->damage + damage < refRules_.maxTransportDamage) {
        t->damage += damage;
        transports_.changed();
        if (wallSeconds - t->notice > transRules_.noticeSeconds) {  // 0x9F to all, at most every 110 s
          t->notice = wallSeconds;
          sendTransportsToAll(*t, 3, wallSeconds);
        }
        saveTransportList();
      } else {
        transportDestroyed(s, m->id, wallSeconds);
      }
      break;
    }
    case 4:  // the original server; own: only the owner's client, not before its time
      ok = !t->cityOwned && t->owner == s.player.index &&
           (wallSeconds - t->start + transRules_.arrivalSlackSeconds) * 1000 >= t->wayMs;
      if (ok) transportArrived(m->id, wallSeconds);
      break;
    default:  // 0x68
      sendTransports(s, wallSeconds);
      break;
  }
  if (!ok) ++refusedTransports_;
}

// ---- A261: torpedo towers, tower kills, refinery names, upgrade prices, refinery bonus ----

// FUN_00517690 (Refinery_SeaTick, the client of the target decides in the original) for the server: an owned refinery
// of somebody else; its attackers always; else by the owner's city c: 1..4 -> not his home, no beacon of c, at war with
// c or banned from it; no city / a pirate city -> only players without a main city (home > 4)
bool Server::towerHostile(int r, const Session& s, int64_t nowMs) const {
  const int st = refineries_.stateFor(r, s.player.index);
  if (st == 0 || st == 1) return false;  // free (the server refuses: no owner) / his own
  if (auto it = s.attacked.find(r); it != s.attacked.end() && nowMs - it->second <= int64_t{refRules_.aggressorSeconds} * 1000)
    return true;  //
  const RefineryOwner& o = refineries_.owner(r);
  const int c = o.city, home = s.player.city;
  if (c >= 1 && c <= 4) {
    if (home == c) return false;
    Player p = game_.emptyPlayer(s.player.saracType);  // Player_CarriesBeaconOf FUN_004bfc60
    if (inv::apply(p, game_.catalog(), s.items) && (cargo::beaconCityMask(p, game_.catalog()) >> (c - 1) & 1)) return false;
    if (home >= 1 && home <= 6 && economy_.loaded() && economy_.city(home).war[size_t(c - 1)]) return true;  // Player_AtWarWith
    return (s.player.cityFlags >> (c - 1) & 1) != 0;  // Player_IsBanned
  }
  return home > 4;
}

// the original server decided by the server: each tower with shots left of an owned refinery fires at the
// nearest hostile SARAC at sea within TowerReach of the refinery, at most every TowerFireSeconds and with one torpedo in
// flight (TowerShotSeconds). Every station gets the shot (0x5F to all); the last shot removes the tower (0x5F byte 4
// bit 7, the record cleared).
void Server::towerTick(int64_t nowMs) {
  if (cfg_.combat() || nowMs < nextTowerTickMs_) return;
  nextTowerTickMs_ = nowMs + 250;
  const int64_t gap = int64_t{std::max(refRules_.towerFireSeconds, refRules_.towerShotSeconds)} * 1000;
  for (int r = 0; r < refineries_.count(); ++r) {
    const RefineryOwner& o = refineries_.owner(r);
    if (!o.player && !o.cityOwned) continue;  // ( == 0 && == 0) -> refused
    const Refinery& rf = refineries_.refinery(r);
    for (int k = 0; k < int(rf.places.size()); ++k) {
      const RefineryPlace& p = rf.places[size_t(k)];
      if (!p.torpedo || !p.level || p.ammo <= 0) continue;
      const uint64_t key = uint64_t(r) << 8 | uint64_t(k);
      if (auto it = towerLastShot_.find(key); it != towerLastShot_.end() && nowMs - it->second < gap) continue;
      Session* best = nullptr;
      int64_t bestD = 0;
      for (auto& [c, v] : sessions_) {
        if (!v.loggedIn || v.closing || !v.started || !v.hasState || v.destroyed ||
            nowMs - v.lastAcceptMs > int64_t{refRules_.towerReportSeconds} * 1000 ||
            (v.state.flags & SubState::Capsule) || centreDistance(r, v.state.pos) > refRules_.towerReach ||
            !towerHostile(r, v, nowMs))
          continue;
        const int64_t d = placeDistance(r, k, v.state.pos);  // FUN_00517840: the nearest tower / target
        if (!best || d < bestD) { best = &v; bestD = d; }
      }
      if (!best) continue;
      bool last = false;
      const int up = p.upgrades;
      if (!refineries_.fireTower(r, k, &last)) continue;
      towerLastShot_[key] = nowMs;
      ++towerShotsFired_;
      sarac::server::TowerShot sim = sarac::server::towerShot(r, k, up, nowMs, towerTolerance());
      {
        torpedo_sim::Flight f;
        game_.towerLaunch(r, k, up, Vec3{}, f, sim.damage);  // the damage of the shot (30 / 45)
      }
      best->towerShots.push_back({r, nowMs, sim.damage});
      if (cfg_.checkTowerHits) best->towerSims.push_back(sim);
      std::erase_if(best->towerShots, [&](const Session::TowerShot& t) {
        return nowMs - t.ms > int64_t{refRules_.towerKillSeconds} * 1000;
      });
      sendToAll(encode(TowerFire{uint8_t(r), uint8_t(k), best->station, uint8_t(up), uint8_t(last ? 1 : 0)}));
      refineryChanged(r, lastWallS_);  // shots left stored; the last shot: the tower is gone for everybody
    }
  }
}

// the original server: the owner of the refinery gets the points of event 0 with the victim's rank
// and a kill (online: the original server + 0x8D to him -> FUN_004a8890 kills + 1; offline: the database). Own (A261):
// the server shot at the reporter from this refinery not long ago and took his destruction by a non-player torpedo
// (exit code 0x14), once per destruction.
void Server::onTowerKill(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeTowerKill(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed tower kill");
  const int r = m->refinery;
  const int64_t window = int64_t{refRules_.towerKillSeconds} * 1000;
  bool ok = !cfg_.combat() && r < refineries_.count() && s.destroyedCause == CauseDowned2 &&
            nowMs - s.destroyedMs <= window && s.towerKillMs < s.destroyedMs;
  ok = ok && std::any_of(s.towerShots.begin(), s.towerShots.end(), [&](const Session::TowerShot& t) {
         return t.refinery == r && nowMs - t.ms <= window;
       });
  const RefineryOwner o = ok ? refineries_.owner(r) : RefineryOwner{};
  ok = ok && o.player && !o.cityOwned && o.player != s.player.index;  // != 0 (a player's refinery)
  if (!ok) {
    ++refusedTowerKills_;
    return;
  }
  s.towerKillMs = nowMs;
  ++towerKills_;
  const int vrank = s.player.rank;
  for (auto& [c, w] : sessions_)
    if (w.loggedIn && !w.closing && w.player.index == o.player) {
      addScore(w, 0, vrank, false);
      ++w.player.kills;  // owner
      try {
        players_.update(w.player);
      } catch (const db::Error&) {
      }
      t_.send(w.conn, encode(TowerKill{uint8_t(r), s.station}), Delivery::Reliable);
      return;
    }
  try {
    if (scores_.loaded()) players_.addKillsScore(o.player, scores_.scoreByAction(0, vrank));
  } catch (const db::Error&) {
  }
}

// the original server: only the owner's station; a name another refinery has (strcasecmp) -> 0xA3 byte 3 = 1, not
// the owner -> 2; else stored, 0x7C to all around and 0xA3 0 to him. Own (A261): the name is checked like a player
// name (printable, not empty, <= 31 bytes; the original copies 32 bytes unchecked).
void Server::onRefineryName(Session& s, const std::vector<uint8_t>& data, int64_t wallSeconds) {
  auto m = decodeRefineryName(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed refinery name");
  const int r = m->refinery;
  auto answer = [&](uint8_t result) { t_.send(s.conn, encode(RefineryName{m->refinery, result, m->name}), Delivery::Reliable); };
  std::string name = m->name;
  while (!name.empty() && (name.front() == ' ' || name.front() == '\t')) name.erase(name.begin());
  bool printable = !name.empty() && name.size() <= 31 && m->result == 0;
  for (char c : name) printable = printable && static_cast<unsigned char>(c) >= 0x20;
  if (cfg_.combat() || r >= refineries_.count() || refineries_.stateFor(r, s.player.index) != 1) {
    ++refusedNames_;
    return answer(2);
  }
  if (!printable || refineries_.nameUsed(r, name)) {
    ++refusedNames_;
    return answer(1);
  }
  refineries_.setRefName(r, name);
  answer(0);
  refineryChanged(r, wallSeconds);  // the new name to everybody (RefineryState.refName), the original server
}

// the original server: six 24-bit prices stored at, 0x83 to the visitors. Own (A261): only the
// owner of the refinery (the original takes them from any station) and only when it has built level 5 (the price rows
// 670..696 of the factory show on the own refinery from level 5, FUN_004f8b60).
void Server::onRefineryUpgradePrices(Session& s, const std::vector<uint8_t>& data) {
  auto m = decodeRefineryUpgradePrices(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed upgrade prices");
  const int r = m->refinery;
  if (cfg_.combat() || r >= refineries_.count() || refineries_.stateFor(r, s.player.index) != 1 ||
      refineries_.refinery(r).level() < 5) {
    ++refusedUpgradePrices_;
    return;
  }
  std::array<int, 6> v{};
  for (int i = 0; i < 6; ++i) v[size_t(i)] = m->prices[size_t(i)];
  refineries_.setUpgradePrices(r, v);
  try {
    saveRefineries(db_, refineries_, r);
  } catch (const db::Error&) {
  }
  t_.send(s.conn, encode(*m), Delivery::Reliable);  // own: the stored prices back to the owner
  sendUpgradePrices(r);
}

void Server::sendUpgradePrices(int r) {
  RefineryUpgradePrices m;
  m.refinery = uint8_t(r);
  for (int i = 0; i < 6; ++i) m.prices[size_t(i)] = std::clamp(refineries_.owner(r).upgradePrices[size_t(i)], 0, kMaxUpgradePrice);
  const auto bytes = encode(m);
  for (auto& [c, v] : sessions_)
    if (v.loggedIn && !v.closing && v.visiting == r) t_.send(v.conn, bytes, Delivery::Reliable);
}

// the original server (when a day has passed since the last one, CITIES): u whole days; per city c of
// the four the bonus round(u * RefineryBonus * 100 * refineries_c / sum), refineries_c = CITY (refineries of its
// players); stored for the absent players ( ring) and paid to every online player of c ( account, 0x25
// kind 3). The clock advances by whole days.
void Server::refineryBonusTick(int64_t wallSeconds, bool force) {
  if (cfg_.combat() || bonus_.empty() || !economy_.loaded()) return;
  const int64_t day = std::max(economy_.params.bonusSeconds, 1);
  int64_t last = 0;
  for (const RefineryBonusRow& b : bonus_) last = std::max(last, b.time);
  int64_t u = (wallSeconds - last) / day;
  if (force) u = std::max<int64_t>(u, 1);
  if (u <= 0) return;
  const int64_t now = force ? std::max(wallSeconds, last + 1) : last + u * day;
  std::array<int64_t, 5> bonus{};
  int sum = 0;
  for (int c = 1; c <= 4; ++c) sum += refineries_.cityCount(c);
  std::vector<RefineryBonusRow> rows;
  for (int c = 1; c <= 4; ++c) {
    if (sum > 0)
      bonus[size_t(c)] = std::llround(double(u) * economy_.params.refineryBonus * 100.0 * refineries_.cityCount(c) / sum);
    rows.push_back({now, c, bonus[size_t(c)]});
  }
  const int64_t keep = int64_t{economy_.params.bonusKeepDays} * day;
  bonus_.insert(bonus_.end(), rows.begin(), rows.end());
  std::erase_if(bonus_, [&](const RefineryBonusRow& b) { return b.time < now - keep; });
  try {
    addRefineryBonus(db_, rows, now - keep);
  } catch (const db::Error&) {
  }
  if (sum <= 0) return;  // local_204 == 0: nobody is paid
  for (auto& [c, v] : sessions_) {
    const int city = v.player.city;
    if (!v.loggedIn || v.closing || city < 1 || city > 4 || bonus[size_t(city)] <= 0) continue;
    const int32_t amount = int32_t(std::min<int64_t>(bonus[size_t(city)], INT32_MAX));
    v.player.account = int32_t(std::min<int64_t>(int64_t{v.player.account} + amount, INT32_MAX));
    bonusPaid_ += amount;
    saveCargo(v);
    t_.send(v.conn, encode(Money{0x25, 3, amount, 0, {}}), Delivery::Reliable);
  }
}

// the original server at the start information: the bonus of the player's city of the calculations since his
// last exit, only if that is 1..179 days ago (uVar4 - 1 < 0xB3); the server books it (the original client).
void Server::sendLoginBonus(Session& s, int64_t wallSeconds) {
  if (cfg_.combat() || s.player.lastExitTime <= 0 || s.player.city < 1 || s.player.city > 4) return;
  const int64_t day = std::max(economy_.params.bonusSeconds, 1);
  const int64_t days = (wallSeconds - s.player.lastExitTime) / day;
  if (days < 1 || days >= economy_.params.bonusKeepDays) return;
  int64_t sum = 0;
  for (const RefineryBonusRow& b : bonus_)
    if (b.city == s.player.city && b.time > s.player.lastExitTime) sum += b.amount;
  if (sum <= 0) return;
  const int32_t amount = int32_t(std::min<int64_t>(sum, INT32_MAX));
  s.player.account = int32_t(std::min<int64_t>(int64_t{s.player.account} + amount, INT32_MAX));
  bonusPaid_ += amount;
  saveCargo(s);
  t_.send(s.conn, encode(Money{0x25, 3, amount, 0, {}}), Delivery::Reliable);
}

// ---- A262: outposts ----

int64_t Server::outpostDistance(int i, int k, const int32_t pos[3]) const {
  const OutpostPart& p = outposts_.layout(i).platforms[size_t(k)];
  return std::abs(int64_t{wrapDelta(wrapWorld(float(p.x)), pos[0])}) +
         std::abs(int64_t{wrapDelta(wrapWorld(float(p.z)), pos[2])});
}

bool Server::nearOutpost(const Session& s, int i) const {
  if (!s.hasState) return false;
  const Outpost& o = outposts_.layout(i);
  const int64_t r = outpostRules_.tradeReach;
  // the rectangle (FUN_0051ca80) grown by TradeReach, wrapping like the positions
  const int64_t dx = wrapDelta(wrapWorld(float(o.x + o.sizeX / 2)), s.state.pos[0]);
  const int64_t dz = wrapDelta(wrapWorld(float(o.z + o.sizeZ / 2)), s.state.pos[2]);
  return std::abs(dx) <= o.sizeX / 2 + r && std::abs(dz) <= o.sizeZ / 2 + r;
}

void Server::saveOutpost(int i) {
  try {
    saveOutposts(db_, outposts_, i);
  } catch (const db::Error&) {
    // kept in memory, written with the next change
  }
}

bool Server::setWar(int a, int b, bool war) {
  if (a < 1 || a > 4 || b < 1 || b > 4 || a == b || !economy_.loaded()) return false;
  economy_.city(a).war[size_t(b - 1)] = war;
  economy_.city(b).war[size_t(a - 1)] = war;
  economy_.changed();
  saveEconomy();
  sendToAll(encode(warFlags()));  // 0x26 (0x27 bytes) to all
  return true;
}

net::OutpostInfo Server::outpostInfo(int i) const {
  const OutpostState& st = outposts_.state(i);
  OutpostInfo m;
  m.outpost = uint8_t(i);
  m.owner = uint8_t(std::clamp(st.owner, 0, 6));
  m.home = uint8_t(std::clamp(st.home, 0, 6));
  for (const OutpostSlot& k : st.slots) {
    if (m.platforms.size() >= kOutpostPlatforms) break;
    m.platforms.push_back({uint8_t(std::clamp(k.box, 0, 6)), uint8_t(std::clamp(k.damage, 0, 255)),
                           uint8_t(std::clamp(k.playerCity, 0, 6)), uint8_t(std::clamp(k.rank, 0, 255)), k.name});
  }
  return m;
}

void Server::sendOutposts(Session& s) {
  for (int i = 0; i < outposts_.count(); ++i) t_.send(s.conn, encode(outpostInfo(i)), Delivery::Reliable);
  sendOutpostMissions(s);
}

// the original server: every running recapture and conquest mission as 0x73
void Server::sendOutpostMissions(Session& s) {
  if (cfg_.combat()) return;
  for (int i = 0; i < outposts_.count(); ++i)
    for (int c : {outposts_.state(i).recapture, outposts_.state(i).conquest})
      if (c >= 1 && c <= 4) t_.send(s.conn, encode(OutpostMission{uint8_t(i), uint8_t(c), true}), Delivery::Reliable);
}

// the original server: 0x41 of that outpost to the asker (the original client never asks)
void Server::onOutpostInfo(Session& s, const std::vector<uint8_t>& data) {
  auto m = decodeOutpostInfo(data);
  if (!m || !m->request || cfg_.combat() || m->outpost >= outposts_.count()) {
    ++refusedOutposts_;
    return;
  }
  t_.send(s.conn, encode(outpostInfo(m->outpost)), Delivery::Reliable);
}

// 0x42: a free platform -> the launch to all (the launcher's client fires, the others
// fly a copy), else 0x43 to the launcher. Own (A262): the CITY_<city>_CONTROL_BOX in the server's inventory (taken
// with its damage), the platform within BoxReach of the launcher. 0x44: a free platform
// -> AddRSBox with the setter's index, station, city, rank and name, 0x44 to all; owner != home -> war between them;
// missions; saved. Else 0x45 (the box is lost, like the original client). Own: only a box this player launched to this
// platform within BoxFlightSeconds, its damage from the server's device; the points of FUN_004a5ea0 from the server.
void Server::onOutpostBox(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeOutpostBox(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed outpost box");
  auto refuse = [&] {
    ++refusedOutposts_;
    OutpostBox a = *m;
    a.refused = true;
    a.station = s.station;
    t_.send(s.conn, encode(a), Delivery::Reliable);
  };
  const int i = m->outpost, k = m->platform, city = m->city;
  if (cfg_.combat() || !s.started || !s.hasState || m->refused || i >= outposts_.count() ||
      k >= int(outposts_.state(i).slots.size()))
    return refuse();
  const int64_t flightMs = int64_t{outpostRules_.boxFlightSeconds} * 1000;
  std::erase_if(s.outpostFlights, [&](const Session::OutpostFlight& f) { return nowMs - f.ms > flightMs; });
  OutpostSlot& slot = outposts_.state(i).slots[size_t(k)];
  if (m->stage == 0) {
    if (slot.box != 0 || outpostDistance(i, k, s.state.pos) > outpostRules_.boxReach) return refuse();
    const std::string key = "CITY_" + std::to_string(city) + "_CONTROL_BOX";
    auto it = std::find_if(s.items.begin(), s.items.end(), [&](const inv::Item& e) {
      const CatalogItem* c = game_.catalog().find(e.id);
      return c && c->keyword == key;
    });
    if (it == s.items.end()) return refuse();
    s.outpostFlights.push_back({i, k, city, std::clamp(it->damage / 10000, 0, 255), nowMs});  //
    s.items.erase(it);
    saveCargo(s);
    OutpostBox a = *m;
    a.station = s.station;
    a.damage = uint8_t(s.outpostFlights.back().damage);
    a.name.clear();
    sendToAll(encode(a));  // the original server: the launcher too
    return;
  }
  auto f = std::find_if(s.outpostFlights.begin(), s.outpostFlights.end(), [&](const Session::OutpostFlight& b) {
    return b.outpost == i && b.platform == k && b.city == city;
  });
  if (f == s.outpostFlights.end()) return refuse();
  const int damage = f->damage;
  s.outpostFlights.erase(f);
  if (slot.box != 0) return refuse();  // 0x45: the box is lost
  OutpostState& st = outposts_.state(i);
  // FUN_004a5ea0 at the setter: own city's box -> 0x12 / 0x19 at the home, 0x10 / 0x18 elsewhere (missions before)
  const int ev = outpostPlacePoints(s.player.city, city, st.home, st.recapture != 0, st.conquest != 0);
  outposts_.addBox(i, k, city, damage, s.player.index, s.station, s.player.city, s.player.rank, s.player.name);
  if (st.owner && st.home && st.owner != st.home) setWar(st.home, st.owner, true);
  OutpostBox a = *m;
  a.station = s.station;
  a.damage = uint8_t(damage);
  a.playerCity = uint8_t(std::clamp(s.player.city, 0, 6));
  a.rank = uint8_t(std::clamp(s.player.rank, 0, 255));
  a.name = s.player.name.substr(0, 32);
  sendToAll(encode(a));
  if (ev >= 0) addScore(s, ev, 0, false);
  outpostMissions(i);
  saveOutpost(i);
}

// 0x46 (GetDamage <= 0x82). Own (A262): a box on the platform, an own shot not
// long ago, the platform within HitReach, at most HitsPerShot reports per shot.
void Server::onOutpostDamage(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeOutpostDamage(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed outpost damage");
  const int i = m->outpost, k = m->platform;
  bool ok = !cfg_.combat() && s.started && s.hasState && !m->destroyed && m->damage > 0 &&
            m->damage <= outpostRules_.maxHitDamage && i < outposts_.count() &&
            k < int(outposts_.state(i).slots.size());
  ok = ok && outposts_.state(i).slots[size_t(k)].box != 0 &&
       nowMs - s.lastShotMs <= int64_t{outpostRules_.hitAfterShotSeconds} * 1000 &&
       outpostDistance(i, k, s.state.pos) <= outpostRules_.hitReach;
  if (ok && s.outpostHitShotMs != s.lastShotMs) {
    s.outpostHitShotMs = s.lastShotMs;
    s.outpostHitsOnShot = 0;
  }
  if (!ok || ++s.outpostHitsOnShot > outpostRules_.hitsPerShot) {
    ++refusedOutposts_;
    return;
  }
  // FUN_0051bcfd: the hit platform's city flags the shooter for its guns (A272)
  if (const int c = outposts_.state(i).slots[size_t(k)].box; c >= 1 && c <= 4) s.outpostAttacked |= 1 << (c - 1);
  applyOutpostDamage(i, k, m->damage, &s, nowMs);
}

// FUN_004c39f0 (Player_OutpostGunFlags) for the server: in the gun zone of an outpost (FUN_0051d0d0 on the reported
// position, wrapping like the positions) and not in the capsule, the cities 1..4 at war with his home (economy) or that
// banned him (cityFlags) without their beacon in his inventory, plus the cities whose boxes he hit (outpostAttacked);
// otherwise none, and the attack flags are cleared - also by an accepted jump (FUN_00521e70). Bit c - 1 = city c.
int Server::outpostGunBits(Session& s, const SubState& m) {
  bool zone = false;
  if (!(m.flags & SubState::Capsule))
    for (int i = 0; i < outposts_.count() && !zone; ++i) {
      const Outpost& o = outposts_.layout(i);
      const int64_t cx = o.x + o.sizeX / 2, cz = o.z + o.sizeZ / 2;
      zone = sarac::inOutpostGunZone(o, double(cx + wrapDelta(wrapWorld(float(cx)), m.pos[0])),
                                     double(cz + wrapDelta(wrapWorld(float(cz)), m.pos[2])));
    }
  if (!zone || (m.flags & SubState::Teleported)) s.outpostAttacked = 0;
  if (!zone) return 0;
  int war = 0;
  const int home = s.player.city;
  if (home >= 1 && home <= 6 && economy_.loaded())
    for (int c = 1; c <= 4; ++c)
      if (c != home && economy_.city(home).war[size_t(c - 1)]) war |= 1 << (c - 1);
  const int banned = s.player.cityFlags & 0xF;
  int beacons = 0;
  if (war | banned) {  // Player_CarriesBeaconOf FUN_004bfc60 from the server's inventory
    Player p = game_.emptyPlayer(s.player.saracType);
    if (inv::apply(p, game_.catalog(), s.items)) beacons = cargo::beaconCityMask(p, game_.catalog());
  }
  return sarac::outpostGunCities(war, banned, beacons) | (s.outpostAttacked & 0xF);
}

void Server::applyOutpostDamage(int i, int k, int damage, Session* shooter, int64_t nowMs) {
  OutpostState& st = outposts_.state(i);
  const int owner0 = st.owner;
  OutpostSlot lost;
  const bool gone = outposts_.addDamage(i, k, damage, outpostRules_.maxBoxDamage, &lost);
  if (gone) {
    // the setter's income: offline (station 0) to his account in the database; online it is lost like the original
    if (!lost.station && lost.player && lost.income > 0) {
      try {
        players_.addAccount(lost.player, int32_t(std::min<int64_t>(lost.income, INT32_MAX)));
      } catch (const db::Error&) {
      }
    }
    if (owner0 && st.home && owner0 != st.home) setWar(st.home, owner0, false);  // cease-fire
  }
  // 0x8F at most every AlarmSeconds while the outpost has an owner
  if (st.owner && nowMs - st.alarmMs > int64_t{outpostRules_.alarmSeconds} * 1000) {
    st.alarmMs = nowMs;
    sendToAll(encode(OutpostAlarm{uint8_t(i)}));
  }
  const int dmg = std::clamp(st.slots[size_t(k)].damage, 0, 255);
  sendToAll(encode(OutpostDamage{uint8_t(i), uint8_t(k), uint8_t(gone ? 0 : dmg), gone,
                                 uint16_t(gone && shooter ? shooter->station : 0)}));
  if (gone && shooter) {  // FUN_004c3e40 at the destroyer
    bool expel = false;
    const int ev = outpostDestroyPoints(shooter->player.city, lost.box, st.home, &expel);
    addScore(*shooter, ev, 0, expel);
  }
  if (gone) outpostMissions(i);
  saveOutpost(i);
}

void Server::outpostMissions(int i) {
  OutpostState& st = outposts_.state(i);
  for (const OutpostMissionEvent& e : checkOutpostMissions(outposts_.boxes(i), st.home, st.recapture, st.conquest))
    if (e.city >= 1 && e.city <= 4) sendToAll(encode(OutpostMission{uint8_t(i), uint8_t(e.city), e.start}));
  outposts_.changed();
}

void Server::outpostPlayerChanged(Session& s) {
  if (cfg_.combat()) return;
  for (int i = 0; i < outposts_.count(); ++i) {
    bool changed = false;
    for (int k = 0; k < int(outposts_.state(i).slots.size()); ++k) {
      OutpostSlot& slot = outposts_.state(i).slots[size_t(k)];
      if (!slot.box || slot.player != s.player.index) continue;
      slot.playerCity = s.player.city;
      slot.rank = s.player.rank;
      changed = true;
      sendToAll(encode(OutpostPlayer{uint8_t(i), uint8_t(k), uint8_t(std::clamp(s.player.city, 0, 6)),
                                     uint8_t(std::clamp(s.player.rank, 0, 255))}));
    }
    if (changed) saveOutpost(i);
  }
}

// ---- A263: police boats ----

bool Server::policeNear(const int32_t pos[3], int city) const {
  int x = 0, z = 0, w = 0, d = 0;
  if (!game_.cityArea(city, x, z, w, d)) return false;
  const int64_t dx = wrapDelta(wrapWorld(float(x + w / 2)), pos[0]), dz = wrapDelta(wrapWorld(float(z + d / 2)), pos[2]);
  const int64_t r = policeRules_.reach;
  return std::abs(dx) <= w / 2 + r && std::abs(dz) <= d / 2 + r;
}

void Server::savePoliceBoats() {
  if (police_.changes() == policeSaved_) return;
  try {
    savePolice(db_, police_);
    policeSaved_ = police_.changes();
  } catch (const db::Error&) {
  }
}

net::PoliceBoatState Server::policeState(int city, int boat, uint8_t kind) const {
  const PoliceRecord& r = police_.at(city, boat);
  PoliceBoatState m;
  m.kind = kind;
  m.city = uint8_t(city);
  m.boat = uint8_t(boat);
  m.state = uint8_t(std::clamp(r.state, 0, 4));
  m.target = r.target;
  for (int i = 0; i < 3; ++i) {
    m.pos[i] = r.pos[i];
    m.dir[i] = r.dir[i];
  }
  m.time = r.time;
  return m;
}

void Server::sendStateOf(Session& to, uint16_t st, int64_t nowMs) {
  const Session* o = st && st != to.station ? station(st) : nullptr;
  if (!o || !o->hasState) return;
  if (auto it = to.sent.find(st); it != to.sent.end() && it->second.version == o->stateVersion) return;
  Sightings out;
  out.subs.push_back({st, o->state});
  to.sent[st] = {o->stateVersion, nowMs};
  t_.send(to.conn, encode(out), Delivery::Reliable);
}

void Server::sendToObservers(int city, int boat, const std::vector<uint8_t>& msg, const Session* sender, bool withSender) {
  const uint32_t bit = 1u << ((city - 1) * 8 + boat);
  const uint16_t target = police_.at(city, boat).target;
  for (auto& [c, o] : sessions_) {
    if (!o.loggedIn || !(o.policeObserved & bit)) continue;
    if (!withSender && sender && o.station == sender->station) continue;
    sendStateOf(o, target, lastNowMs_);
    t_.send(o.conn, msg, Delivery::Reliable);
  }
  if (withSender && sender && !(sender->policeObserved & bit))  // the attacker hears his own report like the original
    t_.send(sender->conn, msg, Delivery::Reliable);
}

// 0x27 / 0x9A: the stored state of each boat (with the attacked player's state
// first) and the asker observes them (the original: one city per station; OpenSARAC every city)
void Server::onPoliceRequest(Session& s, const std::vector<uint8_t>& data) {
  auto m = decodePoliceRequest(data);
  if (!m || cfg_.combat()) {
    ++refusedPolice_;
    return;
  }
  for (int b = 0; b < 8; ++b) {
    if (!(m->mask >> b & 1)) continue;
    s.policeObserved |= 1u << ((m->city - 1) * 8 + b);
    sendStateOf(s, police_.at(m->city, b).target, lastNowMs_);
    t_.send(s.conn, encode(policeState(m->city, b, 0)), Delivery::Reliable);
  }
}

// 0x29 (state 2, the record from the message, to the observers and the sender) / 0x2A
// the original server (state 3, target 0). Own (A263): the attacked player is the sender (the original client only
// reports its own player), the boat within Reach of its city and of the sender, not just destroyed (immunity), the
// time within TimeSlack of the server's; an end only from the player the boat attacks
void Server::onPoliceState(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodePoliceBoatState(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed police state");
  PoliceRecord& r = police_.at(m->city, m->boat);
  const bool ok = !cfg_.combat() && s.hasState && !s.destroyed && m->kind != 0 && policeNear(m->pos, m->city) &&
                  sumDistance(m->pos, s.state.pos) <= policeRules_.reach &&
                  (m->kind == 1 ? !(r.state == 4 && nowMs - r.destroyedMs < policeRules_.immuneMs)
                                : r.target == s.station);
  if (!ok) {
    ++refusedPolice_;
    return;
  }
  const int bi = (m->city - 1) * 8 + m->boat;
  if (m->kind == 2 && cfg_.runPolice && policeAggroSure(s, bi)) {
    // A293: the client's attack rule surely holds (enemy, in the sector by the margin, low enough) - the
    // stop is refused, the boat goes on (state 2 to him again)
    ++policeStopsRefused_;
    ++refusedPolice_;
    t_.send(s.conn, encode(policeState(m->city, m->boat, 0)), Delivery::Reliable);
    return;
  }
  if (m->kind == 1 && cfg_.runPolice) startChase(s, bi, m->pos, m->dir);
  r.state = m->kind == 1 ? 2 : 3;
  r.target = m->kind == 1 ? s.station : 0;
  for (int i = 0; i < 3; ++i) {
    r.pos[i] = m->pos[i];
    r.dir[i] = m->dir[i];
  }
  r.time = nowMs;  // the server's clock (the client's time is not taken)
  police_.changed();
  sendToObservers(m->city, m->boat, encode(policeState(m->city, m->boat, m->kind)), &s, true);
}

// 0x2B
void Server::onPoliceLeave(Session& s, const std::vector<uint8_t>& data) {
  auto m = decodePoliceLeave(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed police leave");
  s.policeObserved &= ~(1u << ((m->city - 1) * 8 + m->boat));
}

// 0x39 (<= 0x82) / 0x98 (<= 0x2D, each mine once per boat): the damage adds up
// to MaxMaatDamage -> state 4, 0x3A to all (0x80 for a mine), 15 s no damage. Own (A263): a hit needs an own shot not
// long ago (HitsPerShot per shot) and the shooter near the boat's city; a mine report names a blast of the server's
// mines of the last BlastSeconds within BlastReach of the reporter, the damage is the server's (band of the blast);
// the points of FUN_004c3a80 come from the server (the original shooter's client: only for direct hits)
void Server::onPoliceDamage(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodePoliceDamage(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed police damage");
  auto refuse = [&] { ++refusedPolice_; };
  if (cfg_.combat() || !s.hasState || !policeNear(s.state.pos, m->city)) return refuse();
  PoliceRecord& r = police_.at(m->city, m->boat);
  int damage = 0;
  if (!m->mine) {
    if (m->damage == 0 || m->damage > policeRules_.maxHitDamage ||
        nowMs - s.lastShotMs > int64_t{policeRules_.hitAfterShotSeconds} * 1000)
      return refuse();
    if (s.policeHitShotMs != s.lastShotMs) {
      s.policeHitShotMs = s.lastShotMs;
      s.policeHitsOnShot = 0;
    }
    if (++s.policeHitsOnShot > policeRules_.hitsPerShot) return refuse();
    damage = m->damage;
    s.policeAttacker |= uint8_t(1u << (m->city - 1));  // FUN_004c39a0(city, 1) - hits other than mines
  } else {
    auto b = std::find_if(blasts_.begin(), blasts_.end(), [&](const Blast& x) { return x.id == m->mineId; });
    if (b == blasts_.end() || sumDistance(b->pos, s.state.pos) > policeRules_.blastReach ||
        std::find(r.mines.begin(), r.mines.end(), m->mineId) != r.mines.end())
      return refuse();
    r.mines.push_back(m->mineId);
    damage = std::min(m->band == 0 ? b->damage : m->band == 1 ? b->damage / 4 : b->damage / 8,
                      policeRules_.maxMineDamage);
    if (damage <= 0) return;
  }
  if (police_.addDamage(m->city, m->boat, damage, policeRules_.maxDamage, policeRules_.immuneMs, nowMs)) {
    ++policeKills_;
    sendToAll(encode(PoliceDestroyed{m->city, m->boat, m->mine, s.station, nowMs}));
    if (!m->mine) {  // FUN_004a5030 -> FUN_004c3a80 at the shooter
      const int home = s.player.city;
      const bool banned = (s.player.cityFlags >> (m->city - 1)) & 1;
      const bool war = home >= 1 && home <= 4 && economy_.loaded() && economy_.city(home).war[size_t(m->city - 1)];
      bool expel = false;
      const int ev = sarac::policeKillPoints(home, m->city, banned, war, &expel);
      addScore(s, ev, 0, expel);
    }
  }
  savePoliceBoats();
}

// the original server (destroyed / left): the boats attacking him return (state 3) from where his last escort
// entry had them, to their observers as 0x2A
void Server::freePolice(Session& s, int64_t nowMs) {
  if (cfg_.combat() || !s.station) return;
  for (int city = 1; city <= 4; ++city)
    for (int b = 0; b < 8; ++b) {
      PoliceRecord& r = police_.at(city, b);
      if (r.target != s.station) continue;
      r.target = 0;
      r.state = 3;
      r.time = nowMs;
      police_.changed();
      sendToObservers(city, b, encode(policeState(city, b, 2)), &s, false);
    }
}

// own (A263): stepInfo 0x40 only for boats the server knows attack the reporter; they move the record
void Server::filterEscorts(Session& s, SubState& m, int64_t nowMs) {
  const size_t n0 = m.escorts.size();
  std::erase_if(m.escorts, [&](const PoliceEscort& e) {
    const PoliceRecord& r = police_.at(e.city, e.boat);
    return cfg_.combat() || r.state != 2 || r.target != s.station || !policeNear(e.pos, e.city);
  });
  if (m.escorts.size() != n0) ++correctedEscorts_;
  for (PoliceEscort& e : m.escorts) {
    PoliceRecord& r = police_.at(e.city, e.boat);
    // A289: the path within the client's attack movement since the boat's last place (the attack start
    // 0x29 or the last escort entry), on the server's clock
    if (cfg_.checkEscorts &&
        escortBound(r.pos, nowMs - r.time, e.pos,
                    EscortTolerance{cfg_.escortTolerancePercent, cfg_.escortSlackCm, cfg_.escortLiftCm}))
      ++correctedEscortPaths_;
    for (int i = 0; i < 3; ++i) {
      r.pos[i] = e.pos[i];
      r.dir[i] = e.dir[i];
    }
    r.time = nowMs;
    e.time = nowMs;
  }
}

}  // namespace sarac::server


namespace sarac::server {

// ---- A264: animals ----

bool Server::animalNear(const int32_t pos[3], int id) const {
  const Animals* a = game_.animals();
  if (!a || id < 0 || size_t(id) >= a->animals().size()) return false;
  const Animal& an = a->animals()[size_t(id)];
  const int64_t dx = wrapDelta(net::wrapWorld(an.cx), pos[0]), dz = wrapDelta(net::wrapWorld(an.cz), pos[2]);
  return std::abs(dx) + std::abs(dz) <= animalRules_.reach;
}

void Server::saveAnimalBoard(int64_t nowMs) {
  if (animals_.changes() == animalsSaved_) return;
  try {
    saveAnimals(db_, animals_, nowMs, int64_t{animalRules_.forgetSeconds} * 1000);
    animalsSaved_ = animals_.changes();
  } catch (const db::Error&) {
  }
}

// 0x12: station <= 299; the animal busy (an attacker, or its last attack / kill younger than 255 s)
// -> 0x22 to the asker; else time, station, 0x12 back to him and to all. 0x14: station 0, to
// all. 0x95: not killed -> time, to all. Own (A264): the station is the sender, he is
// near the animal, it attacks at all (Attack); the end only from the attacked one; the secondary attack only from him,
// its start time within SecondaryWindowSeconds; a refused ask is answered with 0x22 so the client stops waiting
void Server::onAnimalAttack(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeAnimalAttack(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed animal attack");
  s.animalMs = nowMs;  // an animal stops a SARAC too (no crash verdict for a while)
  const int64_t forget = int64_t{animalRules_.forgetSeconds} * 1000;
  const Animals* a = game_.animals();
  const bool ok = !cfg_.combat() && a && s.hasState && m->station == s.station && animals_.valid(m->animal) &&
                  animalNear(s.state.pos, m->animal) &&
                  a->types()[size_t(a->animals()[m->animal].type)].attack;
  AnimalAttack out = *m;
  out.time = nowMs;
  switch (m->kind) {
    case 0: {
      // A283: the reported start of the chase near the asker (the server follows it from there)
      const bool start = ok && chaseStartOk(s, m->animal, m->pos);
      if (start && animals_.request(m->animal, s.station, nowMs, forget)) {
        out.kind = 1;
        out.pos[0] = out.pos[1] = out.pos[2] = 0;
        out.dir[0] = out.dir[1] = out.dir[2] = 0;
        startChase(s, m->animal, m->pos, m->dir, nowMs);
        sendToAll(encode(out));  // the asker included (the original server)
      } else {
        if (!start) ++refusedAnimals_;
        out.kind = 2;
        t_.send(s.conn, encode(out), Delivery::Reliable);
      }
      break;
    }
    case 3: {
      // A283: the end of an attack on the sender. With the collision (reason 1) the server deals the damage;
      // without, only with a reason the server sees (FUN_00403cd0 case 1: time, return distance, refinery / outpost
      // near, capsule; the animal's damage: an own shot during the attack) - else it follows the chase on (a contact
      // then is a forced hit) and the others hear the end when it ends
      auto it = std::find_if(chases_.begin(), chases_.end(), [&](const AnimalChase& c) {
        return c.animal == m->animal && c.station == s.station;
      });
      if (!ok || animals_.at(m->animal).station != s.station) {
        ++refusedAnimals_;
        break;
      }
      if (it != chases_.end()) {
        if (m->reason == 1) chaseHit(*it, s, false, nowMs);
        else if (it->contactMs >= 0) chaseHit(*it, s, true, nowMs);
        else if (!chaseEndOk(*it, s, nowMs)) {
          ++refusedAnimalEnds_;
          break;
        }
        chases_.erase(it);
      }
      animals_.done(m->animal, s.station);
      out.pos[0] = out.pos[1] = out.pos[2] = 0;
      out.dir[0] = out.dir[1] = out.dir[2] = 0;
      out.reason = 0;
      sendToAll(encode(out));
      break;
    }
    case 4:
      if (!ok || m->time > nowMs || nowMs - m->time > int64_t{animalRules_.secondaryWindowSeconds} * 1000 ||
          !animals_.secondary(m->animal, s.station, nowMs)) {
        ++refusedAnimals_;
        break;
      }
      out.time = m->time;  // the attack start for FUN_00404740
      // A283: a resumed attack is followed again (from the reported pose, near the asker)
      if (std::none_of(chases_.begin(), chases_.end(), [&](const AnimalChase& c) { return c.animal == m->animal; }) &&
          chaseStartOk(s, m->animal, m->pos))
        startChase(s, m->animal, m->pos, m->dir, nowMs);
      out.pos[0] = out.pos[1] = out.pos[2] = 0;
      out.dir[0] = out.dir[1] = out.dir[2] = 0;
      sendToAll(encode(out));
      break;
    case 5: {
      // A283: the attacked client's chase started (after the grant, the animal went on along its path):
      // the referee restarts from that pose and time - once, near the asked pose, not before the grant
      auto it = std::find_if(chases_.begin(), chases_.end(), [&](const AnimalChase& c) {
        return c.animal == m->animal && c.station == s.station;
      });
      const bool fine = ok && it != chases_.end() && !it->started && m->time >= it->startMs && m->time <= nowMs &&
                        std::abs(double(wrapDelta(it->ref[0], m->pos[0]))) + std::abs(double(m->pos[1] - it->askY)) +
                                std::abs(double(wrapDelta(it->ref[2], m->pos[2]))) <=
                            double(animalRules_.chaseStartSlackCm);
      if (!fine) {
        ++refusedAnimals_;
        break;
      }
      const int p[3] = {wrapDelta(it->ref[0], m->pos[0]), m->pos[1], wrapDelta(it->ref[2], m->pos[2])};
      int d[3] = {m->dir[0], m->dir[1], m->dir[2]};
      if (fx::length3(d[0], d[1], d[2]) < 256) d[0] = 0, d[1] = 0, d[2] = 1024;
      for (int k = 0; k < 3; ++k) {
        it->an.pos[k] = it->an.fp[k] = it->an.ret[k] = p[k];
        it->an.dir[k] = d[k];
        it->an.fp[3 + k] = d[k];
      }
      it->simMs = m->time;
      it->contactMs = -1;
      it->started = true;
      break;
    }
    default:  // 1 / 2 come from the server only
      ++refusedAnimals_;
      break;
  }
  saveAnimalBoard(nowMs);
}

// ---- A283: referee of the animal collisions ----
// The clients move the animals (docs/gameplay/08_animals.md); the attacked client reports the collision (0x14 with reason 1)
// and online leaves the damage to the server. The server follows every attack it granted with the shared chase code
// (chase::step, FUN_00403660 state 1) from the pose the asker reported, the target = the attacked station's reports
// (extrapolated with its speed). A contact the client keeps silent about (the followed animal's centre in the ship
// box for ContactGraceMs) is dealt as a forced hit; an end without a visible reason is refused. **assumption** A283:
// the report extrapolated with its speed instead of the client's path, "an own shot" for the animal's damage.
bool Server::chaseStartOk(const Session& s, int animal, const int32_t pos[3]) const {
  const Animals* a = game_.animals();
  if (!a || !s.hasState || !animals_.valid(animal)) return false;
  const AnimalType& ty = a->types()[size_t(a->animals()[size_t(animal)].type)];
  const double dx = wrapDelta(s.state.pos[0], pos[0]), dy = double(pos[1]) - s.state.pos[1],
               dz = wrapDelta(s.state.pos[2], pos[2]);
  return std::sqrt(dx * dx + dy * dy + dz * dz) < double(ty.attackDistance + animalRules_.chaseStartSlackCm) &&
         animalNear(pos, animal);
}

void Server::startChase(const Session& s, int animal, const int32_t pos[3], const int16_t dir[3], int64_t nowMs) {
  const Animals* a = game_.animals();
  if (!a) return;
  std::erase_if(chases_, [&](const AnimalChase& c) { return c.animal == animal; });
  AnimalChase c;
  c.animal = animal;
  c.station = s.station;
  c.an = a->animals()[size_t(animal)];
  c.ref[0] = pos[0];
  c.ref[2] = pos[2];
  c.askY = pos[1];
  int d[3] = {dir[0], dir[1], dir[2]};
  if (fx::length3(d[0], d[1], d[2]) < 256) d[0] = 0, d[1] = 0, d[2] = 1024;  // no usable direction
  const int p[3] = {0, pos[1], 0};
  for (int k = 0; k < 3; ++k) {
    c.an.pos[k] = p[k];
    c.an.dir[k] = d[k];
    c.an.fp[k] = p[k];
    c.an.fp[3 + k] = d[k];
    c.an.ret[k] = p[k];
  }
  c.an.state = 1;
  c.an.target = 0;
  c.startMs = c.simMs = nowMs;
  chases_.push_back(c);
}

bool Server::chaseContact(const AnimalChase& c, const Session& v, int* face) const {
  const ShipInfo* si = mines_.ship(v.state.shipType);
  const ObModel* ob = game_.animalOb(c.an.type);
  if (!si || !v.hasState || !ob) return false;
  return chaseInAnimal(v.state, *si, c.ref, c.simMs, c.an.pos, c.an.dir, *ob, animalRules_.contactMarginCm, face);
}

void Server::chaseHit(AnimalChase& c, Session& v, bool forced, int64_t nowMs) {
  const Animals* a = game_.animals();
  if (!a) return;
  const AnimalType& ty = a->types()[size_t(c.an.type)];
  int face = 0;
  chaseContact(c, v, &face);  // the face where the followed animal is (none known: 0, FUN_00520650 inside)
  if (ty.damagePts > 0)
    deliverHits(v, 0, {{0xC, 0, uint8_t(std::clamp(face, 0, 31)), uint8_t(std::clamp(ty.damagePts, 0, 255))}}, nowMs);
  ++animalHits_;
  if (forced) ++forcedAnimalHits_;
}

bool Server::chaseEndOk(const AnimalChase& c, const Session& s, int64_t nowMs) const {
  // FUN_00403cd0 case 1 for the own player: capsule / destroyed, the animal's damage (an own shot during the attack),
  // refinery (20000) / outpost (25000) near, 150000 ms, 20000 cm from the return point - with the report slack
  const int slack = animalRules_.chaseStartSlackCm;
  if (!s.hasState || s.destroyed || (s.state.flags & SubState::Capsule) || s.lastShotMs >= c.startMs) return true;
  if (nowMs - c.startMs + animalRules_.contactGraceMs >= animalRules_.attackMaxMs) return true;
  if (fx::length3(c.an.pos[0] - c.an.ret[0], c.an.pos[1] - c.an.ret[1], c.an.pos[2] - c.an.ret[2]) + slack >=
      animalRules_.attackReturnCm)
    return true;
  auto near2 = [&](int x, int z, int r) {
    return fx::length2(wrapDelta(net::wrapWorld(float(x)), s.state.pos[0]),
                       wrapDelta(net::wrapWorld(float(z)), s.state.pos[2])) < r + slack;
  };
  for (const Refinery& r : game_.refineries().refineries)
    if (near2(r.x, r.z, 20000)) return true;
  for (const Outpost& o : game_.outposts())
    if (near2(o.x, o.z, 25000)) return true;
  return false;
}

void Server::animalTick(int64_t nowMs) {
  if (chases_.empty()) return;
  const Animals* a = game_.animals();
  const auto ground = [this](float x, float z) { return game_.groundHeight(x, z); };
  for (size_t i = 0; i < chases_.size();) {
    AnimalChase& c = chases_[i];
    Session* v = sessionOf(c.station);
    bool drop = !a || !v || !v->hasState || v->destroyed || v->inCity ||
                animals_.at(c.animal).station != c.station || animals_.at(c.animal).killed;
    // the shared chase in 20-ms ticks up to now (at most 2 s per server tick)
    for (int n = 0; !drop && c.simMs + 20 <= nowMs && n < 100; ++n) {
      c.simMs += 20;
      int T[3];
      chaseTarget(v->state, c.ref, c.simMs, T);
      const auto g = [&](float x, float z) { return ground(float(net::wrapWorld(float(c.ref[0]) + x)), float(net::wrapWorld(float(c.ref[2]) + z))); };
      chase::step(c.an, T, g);
      if (c.contactMs < 0 && chaseContact(c, *v, nullptr)) c.contactMs = c.simMs;
    }
    if (!drop && c.contactMs >= 0 && nowMs - c.contactMs > animalRules_.contactGraceMs) {
      // the client kept the collision quiet: the server's hit, the attack ends for all (0x14 of the station)
      chaseHit(c, *v, true, nowMs);
      animals_.done(c.animal, c.station);
      AnimalAttack out{3, uint16_t(c.animal), c.station, nowMs};
      sendToAll(encode(out));
      drop = true;
    }
    // the original's own end of the attack (time, return distance): the client's 0x14 follows; the chase is over
    if (!drop && (nowMs - c.startMs > animalRules_.attackMaxMs + animalRules_.contactGraceMs ||
                  fx::length3(c.an.pos[0] - c.an.ret[0], c.an.pos[1] - c.an.ret[1], c.an.pos[2] - c.an.ret[2]) >=
                      animalRules_.attackReturnCm + animalRules_.chaseStartSlackCm))
      drop = true;
    if (drop) chases_.erase(chases_.begin() + std::ptrdiff_t(i));
    else ++i;
  }
  saveAnimalBoard(nowMs);
}

// 0x13: station 0, time, killed, to all. Own (A264): the sender's station, near, an own shot not
// long ago, the animal mortal (MaxDamageLevel > 0, no school) and not dead already, the position near the animal; the
// time is the server's. AnimalKill (0x90 event 0x1F of FUN_00402870) is worth nothing online: the original server's
// the original server ends at 0x1E
void Server::onAnimalKilled(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeAnimalKilled(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed animal kill");
  const int64_t forget = int64_t{animalRules_.forgetSeconds} * 1000;
  const Animals* a = game_.animals();
  if (cfg_.combat() || !a || !s.hasState || m->station != s.station || !animals_.valid(m->animal) ||
      !animalNear(s.state.pos, m->animal) || !animalNear(m->pos, m->animal) ||
      nowMs - s.lastShotMs > int64_t{animalRules_.killAfterShotSeconds} * 1000) {
    ++refusedAnimals_;
    return;
  }
  const AnimalType& ty = a->types()[size_t(a->animals()[m->animal].type)];
  if (ty.group) {  // A268: a school caught in the own net (0x2C reported before, NetHoldSeconds)
    auto it = s.netted.find(m->animal);
    if (it == s.netted.end() || nowMs - it->second > int64_t{animalRules_.netHoldSeconds} * 1000 ||
        !animals_.kill(m->animal, nowMs, forget)) {
      ++refusedAnimals_;
      return;
    }
    s.netted.erase(it);
    // FUN_004105f0: count x TrupIndex into the cargo - granted by the server (goods with kCaughtGoodsFill)
    if (const CatalogItem* it2 = game_.catalog().find(ty.trupIndex)) {
      const bool goods = it2->refill == Refill::Goods;
      for (int k = 0; k < a->animals()[m->animal].count; ++k)
        grant(s, {0, it2->id, 0, goods ? cargo::kCaughtGoodsFill : -1, -1, 0, 0, 0});
    }
    AnimalKilled out = *m;
    out.time = nowMs;
    sendToAll(encode(out));
    saveAnimalBoard(nowMs);
    return;
  }
  if (ty.maxDamageLevel <= 0 || !animals_.kill(m->animal, nowMs, forget)) {
    ++refusedAnimals_;
    return;
  }
  // A271: every client drops the meat itself (not shredded: FUN_005491d0 -> FUN_00543750, count
  // range(place[2], place[3]) from a cell seed) - the server keeps the upper bound near the reported place
  if (!m->shredded && ty.trupIndex > 0)
    if (const CatalogItem* meat = game_.catalog().find(ty.trupIndex)) {
      Deposits::Pool p;
      p.kind = 1;
      p.item = meat->id;
      p.count = std::max(meat->place[2], meat->place[3]);
      std::copy(m->pos, m->pos + 3, p.pos.begin());
      p.atS = lastWallS_;
      deposits_.addPool(p);
    }
  AnimalKilled out = *m;
  out.time = nowMs;
  sendToAll(encode(out));  // no points: the original server ends at 0x1E (AnimalKill 0x1F counts 0 online)
  saveAnimalBoard(nowMs);
}

// 0x35 / 0x2C / 0xBB: passed on to all by the original. Own (A264): the sender's station, near the animal, alive; 0x2C
// only for a school, 0xBB only for a simple animal (no attacker, no school); the time is the server's
void Server::onAnimalEvent(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeAnimalEvent(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed animal event");
  const Animals* a = game_.animals();
  const int64_t forget = int64_t{animalRules_.forgetSeconds} * 1000;
  if (cfg_.combat() || !a || !s.hasState || m->station != s.station || !animals_.valid(m->animal) ||
      !animalNear(s.state.pos, m->animal) || animals_.dead(m->animal, nowMs, forget)) {
    ++refusedAnimals_;
    return;
  }
  const AnimalType& ty = a->types()[size_t(a->animals()[m->animal].type)];
  if ((m->kind == 1 && !ty.group) || (m->kind == 2 && (ty.group || ty.attack))) {
    ++refusedAnimals_;
    return;
  }
  if (m->kind == 1) {  // A268: only with the own net out (stepInfo 0x0F), once per school
    const bool net = std::any_of(s.state.weapons.begin(), s.state.weapons.end(),
                                 [](const auto& w) { return w.type == 0x0F; });
    if (!net || s.netted.count(m->animal)) {
      ++refusedAnimals_;
      return;
    }
    std::erase_if(s.netted, [&](const auto& e) { return nowMs - e.second > int64_t{animalRules_.netHoldSeconds} * 1000; });
    for (auto& [c, o] : sessions_)  // one net per school
      if (&o != &s && o.netted.count(m->animal)) {
        ++refusedAnimals_;
        return;
      }
    s.netted[m->animal] = nowMs;
  }
  AnimalEvent out = *m;
  out.time = nowMs;
  sendToAll(encode(out));
}

// 0x37: 0x38 with the server time and per animal first..first+29 the seconds since its
// kill (0 = alive); entries older than 255 s are reset
void Server::onAnimalSquare(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeAnimalSquare(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed animal square");
  if (cfg_.combat() || !animals_.valid(m->first)) {
    ++refusedAnimals_;
    return;
  }
  AnimalSquareInfo out;
  out.first = m->first;
  out.time = nowMs;
  const auto v = animals_.ages(m->first, kAnimalsPerSquare, nowMs, int64_t{animalRules_.forgetSeconds} * 1000);
  std::copy(v.begin(), v.end(), out.ages.begin());
  t_.send(s.conn, encode(out), Delivery::Reliable);
  saveAnimalBoard(nowMs);
}

}  // namespace sarac::server

namespace sarac::server {

// ---- A265: seabed objects, weapon effects, docking flights ----

int64_t Server::restoreSeconds(int itemId) const {
  if (itemId < 0 || itemId > 255 || !economy_.loaded()) return 0;
  return int64_t{economy_.resource(itemId).restore} * terrainRules_.restoreUnitSeconds;
}

void Server::saveTakenObjects() {
  if (taken_.changes() == takenSaved_) return;
  try {
    saveTaken(db_, taken_);
    takenSaved_ = taken_.changes();
  } catch (const db::Error&) {
  }
}

// 0x36: the changes of the 61 cells around the position as 0x19 (and every 2.5 s with the coordinates).
// Own (A265): the position near the asker's report, at most one answer per RequestMinMs; the keys still taken
void Server::onTerrainCells(Session& s, const std::vector<uint8_t>& data, int64_t nowMs, int64_t wallSeconds) {
  auto m = decodeTerrainCellsRequest(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed terrain request");
  int cx = 0, cz = 0;
  const float wx = float(m->pos[0]) >= float(kWorldSize / 2) ? float(m->pos[0] - kWorldSize) : float(m->pos[0]);
  const float wz = float(m->pos[2]) >= float(kWorldSize / 2) ? float(m->pos[2] - kWorldSize) : float(m->pos[2]);
  if (cfg_.combat() || !s.hasState || sumDistance(m->pos, s.state.pos) > terrainRules_.requestReach ||
      nowMs - s.terrainAskMs < terrainRules_.requestMinMs || !game_.cellOf(wx, wz, cx, cz)) {
    ++refusedTerrain_;
    return;
  }
  s.terrainAskMs = nowMs;
  const int R = terrainRules_.cellRadius;
  TerrainCells out;
  out.area = true;
  out.cx = cx;
  out.cz = cz;
  out.radius = uint8_t(R);
  for (long long k : taken_.keys([&](long long key) {
         int kx = 0, kz = 0;
         return game_.cellOfKey(key, kx, kz) && std::abs(kx - cx) + std::abs(kz - cz) <= R;
       })) {
    int id = -1;
    float p[3];
    if (game_.spawn(k, id, p) && taken_.taken(k, wallSeconds, restoreSeconds(id))) out.keys.push_back(k);
  }
  t_.send(s.conn, encode(out), Delivery::Reliable);
  sendDepositsNear(s, m->pos);  // the deposits around (0x19 carries the +1 cell objects)
}

// 0x81 / 0x8A / 0xB0 are passed on to all by the original. Own (A265): the sender has the device in the server's
// inventory (BURST_EMITTER with shots / SONIC_RESONATOR / ANTI_ARTIFACT_WEAPON, installed), one per EffectMinMs; the
// value comes from the server (FUN_005592e0 chance, FUN_00558fb0 R, FUN_00559ee0 range with the device's damage);
// the anti-artefact weapon destroys the installed artefacts of the SARACs within the range in the server's
// inventories too (FUN_004a9160 -> FUN_00418be0 at each, the sender's own at FUN_00559f30)
void Server::onWeaponEffect(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeWeaponEffect(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed weapon effect");
  static const char* kKey[3] = {"BURST_EMITTER", "SONIC_RESONATOR", "ANTI_ARTIFACT_WEAPON"};
  const Catalog& cat = game_.catalog();
  auto it = std::find_if(s.items.begin(), s.items.end(), [&](const inv::Item& e) {
    const CatalogItem* c = cat.find(e.id);
    return c && c->keyword == kKey[m->kind] && e.state == 2 && (m->kind != 0 || e.fill != 0);
  });
  if (cfg_.combat() || !s.hasState || m->station != s.station || it == s.items.end() ||
      nowMs - s.effectMs[m->kind] < terrainRules_.effectMinMs) {
    ++refusedTerrain_;
    return;
  }
  const CatalogItem* c = cat.find(it->id);
  const int dmax = c && c->numbers.size() > 1 ? c->numbers[1] * 10000 : 0;
  const int d = dmax > 0 ? int(int64_t{it->damage} * 100 / dmax) : 0;
  int value = 0;
  if (m->kind == 0) {  // FUN_00559400
    const double eff = d >= 80 ? 0.0 : d > 75 ? 0.4 : d > 50 ? 0.6 : d < 26 ? 1.0 : 0.8;
    value = int(eff * 100.0);
  } else if (m->kind == 1) {
    value = int(sarac::weapons::accuracy(d, true) * 7500);
  } else {
    value = d > 50 ? (125 - d) * 200 : 15000;  // FUN_00559ee0
  }
  if (value <= 0) {
    ++refusedTerrain_;
    return;
  }
  s.effectMs[m->kind] = nowMs;
  WeaponEffect out{m->kind, s.station, uint16_t(std::clamp(value, 0, 65535))};
  if (m->kind == 2) {
    auto strip = [&](Session& v) {
      const size_t n = v.items.size();
      std::erase_if(v.items, [&](const inv::Item& e) {
        const CatalogItem* a = cat.find(e.id);
        return a && a->artifact != CatalogItem::Artifact::None && e.state == 2;
      });
      if (v.items.size() != n) saveCargo(v);
    };
    strip(s);
    for (auto& [cn, o] : sessions_)
      if (&o != &s && o.loggedIn && o.hasState && !o.destroyed) {
        const int64_t dx = wrapDelta(s.state.pos[0], o.state.pos[0]), dz = wrapDelta(s.state.pos[2], o.state.pos[2]);
        const int64_t dy = int64_t{o.state.pos[1]} - s.state.pos[1];
        if (dx * dx + dy * dy + dz * dz < int64_t{value} * value) strip(o);
      }
  }
  const auto msg = encode(out);
  for (auto& [cn, o] : sessions_)
    if (o.loggedIn && &o != &s) t_.send(cn, msg, Delivery::Reliable);
}

// 0x21: passed on to all (FUN_004a4950 opens the gate). Own (A265): an existing gate, the sender near it, one report
// per DockMinMs
void Server::onDockFlight(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeDockFlight(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed dock flight");
  float g[3];
  if (!s.hasState || m->station != s.station || !game_.gateCentre(m->inst, m->gate, g) ||
      nowMs - s.dockFlightMs < terrainRules_.dockMinMs) {
    ++refusedTerrain_;
    return;
  }
  const int32_t gp[3] = {wrapWorld(g[0]), int32_t(g[1]), wrapWorld(g[2])};
  if (sumDistance(gp, s.state.pos) > terrainRules_.dockReach) {
    ++refusedTerrain_;
    return;
  }
  s.dockFlightMs = nowMs;
  const auto msg = encode(*m);
  for (auto& [cn, o] : sessions_)
    if (o.loggedIn && &o != &s) t_.send(cn, msg, Delivery::Reliable);
}

}  // namespace sarac::server

namespace sarac::server {

// 0x3D (A266): every other SARAC (not destroyed) inside the city's area, 35 per
// 0x3E, then 0x3F with the count. Own: a known city, the asker at that city (nearCityAt), one answer per
// CitySaracsMinMs; the area with the docking-gate margin of nearCityAt (the gates lie at its edge)
void Server::onCitySaracs(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeCitySaracsRequest(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed city request");
  int ax = 0, az = 0, aw = 0, ad = 0;
  if (cfg_.combat() || !game_.cityArea(m->city, ax, az, aw, ad) || !nearCity(s, m->city) ||
      nowMs - s.citySaracsMs < terrainRules_.citySaracsMinMs) {
    ++refusedTerrain_;
    return;
  }
  s.citySaracsMs = nowMs;
  CitySaracs part;
  part.city = m->city;
  uint16_t total = 0;
  for (const auto& [c, o] : sessions_) {
    // the original server: only stations whose current city is 0 (at sea; A276)
    if (&o == &s || !o.loggedIn || !o.hasState || o.destroyed || o.inCity || !nearCityAt(o.state.pos, m->city)) continue;
    part.pos.push_back({o.state.pos[0], o.state.pos[1], o.state.pos[2]});
    ++total;
    if (part.pos.size() == kMaxCitySaracs) {
      t_.send(s.conn, encode(part), Delivery::Reliable);
      part.pos.clear();
    }
  }
  part.last = true;
  part.total = total;
  t_.send(s.conn, encode(part), Delivery::Reliable);
}

}  // namespace sarac::server

namespace sarac::server {
// 0xAE: the original server passes it on to all (FUN_004a9040 makes the copy). Own (A267): the shooter is at sea, the
// torpedo starts at its SARAC, an installed launcher of the type with the guidance upgrade 4 is in the server's
// inventory and fired at most once per LauncherReloadMs, the target is another SARAC at sea within LauncherLockReach;
// the shot goes to the stations within sight of the shooter
void Server::onLauncherShot(Session& s, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto m = decodeLauncherShot(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed launcher shot");
  const Catalog& cat = game_.catalog();
  int guided = 0;
  for (const inv::Item& e : s.items) {
    const CatalogItem* c = cat.find(e.id);
    if (!c || !c->launcher || e.state != 2 || !(e.upgrades >> 4 & 1)) continue;
    const int type = c->keyword.rfind("HEAVY_", 0) == 0 ? 2 : c->keyword.rfind("HARPOON", 0) == 0 ? 3 : 1;
    if (type == m->type) ++guided;
  }
  std::erase_if(s.launcherShots, [&](int64_t t) { return nowMs - t >= terrainRules_.launcherReloadMs; });
  const Session* target = station(m->target);
  const auto dist = [](const int32_t* a, const int32_t* b) {
    return std::abs(wrapDelta(a[0], b[0])) + std::abs(int64_t{b[1]} - a[1]) + std::abs(wrapDelta(a[2], b[2]));
  };
  if (!s.hasState || s.destroyed || m->type < 1 || m->type > 3 || guided == 0 ||
      int(s.launcherShots.size()) >= guided || dist(m->pos.data(), s.state.pos) > terrainRules_.launcherShotReach ||
      !target || target == &s || !target->hasState || target->destroyed ||
      dist(target->state.pos, s.state.pos) > terrainRules_.launcherLockReach) {
    ++refusedLauncherShots_;
    return;
  }
  s.launcherShots.push_back(nowMs);
  s.lastShotMs = nowMs;
  m->station = s.station;
  const auto out = encode(*m);
  for (ConnId c : stations_) {
    if (!c || c == s.conn) continue;
    auto it = sessions_.find(c);
    if (it != sessions_.end() && it->second.loggedIn && it->second.hasState &&
        sumDistance(s.state.pos, it->second.state.pos) <= kSightRange)
      t_.send(c, out, Delivery::Reliable);
  }
}
}  // namespace sarac::server
