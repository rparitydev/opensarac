// The server: city prices and trade, salary, scores.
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

}  // namespace sarac::server
