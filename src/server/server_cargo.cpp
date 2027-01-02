// The server: cargo, combat cargo, beacons, deposits, pickups, logout.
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

// the original server: up to ten picks over the stations online, each the highest score not above the
// previous pick (on equal scores the higher station wins, `<=`), no station twice; the asker is counted in the ten but
// not sent (the client has its own entry)
void Server::sendScores(Session& session) {
  std::vector<const Session*> online;
  for (const auto& [id, candidate] : sessions_)
    if (candidate.loggedIn && candidate.station) online.push_back(&candidate);
  std::sort(online.begin(), online.end(),
            [](const Session* left, const Session* right) { return left->station < right->station; });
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
  ScoreList list;
  for (const Session* x : picked)
    if (x != &session)
      list.entries.push_back({x->player.name, uint8_t(x->player.rank), uint16_t(x->player.kills),
                              uint16_t(x->player.downed), uint16_t(x->player.crashes), int32_t(x->player.score)});
  t_.send(session.conn, encode(list), Delivery::Reliable);
}

void Server::sendCargo(Session& session) {
  CargoState cargoState = toCargo(session.player.account, session.player.saracType, session.items, session.ship);
  cargoState.hasShip = session.shipKnown;
  t_.send(session.conn, encode(cargoState), Delivery::Reliable);
}

// A270: an item handed out by the server (city purchase, pickup, trade, salvage, catch); it is written to
// the database with the cargo so that a restart or a new login before the client's next report does not lose it
void Server::grant(Session& session, const inv::Item& item) {
  session.granted.push_back(item);
  saveCargo(session);
}

void Server::saveCargo(Session& session) {
  std::array<std::string, 4> cargo = session.player.cargoSpace;
  cargo[0] = inv::toText(session.items);
  if (cargo[0].empty()) cargo[0] = " ";  // the original's empty value
  if (session.shipKnown) cargo[1] = inv::shipText(session.ship) + ";";  // ";" = known, no parts (" " = unknown)
  // own (A270): the grants not yet taken by an accepted report - a restart / new login keeps them
  cargo[2] = inv::toText(session.granted);
  if (cargo[2].empty()) cargo[2] = " ";
  session.player.cargoSpace = cargo;
  try {
    players_.updateCargo(session.player.index, session.player.account, cargo);
  } catch (const db::Error&) {
    // kept in the session; the next accepted change or the logout writes it again
  }
}

void Server::onCargoState(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto msg = decodeCargoState(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed cargo");
  inv::Items items = fromCargo(*msg);
  bool fixed = false;
  // an agent without his first city has no credits yet (the start capital is the server's)
  const bool early = !sender.started && msg->credits != sender.player.account && cfg_.gameMode != kTeamCombat &&
                     cfg_.gameMode != kFreeForAll;
  inv::Ship ship = msg->hasShip ? fromShipEntries(msg->ship) : sender.ship;
  // A281: the hits this report confirms are booked on the server's copy first; the report must hold at
  // least that damage on every part (repair artifact excepted, it repairs at sea) - else the server's copy goes back
  // likewise after environment hits the client reported (EnvHit, booked at once)
  const bool hitsBooked = bookHits(sender, std::min(msg->hitsApplied, sender.hitSeq), nowMs);
  const bool envDue = std::exchange(sender.envCheckDue, false);
  if ((hitsBooked || envDue) && msg->shipClass == sender.player.saracType && !repairArtifact(items)) {
    const inv::Ship noShip;
    const bool kept = inv::damageKept(game_.catalog(), sender.items, sender.shipKnown ? sender.ship : noShip,
                                      sender.granted, items, sender.shipKnown ? ship : noShip) &&
                      (!msg->hasShip || !sender.shipKnown || shipPartsOk(sender, items, ship));
    if (!kept) {
      ++refusedDamage_;
      saveCargo(sender);
      return sendCargo(sender);
    }
  }
  Player probe;
  std::vector<int> pickedIds;
  for (const inv::Item& grantedItem : sender.granted) pickedIds.push_back(grantedItem.id);
  if (early || msg->credits < 0 || !game_.validCargo(msg->shipClass, items) ||
      (msg->hasShip && !game_.playerOf(msg->shipClass, items, ship, probe)) ||
      !inv::mergeArtifacts(sender.items, pickedIds, items, game_.catalog(), &fixed, cfg_.artifactSlackMs)) {
    ++refusedCargo_;
    return sendCargo(sender);  // the server's copy goes back and replaces the client's
  }
  if (fixed) ++artifactsRaised_;  // farther behind the server's used time than ArtifactSlackMs
  if (cfg_.combat()) return onCombatCargo(sender, *msg, std::move(items), std::move(ship), fixed, nowMs);
  // A259: in the full game an item appears only through the server - its copy plus what it handed out
  // since (city purchase, pickup, trade, salvage); more objects, contents or upgrades of a kind than that: refused,
  // the server's copy goes back (the grants stay for the next report). A ship class change brings the shipyard's
  // copy (Purchase), so a report of the other class is checked below.
  // (an older record without known ship parts: the parts are left out on both sides until the first report with them)
  const bool conserve = !cfg_.combat() && sender.started && msg->shipClass == sender.player.saracType;
  const inv::Ship noShip;
  const inv::Ship& shipBefore = sender.shipKnown ? sender.ship : noShip;
  const inv::Ship& shipNow = sender.shipKnown ? (msg->hasShip ? ship : sender.ship) : noShip;
  if (conserve && !inv::conserved(game_.catalog(), sender.items, shipBefore, sender.granted, items, shipNow)) {
    ++refusedItems_;
    return sendCargo(sender);
  }
  // A275: a beacon keeps its points / home / expulsion bits (they decide the points of its sale)
  if (conserve && !inv::beaconsKept(game_.catalog(), sender.items, sender.granted, items)) {
    ++refusedItems_;
    return sendCargo(sender);
  }
  // A285: oxygen and energy at most what the server's model left (tanks of the ship and the cargo)
  if (const int lv = conserve ? lifeCheck(sender, items, ship, msg->hasShip, nowMs) : 0) {
    ++(lv == 2 ? refusedLife_ : lifeResent_);
    return sendCargo(sender);
  }
  // A271: the damage of cargo items / plates / tanks goes down only in the dry dock (Purchase sets the copy)
  // or with a repair artifact in the cargo (REPAIR_ARTIFACT FUN_00430110, as shipPartsOk)
  if (conserve && !repairArtifact(items) &&
      !inv::damageKept(game_.catalog(), sender.items, shipBefore, sender.granted, items, shipNow)) {
    ++refusedItems_;
    return sendCargo(sender);
  }
  // A258: in the full game the account is the server's - every change comes with a message the server
  // prices itself (city trade, refinery, dock / shipyard / teleporter, licence, transfer, salary, trade, refinery
  // payouts); a report with other credits keeps the server's value and gets it back. The ship class changes only with
  // a shipyard purchase (combat games: onCombatCargo).
  bool wrong = false;
  if (!cfg_.combat() && sender.started) {
    if (msg->credits != sender.player.account) wrong = true;
    if (msg->shipClass != sender.player.saracType) wrong = true;
  }
  // the ship's parts: a known part (kind, slot, id) never loses damage without the dock (repair artifact excepted)
  if (msg->hasShip && sender.shipKnown && !shipPartsOk(sender, items, ship)) wrong = true;
  if (wrong) {
    ++refusedCredits_;
    if (msg->hasShip && sender.shipKnown && !shipPartsOk(sender, items, ship)) ship = sender.ship;
    if (!cfg_.combat() && sender.started && msg->shipClass != sender.player.saracType) {
      sender.granted.clear();
      saveCargo(sender);
      return sendCargo(sender);  // the items belong to the other class's cargo space
    }
  }
  if (conserve) noteLost(sender, sender.items, shipBefore, items, shipNow, nowMs);
  sender.items = std::move(items);
  sender.granted.clear();
  if (cfg_.combat() || !sender.started) {
    sender.player.account = msg->credits;
    sender.player.saracType = msg->shipClass;
  }
  if (msg->hasShip || sender.shipKnown) {
    sender.ship = std::move(ship);
    sender.shipKnown = true;
  }
  saveCargo(sender);
  if (fixed || wrong) sendCargo(sender);  // an artifact's used time was raised / the server's credits and parts
}

// A275: a combat game starts with a fresh agent (FrontEnd::startCombat -> newAgent: empty player of the
// class + Cargo_StartEquipment FUN_004169f0(1) for combat) - the shipyard's free choice (CSARAC.DLG) only converts it
void Server::combatFresh(int shipClass, inv::Items& items, inv::Ship& ship) const {
  Player player = game_.emptyPlayer(shipClass);
  cargo::startEquipment(player, game_.catalog(), game_.vfs(), true, false, false);
  items = inv::itemsOf(player);
  ship = inv::shipOf(player);
}

// the arena respawn (Movers_Tick FUN_00533d40 -> FUN_00532b90 -> FUN_004169f0(1)) on the server's copy: layer-1 tanks
// renewed, the light launcher back if its bay is empty, everything repaired (World::combatTick)
void Server::combatRenewed(const Session& session, inv::Items& items, inv::Ship& ship) const {
  Player player;
  if (!game_.playerOf(session.player.saracType, session.items, session.ship, player))
    return combatFresh(session.player.saracType, items, ship);
  cargo::startEquipment(player, game_.catalog(), game_.vfs(), true, false, false);
  items = inv::itemsOf(player);
  ship = inv::shipOf(player);
}

// A275: the cargo of a combat game. The original server takes 0x04 as reported (the original server
// stores account and cargo unchecked); OpenSARAC: there is nothing to buy in an arena, so
//  - the ship class is chosen freely only before the first position report (CSARAC.DLG, Combat_ChooseSarac
//    FUN_0047a4d0) - the cargo is then the fresh agent of that class; later class changes are refused,
//  - objects only from the server's copy (plus its grants: pickups, trades) or, after the arena respawn, from the
//    renewed start equipment; damage goes down only with that renewal or a repair artifact,
//  - credits are never taken from the report (no credit transactions in combat games) - the server's account goes back.
void Server::onCombatCargo(Session& sender, const net::CargoState& cargoState, inv::Items items, inv::Ship ship,
                           bool fixed, int64_t nowMs) {
  const Catalog& cat = game_.catalog();
  const bool choosing = !sender.hasState;
  if (!choosing && cargoState.shipClass != sender.player.saracType) {
    ++refusedItems_;
    return sendCargo(sender);
  }
  inv::Items baseItems = sender.items;
  inv::Ship baseShip = sender.ship;
  if (choosing) combatFresh(cargoState.shipClass, baseItems, baseShip);
  auto fits = [&](const inv::Items& bi, const inv::Ship& bs) {
    return inv::conserved(cat, bi, bs, sender.granted, items, ship) &&
           (repairArtifact(items) || inv::damageKept(cat, bi, bs, sender.granted, items, ship));
  };
  bool ok = fits(baseItems, baseShip);
  if (!ok && !choosing && (sender.destroyed || nowMs <= sender.combatRenewUntilMs)) {
    combatRenewed(sender, baseItems, baseShip);
    ok = fits(baseItems, baseShip);
  }
  if (!ok) {
    ++refusedItems_;
    return sendCargo(sender);
  }
  sender.items = std::move(items);
  sender.ship = std::move(ship);
  sender.shipKnown = true;
  sender.granted.clear();
  sender.player.saracType = cargoState.shipClass;
  saveCargo(sender);
  // the server's credits (and artifact times) go back
  if (fixed || cargoState.credits != sender.player.account) sendCargo(sender);
}

// damage of the ship's parts goes down only in the dock or the shipyard (Purchase) or with a repair artifact
// in the cargo (REPAIR_ARTIFACT, FUN_00430110); plates / tanks moved to another slot or from the cargo count as new
bool Server::repairArtifact(const inv::Items& items) const {
  for (const inv::Item& item : items)
    if (const CatalogItem* it = game_.catalog().find(item.id); it && it->artifact == CatalogItem::Artifact::Repair)
      return true;
  return false;
}

bool Server::cityWar(int cityA, int cityB) const {
  return economy_.loaded() && cityA >= 1 && cityA <= CityEconomy::kCities && cityB >= 1 && cityB <= 6 &&
         economy_.city(cityA).war[size_t(cityB - 1)];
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
void Server::dropBeacon(Session& session) {
  const int id = beaconItem();
  if (id < 0 || cfg_.combat() || !session.started || !session.hasState) return;
  const int homeBits = std::clamp(session.player.city, 0, 0xFF) | ((session.player.cityFlags & 0x3F) << 8);
  inv::Item beacon{0, id, 0, -1, -1, std::max(session.player.score, 0), 0, homeBits};
  std::array<int32_t, 3> at{session.state.pos[0], session.state.pos[1] - 100, session.state.pos[2]};
  std::vector<uint32_t> dropped;
  const Deposits::Entry& deposit =
      deposits_.add(session.player.name, beacon, at, lastWallS_, salvage_.lostKept, &dropped);
  session.depositsKnown.insert(deposit.id);  // the victim has his own (A267: own drop vs. the server's place)
  sendDeposit(deposit, 0, &session);
  for (uint32_t gone : dropped) {
    Deposits::Entry goneEntry;
    goneEntry.id = gone;
    sendDeposit(goneEntry, 1, nullptr);
  }
  ++beaconsDropped_;
}

// A275: Shop_Handler FUN_004f1320 on the sale of a beacon (type 9, price 0): its home city at war
// with the docked city -> event 4 (BeaconPrize); its home = the docked city -> 3, or 2 when that city is at war with
// anybody (FUN_00422560); index = rank of the points stored in it (FUN_005598a0). Computed from the server's copy
// of the beacon (beaconsKept) instead of the client's 0x90.
void Server::beaconSold(Session& session, const inv::Item& beacon, int city) {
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
  addScore(session, ev, scores_.rankOf(uint32_t(std::max(beacon.damage, 0))), false);
  ++beaconScores_;
}

bool Server::shipPartsOk(const Session& session, const inv::Items& items, const inv::Ship& ship) const {
  if (repairArtifact(items)) return true;
  for (const inv::ShipPart& was : session.ship) {
    const auto now = std::find_if(ship.begin(), ship.end(), [&](const inv::ShipPart& part) {
      return part.kind == was.kind && part.slot == was.slot && (part.kind == 0 || part.id == was.id);
    });
    if (was.kind == 0 && now == ship.end()) return false;  // a device reported repaired
    if (now != ship.end() && now->damage < was.damage) return false;
  }
  return true;
}

// A259: objects of the server's copy plus the grants that are missing in the accepted report left the cargo
// without a server action (thrown overboard in the dock, a catch without room, used up); they are remembered at the
// last reported place so that a carcass caught there again can be granted (SalvageRules: LostKept, LostSeconds)
void Server::noteLost(Session& session, const inv::Items& known, const inv::Ship& knownShip, const inv::Items& incoming,
                      const inv::Ship& incomingShip, int64_t nowMs) {
  const Catalog& cat = game_.catalog();
  std::map<int, int> now;
  for (const inv::Item& item : incoming) ++now[item.id];
  for (const inv::ShipPart& part : incomingShip)
    if (part.kind != 0) ++now[part.id];
  inv::Items pool = known;
  for (const inv::ShipPart& part : knownShip)
    if (part.kind != 0)
      pool.push_back({0, part.id, 0, part.kind == 2 ? part.fill : -1, -1, part.damage, part.upgrades, 0});
  pool.insert(pool.end(), session.granted.begin(), session.granted.end());
  for (const inv::Item& item : pool) {
    const CatalogItem* it = cat.find(item.id);
    if (!it || it->artifact != CatalogItem::Artifact::None) continue;
    if (now[item.id] > 0) {
      --now[item.id];
      continue;
    }
    // A267: a deposit for everybody (original 0x18 +1 when it lands), the others within sight see it
    std::array<int32_t, 3> at{};
    for (int k = 0; k < 3; ++k) at[size_t(k)] = session.hasState ? session.state.pos[k] : 0;
    std::vector<uint32_t> dropped;
    // A271: a packed good goes overboard as one refined container (client drydock id 238: type 152,
    // refined.ob, DAT_00603700) - caught, the cargo gets that container, so the deposit is the container
    inv::Item lost = item;
    if (item.packed && !cargo::isBeacon(*it))  // beacon: home
      lost = {0, transRules_.wreckItem, 0, -1, -1, item.damage, 0, 0};
    const Deposits::Entry& deposit =
        deposits_.add(session.player.name, lost, at, lastWallS_, salvage_.lostKept, &dropped);
    session.depositsKnown.insert(deposit.id);
    sendDeposit(deposit, 0, &session);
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
net::Deposit Server::depositMessage(const Deposits::Entry& entry, uint8_t kind) const {
  Deposit msg{kind, entry.id, uint16_t(std::clamp(entry.item.id, 0, 65535)), entry.pos};
  if (const CatalogItem* it = game_.catalog().find(entry.item.id); kind == 0 && it && cargo::isBeacon(*it)) {
    msg.points = std::max(entry.item.damage, 0);
    msg.home = uint16_t(std::clamp(entry.item.packed, 0, 0xFFFF));
  }
  return msg;
}

void Server::sendDeposit(const Deposits::Entry& entry, uint8_t kind, const Session* skip) {
  Deposit msg = depositMessage(entry, kind);
  const auto out = encode(msg);
  for (auto& [conn, session] : sessions_) {
    if (&session == skip || !session.loggedIn) continue;
    if (kind == 1) {  // gone: to everybody who has it
      if (session.depositsKnown.erase(entry.id)) t_.send(conn, out, Delivery::Reliable);
      continue;
    }
    if (session.hasState && sumDistance(entry.pos.data(), session.state.pos) <= kSightRange &&
        session.depositsKnown.insert(entry.id).second)
      t_.send(conn, out, Delivery::Reliable);
  }
}

void Server::sendDepositsNear(Session& session, const int32_t pos[3]) {
  for (const Deposits::Entry& entry : deposits_.all())
    if (sumDistance(entry.pos.data(), pos) <= kSightRange && session.depositsKnown.insert(entry.id).second)
      t_.send(session.conn, encode(depositMessage(entry, 0)), Delivery::Reliable);
}

void Server::saveDepositsNow() {
  if (deposits_.changes() == depositsSaved_) return;
  store("lost objects", Retry::NoRetry, [this] {  // not saved: the counter stays behind, saved again later
    saveDeposits(db_, deposits_);
    depositsSaved_ = deposits_.changes();
  });
}

void Server::onPickup(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto msg = decodePickup(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed pickup");
  const Catalog& cat = game_.catalog();
  if (msg->key < 0) {
    // A259: a carcass / salvage object of the client's world - granted as a known loss near its place
    // (goods: one caught object = kCaughtGoodsFill of the lost contents) or as an animal carcass within the limit
    const CatalogItem* it = cat.find(msg->item);
    if (!sender.hasState || !it || it->artifact != CatalogItem::Artifact::None) {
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
    Deposits::Entry* nearest = nullptr;
    int64_t best = int64_t{salvage_.salvageReach} + 1;
    for (Deposits::Entry& entry : deposits_.all())
      if (entry.item.id == msg->item)
        if (const int64_t dd = sumDistance(entry.pos.data(), sender.state.pos); dd < best) {
          best = dd;
          nearest = &entry;
        }
    if (nearest) {
      inv::Item caught = nearest->item;
      caught.bay = 0;
      bool gone = true;
      if (goods) {
        const int have = nearest->item.fill < 0 ? it->fillMax : nearest->item.fill;
        caught.fill = std::min(have, cargo::kCaughtGoodsFill);
        caught.upgrades = 0;
        nearest->item.fill = have - caught.fill;
        gone = nearest->item.fill <= 0;
        deposits_.touch();
      }
      if (gone) {
        const Deposits::Entry removed = *nearest;
        deposits_.remove(removed.id);
        sender.depositsKnown.erase(removed.id);
        sendDeposit(removed, 1, nullptr);
      }
      grant(sender, caught);
      return;
    }
    // A260: a container of a destroyed transport ship near the destroyer's place
    deposits_.expirePools(lastWallS_, salvage_.lostSeconds);
    if (deposits_.takeFromPool(0, msg->item, sender.state.pos, transRules_.reach)) {
      grant(sender, {0, msg->item, 0, goods ? cargo::kCaughtGoodsFill : -1, -1, 0, 0, 0});
      return;
    }
    // A271: the meat of an animal whose kill the server accepted (0x13), near its place
    if (salvage_.carcass(msg->item) && deposits_.takeFromPool(1, msg->item, sender.state.pos, salvage_.salvageReach)) {
      grant(sender, {0, msg->item, 0, goods ? cargo::kCaughtGoodsFill : -1, -1, 0, 0, 0});
      return;
    }
    if (salvage_.carcass(msg->item)) {  // fallback without a known kill (CarcassPerMinute, 0 = off)
      if (nowMs - sender.carcassMinuteMs >= 60000) {
        sender.carcassMinuteMs = nowMs;
        sender.carcassCount = 0;
      }
      if (sender.carcassCount < salvage_.carcassPerMinute) {
        ++sender.carcassCount;
        grant(sender, {0, msg->item, 0, goods ? cargo::kCaughtGoodsFill : -1, -1, 0, 0, 0});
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
  float spawnPos[3];
  if (!sender.hasState || !game_.spawn(msg->key, id, spawnPos) ||
      taken_.taken(msg->key, lastWallS_, restoreSeconds(id))) {
    ++refusedPickups_;
    return;
  }
  const std::array<int32_t, 3> at{wrapWorld(spawnPos[0]), static_cast<int32_t>(std::lround(spawnPos[1])),
                                  wrapWorld(spawnPos[2])};
  if (sumDistance(at.data(), sender.state.pos) > kReach) {
    ++refusedPickups_;
    return;
  }
  sender.taken[msg->key] = at;
  taken_.take(msg->key, lastWallS_);
  {  // own (A265): the others take it out of their cell at once (the original only with the next 0x19)
    TerrainCells one;
    one.keys.push_back(msg->key);
    const auto encoded = encode(one);
    for (auto& [conn, other] : sessions_)
      if (other.loggedIn && &other != &sender) t_.send(conn, encoded, Delivery::Reliable);
  }
  // the caught object: goods with the fill of FUN_0042d6b0 (cargo::addCaught), others full (-1)
  const CatalogItem* it = cat.find(id);
  grant(sender, {0, id, 0, it && it->refill == Refill::Goods ? cargo::kCaughtGoodsFill : -1, -1, 0, 0, 0});
}

void Server::logout(Session& session, int64_t wallSeconds) {
  if (!session.loggedIn) return;
  if (session.dockedWith) undockPair(session);
  endTow(session);
  if (session.chatChannels[4]) leaveRoom(session, session.chatChannels[4]);
  if (const uint16_t id = tradeRoomOf(session.station)) closeTradeRoom(id, session.station);  // A242
  invites_.erase(std::remove_if(invites_.begin(), invites_.end(),
                                [&](const Invite& invite) {
                                  return invite.from == session.station || invite.to == session.station;
                                }),
                 invites_.end());
  ownerGoneWeapons(session, lastNowMs_);
  // A281: leaving does not escape the hits taken - the unconfirmed ones are booked before the cargo is saved
  if (!session.pendingHits.empty()) bookHits(session, session.pendingHits.back().seq, lastNowMs_);
  session.loggedIn = false;
  if (session.station && session.station <= stations_.size()) stations_[session.station - 1u] = 0;
  if (session.station) sendToAll(encode(PlayerInfo{session.station, 0, 0, 0, {}}));
  mines_.detachOwner(session.station);  // the mines stay; a later occupant of the station must not own them
  outposts_.playerExit(session.station);
  freePolice(session, lastNowMs_);        // the boats attacking him return
  animals_.freeStation(session.station);  // own (A264): the animals attacking him are free again
  session.station = 0;
  session.player.inGame = false;
  session.player.lastExitTime = wallSeconds;
  session.player.salaryTime = session.salaryMs / 1000;
  try {
    players_.update(session.player);
    saveCargo(session);
  } catch (const db::Error&) {
    // the record stays "in game" until the next server start resets it (UpdateAllPlayersNotInAGame)
  }
}

}  // namespace sarac::server
