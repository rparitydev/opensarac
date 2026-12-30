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
  store("lost objects", Retry::NoRetry, [this] {  // not saved: the counter stays behind, saved again later
    saveDeposits(db_, deposits_);
    depositsSaved_ = deposits_.changes();
  });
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

}  // namespace sarac::server
