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
  std::string loadError;
  if (!game_.load(cfg_.gameDir, cfg_.gameMode == kTeamCombat || cfg_.gameMode == kFreeForAll, &loadError)) {
    if (err) *err = "game data: " + loadError;
    return false;
  }
  if (!mines_.load(cfg_.gameDir, &loadError)) {
    if (err) *err = "game data: " + loadError;
    return false;
  }
  // city prices from the economy files; the stored state of the last run (stocks, prices, war flags, time of
  // the last calculation) continues, else the start state is stored at once
  if (!economy_.load(cfg_.economyDir, &loadError)) {
    if (err) *err = "economy: " + loadError;
    return false;
  }
  if (!scores_.load(cfg_.economyDir, &loadError)) {  // the original server
    if (err) *err = "economy: " + loadError;
    return false;
  }
  if (!refRules_.load(cfg_.economyDir, &loadError)) {  // the original server
    if (err) *err = "economy: " + loadError;
    return false;
  }
  if (!camRules_.load(cfg_.economyDir, &loadError)) {  // remote cameras (own rules, A257)
    if (err) *err = "economy: " + loadError;
    return false;
  }
  if (!salvage_.load(cfg_.economyDir, &loadError)) {  // lost objects / carcasses (own rules, A259)
    if (err) *err = "economy: " + loadError;
    return false;
  }
  if (!transRules_.load(cfg_.economyDir, &loadError)) {  // transport ships (own rules, A260)
    if (err) *err = "economy: " + loadError;
    return false;
  }
  if (!outpostRules_.load(cfg_.economyDir, &loadError)) {  // original box damage limit + own rules (A262)
    if (err) *err = "economy: " + loadError;
    return false;
  }
  outposts_.init(game_.outposts(), outpostRules_);
  if (!policeRules_.load(cfg_.economyDir, &loadError)) {  // original boat damage limit + own rules (A263)
    if (err) *err = "economy: " + loadError;
    return false;
  }  // the original server ctor: every outpost its home's
  if (!animalRules_.load(cfg_.economyDir, &loadError)) {  // the original server 255 s + own rules (A264)
    if (err) *err = "economy: " + loadError;
    return false;
  }
  if (!terrainRules_.load(cfg_.economyDir, &loadError)) {  // the original server + own rules (A265)
    if (err) *err = "economy: " + loadError;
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
  } catch (const db::Error& error) {
    if (err) *err = std::string("database: ") + error.what();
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
  } catch (const db::Error& error) {
    if (err) *err = std::string("database: ") + error.what();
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
  } catch (const db::Error& error) {
    if (err) *err = std::string("database: ") + error.what();
    return false;
  }
  try {  // the original server (else the start state is stored)
    if (!loadOutposts(db_, outposts_) && !cfg_.combat()) saveOutposts(db_, outposts_);
  } catch (const db::Error& error) {
    if (err) *err = std::string("database: ") + error.what();
    return false;
  }
  try {  // the original server - the ships in flight go on (their start time is wall clock time)
    loadTransports(db_, transports_);
    transportsSaved_ = transports_.changes();
  } catch (const db::Error& error) {
    if (err) *err = std::string("database: ") + error.what();
    return false;
  }
  try {  // A217: the mines of the last run lie where they were
    mines_.restore(loadMines(db_));
    minesSaved_ = mines_.changes();
  } catch (const db::Error& error) {
    if (err) *err = std::string("database: ") + error.what();
    return false;
  }
  return t_.listen(cfg_.port, err);
}

int Server::onlineCount() const {
  return static_cast<int>(std::count_if(stations_.begin(), stations_.end(), [](ConnId conn) { return conn != 0; }));
}

const Server::Session* Server::station(uint16_t number) const {
  if (number == 0 || number > stations_.size() || !stations_[number - 1u]) return nullptr;
  auto it = sessions_.find(stations_[number - 1u]);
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
  for (auto& event : ev) {
    switch (event.type) {
      case Event::Type::Connected:
        {
          Session ns;
          ns.conn = event.conn;
          ns.connectedAt = nowMs;
          ns.address = event.reason;
          const auto pending = std::count_if(sessions_.begin(), sessions_.end(), [&](const auto& x) {
            return !x.second.loggedIn && !ns.address.empty() && x.second.address == ns.address;
          });
          Session& session = sessions_[event.conn] = std::move(ns);
          if (cfg_.maxPendingPerAddress > 0 && pending >= cfg_.maxPendingPerAddress) {  // A303
            ++refusedAuthLimit_;
            reject(session, static_cast<int>(RejectReason::TooManyAttempts), "too many connections");
          }
        }
        break;
      case Event::Type::Disconnected:
        t_.open(event);  // forgets the keys
        if (auto it = sessions_.find(event.conn); it != sessions_.end()) {
          logout(it->second, wallSeconds);
          sessions_.erase(it);
        }
        break;
      case Event::Type::Message:
        if (!t_.open(event)) break;  // A312: not sealed with the session keys (relayed and changed, added, repeated)
        if (auto it = sessions_.find(event.conn); it != sessions_.end())
          onMessage(it->second, event.data, nowMs, wallSeconds);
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
  for (auto& [conn, session] : sessions_)
    if (!session.towerSims.empty()) towerHitTick(session, nowMs);  // sure tower hits nobody reported
  for (auto& [conn, session] : sessions_)
    if (!session.envExpects.empty()) envTick(session, nowMs);  // proven collision damage nobody reported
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
  for (auto& [conn, session] : sessions_)
    if (!session.loggedIn && !session.closing &&
        (session.login ? nowMs - session.login->sinceMs > cfg_.authTimeoutMs
                       : nowMs - session.connectedAt > cfg_.loginTimeoutMs)) {
      session.closing = true;
      dropQueue_.push_back(conn);
    }
  for (ConnId conn : dropQueue_) {
    if (auto it = sessions_.find(conn); it != sessions_.end()) {
      logout(it->second, wallSeconds);
      sessions_.erase(it);
      t_.close(conn, "closed by server");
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
  for (auto& [conn, session] : sessions_) {
    if (session.loggedIn) t_.send(conn, encodeBye(), Delivery::Reliable);
    logout(session, wallSeconds);
    t_.close(conn, "server shutdown");
  }
  retryWrites(lastNowMs_, true);  // A323: a last try; what still fails is lost and says so
  if (log_ && pendingWrites() > 0)
    log_("database: " + std::to_string(pendingWrites()) + " writes could not be done before the stop");
  sessions_.clear();
}

void Server::onMessage(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs, int64_t wallSeconds) {
  if (sender.closing) return;
  lastNowMs_ = nowMs;
  lastWallS_ = wallSeconds;
  const auto type = peekType(data);
  if (!type) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed message");
  switch (*type) {
    case MsgType::Hello:
      if (sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "already logged in");
      return login(sender, data, nowMs);
    case MsgType::AuthReply:
      return authReply(sender, data, nowMs);
    case MsgType::KeyAdd:
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onKeyAdd(sender, data);
    case MsgType::TimeRequest: {
      auto msg = decodeTimeRequest(data);
      if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed time request");
      t_.send(sender.conn, encode(TimeReply{msg->clientTime, nowMs}), Delivery::Unreliable);
      return;
    }
    case MsgType::SubState:
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onSubState(sender, data, nowMs);
    case MsgType::Hits:
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onHits(sender, data, nowMs);
    case MsgType::DockRequest:
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onDockRequest(sender, data, nowMs);
    case MsgType::DockAccept:
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onDockAccept(sender, data, nowMs);
    case MsgType::DockRelease:
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onDockRelease(sender, data);
    case MsgType::TowRequest:
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onTowRequest(sender, data, nowMs);
    case MsgType::TowAnswer:
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onTowAnswer(sender, data, nowMs);
    case MsgType::TowRelease:
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onTowRelease(sender, data, nowMs);
    case MsgType::CityEntered:
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onCityEntered(sender, data);
    case MsgType::Destroyed:
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onDestroyed(sender, data);
    case MsgType::ChatChannel:  // original 0x16
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onChatChannel(sender, data);
    case MsgType::ChatSay:  // original 0x08
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onChatSay(sender, data);
    case MsgType::ChatPrivate:  // original 0x17
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onChatPrivate(sender, data, nowMs);
    case MsgType::CityPricesRequest:  // original 0x1E
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onCityPrices(sender, data);
    case MsgType::RefineryBox:  // original 0x4F / 0x51
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onRefineryBox(sender, data, nowMs, wallSeconds);
    case MsgType::RefineryDamage:  // original 0x53
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onRefineryDamage(sender, data, nowMs, wallSeconds);
    case MsgType::RefineryVisit:  // original 0x79
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onRefineryVisit(sender, data);
    case MsgType::RefineryRegulators:  // original 0x5D
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onRefineryRegulators(sender, data);
    case MsgType::RefineryGoods:  // original 0x77 / 0x76
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onRefineryGoods(sender, data, wallSeconds);
    case MsgType::RefineryQueue:  // original 0x82
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onRefineryQueue(sender, data);
    case MsgType::Purchase:  // own: dock / shipyard / teleporter
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onPurchase(sender, data);
    case MsgType::MoneyTransfer:  // original 0x25 kind 1 the original server
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onMoneyTransfer(sender, data, wallSeconds);
    case MsgType::Camera:  // original 0x9C / 0x9D
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onCamera(sender, data, wallSeconds);
    case MsgType::UpgradeLicence:  // original 0x88
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onUpgradeLicence(sender, data);
    case MsgType::RefineryStock:  // original 0x4C
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onRefineryStock(sender, data);
    case MsgType::TransportReport:  // original 0x68 / 0x6B / 0x6D / 0x6F / 0x7A / 0x99
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onTransportReport(sender, data, nowMs, wallSeconds);
    case MsgType::TowerKill:  // original 0x8D
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onTowerKill(sender, data, nowMs);
    case MsgType::EnvHit:  // own: environment damage the client dealt itself
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onEnvHit(sender, data, nowMs);
    case MsgType::RefineryName:  // original 0x7C
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onRefineryName(sender, data, wallSeconds);
    case MsgType::RefineryUpgradePrices:  // original 0x83
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onRefineryUpgradePrices(sender, data);
    case MsgType::OutpostInfo:  // original 0x40
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onOutpostInfo(sender, data);
    case MsgType::OutpostBox:  // original 0x42 / 0x44
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onOutpostBox(sender, data, nowMs);
    case MsgType::OutpostDamage:  // original 0x46
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onOutpostDamage(sender, data, nowMs);
    case MsgType::PoliceRequest:  // original 0x27 / 0x9A
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onPoliceRequest(sender, data);
    case MsgType::PoliceBoatState:  // original 0x29 / 0x2A
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onPoliceState(sender, data, nowMs);
    case MsgType::PoliceLeave:  // original 0x2B
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onPoliceLeave(sender, data);
    case MsgType::PoliceDamage:  // original 0x39 / 0x98
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onPoliceDamage(sender, data, nowMs);
    case MsgType::AnimalAttack:  // original 0x12 / 0x14 / 0x95
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onAnimalAttack(sender, data, nowMs);
    case MsgType::AnimalKilled:  // original 0x13
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onAnimalKilled(sender, data, nowMs);
    case MsgType::AnimalEvent:  // original 0x35 / 0x2C / 0xBB: passed on to all
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onAnimalEvent(sender, data, nowMs);
    case MsgType::TerrainCellsRequest:  // original 0x36
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onTerrainCells(sender, data, nowMs, wallSeconds);
    case MsgType::WeaponEffect:  // original 0x81 / 0x8A / 0xB0: passed on to all
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onWeaponEffect(sender, data, nowMs);
    case MsgType::LauncherShot:  // original 0xAE: passed on to all
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onLauncherShot(sender, data, nowMs);
    case MsgType::CitySaracsRequest:  // original 0x3D
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onCitySaracs(sender, data, nowMs);
    case MsgType::DockFlight:  // original 0x21: passed on to all
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onDockFlight(sender, data, nowMs);
    case MsgType::AnimalSquare:  // original 0x37
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onAnimalSquare(sender, data, nowMs);
    case MsgType::MissionsRequest:  // original 0x71
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      sendMissions(sender);
      return sendOutpostMissions(sender);  // the original server: the outposts' 0x73 as well
    case MsgType::RefineryOwnerAction:  // original 0x80 / 0x7D
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onRefineryOwnerAction(sender, data, wallSeconds);
    case MsgType::RefineryPost:  // original 0x61
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onRefineryPost(sender, data, nowMs, wallSeconds);
    case MsgType::RefineryMailbox:  // original 0x62
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onRefineryMailbox(sender, data);
    case MsgType::RefineryReport:  // original 0x97 / 0x96
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onRefineryReport(sender, data, wallSeconds);
    case MsgType::RefineryRepair:  // original 0x64 / 0x66
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onRefineryRepair(sender, data, wallSeconds);
    case MsgType::RefineryAccount:  // original 0x5B
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onRefineryAccount(sender, data, wallSeconds);
    case MsgType::ScoreEvent:  // original 0x90
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onScoreEvent(sender, data);
    case MsgType::SalaryRequest:  // original 0x92
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onSalary(sender, data);
    case MsgType::CityTrade:  // original 0x20
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onCityTrade(sender, data);
    case MsgType::Trade:  // original 0x2F..0x34: relayed to the station in the message (net_messages.md)
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onTrade(sender, data, nowMs);
    case MsgType::ReportPlayer:  // original 0x93 / 0x94
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onReportPlayer(sender, data, nowMs, wallSeconds);
    case MsgType::ChatFind:  // original 0xB3
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onChatFind(sender, data);
    case MsgType::ScoresRequest:  // original 0x23
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      if (data.size() != 2)
        return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed scores request");
      return sendScores(sender);
    case MsgType::CargoRequest:  // original 0x05
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      if (data.size() != 2)  // the type only
        return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed cargo request");
      return sendCargo(sender);
    case MsgType::CargoState:  // original 0x04
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onCargoState(sender, data, nowMs);
    case MsgType::Pickup:
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onPickup(sender, data, nowMs);
    case MsgType::WeaponEnded:
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onWeaponEnded(sender, data, nowMs);
    case MsgType::MineLay:
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      return onMineLay(sender, data, nowMs);
    case MsgType::MineIgnite:
      if (!sender.loggedIn) return reject(sender, static_cast<int>(RejectReason::BadMessage), "not logged in");
      mines_.ignite(sender.station);
      return;
    case MsgType::Bye:
      logout(sender, wallSeconds);
      sender.closing = true;
      dropQueue_.push_back(sender.conn);
      return;
    default:
      // nothing else is defined yet; before login nothing but Hello/TimeRequest is accepted
      return reject(sender, static_cast<int>(RejectReason::BadMessage), "unexpected message");
  }
}

// Checks as in the original server (version, free station, database) plus own ones (**assumption** A207:
// game mode, name rules, name already in game).
void Server::login(Session& session, const std::vector<uint8_t>& data, int64_t nowMs) {
  if (session.login) return reject(session, static_cast<int>(RejectReason::BadMessage), "login already running");
  auto hello = decodeHello(data);
  if (!hello) return reject(session, static_cast<int>(RejectReason::BadMessage), "malformed hello");
  if (hello->magic != kProtocolMagic || hello->version != kProtocolVersion)
    return reject(session, static_cast<int>(RejectReason::Version),
                  versionRejectText(kProtocolVersion, OPENSARAC_VERSION, cfg_.downloadUrl));
  if (hello->gameMode != cfg_.gameMode)
    return reject(session, static_cast<int>(RejectReason::BadMessage), "wrong game");
  // A213: the arena number names the game instance (Game_StartMode FUN_00475350 "..._%i"); this server is
  // the instance of cfg.arena - another number is another game
  if (hello->arena != cfg_.arena) {
    ++refusedArena_;
    return reject(session, static_cast<int>(RejectReason::BadMessage), "wrong arena");
  }
  if (!validPlayerName(hello->name)) return reject(session, static_cast<int>(RejectReason::BadName), "invalid name");
  auto free = std::find(stations_.begin(), stations_.end(), ConnId{0});
  if (free == stations_.end()) return reject(session, static_cast<int>(RejectReason::Full), "server full");
  // A303: too many wrong passwords from this address - not even a right one is taken until the window is over
  if (authFailures_.reached(session.address, nowMs, cfg_.authFailuresPerAddress, cfg_.authWindowMs)) {
    ++refusedAuthLimit_;
    return reject(session, static_cast<int>(RejectReason::TooManyAttempts), "too many attempts");
  }
  try {
    if (nameBusy(hello->name)) return reject(session, static_cast<int>(RejectReason::NameInUse), "name in use");
    Session::Login attempt;
    attempt.name = hello->name;
    attempt.sinceMs = nowMs;
    attempt.serverNonce = auth::randomKey();
    if (auto stored = accounts_.find(hello->name)) {
      attempt.verifier = *stored;
    } else {  // a new name, or an agent from before the accounts: whoever comes first sets the password
      attempt.newAccount = true;
      attempt.verifier.salt = auth::randomSalt();
      attempt.verifier.iterations = static_cast<uint32_t>(cfg_.passwordIterations);
      if (newAccounts_.reached(session.address, nowMs, cfg_.newAccountsPerAddress, cfg_.authWindowMs)) {
        ++refusedAuthLimit_;
        return reject(session, static_cast<int>(RejectReason::TooManyAttempts), "too many new accounts");
      }
    }
    if (!attempt.newAccount && cfg_.maxDeviceKeys > 0) attempt.keys = accounts_.keys(hello->name);  // A313
    sendChallenge(session, std::move(attempt));
  } catch (const db::Error&) {
    return reject(session, static_cast<int>(RejectReason::Database), "database error");
  }
}

void Server::sendChallenge(Session& session, Session::Login&& attempt) {
  AuthChallenge challenge{attempt.newAccount, attempt.verifier.salt, attempt.verifier.iterations, attempt.serverNonce,
                          static_cast<uint32_t>(cfg_.passwordIterations)};
  attempt.keyOffered = !attempt.keys.empty() && !attempt.retried;
  if (attempt.keyOffered) {
    attempt.eph = auth::ephemeral();
    challenge.keyLogin = true;
    challenge.serverEph = attempt.eph.pub;
  }
  t_.send(session.conn, encode(challenge), Delivery::Reliable);
  session.login = std::move(attempt);
}

// A313: a device key after a login - registered with the account, at most MaxDeviceKeys
void Server::onKeyAdd(Session& sender, const std::vector<uint8_t>& data) {
  auto msg = decodeKeyAdd(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed device key");
  try {
    if (cfg_.maxDeviceKeys <= 0 || !auth::validPublicKey(msg->device)) {
      ++refusedKeys_;
      return;
    }
    const auto have = accounts_.keys(sender.player.name);
    if (std::find(have.begin(), have.end(), msg->device) != have.end()) return;
    if (int(have.size()) >= cfg_.maxDeviceKeys || !accounts_.find(sender.player.name)) {
      ++refusedKeys_;
      return;
    }
    if (accounts_.addKey(sender.player.name, msg->device, lastWallS_)) ++keysAdded_;
  } catch (const db::Error&) {
    ++refusedKeys_;
  }
}

bool Server::nameBusy(const std::string& name) {
  for (const auto& [conn, session] : sessions_)
    if (session.loggedIn && session.player.name == name) return true;
  return players_.nameInGame(name);
}

// A303: the second half of the login - only a valid proof (or the first password of a name) leads to the agent
void Server::authReply(Session& session, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto msg = decodeAuthReply(data);
  if (session.loggedIn || !session.login || !msg || msg->newAccount != session.login->newAccount ||
      (msg->keyLogin && !session.login->keyOffered))
    return reject(session, static_cast<int>(RejectReason::BadMessage), "unexpected login answer");
  // A310: a new password only for a known name and with a salt (its keys come masked, A312: checked below)
  if (msg->change && (msg->newAccount ||
                      std::all_of(msg->newSalt.begin(), msg->newSalt.end(), [](uint8_t byte) { return byte == 0; }))) {
    ++refusedPasswordChanges_;
    return reject(session, static_cast<int>(RejectReason::BadMessage), "bad password change");
  }
  Session::Login attempt = std::move(*session.login);
  session.login.reset();  // every challenge is good for one answer
  if (authFailures_.reached(session.address, nowMs, cfg_.authFailuresPerAddress, cfg_.authWindowMs)) {
    ++refusedAuthLimit_;
    return reject(session, static_cast<int>(RejectReason::TooManyAttempts), "too many attempts");
  }
  if (attempt.newAccount) {
    if (newAccounts_.reached(session.address, nowMs, cfg_.newAccountsPerAddress, cfg_.authWindowMs)) {
      ++refusedAuthLimit_;
      return reject(session, static_cast<int>(RejectReason::TooManyAttempts), "too many new accounts");
    }
    attempt.verifier.storedKey = msg->proof;
    attempt.verifier.serverKey = msg->serverKey;
  }
  const auth::Exchange x{attempt.name, msg->clientNonce, attempt.serverNonce, attempt.verifier.salt,
                         attempt.verifier.iterations};
  auth::Key secret = attempt.verifier.serverKey;  // A312: a new account's session secret (sent in the open)
  const bool keyLogin = msg->keyLogin;
  if (keyLogin) {  // A313: the signature of a registered device key, the secret from X25519
    if (std::find(attempt.keys.begin(), attempt.keys.end(), msg->device) == attempt.keys.end()) {
      ++refusedKeys_;  // not (or no longer) registered: the password, in a fresh exchange
      attempt.retried = true;
      attempt.serverNonce = auth::randomKey();
      return sendChallenge(session, std::move(attempt));
    }
    const auto transcript = auth::keyTranscript(x, attempt.eph.pub, msg->clientEph, msg->device);
    const auto shared = auth::agree(attempt.eph.priv, msg->clientEph);
    if (!shared || !auth::verifySignature(msg->device, transcript, msg->signature)) {
      ++refusedKeys_;
      authFailures_.add(session.address, nowMs, cfg_.authWindowMs);
      return reject(session, static_cast<int>(RejectReason::BadPassword), "wrong device key signature");
    }
    secret = auth::keySecret(*shared, transcript);
  } else if (!attempt.newAccount && !auth::checkClientProof(attempt.verifier, x, msg->proof, secret)) {
    ++refusedPasswords_;
    authFailures_.add(session.address, nowMs, cfg_.authWindowMs);
    return reject(session, static_cast<int>(RejectReason::BadPassword), "wrong password");
  }
  if (msg->change) {  // A310 / A312: the new keys were masked with the session's secret
    auth::xorInto(msg->newStoredKey, auth::sessionMask(secret, x, "new stored key"));
    auth::xorInto(msg->newServerKey, auth::sessionMask(secret, x, "new server key"));
    const auth::Key zero{};
    if (auth::equal(msg->newStoredKey, zero) || auth::equal(msg->newServerKey, zero)) {
      ++refusedPasswordChanges_;
      return reject(session, static_cast<int>(RejectReason::BadMessage), "bad password change");
    }
  }
  // the world went on while the password was typed
  auto free = std::find(stations_.begin(), stations_.end(), ConnId{0});
  if (free == stations_.end()) return reject(session, static_cast<int>(RejectReason::Full), "server full");
  bool isNew = false, passwordChanged = false;
  try {
    if (nameBusy(attempt.name)) return reject(session, static_cast<int>(RejectReason::NameInUse), "name in use");
    const auto now = accounts_.find(attempt.name);
    if (attempt.newAccount ? now.has_value() : !now || !auth::equal(now->storedKey, attempt.verifier.storedKey))
      return reject(session, static_cast<int>(RejectReason::BadPassword), "account changed, please try again");
    if (attempt.newAccount) {
      accounts_.create(attempt.name, attempt.verifier, lastWallS_);
      newAccounts_.add(session.address, nowMs, cfg_.authWindowMs);
    }
    if (msg->change) {  // A310: the proof of the old password is valid - the new one replaces it
      passwordChanged =
          accounts_.update(attempt.name, auth::Verifier{msg->newSalt, static_cast<uint32_t>(cfg_.passwordIterations),
                                                        msg->newStoredKey, msg->newServerKey});
      if (passwordChanged) ++passwordChanges_;
    }
    auto record = players_.find(attempt.name, cfg_.gameMode);
    if (!record) {
      record = players_.create(attempt.name, attempt.name, cfg_.gameMode, 1);
      isNew = true;
    }
    record->inGame = true;
    players_.update(*record);
    session.player = *record;
    // the inventory of the record; a new record has the original start values (the original server: Account 0,
    // cargo " ", SaracType 0) - the start capital comes with the first city (onDestroyed)
    if (!inv::fromText(session.player.cargoSpace[0], session.items) ||
        !game_.validCargo(session.player.saracType, session.items))
      session.items.clear();
    {  // the ship's parts (CargoSpace2; " " = not known yet, the client's first report is taken, A258)
      Player probe;
      session.shipKnown = session.player.cargoSpace[1].find_first_not_of(' ') != std::string::npos &&
                          inv::shipFromText(session.player.cargoSpace[1], session.ship) &&
                          game_.playerOf(session.player.saracType, session.items, session.ship, probe);
      if (!session.shipKnown) session.ship.clear();
    }
    // A270: grants of the last session not yet in an accepted report (CargoSpace3, own use of the column)
    if (!inv::fromText(session.player.cargoSpace[2], session.granted)) session.granted.clear();
    if (cfg_.combat()) {  // A275: every combat game starts with a fresh agent (FrontEnd::startCombat)
      combatFresh(session.player.saracType, session.items, session.ship);
      session.shipKnown = true;
      session.granted.clear();
    }
    session.started = session.player.city != 0 || session.player.account != 0 || !session.items.empty();
    session.salaryMs = std::max<int64_t>(session.player.salaryTime, 0) * 1000;
    // known player: rank from the score table (net_messages.md "Bekannter Spieler", the original server)
    if (scores_.loaded()) session.player.rank = scores_.rankOf(uint32_t(std::max(session.player.score, 0)));
    // Player from the refineries he owns (the original keeps a counter, offline losses are not counted, A251)
    session.player.refineryCount = refineries_.ownedBy(session.player.index);
    // A276: the current city is a column of the record (CurrentCity) - who left in a city is still
    // in it until his first position report
    session.inCity =
        session.player.currentCity >= 1 && session.player.currentCity <= 6 ? session.player.currentCity : 0;
  } catch (const db::Error&) {
    return reject(session, static_cast<int>(RejectReason::Database), "database error");
  }
  // a new occupant of a station: nobody has been sent its state yet
  t_.seal(session.conn, auth::sessionKeys(secret, x, false));  // A312: from the login answer on, everything is sealed
  if (keyLogin) ++keyLogins_;
  const auto newStation = static_cast<uint16_t>(free - stations_.begin() + 1);
  for (auto& [conn, other] : sessions_) other.sent.erase(newStation);
  *free = session.conn;
  session.station = static_cast<uint16_t>(free - stations_.begin() + 1);
  session.loggedIn = true;
  mines_.attachOwner(session.player.index, session.station);  // his saved / earlier mines answer to Alt+Space again
  {  // A226: the record's counters with the login answer (FUN_004a2380), also in the combat games
    Welcome welcome{session.station, nowMs, isNew};
    if (!isNew) {
      welcome.kills = uint16_t(std::clamp<long long>(session.player.kills, 0, 0xFFFF));
      welcome.downed = uint16_t(std::clamp<long long>(session.player.downed, 0, 0xFFFF));
      welcome.crashes = uint16_t(std::clamp<long long>(session.player.crashes, 0, 0xFFFF));
    }
    // a key login: the seal is the answer
    if (!keyLogin) welcome.serverProof = auth::serverProof(attempt.verifier.serverKey, x);
    welcome.passwordChanged = passwordChanged;
    t_.send(session.conn, encode(welcome), Delivery::Reliable);
  }
  t_.send(session.conn, encode(gameInfo(cfg_.gameMode, cfg_.arena)), Delivery::Reliable);
  // original 0x0E with the login answer (the original server)
  t_.send(session.conn, encode(cityInfo()), Delivery::Reliable);
  if (!cfg_.combat())
    t_.send(session.conn, encode(Score{session.player.score}), Delivery::Reliable);  // the stored score
  sendMissions(session);
  sendOfflineMoney(session);
  sendLoginBonus(session, lastWallS_);  // the original server (0x25 kind 3)
  if (!cfg_.combat()) {
    t_.send(session.conn, encode(warFlags()), Delivery::Reliable);  // the original server: 0x26
    outposts_.playerEnter(session.player.index, session.station);
    sendOutposts(session);  // the original server: 0x41 per outpost (+ 0x73)
    sendRefineries(session, lastWallS_);
    sendTransports(session, lastWallS_);  // the original server (the client asks with 0x68)
    // player (Players.UpgradeLicense) like the login data (FUN_004a2380 -> FUN_00516560)
    t_.send(session.conn, encode(UpgradeLicence{uint8_t(session.player.upgradeLicense & 0x3F)}), Delivery::Reliable);
    // the original server (0x9E)
    store("read the cameras of player " + std::to_string(session.player.index), Retry::NoRetry, [&] {
      net::Camera list;
      list.kind = 2;
      list.cameras = loadCameras(db_, session.player.index);
      t_.send(session.conn, encode(list), Delivery::Reliable);
    });
  }  // the client asks per refinery (0x4A) - OpenSARAC: all at once
  // player list: the newcomer gets everybody, everybody gets the newcomer
  for (size_t i = 0; i < stations_.size(); ++i)
    if (stations_[i] && stations_[i] != session.conn)
      if (const Session* existing = station(static_cast<uint16_t>(i + 1)))
        t_.send(session.conn, encode(playerInfo(*existing)), Delivery::Reliable);
  sendToAll(encode(playerInfo(session)));
  t_.send(session.conn, encodeStartInfoDone(), Delivery::Reliable);  // 0x8C: the end of the original server
}

}  // namespace sarac::server
