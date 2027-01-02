// The server: refineries: state, damage, accounts, repairs, mail, stock, goods, licences, cameras.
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

int64_t Server::placeDistance(int refinery, int place, const int32_t pos[3]) const {
  const RefineryPlace& placeState = refineries_.refinery(refinery).places[size_t(place)];
  return std::abs(int64_t{wrapDelta(wrapWorld(float(placeState.x)), pos[0])}) +
         std::abs(int64_t{wrapDelta(wrapWorld(float(placeState.z)), pos[2])});
}

RefineryState Server::refineryState(int refinery, uint32_t player, int64_t wallSeconds) const {
  // the original server: per receiver (byte 4 bit 7 = his), owner city, units, owner name
  RefineryState state;
  state.refinery = uint8_t(refinery);
  state.owner = uint8_t(refineries_.stateFor(refinery, player));
  const RefineryOwner& owner = refineries_.owner(refinery);
  state.city = uint8_t(std::clamp(owner.city, 0, 6));
  state.name = owner.cityOwned ? std::string() : owner.name.substr(0, 32);
  state.refName = owner.refName.substr(0, 32);  // the original server
  if (state.owner == 1) {  // only the owner sees the account and the automatic transport
    state.account = int32_t(std::clamp<int64_t>(owner.account, 0, 0x7FFFFFFF));
    state.autoTransport = owner.autoTransport ? 1 : 0;
  }
  for (const RefineryPlace& placeState : refineries_.refinery(refinery).places) {
    RefineryState::Place placeMsg;
    placeMsg.level = uint8_t(std::clamp(placeState.level, 0, 5));
    placeMsg.damage = uint32_t(std::max(placeState.damage, 0));
    placeMsg.ageS =
        placeState.level ? uint32_t(std::clamp<int64_t>(wallSeconds - placeState.placedS, 0, 0x7FFFFFFF)) : 0;
    state.places.push_back(placeMsg);
  }
  return state;
}

void Server::sendRefineries(Session& session, int64_t wallSeconds) {
  for (int r = 0; r < refineries_.count(); ++r) {
    t_.send(session.conn, encode(refineryState(r, session.player.index, wallSeconds)), Delivery::Reliable);
    // the original server: 0x48 (regulators, stock) per own refinery, then 0x49
    if (!refineries_.owner(r).cityOwned && refineries_.owner(r).player == session.player.index) {
      sendStock(session, r);
      RefineryUpgradePrices up;  // the own prices for the factory rows
      up.refinery = uint8_t(r);
      for (int i = 0; i < 6; ++i) up.prices[size_t(i)] = std::clamp(refineries_.owner(r).upgradePrices[size_t(i)], 0, kMaxUpgradePrice);
      t_.send(session.conn, encode(up), Delivery::Reliable);
    }
  }
}

void Server::refineryChanged(int refinery, int64_t wallSeconds) {
  saveRefineryNow(refinery);
  // 0x51 / 0x54 to all (the original server); the owner bit is per receiver
  for (auto& [conn, session] : sessions_)
    if (session.loggedIn && !session.closing)
      t_.send(session.conn, encode(refineryState(refinery, session.player.index, wallSeconds)), Delivery::Reliable);
  sendSellInfo(refinery);  // after account / owner changes, like the original server
}

void Server::onRefineryBox(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs, int64_t wallSeconds) {
  auto msg = decodeRefineryBox(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed refinery box");
  // refusal 0x50 / 0x52 to the sender: its client drops the unit into the sea
  auto refuse = [&] {
    ++refusedRefinery_;
    RefineryBox answer = *msg;
    answer.refused = true;
    t_.send(sender.conn, encode(answer), Delivery::Reliable);
  };
  const int refinery = msg->refinery, place = msg->place, level = msg->level;
  // FULL_GAME handlers only (no refineries in the combat games); GetNumber / GetPlatformNumber in range
  if (cfg_.combat() || !sender.started || !sender.hasState || msg->refused || refinery >= refineries_.count() ||
      place >= int(refineries_.refinery(refinery).places.size()))
    return refuse();
  const bool tower = refineries_.refinery(refinery).places[size_t(place)].torpedo;
  // A251: launched only when stopped (placeRefineryBox / placeTorpedoTower `stopped`, text 140)
  if (msg->stage == 0 &&
      std::hypot(double(sender.state.vel[0]), double(sender.state.vel[2])) > refRules_.boxStoppedSpeed)
    return refuse();
  const int64_t flightMs = int64_t{refRules_.boxFlightSeconds} * 1000;
  std::erase_if(sender.boxFlights, [&](const Session::BoxFlight& flight) { return nowMs - flight.ms > flightMs; });
  if (tower) {
    // 0x55 (refused 0x56: a foreign owner, a tower on the platform); own (A254): the
    // client's rules (placeTorpedoTower: own refinery), the platform within reach, the tower device in the server's
    // inventory. 0x57: platform still free, the damage from the server's device
    if (msg->stage == 0) {
      if (refineries_.checkTower(refinery, place, sender.player.index) != 0 ||
          placeDistance(refinery, place, sender.state.pos) > refRules_.boxReach)
        return refuse();
      auto it = std::find_if(sender.items.begin(), sender.items.end(), [&](const inv::Item& item) {
        const CatalogItem* catalogItem = game_.catalog().find(item.id);
        return catalogItem && catalogItem->keyword == "WEAPON_TORPEDO_TOWER";
      });
      if (it == sender.items.end()) return refuse();
      // useTorpedoTower: ( / 10000) * 150 / 150
      sender.boxFlights.push_back({refinery, place, 0, it->damage / 10000, nowMs});
      sender.items.erase(it);
      saveCargo(sender);
      return;
    }
    auto flight =
        std::find_if(sender.boxFlights.begin(), sender.boxFlights.end(), [&](const Session::BoxFlight& entry) {
          return entry.refinery == refinery && entry.place == place && entry.level == 0;
        });
    if (flight == sender.boxFlights.end()) return refuse();
    const int pts = flight->damage;
    sender.boxFlights.erase(flight);
    if (!refineries_.setTower(refinery, place, pts, sender.player.index)) return refuse();
    refineryChanged(refinery, wallSeconds);
    return;
  }
  if (msg->stage == 0) {
    // 0x4F: the client's rules (FUN_00511590 / the original server: foreign owner, level present, place used,
    // level 1 first), own (A251): the place within the beam's reach, the unit in the server's inventory
    if (refineries_.check(refinery, place, level, sender.player.index) != 0 ||
        placeDistance(refinery, place, sender.state.pos) > refRules_.boxReach)
      return refuse();
    const std::string key = "REFINERY_BOX_" + std::to_string(level);
    auto it = std::find_if(sender.items.begin(), sender.items.end(), [&](const inv::Item& item) {
      const CatalogItem* catalogItem = game_.catalog().find(item.id);
      return catalogItem && catalogItem->keyword == key;
    });
    if (it == sender.items.end()) return refuse();
    sender.boxFlights.push_back({refinery, place, level, it->damage, nowMs});
    sender.items.erase(it);
    saveCargo(sender);
    return;
  }
  // 0x51: only a unit this player launched to this place
  auto flight = std::find_if(sender.boxFlights.begin(), sender.boxFlights.end(), [&](const Session::BoxFlight& entry) {
    return entry.refinery == refinery && entry.place == place && entry.level == level;
  });
  if (flight == sender.boxFlights.end()) return refuse();
  const int damage = flight->damage;
  sender.boxFlights.erase(flight);
  const RefineryOwner who{sender.player.index, sender.player.name, sender.player.city, false};
  bool claimed = false;
  if (refineries_.setBox(refinery, place, level, damage, who, wallSeconds, &claimed) != 0) return refuse();
  if (claimed) {  // the original server, Player += 1, CITY += 1 and the war by supremacy
    sender.player.refineryCount = refineries_.ownedBy(sender.player.index);
    players_.update(sender.player);
    supremacy(who.city, refineries_.activeCount(), true);
  }
  refineryChanged(refinery, wallSeconds);
  // A276: FUN_004a6870 at the sender of 0x51 (confirmation, bit 7 of byte 0x0B): event 0xB, index = level - 1
  addScore(sender, 0xB, level - 1, false);
  ++refineryScores_;
}

void Server::onRefineryDamage(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs, int64_t wallSeconds) {
  auto msg = decodeRefineryDamage(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed refinery damage");
  const int refinery = msg->refinery, place = msg->place;
  // the original server: damage <= 130, a unit on the place; own (A251): a launch of the shooter not long ago,
  // at most one hit per unit place and launch, the place within the shooter's sight
  bool ok = !cfg_.combat() && sender.started && sender.hasState && msg->damage <= refRules_.maxHitDamage &&
            refinery < refineries_.count() && place < int(refineries_.refinery(refinery).places.size());
  if (ok) {
    const RefineryPlace& placeState = refineries_.refinery(refinery).places[size_t(place)];
    ok = placeState.level > 0 && nowMs - sender.lastShotMs <= int64_t{refRules_.hitAfterShotSeconds} * 1000 &&
         placeDistance(refinery, place, sender.state.pos) <= refRules_.hitReach;
  }
  if (ok && sender.hitShotMs != sender.lastShotMs) {
    sender.hitShotMs = sender.lastShotMs;
    sender.hitsOnShot = 0;
  }
  if (!ok || ++sender.hitsOnShot > refRules_.hitsPerShot) {
    ++refusedRefinery_;
    return;
  }
  sender.attacked[refinery] = nowMs;  // refinery (FUN_005128b0): its towers shoot at the attacker
  applyRefineryDamage(refinery, place, msg->damage, nowMs, wallSeconds, &sender);
}

void Server::applyRefineryDamage(int refinery, int place, int damage, int64_t nowMs, int64_t wallSeconds,
                                 Session* shooter) {
  const RefineryPlace& hit = refineries_.refinery(refinery).places[size_t(place)];
  const int maxPoints = hit.torpedo ? refRules_.maxTowerDamage : refRules_.maxBoxDamage[size_t(hit.level - 1)];
  // A276: the units and the owner before the hit, for the destroyer's points (FUN_004a6ab0 reads its own
  // copy of the refinery before it removes the unit). Towers are not units (0x5A, no points); mine hits (shooter null,
  // 0x54 bit 0x40) give none.
  const bool unit = !hit.torpedo;
  const int hitLevel = hit.level;
  std::vector<int> levels;
  if (unit && hitLevel == 1)
    for (const RefineryPlace& placeState : refineries_.refinery(refinery).places)
      if (!placeState.torpedo && placeState.level > 0) levels.push_back(placeState.level);
  if (unit && hitLevel > 1) levels.push_back(hitLevel);
  const RefineryOwner owner0 = refineries_.owner(refinery);
  RefineryOwner lost;
  const int res = refineries_.addDamage(refinery, place, damage, maxPoints, &lost);
  if (res == 2 && unit && shooter && scores_.loaded()) {
    const int home = shooter->player.city;
    const bool own = !owner0.cityOwned && owner0.player && owner0.player == shooter->player.index;
    const int ownerCity = !owner0.player && !owner0.cityOwned ? -1 : own ? home : owner0.city;
    const bool war = cityWar(ownerCity, home);
    const bool banned = ownerCity >= 1 && ownerCity <= 4 && ((shooter->player.cityFlags >> (ownerCity - 1)) & 1);
    const int ev = sarac::refineryBoxPoints(ownerCity, home, {.atWar = war, .banned = banned});
    const bool expel = ownerCity >= 0 && sarac::refineryLossExpels(owner0.cityOwned, own, ownerCity, home);
    if (ev >= 0)
      for (size_t i = 0; i < levels.size(); ++i) {
        addScore(*shooter, ev, levels[i] - 1, expel && i + 1 == levels.size());  // FUN_004bfd10 after the points
        ++refineryScores_;
      }
  }
  refineryAlarm(refinery, nowMs);
  if (lost.player) {  // the owner's counter (Player -= 1) and the refinery account goes to him
    bool online = false;
    for (auto& [conn, session] : sessions_)
      if (session.loggedIn && session.player.index == lost.player) {
        // online the original leaves it to his client (FUN_005148d0: Player +=); OpenSARAC books it on the
        // server as well (the client's next cargo report carries the same credits, A253)
        online = true;
        session.player.refineryCount = refineries_.ownedBy(session.player.index);
        session.player.account += int(std::min<int64_t>(lost.account, 0x7FFFFFFF));
        players_.update(session.player);
        saveCargo(session);
      }
    if (!online && lost.account > 0) {
      const uint32_t owner = lost.player;
      const int amount = int(std::min<int64_t>(lost.account, 0x7FFFFFFF));
      store("refinery account for player " + std::to_string(owner), Retry::Booking, [this, owner, amount] {
        if (auto rec = players_.byIndex(owner))  // read when it is written: the amount is added exactly once
          players_.updateCargo(rec->index, rec->account + amount, rec->cargoSpace);
      });
    }
    // CITY -= 1, then the test with the refinery still counted as active (the original server comes later)
    supremacy(lost.city, refineries_.activeCount() + 1, false);
  }
  refineryChanged(refinery, wallSeconds);
}

WarFlags Server::warFlags() const {
  WarFlags flags;
  for (int c = 1; c <= 6; ++c)
    for (int k = 0; k < 6; ++k) flags.war[size_t(c - 1)][size_t(k)] = economy_.city(c).war[size_t(k)] ? 1 : 0;
  return flags;
}

// CITY is the number of logged-in players whose home is this city - set 0 in the original server,
// +1 in the original server (home != 0, at most the registered players), on a move and -1 on an expel; the
// original server takes it as the
// consumption factor: stock -= round(stock * ( * MaxXCityUsed) / 10000). OpenSARAC counts the sessions before
// every price tick (**approximation** A245: the same number without the original's running counter)
void Server::countCityPlayers() {
  if (!economy_.loaded() || cfg_.combat()) return;
  std::array<uint32_t, CityEconomy::kCities> playersPerCity{};
  for (const auto& [conn, session] : sessions_)
    if (session.loggedIn && session.player.city >= 1 && session.player.city <= CityEconomy::kCities)
      ++playersPerCity[size_t(session.player.city - 1)];
  for (int c = 1; c <= CityEconomy::kCities; ++c) economy_.city(c).usage = playersPerCity[size_t(c - 1)];
}

void Server::supremacy(int city, int active, bool war) {
  // the original server accepts the main cities 1..4 only
  if (city < 1 || city > 4) return;
  const int refineryCount = refineries_.cityCount(city);
  if (!(active / 2 <= refineryCount && refineryCount > 3)) return;
  for (int other = 1; other <= 4; ++other)
    if (other != city) {
      economy_.city(city).war[size_t(other - 1)] = war;
      economy_.city(other).war[size_t(city - 1)] = war;
    }
  economy_.changed();
  saveEconomy();
  sendToAll(encode(warFlags()));
}

void Server::onRefineryAccount(Session& sender, const std::vector<uint8_t>& data, int64_t wallSeconds) {
  auto msg = decodeRefineryAccount(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed refinery account");
  // the original server: refused (0x5C) when the account would become negative. Own (A253): only the owner (the
  // original lets anybody), a deposit only from the credits the server knows, the change booked on his credits too
  const int refinery = msg->refinery;
  const int64_t change = msg->amount;
  bool ok = msg->kind == 0 && !cfg_.combat() && sender.started && refinery < refineries_.count();
  if (ok) {
    const RefineryOwner& owner = refineries_.owner(refinery);
    ok = !owner.cityOwned && owner.player == sender.player.index &&
         (change <= 0 || change <= int64_t{sender.player.account}) &&
         -change <= int64_t{0x7FFFFFFF} - std::max(sender.player.account, 0);
  }
  if (!ok || !refineries_.changeAccount(refinery, change)) {
    ++refusedRefinery_;
    t_.send(sender.conn, encode(RefineryAccount{msg->refinery, 2, msg->amount}), Delivery::Reliable);
    return;
  }
  sender.player.account -= int(change);
  saveCargo(sender);
  t_.send(sender.conn, encode(RefineryAccount{msg->refinery, 1, int32_t(refineries_.owner(refinery).account)}),
          Delivery::Reliable);
  refineryChanged(refinery, wallSeconds);  // the account to the owner (0x5E to the visitors: with the customer trade)
  autoTransport(refinery, &sender, wallSeconds);  // the original server above 0x53C9
}

int Server::repairRate(const std::string& keyword) const {
  for (const CatalogItem& it : game_.catalog().items)
    if (it.keyword == keyword) return it.numbers.empty() ? 0 : it.numbers[0];
  return 0;
}

void Server::onRefineryRepair(Session& sender, const std::vector<uint8_t>& data, int64_t wallSeconds) {
  auto msg = decodeRefineryRepair(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed refinery repair");
  // the original server: refused (0x65 / 0x67) for a foreign owner or nothing on the place; own
  // (A254): only the owner, only a damaged unit / tower, and the repair price of the client (boxRepairPrice /
  // towerRepairPrice with the device's repair rate) is taken from the credits the server knows
  const int refinery = msg->refinery, place = msg->place;
  bool ok = msg->kind == 0 && !cfg_.combat() && sender.started && refinery < refineries_.count() &&
            place < int(refineries_.refinery(refinery).places.size());
  int price = 0;
  if (ok) {
    const RefineryOwner& owner = refineries_.owner(refinery);
    const RefineryPlace& placeState = refineries_.refinery(refinery).places[size_t(place)];
    ok = !owner.cityOwned && owner.player == sender.player.index && placeState.level > 0 && placeState.damage > 0;
    if (ok)
      price = placeState.torpedo
                  ? towerRepairPrice(placeState, repairRate("WEAPON_TORPEDO_TOWER"))
                  : boxRepairPrice(placeState, repairRate("REFINERY_BOX_" + std::to_string(placeState.level)));
    ok = ok && price >= 0 && price <= sender.player.account;
  }
  if (!ok || !refineries_.repair(refinery, place)) {
    ++refusedRefinery_;
    t_.send(sender.conn, encode(RefineryRepair{msg->refinery, msg->place, 2}), Delivery::Reliable);
    return;
  }
  sender.player.account -= price;
  saveCargo(sender);
  t_.send(sender.conn, encode(RefineryRepair{msg->refinery, msg->place, 1}), Delivery::Reliable);
  refineryChanged(refinery, wallSeconds);  // the repaired place to all (the original server)
}

void Server::refineryAlarm(int refinery, int64_t nowMs) {
  // the original server: 110 s after the last one, a refinery with an owner city
  // ( & 0x3F without bit 0x40, A254: a city's refinery or one of a player with a home city) -> 0x8E to all
  const RefineryOwner& owner = refineries_.owner(refinery);
  if (owner.city <= 0 || (!owner.player && !owner.cityOwned)) return;
  if (refineryAlarmMs_.size() < size_t(refineries_.count())) refineryAlarmMs_.resize(size_t(refineries_.count()), INT64_MIN);
  int64_t& last = refineryAlarmMs_[size_t(refinery)];
  if (last != INT64_MIN && nowMs - last <= int64_t{refRules_.alarmSeconds} * 1000) return;
  last = nowMs;
  sendToAll(encode(RefineryAlarm{uint8_t(refinery)}));
}

void Server::onRefineryOwnerAction(Session& sender, const std::vector<uint8_t>& data, int64_t wallSeconds) {
  auto msg = decodeRefineryOwnerAction(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed refinery owner action");
  const int refinery = msg->refinery;
  // the original server: only the owner (the owner's station is the sender's); own (A255): the sale
  // with the client's rule canSellToCity (level > 3, a city of the refinery's OwnCity mask = the home city), the price
  // (cityPrice) and the refinery account booked on the server's credits
  bool ok = !cfg_.combat() && sender.started && refinery < refineries_.count() &&
            !refineries_.owner(refinery).cityOwned && refineries_.owner(refinery).player == sender.player.index;
  if (ok && msg->action == 0) {
    Refinery view = refineries_.refinery(refinery);
    view.state = 1;
    ok = canSellToCity(view, sender.player.city, wallSeconds);
  }
  if (!ok) {
    ++refusedRefinery_;
    return;
  }
  if (msg->action == 1) {
    refineries_.setAutoTransport(refinery, msg->value != 0);
    refineryChanged(refinery, wallSeconds);
    autoTransport(refinery, &sender, wallSeconds);  // the original server above 0x53C9
    return;
  }
  if (msg->action == 2) {  // automatic production on / off
    refineries_.setAutoProduction(refinery, msg->value != 0);
    autoProduce(refinery);
    saveRefineryNow(refinery);
    sendStock(sender, refinery);
    sendSellInfo(refinery);
    return;
  }
  const int64_t price = cityPrice(refineries_.refinery(refinery), game_.catalog());
  RefineryOwner was;
  refineries_.saleToCity(refinery, &was);
  sender.player.account = int(std::min<int64_t>(int64_t{sender.player.account} + price + was.account, 0x7FFFFFFF));
  sender.player.refineryCount = refineries_.ownedBy(sender.player.index);
  players_.update(sender.player);
  saveCargo(sender);
  refineryChanged(refinery, wallSeconds);  // 0x4E to all around: the refinery belongs to the city now
}

void Server::onRefineryPost(Session& sender, const std::vector<uint8_t>& data, int64_t nowMs, int64_t wallSeconds) {
  auto msg = decodeRefineryPost(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed refinery post");
  const int refinery = msg->refinery;
  // the original server (anybody, with the station's name); own (A255): the owner or a SARAC
  // at the refinery (BoxReach of a place), printable text, at most one line per MailboxSeconds
  std::string text;
  for (char character : msg->text)
    if (static_cast<unsigned char>(character) >= 0x20) text += character;
  bool ok = !cfg_.combat() && sender.started && refinery < refineries_.count() && !text.empty() &&
            (sender.lastPostMs == INT64_MIN || nowMs - sender.lastPostMs >= int64_t{refRules_.mailboxSeconds} * 1000);
  if (ok && refineries_.owner(refinery).player != sender.player.index) {
    bool near = false;
    for (int k = 0; k < int(refineries_.refinery(refinery).places.size()) && sender.hasState && !near; ++k)
      near = placeDistance(refinery, k, sender.state.pos) <= refRules_.boxReach;
    ok = near;
  }
  if (!ok) {
    ++refusedRefinery_;
    return;
  }
  sender.lastPostMs = nowMs;
  refineries_.addNote(refinery, {wallSeconds, sender.player.name.substr(0, 32), text}, refRules_.mailboxLines);
  saveRefineryNow(refinery);
  for (auto& [conn, session] : sessions_)  // the owner's open mailbox (0x63, like the original's event 0x30)
    if (session.loggedIn && session.player.index == refineries_.owner(refinery).player &&
        refineries_.owner(refinery).player)
      sendMailbox(session, refinery);
}

void Server::sendMailbox(Session& session, int refinery) {
  RefineryMailbox mb;
  mb.refinery = uint8_t(refinery);
  for (const RefineryNote& note : refineries_.mailbox(refinery)) mb.lines.push_back({note.time, note.name, note.text});
  t_.send(session.conn, encode(mb), Delivery::Reliable);
}

void Server::onRefineryMailbox(Session& sender, const std::vector<uint8_t>& data) {
  auto msg = decodeRefineryMailbox(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed refinery mailbox");
  // the original server answers anybody; own (A255): only the owner reads his mailbox
  if (!msg->request || cfg_.combat() || msg->refinery >= refineries_.count() ||
      refineries_.owner(msg->refinery).cityOwned || refineries_.owner(msg->refinery).player != sender.player.index) {
    ++refusedRefinery_;
    return;
  }
  sendMailbox(sender, msg->refinery);
}

void Server::onRefineryReport(Session& sender, const std::vector<uint8_t>& data, int64_t wallSeconds) {
  auto msg = decodeRefineryReport(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed refinery report");
  const int refinery = msg->refinery;
  // the original server stores any line; own (A255): only the owner, at least one line, and
  // every line taken from the server's own mailbox by its time (the client cannot forge the reported text)
  bool ok = !cfg_.combat() && refinery < refineries_.count() && !refineries_.owner(refinery).cityOwned &&
            refineries_.owner(refinery).player == sender.player.index && !msg->times.empty();
  std::vector<std::pair<int64_t, std::string>> lines;
  for (int64_t noteTime : msg->times) {
    if (!ok) break;
    const auto& mb = refineries_.mailbox(refinery);
    auto it = std::find_if(mb.begin(), mb.end(), [&](const RefineryNote& note) { return note.time == noteTime; });
    ok = it != mb.end();
    if (ok) lines.push_back({it->time, it->name + ": " + it->text});
  }
  if (!ok) {
    ++refusedRefinery_;
    return;
  }
  const Refinery& rf = refineries_.refinery(refinery);
  const std::string name = rf.name.empty() ? "Refinery " + std::to_string(refinery) : rf.name;
  if (reports_.writeRefinery(sender.player.name, name, msg->subject, lines, wallSeconds)) ++reportsWritten_;
}

int64_t Server::centreDistance(int refinery, const int32_t pos[3]) const {
  const Refinery& rf = refineries_.refinery(refinery);
  return std::abs(int64_t{wrapDelta(wrapWorld(float(rf.x)), pos[0])}) +
         std::abs(int64_t{wrapDelta(wrapWorld(float(rf.z)), pos[2])});
}

void Server::sendStock(Session& session, int refinery) {
  RefineryStock stockMsg;
  stockMsg.refinery = uint8_t(refinery);
  const RefineryEconomy& stock = refineries_.stockOf(refinery);
  stockMsg.total = stock.totalUnits();
  for (int i = 0; i < 4; ++i) stockMsg.regulators[i] = int16_t(refineries_.owner(refinery).regulators[size_t(i)]);
  stockMsg.goods = stock.goods;
  stockMsg.autoProduction = refineries_.owner(refinery).autoProduction ? 1 : 0;
  for (int i = 0; i < 4; ++i) stockMsg.points[i] = stock.points[i];
  for (const RefineryOrder& order : stock.queue) stockMsg.queue.push_back({order.itemId, order.count, order.mask});
  for (const RefineryOrder& order : stock.produced)
    stockMsg.produced.push_back({order.itemId, order.count, order.mask});
  t_.send(session.conn, encode(stockMsg), Delivery::Reliable);
}

void Server::sendSellInfo(int refinery) {
  // the original server: account, regulators, stock to every visitor but the owner
  const RefineryOwner& owner = refineries_.owner(refinery);
  RefinerySellInfo info;
  info.refinery = uint8_t(refinery);
  info.cityOwned = owner.cityOwned ? 1 : 0;
  info.account = owner.cityOwned ? 0 : int32_t(std::clamp<int64_t>(owner.account, 0, 0x7FFFFFFF));
  info.total = refineries_.stockOf(refinery).totalUnits();
  for (int i = 0; i < 4; ++i) info.regulators[i] = owner.cityOwned ? 0 : int16_t(owner.regulators[size_t(i)]);
  for (const RefineryOrder& order : refineries_.stockOf(refinery).produced)
    info.produced.push_back({order.itemId, order.count, order.mask});  // 0x86
  const auto bytes = encode(info);
  for (auto& [conn, session] : sessions_)
    if (session.loggedIn && !session.closing && session.visiting == refinery &&
        (owner.cityOwned || session.player.index != owner.player))
      t_.send(session.conn, bytes, Delivery::Reliable);
  sendUpgradePrices(refinery);  // 0x83 with the visit (0x86 carries them in the original)
}

void Server::onRefineryVisit(Session& sender, const std::vector<uint8_t>& data) {
  auto msg = decodeRefineryVisit(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed refinery visit");
  const int refinery = msg->refinery;
  if (!msg->in) {  // the original server byte 4 = 0: the station leaves the visitors
    if (sender.visiting == refinery) sender.visiting = -1;
    return;
  }
  // byte 4 = 1: a free one of the four visitor places, then 0x5E (and 0x86 with the factory) to him. Own (A256): an
  // owned refinery (a player's or a city's), at its centre (VisitReach)
  int visitors = 0;
  for (auto& [conn, session] : sessions_)
    if (session.loggedIn && session.visiting == refinery && &session != &sender) ++visitors;
  const bool ok = !cfg_.combat() && sender.started && sender.hasState && refinery < refineries_.count() &&
                  (refineries_.owner(refinery).cityOwned || refineries_.owner(refinery).player) &&
                  visitors < refRules_.maxVisitors &&
                  centreDistance(refinery, sender.state.pos) <= refRules_.visitReach;
  if (!ok) {
    ++refusedRefinery_;
    return;
  }
  sender.visiting = refinery;
  sendSellInfo(refinery);
}

void Server::onRefineryRegulators(Session& sender, const std::vector<uint8_t>& data) {
  auto msg = decodeRefineryRegulators(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed refinery regulators");
  const int refinery = msg->refinery;
  // the original server takes them from anybody; own (A256): only the owner, -100..999 (decoder)
  if (cfg_.combat() || refinery >= refineries_.count() || refineries_.owner(refinery).cityOwned ||
      refineries_.owner(refinery).player != sender.player.index) {
    ++refusedRefinery_;
    return;
  }
  refineries_.setRegulators(refinery, {msg->regulators[0], msg->regulators[1], msg->regulators[2], msg->regulators[3]});
  saveRefineryNow(refinery);
  sendSellInfo(refinery);
}

void Server::onRefineryStock(Session& sender, const std::vector<uint8_t>& data) {
  auto msg = decodeRefineryStock(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed refinery stock");
  // the original server answers anybody; own (A256): only the owner sees the stock
  if (!msg->request || cfg_.combat() || msg->refinery >= refineries_.count() ||
      refineries_.owner(msg->refinery).cityOwned || refineries_.owner(msg->refinery).player != sender.player.index) {
    ++refusedRefinery_;
    return;
  }
  sendStock(sender, msg->refinery);
}

void Server::onRefineryGoods(Session& sender, const std::vector<uint8_t>& data, int64_t wallSeconds) {
  auto msg = decodeRefineryGoods(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed refinery goods");
  const int refinery = msg->refinery;
  // the original server take amount and payment from the client. Own (A256): the server repeats
  // the action on its copy of the cargo with the client's functions (reftrade), so the units come from the server's
  // containers and the price from its account and regulators; the owner works at the refinery (VisitReach), a
  // customer must have docked (0x79)
  const Catalog& cat = game_.catalog();
  bool ok = !cfg_.combat() && sender.started && sender.hasState && refinery < refineries_.count();
  Player player = game_.emptyPlayer(sender.player.saracType);
  ok = ok && inv::apply(player, cat, sender.items);
  player.credits = sender.player.account;
  const RefineryOwner owner = ok ? refineries_.owner(refinery) : RefineryOwner{};
  const bool own = ok && !owner.cityOwned && owner.player && owner.player == sender.player.index;
  const int level = ok ? refineries_.refinery(refinery).activeLevel(wallSeconds) : 0;
  const int bays = int(player.cargo.size());
  // cargo actions of the owner at the refinery; producing works from the remote screens as well (FUN_004f6c90)
  if (ok && (msg->op <= 2 || msg->op == 5))
    ok = own && centreDistance(refinery, sender.state.pos) <= refRules_.visitReach;
  if (ok && msg->op == 4) ok = own;
  // the customer screen exists only after the server answered his visit (DAT_006427fc, 0x86
  // FUN_004a8640) and while he is docked there - a visit announced once does not allow trading from afar
  if (ok && (msg->op == 3 || msg->op == 6))
    ok = sender.visiting == refinery && centreDistance(refinery, sender.state.pos) <= refRules_.visitReach;
  if (ok && (msg->op == 0 || msg->op == 2 || msg->op == 3)) ok = msg->bay < bays && player.cargo[msg->bay] >= 0;
  if (ok && (msg->op == 5 || msg->op == 6))
    ok = msg->field >= 0 && msg->field < bays && player.cargo[size_t(msg->field)] < 0;
  bool changedAccount = false;
  // A279: the customer's prices are the client's (its table and missions), not the process-wide ones of the
  // server (the single player's table and start mission)
  ScopedEconomy pricesOfClient(clientPrices(sender));
  ScopedMissions missionsOfClient(clientMissions(sender));
  if (ok) {
    RefineryEconomy& stock = refineries_.stock(refinery);
    switch (msg->op) {
      case 0: {  // owner: FUN_00508b10 button 204 (refineryAccepts at the effective level, clipped to the capacity)
        const CatalogItem* it = cat.find(player.cargo[msg->bay]);
        ok = it && refineryAccepts(*it, false, false, level) &&
             reftrade::put(player, cat, stock, msg->bay, msg->all != 0) > 0;
        break;
      }
      case 1: {  // owner: button 203 at the selected empty field
        size_t entry = stock.goods.size();
        for (size_t i = 0; i < stock.goods.size(); ++i)
          if (stock.goods[i].first == msg->item) entry = i;
        ok = entry < stock.goods.size() && msg->field >= 0 && msg->field < bays &&
             player.cargo[size_t(msg->field)] < 0 && reftrade::get(player, cat, stock, entry, msg->field);
        break;
      }
      case 2:  // owner: button 205 (a packed container from the entry of its kind)
        ok = reftrade::fill(player, cat, stock, msg->bay);
        break;
      case 4:  // owner: factory "produce" (FUN_00518090; the client sends 0x85 with the result)
        ok = !stock.queue.empty();
        if (ok) stock.produce(cat);
        break;
      case 5:  // owner: storage FUN_0050b0a0 button 203 (0x87 without payment)
        ok = reftrade::takeProduced(player, cat, stock, msg->item, msg->field);
        break;
      case 6: {  // customer: rfcus24 button 203 (0x87: the original server, account += price)
        ok = sender.visiting == refinery && !own && (owner.cityOwned || owner.player);
        if (!ok) break;
        long acc = long(owner.account);
        // + the upgrades at the refinery's prices (FUN_0042a040, 0x83)
        ok = reftrade::buyFromRefinery(player, cat, stock, msg->item, 0, owner.cityOwned ? nullptr : &acc, msg->field,
                                       &owner.upgradePrices) == 0;
        if (ok && !owner.cityOwned) changedAccount = refineries_.changeAccount(refinery, int64_t{acc} - owner.account);
        break;
      }
      default: {  // customer: rfcus24 button 204, docked, a refinery of another owner
        const CatalogItem* it = cat.find(player.cargo[msg->bay]);
        ok = sender.visiting == refinery && !own && (owner.cityOwned || owner.player) && it;
        if (!ok) break;
        const int regulator = reftrade::regulatorIndex(*it);
        long acc = long(owner.account);
        const long price =
            reftrade::sellToRefinery(player, cat, msg->bay, msg->all != 0, owner.cityOwned,
                                     regulator >= 0 ? owner.regulators[size_t(regulator)] : 0, &acc, level, &stock);
        ok = price >= 0;
        if (ok && !owner.cityOwned) changedAccount = refineries_.changeAccount(refinery, int64_t{acc} - owner.account);
        break;
      }
    }
  }
  if (!ok) {
    ++refusedRefinery_;
    sendCargo(sender);  // the server's copy goes back
    if (refinery < refineries_.count() && own) sendStock(sender, refinery);
    else if (refinery < refineries_.count() && sender.visiting == refinery) sendSellInfo(refinery);
    return;
  }
  sender.items = inv::itemsOf(player);
  sender.player.account = player.credits;
  saveCargo(sender);
  if (msg->op == 0 || msg->op == 3 || msg->op == 6) autoProduce(refinery);  // the original server after Put / TakeOne
  saveRefineryNow(refinery);
  // the answer to the sender and the owner (the original server), 0x5E to the visitors
  for (auto& [conn, session] : sessions_)
    if (session.loggedIn && !session.closing && !owner.cityOwned && owner.player &&
        session.player.index == owner.player)
      sendStock(session, refinery);
  if (changedAccount)
    for (auto& [conn, session] : sessions_)  // the owner's account display (RefineryState, only he sees it)
      if (session.loggedIn && !session.closing && session.player.index == owner.player)
        t_.send(session.conn, encode(refineryState(refinery, session.player.index, wallSeconds)), Delivery::Reliable);
  sendSellInfo(refinery);
  if (msg->op == 0 || msg->op == 3) autoTransport(refinery, &sender, wallSeconds);
}

bool Server::autoProduce(int refinery) {
  if (refinery < 0 || refinery >= refineries_.count() || !refineries_.owner(refinery).autoProduction ||
      refineries_.stockOf(refinery).queue.empty())
    return false;
  return refineries_.stock(refinery).produce(game_.catalog());  // own (A257): the client's rule FUN_00518090
}

void Server::onRefineryQueue(Session& sender, const std::vector<uint8_t>& data) {
  auto msg = decodeRefineryQueue(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed refinery queue");
  const int refinery = msg->refinery;
  // the original server: only the owner; own (A257): the client's rules of the factory screen - a
  // producible device (FUN_004184a0), at most 72 - store pieces per order (FUN_00511150), the upgrade levels of the
  // device and the player's licences (FUN_004f6c90 check boxes 651..655)
  bool ok = !cfg_.combat() && refinery < refineries_.count() && !refineries_.owner(refinery).cityOwned &&
            refineries_.owner(refinery).player == sender.player.index;
  const Catalog& cat = game_.catalog();
  std::vector<RefineryOrder> queue;
  if (ok) {
    const auto made = reftrade::producible(cat);
    const int stored = refineries_.stockOf(refinery).producedCount();
    for (const FactoryEntry& order : msg->orders) {
      const CatalogItem* it = cat.find(order.item);
      ok = ok && it && std::find(made.begin(), made.end(), it) != made.end() &&
           stored + order.count <= RefineryEconomy::kMaxProduced &&
           (order.mask & ~(reftrade::factoryUpgradeLevels(cat, *it) & sender.player.upgradeLicense)) == 0;
      queue.push_back({order.item, order.count, order.mask});
    }
  }
  if (!ok) {
    ++refusedRefinery_;
    if (refinery < refineries_.count() && refineries_.owner(refinery).player == sender.player.index)
      sendStock(sender, refinery);
    return;
  }
  refineries_.stock(refinery).queue = std::move(queue);
  autoProduce(refinery);
  saveRefineryNow(refinery);
  sendStock(sender, refinery);
  sendSellInfo(refinery);
}

void Server::onUpgradeLicence(Session& sender, const std::vector<uint8_t>& data) {
  auto msg = decodeUpgradeLicence(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed upgrade licence");
  // the original server takes the byte; own (A257): licences are bought, never given back (the server keeps every
  // bit it knows), only by a started agent
  // A258: each new licence costs licencePrice (FUN_004f67f0) in a city that offers it (kUpgradeLevels mask,
  // the last report in the city's area), paid from the server's account
  const int added = msg->bits & ~sender.player.upgradeLicense;
  int64_t price = 0;
  const bool keeps = (msg->bits & sender.player.upgradeLicense) == sender.player.upgradeLicense;
  bool ok = sender.started && !cfg_.combat() && keeps;
  if (ok && added) {
    ok = msg->city >= 1 && nearCity(sender, msg->city);
    for (int i = 0; i < 6 && ok; ++i)
      if (added >> i & 1) {
        ok = (kUpgradeLevels[i].cityMask >> (msg->city - 1)) & 1;
        price += licencePrice(i, msg->city == sender.player.city);
      }
    ok = ok && price <= sender.player.account;
  }
  if (!ok) {
    if (!keeps) ++refusedRefinery_;  // a licence given back (A257)
    else ++refusedPurchases_;        // no city offering it here / not enough credits (A258)
    t_.send(sender.conn, encode(UpgradeLicence{uint8_t(sender.player.upgradeLicense & 0x3F)}), Delivery::Reliable);
    sendCargo(sender);
    return;
  }
  sender.player.account -= int(price);
  if (added) saveCargo(sender);
  sender.player.upgradeLicense = msg->bits;
  savePlayerNow(sender.player.index);
}

void Server::onCamera(Session& sender, const std::vector<uint8_t>& data, int64_t wallSeconds) {
  auto msg = decodeCamera(data);
  if (!msg) return reject(sender, static_cast<int>(RejectReason::BadMessage), "malformed camera");
  // the original server store what the client sends. Own (A257): a printable name, set only at the
  // own SARAC (CameraReach of the last reported position), a new name (FUN_004d60b0 refreshes an existing one
  // locally), at most MaxCameras; delete only an existing one; the server sets lTime.
  bool ok = msg->kind < 2 && !cfg_.combat() && sender.started;
  std::vector<CameraEntry> list;
  CameraEntry camera = ok ? msg->cameras[0] : CameraEntry{};
  for (char character : camera.name) ok = ok && static_cast<unsigned char>(character) >= 0x20;
  ok = ok && !camera.name.empty();
  if (ok) {
    try {
      list = loadCameras(db_, sender.player.index);
    } catch (const db::Error&) {
      ok = false;
    }
  }
  const auto it =
      std::find_if(list.begin(), list.end(), [&](const CameraEntry& entry) { return entry.name == camera.name; });
  if (ok && msg->kind == 0) {
    const int32_t pos[3] = {wrapWorld(float(camera.x)), camera.y, wrapWorld(float(camera.z))};
    ok = sender.hasState && it == list.end() && int(list.size()) < camRules_.maxCameras &&
         std::abs(int64_t{wrapDelta(pos[0], sender.state.pos[0])}) +
                 std::abs(int64_t{wrapDelta(pos[2], sender.state.pos[2])}) <=
             camRules_.cameraReach;
    camera.time = wallSeconds;
    if (ok) list.push_back(camera);
  } else if (ok) {
    ok = it != list.end();
    if (ok) list.erase(it);
  }
  if (!ok) {
    ++refusedCameras_;
    return;
  }
  store("cameras of player " + std::to_string(sender.player.index), Retry::LatestState,
        [this, index = sender.player.index, list] { saveCameras(db_, index, list); });
}

}  // namespace sarac::server
