// The server: jumps, purchases, money transfers, transport ships, towers, refinery names and bonus.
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

// Before the first position report of a session the client is still in the city it starts in (FrontEnd: the home city
// 1..4, without one Gabriel or Demeter) and has nothing to report: it trades, buys and asks for a free gate there.
// **own addition** A305
bool Server::nearCity(const Session& s, int city) const {
  if (s.hasState) return nearCityAt(s.state.pos, city);
  const int home = s.player.city;
  return home >= 1 && home <= 4 ? city == home : city == 2 || city == 4;
}

// A307 (own): a SARAC leaving city sel appears at the exit of the gate the server chose in its 0x3F (the client's rule,
// World::exitGateChoices); without a choice (the client got no answer and drew a gate itself) at the exit of any gate
// of the city. Horizontal distance, JumpReachCm (the client raises the place above the ground: World::leaveGate).
bool Server::atCityExit(const Session& s, int sel, const int32_t pos[3], int32_t to[3]) const {
  const int cls = s.player.saracType;
  bool first = true, ok = false;
  auto near = [&](const int32_t at[3]) {
    if (first) std::copy(at, at + 3, to);
    first = false;
    if (std::abs(int64_t{wrapDelta(at[0], pos[0])}) + std::abs(int64_t{wrapDelta(at[2], pos[2])}) <= cfg_.jumpReachCm) {
      std::copy(at, at + 3, to);
      ok = true;
    }
  };
  if (s.exitSel == sel && s.exitInst >= 0) {
    near(s.exitAt);
    return ok;
  }
  for (const GameData::ExitGate& g : game_.exitGates(cls, sel, {})) {
    const int32_t at[3] = {wrapWorld(g.at.x), int32_t(std::lround(g.at.y)), wrapWorld(g.at.z)};
    near(at);
    if (ok) return true;
  }
  return ok || first;  // a city without gates: not checked
}

// A307 (own): the first report of a session lies at the exit of a gate of the city the session starts in (A305: the
// home city, without one Gabriel or Demeter) - the chosen one when the client asked (0x3D). Before 1.0.2 the server
// took it anywhere. Not in the combat games (the arena respawn) and without CheckStartPlace. **own addition** A307
bool Server::startPlaceOk(Session& s, const SubState& m, int32_t to[3]) const {
  if (!cfg_.checkStartPlace || cfg_.combat() || s.destroyed) return true;
  const int home = s.player.city;
  if (home >= 1 && home <= 4) return atCityExit(s, home, m.pos, to);
  int32_t other[3];
  if (atCityExit(s, 2, m.pos, to) || atCityExit(s, 4, m.pos, other)) return true;
  return false;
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
    if (nearCityAt(s.state.pos, c) && nearCityAt(to.pos, c)) {
      int32_t at[3];
      if (atCityExit(s, c, to.pos, at)) {
        s.exitSel = 0;  // the chosen gate is used
        return true;
      }
    }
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
  savePlayerNow(s.player.index);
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
    store("read the player " + m->name, Retry::NoRetry, [&] { rec = players_.find(m->name, cfg_.gameMode); });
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
  saveRefineryNow(r);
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
  store("transport revenue of player " + std::to_string(t.owner), Retry::Booking,
        [this, record = MoneyTransaction{t.owner, 4, amount, wallSeconds, {}}] { players_.addMoneyTransaction(record); });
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
    if (!o.player && !o.cityOwned) continue;  // neither a player nor the city owns it -> no tower shots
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
      savePlayerNow(w.player.index);
      t_.send(w.conn, encode(TowerKill{uint8_t(r), s.station}), Delivery::Reliable);
      return;
    }
  if (scores_.loaded()) {
    const uint32_t owner = o.player;
    const int score = scores_.scoreByAction(0, vrank);
    store("tower kill score of player " + std::to_string(owner), Retry::Booking,
          [this, owner, score] { players_.addKillsScore(owner, score); });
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
  saveRefineryNow(r);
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
// players); stored for the absent players (in the ring of past bonuses, paid at their next login) and paid to every
// online player of c (to the account, message 0x25 kind 3). The clock advances by whole days.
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
  store("refinery bonus", Retry::Booking, [this, rows, before = now - keep] { addRefineryBonus(db_, rows, before); });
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

}  // namespace sarac::server
