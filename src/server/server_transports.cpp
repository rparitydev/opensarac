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
bool Server::nearCity(const Session& session, int city) const {
  if (session.hasState) return nearCityAt(session.state.pos, city);
  const int home = session.player.city;
  return home >= 1 && home <= 4 ? city == home : city == 2 || city == 4;
}

// A307 (own): a SARAC leaving city sel appears at the exit of the gate the server chose in its 0x3F (the client's rule,
// World::exitGateChoices); without a choice (the client got no answer and drew a gate itself) at the exit of any gate
// of the city. Horizontal distance, JumpReachCm (the client raises the place above the ground: World::leaveGate).
bool Server::atCityExit(const Session& session, int sel, const int32_t pos[3], int32_t to[3]) const {
  const int cls = session.player.saracType;
  bool first = true, ok = false;
  auto near = [&](const int32_t at[3]) {
    if (first) std::copy(at, at + 3, to);
    first = false;
    if (std::abs(int64_t{wrapDelta(at[0], pos[0])}) + std::abs(int64_t{wrapDelta(at[2], pos[2])}) <= cfg_.jumpReachCm) {
      std::copy(at, at + 3, to);
      ok = true;
    }
  };
  if (session.exitSel == sel && session.exitInst >= 0) {
    near(session.exitAt);
    return ok;
  }
  for (const GameData::ExitGate& gate : game_.exitGates(cls, sel, {})) {
    const int32_t at[3] = {wrapWorld(gate.at.x), int32_t(std::lround(gate.at.y)), wrapWorld(gate.at.z)};
    near(at);
    if (ok) return true;
  }
  return ok || first;  // a city without gates: not checked
}

// A307 (own): the first report of a session lies at the exit of a gate of the city the session starts in (A305: the
// home city, without one Gabriel or Demeter) - the chosen one when the client asked (0x3D). Before 1.0.2 the server
// took it anywhere. Not in the combat games (the arena respawn) and without CheckStartPlace. **own addition** A307
bool Server::startPlaceOk(Session& session, const SubState& report, int32_t to[3]) const {
  if (!cfg_.checkStartPlace || cfg_.combat() || session.destroyed) return true;
  const int home = session.player.city;
  if (home >= 1 && home <= 4) return atCityExit(session, home, report.pos, to);
  int32_t other[3];
  if (atCityExit(session, 2, report.pos, to) || atCityExit(session, 4, report.pos, other)) return true;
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
bool Server::jumpAllowed(Session& session, const SubState& to) {
  if (!cfg_.checkJumps || cfg_.combat() || session.destroyed) return true;  // combat: the arena respawn (FUN_00532b90)
  if (session.jumpPaid) {
    const int64_t jumpCm = std::abs(int64_t{wrapDelta(session.jumpTo[0], to.pos[0])}) +
                           std::abs(int64_t{wrapDelta(session.jumpTo[1], to.pos[2])});
    if (jumpCm <= cfg_.jumpReachCm) {
      session.jumpPaid = false;
      return true;
    }
  }
  for (int c = 1; c <= CityEconomy::kCities; ++c)
    if (nearCityAt(session.state.pos, c) && nearCityAt(to.pos, c)) {
      int32_t at[3];
      if (atCityExit(session, c, to.pos, at)) {
        session.exitSel = 0;  // the chosen gate is used
        return true;
      }
    }
  for (int r = 0; r < refineries_.count(); ++r)
    if (centreDistance(r, session.state.pos) <= refRules_.visitReach &&
        centreDistance(r, to.pos) <= refRules_.visitReach)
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
void Server::onPurchase(Session& sender, const std::vector<uint8_t>& data) {
  const auto msg = decodePurchase(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed purchase");
  auto refuse = [&] {
    ++refusedPurchases_;
    sendCargo(sender);
  };
  Player player;
  if (cfg_.combat() || !sender.started || (!sender.hasState && (msg->city == 0 || msg->kind > 4)) ||
      !sender.shipKnown || !game_.playerOf(sender.player.saracType, sender.items, sender.ship, player))
    return refuse();
  // A279: the departments price with the client's table and missions (the city's 0x1F it got on entering)
  ScopedEconomy pricesOfClient(clientPrices(sender));
  ScopedMissions missionsOfClient(clientMissions(sender));
  player.credits = sender.player.account;
  player.points = std::max(sender.player.score, 0);
  player.capsule = (sender.state.flags & SubState::Capsule) != 0;
  const bool home = msg->city != 0 && msg->city == sender.player.city;
  if (msg->kind <= 4) {
    bool at = msg->city != 0 && nearCity(sender, msg->city);
    if (msg->city == 0 && msg->kind <= 3)  // refinery dry dock
      for (int r = 0; r < refineries_.count() && !at; ++r)
        at = centreDistance(r, sender.state.pos) <= refRules_.visitReach;
    if (!at) return refuse();
  }
  if (msg->kind <= 3) {
    DryDock dd(game_.catalog(), player);
    dd.setPlace(!home, msg->city);
    dd.selectSlot(msg->slot);
    if (dd.perform(msg->kind, msg->level) != 0) return refuse();
  } else if (msg->kind == 4) {
    // FrontEnd::shipyardHere: home city, or home and city both pirate cities
    if (!(home || (sender.player.city > 4 && msg->city > 4))) return refuse();
    ShipYard yard(game_.vfs(), game_.catalog(), player, game_.classes(), game_.ranks());
    yard.setPlace(!home);
    if (!yard.buyClass(msg->level)) return refuse();
  } else {
    const float groundY = game_.groundHeight(float(msg->x), float(msg->z));
    if (teleportHeightCheck(game_.seaLevel(), groundY, msg->level) != 0) return refuse();
    const TeleportLine tl =
        teleportLine(sender.state.pos[0], sender.state.pos[1], sender.state.pos[2], wrapWorld(float(msg->x)),
                     wrapWorld(float(msg->z)), int(groundY), msg->level, kWorldSize, kWorldSize);
    if (player.credits < tl.cost) return refuse();
    player.credits -= tl.cost;
    sender.jumpPaid = true;  // the next jump report may land there
    sender.jumpTo[0] = wrapWorld(float(msg->x));
    sender.jumpTo[1] = wrapWorld(float(msg->z));
  }
  sender.items = inv::itemsOf(player);
  sender.ship = inv::shipOf(player);
  sender.player.account = player.credits;
  sender.player.saracType = player.shipClass;
  ++purchases_;
  saveCargo(sender);
  savePlayerNow(sender.player.index);
}

// the original server: byte 3 <= 1, int32 amount, name 0x20 of the receiver. Online -> echo to the
// sender (FUN_004a49a0 kind 1, own station: account -= amount) and 0x25 kind 1 with the sender's name to the receiver
// (account += amount); offline -> MoneyTransactions row (type 1) by name, echo; unknown name -> 0x24 with the name
// (FUN_004efb10: text 607). The original takes any amount; own (A258): 0 < amount <= the server's account, not the own
// name, full game and started; the server books both accounts.
void Server::onMoneyTransfer(Session& sender, const std::vector<uint8_t>& data, int64_t wallSeconds) {
  const auto msg = decodeMoneyTransfer(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed transfer");
  if (cfg_.combat() || !sender.started || msg->result != 0 || msg->amount <= 0 || msg->amount > sender.player.account ||
      msg->name.empty() || msg->name == sender.player.name) {
    ++refusedTransfers_;
    return sendCargo(sender);
  }
  Session* to = nullptr;
  for (auto& [conn, candidate] : sessions_)
    if (candidate.loggedIn && candidate.player.name == msg->name && &candidate != &sender) to = &candidate;
  if (to) {
    sender.player.account -= msg->amount;
    to->player.account += msg->amount;
    saveCargo(sender);
    saveCargo(*to);
    t_.send(to->conn, encode(MoneyTransfer{1, msg->amount, sender.player.name.substr(0, 32)}), Delivery::Reliable);
  } else {
    std::optional<PlayerRecord> rec;
    store("read the player " + msg->name, Retry::NoRetry, [&] { rec = players_.find(msg->name, cfg_.gameMode); });
    if (!rec || rec->index == sender.player.index) {
      t_.send(sender.conn, encode(MoneyTransfer{2, msg->amount, msg->name}), Delivery::Reliable);
      return;
    }
    try {
      db::Transaction tr(db_);
      players_.addMoneyTransaction(MoneyTransaction{rec->index, 1, msg->amount, wallSeconds, sender.player.name});
      sender.player.account -= msg->amount;
      players_.updateCargo(sender.player.index, sender.player.account, sender.player.cargoSpace);
      tr.commit();
    } catch (const db::Error&) {
      ++refusedTransfers_;
      return sendCargo(sender);
    }
  }
  t_.send(sender.conn, encode(MoneyTransfer{0, msg->amount, msg->name}), Delivery::Reliable);
}

// ---- transport ships (as in the original server; A260) ----

// distance (|dx| + |dz|, wrapping) of pos from the straight way refinery -> centre of city `city`
int64_t Server::routeDistance(int refinery, int city, const int32_t pos[3]) const {
  const Refinery& rf = refineries_.refinery(refinery);
  int ax = 0, az = 0, aw = 0, ad = 0;
  const int32_t from[2] = {wrapWorld(float(rf.x)), wrapWorld(float(rf.z))};
  const double px = wrapDelta(from[0], pos[0]), pz = wrapDelta(from[1], pos[2]);
  if (!game_.cityArea(city, ax, az, aw, ad)) return std::abs(int64_t(px)) + std::abs(int64_t(pz));
  const double bx = wrapDelta(from[0], wrapWorld(float(ax + aw / 2))),
               bz = wrapDelta(from[1], wrapWorld(float(az + ad / 2)));
  const double l2 = bx * bx + bz * bz;
  const double along = l2 > 0 ? std::clamp((px * bx + pz * bz) / l2, 0.0, 1.0) : 0.0;
  return std::llround(std::abs(px - along * bx) + std::abs(pz - along * bz));
}

// own estimate of ONE_TRANSPORT until the orderer's client reports the way of its route (FUN_00552530)
int32_t Server::transportEstimateMs(int refinery, int city) const {
  const Refinery& rf = refineries_.refinery(refinery);
  int ax = 0, az = 0, aw = 0, ad = 0;
  if (!game_.cityArea(city, ax, az, aw, ad)) return transRules_.fixedMs;
  const int32_t ra[2] = {wrapWorld(float(rf.x)), wrapWorld(float(rf.z))};
  const double dx = wrapDelta(ra[0], wrapWorld(float(ax + aw / 2))), dz = wrapDelta(ra[1], wrapWorld(float(az + ad / 2)));
  return int32_t(transRules_.fixedMs + std::hypot(dx, dz) * 1000.0 / transRules_.speed);
}

net::TransportInfo Server::transportInfo(const ShipTransport& ship, TransportInfoKind kind, uint32_t receiver,
                                         int64_t wallSeconds) const {
  net::TransportInfo info;
  info.kind = kind;
  info.id = ship.id;
  info.refinery = uint8_t(ship.refinery);
  info.city = uint8_t(ship.city);
  // byte 9 of 0x6A / 0x69: 0x20 automatic, 0x40 to the owner, 0x80 a city's refinery
  info.flags =
      uint8_t((ship.automatic ? 0x20 : 0) | (!ship.cityOwned && ship.owner && ship.owner == receiver ? 0x40 : 0) |
              (ship.cityOwned ? 0x80 : 0));
  info.ageMs = uint32_t(std::clamp<int64_t>((wallSeconds - ship.start) * 1000, 0, int64_t{UINT32_MAX}));
  info.name = ship.name;
  return info;
}

void Server::sendTransportsToAll(const ShipTransport& ship, TransportInfoKind kind, int64_t wallSeconds) {
  for (auto& [conn, session] : sessions_)
    if (session.loggedIn && !session.closing)
      t_.send(session.conn, encode(transportInfo(ship, kind, session.player.index, wallSeconds)), Delivery::Reliable);
}

void Server::sendTransports(Session& session, int64_t wallSeconds) {
  if (cfg_.combat()) return;
  transportTick(wallSeconds);  // the original server: arrived ones are paid first
  for (const ShipTransport& ship : transports_.all())
    t_.send(session.conn, encode(transportInfo(ship, TransportInfoKind::Listed, session.player.index, wallSeconds)),
            Delivery::Reliable);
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
bool Server::startTransport(Session* asker, int refinery, int city, bool automatic, int64_t wallSeconds) {
  const RefineryOwner owner = refineries_.owner(refinery);
  const RefineryEconomy& stock = refineries_.stockOf(refinery);
  if (stock.goods.empty() || city < 1 || city > 4) return false;
  if (automatic && !owner.cityOwned) {
    if (owner.account < economy_.params.transportOwn ||
        !refineries_.changeAccount(refinery, -int64_t{economy_.params.transportOwn}))
      return false;
  } else if (!automatic) {
    if (!asker) return false;
    const int price = city == asker->player.city ? economy_.params.transportOwn : economy_.params.transportOther;
    if (asker->player.account < price) return false;
    asker->player.account -= price;
    saveCargo(*asker);
    sendCargo(*asker);
  }
  ShipTransport ship;
  ship.refinery = refinery;
  ship.city = city;
  ship.automatic = automatic;
  ship.cityOwned = owner.cityOwned;
  ship.owner = owner.cityOwned ? 0 : owner.player;
  ship.name = owner.name;
  ship.start = wallSeconds;
  ship.wayMs = transportEstimateMs(refinery, city);
  RefineryEconomy& st = refineries_.stock(refinery);
  ship.goods = st.goods;
  st.goods.clear();
  ship.asker = asker ? asker->station : 0;
  const ShipTransport& added = transports_.add(std::move(ship));
  saveTransportList();
  saveRefineryNow(refinery);
  sendTransportsToAll(added, TransportInfoKind::Started, wallSeconds);
  if (asker)
    t_.send(asker->conn,
            encode(transportInfo(added, TransportInfoKind::WayTimeWanted, asker->player.index, wallSeconds)),
            Delivery::Reliable);
  for (auto& [conn, session] : sessions_)  // the owner's stock display (empty now) and account
    if (session.loggedIn && !session.closing && !owner.cityOwned && owner.player &&
        session.player.index == owner.player) {
      sendStock(session, refinery);
      t_.send(session.conn, encode(refineryState(refinery, session.player.index, wallSeconds)), Delivery::Reliable);
    }
  sendSellInfo(refinery);
  return true;
}

// the original server after a change of the stock: automatic on and
// more than 0x53C9 units in stock
void Server::autoTransport(int refinery, Session* asker, int64_t wallSeconds) {
  if (cfg_.combat() || refinery < 0 || refinery >= refineries_.count()) return;
  const RefineryOwner& owner = refineries_.owner(refinery);
  if (!owner.autoTransport || (!owner.cityOwned && !owner.player) ||
      refineries_.stockOf(refinery).totalUnits() < transRules_.autoAmount)
    return;
  startTransport(asker, refinery, owner.city, true, wallSeconds);
}

// the original server: the city pays the owner (0x25 kind 4 online, a MoneyTransactions row offline); a
// city's refinery gets nothing. The goods count against the city's missions (0x74 when fulfilled).
void Server::transportArrived(uint16_t id, int64_t wallSeconds) {
  ShipTransport* found = transports_.find(id);
  if (!found) return;
  const ShipTransport ship = *found;
  transports_.remove(id);
  saveTransportList();
  ++transportsArrived_;
  const int64_t money = economy_.loaded() ? economy_.transportRevenue(ship.city, ship.goods) : 0;
  sendMissionEvents();
  if (money <= 0 || ship.cityOwned || !ship.owner) return;
  const int32_t amount = int32_t(std::min<int64_t>(money, INT32_MAX));
  transportRevenue_ += amount;
  for (auto& [conn, session] : sessions_)
    if (session.loggedIn && !session.closing && session.player.index == ship.owner) {
      session.player.account = int32_t(std::min<int64_t>(int64_t{session.player.account} + amount, INT32_MAX));
      saveCargo(session);
      t_.send(session.conn, encode(Money{0x25, 4, amount, 0, {}}), Delivery::Reliable);
      return;
    }
  store("transport revenue of player " + std::to_string(ship.owner), Retry::Booking,
        [this, record = MoneyTransaction{ship.owner, 4, amount, wallSeconds, {}}] {
          players_.addMoneyTransaction(record);
        });
}

// the original server (every 900 s and with 0x68): a ship whose way time is over arrives. OpenSARAC checks
// every tick (own, A260).
void Server::transportTick(int64_t wallSeconds) {
  if (cfg_.combat()) return;
  std::vector<uint16_t> done;
  for (const ShipTransport& ship : transports_.all())
    if ((wallSeconds - ship.start) * 1000 > ship.wayMs) done.push_back(ship.id);
  for (uint16_t id : done) transportArrived(id, wallSeconds);
}

// the original server at the damage limit (MaxTransportDamage): 0x6C to all,
// 0x78 with the cargo to the reporter (his client drops it), the ship gone. Own (A260): the containers can be caught
// near the reporter (wrecks_), the points of the destroyer from the server (FUN_004c3da0 events 0x15..0x17).
void Server::transportDestroyed(Session& destroyer, uint16_t id, int64_t wallSeconds) {
  ShipTransport* found = transports_.find(id);
  if (!found) return;
  const ShipTransport ship = *found;
  transports_.remove(id);
  saveTransportList();
  for (auto& [conn, other] : sessions_)
    if (other.loggedIn && !other.closing && &other != &destroyer)
      t_.send(other.conn, encode(transportInfo(ship, TransportInfoKind::Destroyed, other.player.index, wallSeconds)),
              Delivery::Reliable);
  net::TransportInfo drop =
      transportInfo(ship, TransportInfoKind::DestroyedByReceiver, destroyer.player.index, wallSeconds);
  drop.goods = ship.goods;
  t_.send(destroyer.conn, encode(drop), Delivery::Reliable);
  // FUN_00510aa0: one container per fillMax units of every goods entry (the client's damageTransport)
  int count = 0;
  for (const auto& [gid, units] : ship.goods)
    if (const CatalogItem* it = game_.catalog().find(gid); it && it->fillMax > 0) count += (units + it->fillMax - 1) / it->fillMax;
  if (count > 0) {
    Deposits::Pool wreck;
    std::copy(destroyer.state.pos, destroyer.state.pos + 3, wreck.pos.begin());
    wreck.item = transRules_.wreckItem;
    wreck.count = count;
    wreck.atS = wallSeconds;
    deposits_.addPool(wreck);  // A271: stored with the deposits
  }
  // FUN_004c3da0(target city): a transport of the own home city 0x15; else at war with it / expelled 0x16, else 0x17;
  // pirates (home > 4) 0x16
  if (!scores_.loaded()) return;
  const int home = destroyer.player.city;
  auto war = [&](int fromCity, int toCity) {
    return economy_.loaded() && fromCity >= 1 && fromCity <= CityEconomy::kCities && toCity >= 1 && toCity <= 6 &&
           economy_.city(fromCity).war[size_t(toCity - 1)];
  };
  const bool banned = ship.city >= 1 && ship.city <= 4 && ((destroyer.player.cityFlags >> (ship.city - 1)) & 1);
  int event = 0x17;
  if (home >= 1 && home <= 4) event = home == ship.city ? 0x15 : (war(home, ship.city) || banned ? 0x16 : 0x17);
  else if (home > 4) event = 0x16;
  else event = banned ? 0x16 : 0x17;
  addScore(destroyer, event, 0, false);
}

void Server::onTransportReport(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs, int64_t wallSeconds) {
  const auto msg = decodeTransportReport(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed transport report");
  bool ok = !cfg_.combat() && sender.started && sender.hasState;
  // every kind but Call and ListAll names a ship in flight
  const bool namesShip = msg->kind != TransportReportKind::Call && msg->kind != TransportReportKind::ListAll;
  ShipTransport* ship = namesShip ? transports_.find(msg->id) : nullptr;
  if (ok && namesShip) ok = ship != nullptr;
  if (!ok) {
    ++refusedTransports_;
    return;
  }
  switch (msg->kind) {
    case TransportReportKind::Call: {  // the original server: GetRefinery <= 0x45, GetCity <= 4
      // own (A260): the owner at his refinery (the hub of the docked refinery), a player's refinery, not at war with
      // the target city (the client's FUN_00552c10: FUN_004c3760)
      const int refinery = msg->refinery, city = msg->city;
      const bool war = economy_.loaded() && sender.player.city >= 1 && sender.player.city <= 6 && city >= 1 &&
                       city <= 4 && economy_.city(sender.player.city).war[size_t(city - 1)];
      // and the effective level FUN_00516ce0(1) > 0 (Transport_CanCall FUN_00552c10)
      ok = refinery < refineries_.count() && city >= 1 && city <= 4 && !refineries_.owner(refinery).cityOwned &&
           refineries_.owner(refinery).player == sender.player.index &&
           centreDistance(refinery, sender.state.pos) <= refRules_.visitReach &&
           refineries_.refinery(refinery).activeLevel(wallSeconds) > 0 && !war &&
           startTransport(&sender, refinery, city, false, wallSeconds);
      break;
    }
    case TransportReportKind::WayTime:  // the original server: = the client's value; own: once, from the asker, clamped
      ok = ship->asker == sender.station && !ship->wayReported && msg->value > 0;
      if (ok) {
        const int32_t est = transportEstimateMs(ship->refinery, ship->city);
        ship->wayMs = std::clamp<int32_t>(msg->value, int32_t(int64_t{est} * transRules_.wayMinPercent / 100),
                                          int32_t(int64_t{est} * transRules_.wayMaxPercent / 100));
        ship->wayReported = true;
        transports_.changed();
        saveTransportList();
      }
      break;
    case TransportReportKind::Hit:
    case TransportReportKind::Mine: {  // the original server (GetDamage <= 0x2D, the mine once per ship)
      // own (A260): the reporter near the route; a hit needs an own launch not long ago (HitsPerShot per launch);
      // a mine is one of the server's, near the reporter - the server sets it off and takes its damage
      ok = routeDistance(ship->refinery, ship->city, sender.state.pos) <= transRules_.reach;
      int damage = 0;
      if (ok && msg->kind == TransportReportKind::Hit) {
        if (sender.transportShotMs != sender.lastShotMs) {
          sender.transportShotMs = sender.lastShotMs;
          sender.transportHits = 0;
        }
        ok = msg->value > 0 && msg->value <= transRules_.maxHit &&
             nowMs - sender.lastShotMs <= int64_t{refRules_.hitAfterShotSeconds} * 1000 &&
             ++sender.transportHits <= refRules_.hitsPerShot;
        damage = msg->value;
      } else if (ok) {
        const MineField::Entry* mine = nullptr;
        for (const MineField::Entry& entry : mines_.mines())
          if (entry.id == msg->mine) mine = &entry;
        ok = mine != nullptr;
        if (ok) {
          // |dx| + |dz| like the route: the ship flies high above a mine on the ground
          ok = std::abs(int64_t{wrapDelta(wrapWorld(mine->m.pos.x), sender.state.pos[0])}) +
                       std::abs(int64_t{wrapDelta(wrapWorld(mine->m.pos.z), sender.state.pos[2])}) <=
                   transRules_.reach &&
               mines_.fuse(msg->mine);
          damage = std::min(mine ? mine->m.damage : 0, transRules_.maxMineDamage);
        }
      }
      if (!ok) break;
      if (ship->damage + damage < refRules_.maxTransportDamage) {
        ship->damage += damage;
        transports_.changed();
        if (wallSeconds - ship->notice > transRules_.noticeSeconds) {  // 0x9F to all, at most every 110 s
          ship->notice = wallSeconds;
          sendTransportsToAll(*ship, TransportInfoKind::Attacked, wallSeconds);
        }
        saveTransportList();
      } else {
        transportDestroyed(sender, msg->id, wallSeconds);
      }
      break;
    }
    case TransportReportKind::Arrived:  // the original server; own: only the owner's client, not before its time
      ok = !ship->cityOwned && ship->owner == sender.player.index &&
           (wallSeconds - ship->start + transRules_.arrivalSlackSeconds) * 1000 >= ship->wayMs;
      if (ok) transportArrived(msg->id, wallSeconds);
      break;
    case TransportReportKind::ListAll:  // 0x68
      sendTransports(sender, wallSeconds);
      break;
  }
  if (!ok) ++refusedTransports_;
}

// ---- A261: torpedo towers, tower kills, refinery names, upgrade prices, refinery bonus ----

// FUN_00517690 (Refinery_SeaTick, the client of the target decides in the original) for the server: an owned refinery
// of somebody else; its attackers always; else by the owner's city (ownerCity) 1..4: not his home, no beacon of it,
// at war with it or banned from it; no city / a pirate city -> only players without a main city (home > 4)
bool Server::towerHostile(int refinery, const Session& target, int64_t nowMs) const {
  const int st = refineries_.stateFor(refinery, target.player.index);
  if (st == 0 || st == 1) return false;  // free (the server refuses: no owner) / his own
  if (auto it = target.attacked.find(refinery);
      it != target.attacked.end() && nowMs - it->second <= int64_t{refRules_.aggressorSeconds} * 1000)
    return true;  //
  const RefineryOwner& owner = refineries_.owner(refinery);
  const int ownerCity = owner.city, home = target.player.city;
  if (ownerCity >= 1 && ownerCity <= 4) {
    if (home == ownerCity) return false;
    Player player = game_.emptyPlayer(target.player.saracType);  // Player_CarriesBeaconOf FUN_004bfc60
    if (inv::apply(player, game_.catalog(), target.items) &&
        (cargo::beaconCityMask(player, game_.catalog()) >> (ownerCity - 1) & 1))
      return false;
    if (home >= 1 && home <= 6 && economy_.loaded() && economy_.city(home).war[size_t(ownerCity - 1)])
      return true;  // Player_AtWarWith
    return (target.player.cityFlags >> (ownerCity - 1) & 1) != 0;  // Player_IsBanned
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
    const RefineryOwner& owner = refineries_.owner(r);
    if (!owner.player && !owner.cityOwned) continue;  // neither a player nor the city owns it -> no tower shots
    const Refinery& rf = refineries_.refinery(r);
    for (int k = 0; k < int(rf.places.size()); ++k) {
      const RefineryPlace& place = rf.places[size_t(k)];
      if (!place.torpedo || !place.level || place.ammo <= 0) continue;
      const uint64_t key = uint64_t(r) << 8 | uint64_t(k);
      if (auto it = towerLastShot_.find(key); it != towerLastShot_.end() && nowMs - it->second < gap) continue;
      Session* best = nullptr;
      int64_t bestD = 0;
      for (auto& [conn, candidate] : sessions_) {
        if (!candidate.loggedIn || candidate.closing || !candidate.started || !candidate.hasState ||
            candidate.destroyed || nowMs - candidate.lastAcceptMs > int64_t{refRules_.towerReportSeconds} * 1000 ||
            (candidate.state.flags & SubState::Capsule) ||
            centreDistance(r, candidate.state.pos) > refRules_.towerReach || !towerHostile(r, candidate, nowMs))
          continue;
        const int64_t distance = placeDistance(r, k, candidate.state.pos);  // FUN_00517840: the nearest tower / target
        if (!best || distance < bestD) {
          best = &candidate;
          bestD = distance;
        }
      }
      if (!best) continue;
      bool last = false;
      const int up = place.upgrades;
      if (!refineries_.fireTower(r, k, &last)) continue;
      towerLastShot_[key] = nowMs;
      ++towerShotsFired_;
      sarac::server::TowerShot sim = sarac::server::towerShot(r, k, up, nowMs, towerTolerance());
      {
        torpedo_sim::Flight flight;
        game_.towerLaunch(r, k, up, Vec3{}, flight, sim.damage);  // the damage of the shot (30 / 45)
      }
      best->towerShots.push_back({r, nowMs, sim.damage});
      if (cfg_.checkTowerHits) best->towerSims.push_back(sim);
      std::erase_if(best->towerShots, [&](const Session::TowerShot& shot) {
        return nowMs - shot.ms > int64_t{refRules_.towerKillSeconds} * 1000;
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
void Server::onTowerKill(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs) {
  auto msg = decodeTowerKill(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed tower kill");
  const int refinery = msg->refinery;
  const int64_t window = int64_t{refRules_.towerKillSeconds} * 1000;
  bool ok = !cfg_.combat() && refinery < refineries_.count() && sender.destroyedCause == CauseDowned2 &&
            nowMs - sender.destroyedMs <= window && sender.towerKillMs < sender.destroyedMs;
  ok = ok && std::any_of(sender.towerShots.begin(), sender.towerShots.end(), [&](const Session::TowerShot& shot) {
         return shot.refinery == refinery && nowMs - shot.ms <= window;
       });
  const RefineryOwner owner = ok ? refineries_.owner(refinery) : RefineryOwner{};
  ok = ok && owner.player && !owner.cityOwned && owner.player != sender.player.index;  // != 0 (a player's refinery)
  if (!ok) {
    ++refusedTowerKills_;
    return;
  }
  sender.towerKillMs = nowMs;
  ++towerKills_;
  const int vrank = sender.player.rank;
  for (auto& [conn, ownerSession] : sessions_)
    if (ownerSession.loggedIn && !ownerSession.closing && ownerSession.player.index == owner.player) {
      addScore(ownerSession, 0, vrank, false);
      ++ownerSession.player.kills;  // owner
      savePlayerNow(ownerSession.player.index);
      t_.send(ownerSession.conn, encode(TowerKill{uint8_t(refinery), sender.station}), Delivery::Reliable);
      return;
    }
  if (scores_.loaded()) {
    const uint32_t ownerIndex = owner.player;
    const int score = scores_.scoreByAction(0, vrank);
    store("tower kill score of player " + std::to_string(ownerIndex), Retry::Booking,
          [this, ownerIndex, score] { players_.addKillsScore(ownerIndex, score); });
  }
}

// the original server: only the owner's station; a name another refinery has (strcasecmp) -> 0xA3 byte 3 = 1, not
// the owner -> 2; else stored, 0x7C to all around and 0xA3 0 to him. Own (A261): the name is checked like a player
// name (printable, not empty, <= 31 bytes; the original copies 32 bytes unchecked).
void Server::onRefineryName(Session& sender, const std::vector<uint8_t>& data, int64_t wallSeconds) {
  auto msg = decodeRefineryName(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed refinery name");
  const int refinery = msg->refinery;
  auto answer = [&](uint8_t result) {
    t_.send(sender.conn, encode(RefineryName{msg->refinery, result, msg->name}), Delivery::Reliable);
  };
  std::string name = msg->name;
  while (!name.empty() && (name.front() == ' ' || name.front() == '\t')) name.erase(name.begin());
  bool printable = !name.empty() && name.size() <= 31 && msg->result == 0;
  for (char character : name) printable = printable && static_cast<unsigned char>(character) >= 0x20;
  if (cfg_.combat() || refinery >= refineries_.count() || refineries_.stateFor(refinery, sender.player.index) != 1) {
    ++refusedNames_;
    return answer(2);
  }
  if (!printable || refineries_.nameUsed(refinery, name)) {
    ++refusedNames_;
    return answer(1);
  }
  refineries_.setRefName(refinery, name);
  answer(0);
  refineryChanged(refinery, wallSeconds);  // the new name to everybody (RefineryState.refName), the original server
}

// the original server: six 24-bit prices stored at, 0x83 to the visitors. Own (A261): only the
// owner of the refinery (the original takes them from any station) and only when it has built level 5 (the price rows
// 670..696 of the factory show on the own refinery from level 5, FUN_004f8b60).
void Server::onRefineryUpgradePrices(Session& sender, const std::vector<uint8_t>& data) {
  auto msg = decodeRefineryUpgradePrices(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed upgrade prices");
  const int refinery = msg->refinery;
  if (cfg_.combat() || refinery >= refineries_.count() || refineries_.stateFor(refinery, sender.player.index) != 1 ||
      refineries_.refinery(refinery).level() < 5) {
    ++refusedUpgradePrices_;
    return;
  }
  std::array<int, 6> prices{};
  for (int i = 0; i < 6; ++i) prices[size_t(i)] = msg->prices[size_t(i)];
  refineries_.setUpgradePrices(refinery, prices);
  saveRefineryNow(refinery);
  t_.send(sender.conn, encode(*msg), Delivery::Reliable);  // own: the stored prices back to the owner
  sendUpgradePrices(refinery);
}

void Server::sendUpgradePrices(int refinery) {
  RefineryUpgradePrices msg;
  msg.refinery = uint8_t(refinery);
  for (int i = 0; i < 6; ++i)
    msg.prices[size_t(i)] = std::clamp(refineries_.owner(refinery).upgradePrices[size_t(i)], 0, kMaxUpgradePrice);
  const auto bytes = encode(msg);
  for (auto& [conn, session] : sessions_)
    if (session.loggedIn && !session.closing && session.visiting == refinery)
      t_.send(session.conn, bytes, Delivery::Reliable);
}

// the original server (when a day has passed since the last one, CITIES): `days` whole days; per city c of
// the four the bonus round(days * RefineryBonus * 100 * refineries_c / sum), refineries_c = CITY (refineries of its
// players); stored for the absent players (in the ring of past bonuses, paid at their next login) and paid to every
// online player of c (to the account, message 0x25 kind 3). The clock advances by whole days.
void Server::refineryBonusTick(int64_t wallSeconds, bool force) {
  if (cfg_.combat() || bonus_.empty() || !economy_.loaded()) return;
  const int64_t day = std::max(economy_.params.bonusSeconds, 1);
  int64_t last = 0;
  for (const RefineryBonusRow& row : bonus_) last = std::max(last, row.time);
  int64_t days = (wallSeconds - last) / day;
  if (force) days = std::max<int64_t>(days, 1);
  if (days <= 0) return;
  const int64_t now = force ? std::max(wallSeconds, last + 1) : last + days * day;
  std::array<int64_t, 5> bonus{};
  int sum = 0;
  for (int c = 1; c <= 4; ++c) sum += refineries_.cityCount(c);
  std::vector<RefineryBonusRow> rows;
  for (int c = 1; c <= 4; ++c) {
    if (sum > 0)
      bonus[size_t(c)] =
          std::llround(double(days) * economy_.params.refineryBonus * 100.0 * refineries_.cityCount(c) / sum);
    rows.push_back({now, c, bonus[size_t(c)]});
  }
  const int64_t keep = int64_t{economy_.params.bonusKeepDays} * day;
  bonus_.insert(bonus_.end(), rows.begin(), rows.end());
  std::erase_if(bonus_, [&](const RefineryBonusRow& row) { return row.time < now - keep; });
  store("refinery bonus", Retry::Booking, [this, rows, before = now - keep] { addRefineryBonus(db_, rows, before); });
  if (sum <= 0) return;  // local_204 == 0: nobody is paid
  for (auto& [conn, session] : sessions_) {
    const int city = session.player.city;
    if (!session.loggedIn || session.closing || city < 1 || city > 4 || bonus[size_t(city)] <= 0) continue;
    const int32_t amount = int32_t(std::min<int64_t>(bonus[size_t(city)], INT32_MAX));
    session.player.account = int32_t(std::min<int64_t>(int64_t{session.player.account} + amount, INT32_MAX));
    bonusPaid_ += amount;
    saveCargo(session);
    t_.send(session.conn, encode(Money{0x25, 3, amount, 0, {}}), Delivery::Reliable);
  }
}

// the original server at the start information: the bonus of the player's city of the calculations since his
// last exit, only if that is 1..179 days ago (uVar4 - 1 < 0xB3); the server books it (the original client).
void Server::sendLoginBonus(Session& session, int64_t wallSeconds) {
  if (cfg_.combat() || session.player.lastExitTime <= 0 || session.player.city < 1 || session.player.city > 4) return;
  const int64_t day = std::max(economy_.params.bonusSeconds, 1);
  const int64_t days = (wallSeconds - session.player.lastExitTime) / day;
  if (days < 1 || days >= economy_.params.bonusKeepDays) return;
  int64_t sum = 0;
  for (const RefineryBonusRow& row : bonus_)
    if (row.city == session.player.city && row.time > session.player.lastExitTime) sum += row.amount;
  if (sum <= 0) return;
  const int32_t amount = int32_t(std::min<int64_t>(sum, INT32_MAX));
  session.player.account = int32_t(std::min<int64_t>(int64_t{session.player.account} + amount, INT32_MAX));
  bonusPaid_ += amount;
  saveCargo(session);
  t_.send(session.conn, encode(Money{0x25, 3, amount, 0, {}}), Delivery::Reliable);
}

// ---- A262: outposts ----

}  // namespace sarac::server
