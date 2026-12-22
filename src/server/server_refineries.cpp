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

}  // namespace sarac::server
