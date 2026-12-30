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

#include "server/server_internal.h"

namespace sarac::server {

using namespace sarac::net;

Server::Server(Config cfg, db::Connection& db, Transport& transport)
    : cfg_(std::move(cfg)), db_(db), t_(transport), players_(db), accounts_(db) {
  reports_ = ReportStore(cfg_.reportDir);  // declared before cfg_: set here
  exitDraw_ = uint32_t(std::chrono::steady_clock::now().time_since_epoch().count());
  stations_.assign(static_cast<size_t>(cfg_.playerLimit()), 0);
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
  retryWrites(nowMs);  // A323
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
        t_.open(e);  // forgets the keys
        if (auto it = sessions_.find(e.conn); it != sessions_.end()) {
          logout(it->second, wallSeconds);
          sessions_.erase(it);
        }
        break;
      case Event::Type::Message:
        if (!t_.open(e)) break;  // A312: not sealed with the session keys (relayed and changed, added, repeated)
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
  store("mines", Retry::NoRetry, [this] {  // not saved: the counter stays behind and the next tick saves again
    sarac::server::saveMines(db_, mines_.mines());
    minesSaved_ = mines_.changes();
  });
}

// the cities' state in one transaction; a failure is tried again at the next interval
void Server::saveEconomy() {
  if (!economy_.loaded() || economy_.changes() == economySaved_) return;
  store("city economy", Retry::NoRetry, [this] {  // not saved: the counter stays behind, saved again later
    sarac::server::saveEconomy(db_, economy_);
    economySaved_ = economy_.changes();
  });
}

void Server::stop(int64_t wallSeconds) {
  saveMines();
  saveTakenObjects();
  saveDepositsNow();
  saveEconomy();
  // the killed animals are stored with their age; saved with each change, that age is older at the stop - the
  // next process (its clock starts at 0) would bring them back too late. Saved again with the clock of the stop.
  store("animals", Retry::NoRetry, [this] {
    saveAnimals(db_, animals_, std::max(lastNowMs_, tickNowMs_), int64_t{animalRules_.forgetSeconds} * 1000);
    animalsSaved_ = animals_.changes();
  });
  for (auto& [c, s] : sessions_) {
    if (s.loggedIn) t_.send(c, encodeBye(), Delivery::Reliable);
    logout(s, wallSeconds);
    t_.close(c, "server shutdown");
  }
  retryWrites(lastNowMs_, true);  // A323: a last try; what still fails is lost and says so
  if (log_ && pendingWrites() > 0)
    log_("database: " + std::to_string(pendingWrites()) + " writes could not be done before the stop");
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
    case MsgType::KeyAdd:
      if (!s.loggedIn) return reject(s, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onKeyAdd(s, data);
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
                  versionRejectText(kProtocolVersion, OPENSARAC_VERSION, cfg_.downloadUrl));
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
    if (!l.newAccount && cfg_.maxDeviceKeys > 0) l.keys = accounts_.keys(h->name);  // A313
    sendChallenge(s, std::move(l));
  } catch (const db::Error&) {
    return reject(s, static_cast<int>(RejectReason::Database), "database error");
  }
}

void Server::sendChallenge(Session& s, Session::Login&& l) {
  AuthChallenge c{l.newAccount, l.verifier.salt, l.verifier.iterations, l.serverNonce,
                  static_cast<uint32_t>(cfg_.passwordIterations)};
  l.keyOffered = !l.keys.empty() && !l.retried;
  if (l.keyOffered) {
    l.eph = auth::ephemeral();
    c.keyLogin = true;
    c.serverEph = l.eph.pub;
  }
  t_.send(s.conn, encode(c), Delivery::Reliable);
  s.login = std::move(l);
}

// A313: a device key after a login - registered with the account, at most MaxDeviceKeys
void Server::onKeyAdd(Session& s, const std::vector<uint8_t>& data) {
  auto m = decodeKeyAdd(data);
  if (!m) return reject(s, static_cast<int>(RejectReason::BadMessage), "malformed device key");
  try {
    if (cfg_.maxDeviceKeys <= 0 || !auth::validPublicKey(m->device)) {
      ++refusedKeys_;
      return;
    }
    const auto have = accounts_.keys(s.player.name);
    if (std::find(have.begin(), have.end(), m->device) != have.end()) return;
    if (int(have.size()) >= cfg_.maxDeviceKeys || !accounts_.find(s.player.name)) {
      ++refusedKeys_;
      return;
    }
    if (accounts_.addKey(s.player.name, m->device, lastWallS_)) ++keysAdded_;
  } catch (const db::Error&) {
    ++refusedKeys_;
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
  if (s.loggedIn || !s.login || !m || m->newAccount != s.login->newAccount || (m->keyLogin && !s.login->keyOffered))
    return reject(s, static_cast<int>(RejectReason::BadMessage), "unexpected login answer");
  // A310: a new password only for a known name and with a salt (its keys come masked, A312: checked below)
  if (m->change && (m->newAccount || std::all_of(m->newSalt.begin(), m->newSalt.end(), [](uint8_t b) { return b == 0; }))) {
    ++refusedPasswordChanges_;
    return reject(s, static_cast<int>(RejectReason::BadMessage), "bad password change");
  }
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
  auth::Key secret = l.verifier.serverKey;  // A312: a new account's session secret (sent in the open)
  const bool keyLogin = m->keyLogin;
  if (keyLogin) {  // A313: the signature of a registered device key, the secret from X25519
    if (std::find(l.keys.begin(), l.keys.end(), m->device) == l.keys.end()) {
      ++refusedKeys_;  // not (or no longer) registered: the password, in a fresh exchange
      l.retried = true;
      l.serverNonce = auth::randomKey();
      return sendChallenge(s, std::move(l));
    }
    const auto t = auth::keyTranscript(x, l.eph.pub, m->clientEph, m->device);
    const auto shared = auth::agree(l.eph.priv, m->clientEph);
    if (!shared || !auth::verifySignature(m->device, t, m->signature)) {
      ++refusedKeys_;
      authFailures_.add(s.address, nowMs, cfg_.authWindowMs);
      return reject(s, static_cast<int>(RejectReason::BadPassword), "wrong device key signature");
    }
    secret = auth::keySecret(*shared, t);
  } else if (!l.newAccount && !auth::checkClientProof(l.verifier, x, m->proof, secret)) {
    ++refusedPasswords_;
    authFailures_.add(s.address, nowMs, cfg_.authWindowMs);
    return reject(s, static_cast<int>(RejectReason::BadPassword), "wrong password");
  }
  if (m->change) {  // A310 / A312: the new keys were masked with the session's secret
    auth::xorInto(m->newStoredKey, auth::sessionMask(secret, x, "new stored key"));
    auth::xorInto(m->newServerKey, auth::sessionMask(secret, x, "new server key"));
    const auth::Key zero{};
    if (auth::equal(m->newStoredKey, zero) || auth::equal(m->newServerKey, zero)) {
      ++refusedPasswordChanges_;
      return reject(s, static_cast<int>(RejectReason::BadMessage), "bad password change");
    }
  }
  // the world went on while the password was typed
  auto free = std::find(stations_.begin(), stations_.end(), ConnId{0});
  if (free == stations_.end()) return reject(s, static_cast<int>(RejectReason::Full), "server full");
  bool isNew = false, passwordChanged = false;
  try {
    if (nameBusy(l.name)) return reject(s, static_cast<int>(RejectReason::NameInUse), "name in use");
    const auto now = accounts_.find(l.name);
    if (l.newAccount ? now.has_value() : !now || !auth::equal(now->storedKey, l.verifier.storedKey))
      return reject(s, static_cast<int>(RejectReason::BadPassword), "account changed, please try again");
    if (l.newAccount) {
      accounts_.create(l.name, l.verifier, lastWallS_);
      newAccounts_.add(s.address, nowMs, cfg_.authWindowMs);
    }
    if (m->change) {  // A310: the proof of the old password is valid - the new one replaces it
      passwordChanged = accounts_.update(
          l.name, auth::Verifier{m->newSalt, static_cast<uint32_t>(cfg_.passwordIterations), m->newStoredKey, m->newServerKey});
      if (passwordChanged) ++passwordChanges_;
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
  t_.seal(s.conn, auth::sessionKeys(secret, x, false));  // A312: from the login answer on, everything is sealed
  if (keyLogin) ++keyLogins_;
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
    if (!keyLogin) w.serverProof = auth::serverProof(l.verifier.serverKey, x);  // a key login: the seal is the answer
    w.passwordChanged = passwordChanged;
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
    store("read the cameras of player " + std::to_string(s.player.index), Retry::NoRetry, [&] {  // the original server (0x9E)
      net::Camera list;
      list.kind = 2;
      list.cameras = loadCameras(db_, s.player.index);
      t_.send(s.conn, encode(list), Delivery::Reliable);
    });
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

}  // namespace sarac::server
