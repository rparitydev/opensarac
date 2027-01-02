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
void Server::onCityPrices(Session& sender, const std::vector<uint8_t>& data) {
  const auto msg = net::decodeCityPricesRequest(data);
  if (!msg || msg->city < 1 || msg->city > CityEconomy::kCities) {
    ++refusedPrices_;
    return;
  }
  const CityState& cityState = economy_.city(msg->city);
  net::CityPrices out;
  out.city = msg->city;
  out.buy = cityState.buy;
  out.sell = cityState.sell;
  t_.send(sender.conn, net::encode(out), Delivery::Reliable);
  // A279: the client takes every answer as its table (FUN_004a45a0, main.cpp setEconomy)
  sender.prices.city = msg->city;
  sender.prices.low = cityState.buy;
  sender.prices.high = cityState.sell;
  sender.prices.valid = true;
  sender.pricesSent = true;
}

// A279: the table the client prices with - its last 0x1F; without one it asks for its home city's (last
// home, else 1) before a refinery's department opens (main.cpp)
EconomyTable Server::clientPrices(const Session& session) const {
  if (session.pricesSent) return session.prices;
  auto ok = [](int city) { return city >= 1 && city <= CityEconomy::kCities; };
  const int priceCity = ok(session.player.city)       ? session.player.city
                        : ok(session.player.lastCity) ? session.player.lastCity
                                                      : 1;
  EconomyTable table;
  table.city = priceCity;
  table.low = economy_.city(priceCity).buy;
  table.high = economy_.city(priceCity).sell;
  table.valid = true;
  return table;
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
void Server::onCityTrade(Session& sender, const std::vector<uint8_t>& data) {
  const auto msg = net::decodeCityTrade(data);
  auto refuse = [&] { ++refusedCityTrades_; };
  if (!msg || !sender.started || cfg_.gameMode == kTeamCombat || cfg_.gameMode == kFreeForAll) return refuse();
  // at an outpost (byte 3 bits 4..7 = outpost + 1) its owner's prices, the SARAC at the outpost
  const int outpost = int(msg->outpost) - 1;
  if (outpost >= 0) {
    if (outpost >= outposts_.count() || outposts_.state(outpost).owner != msg->city || !nearOutpost(sender, outpost))
      return refuse();
  } else if (!nearCity(sender, msg->city)) {
    return refuse();
  }
  const Catalog& cat = game_.catalog();
  const CatalogItem* it = cat.find(msg->item);
  if (!it || it->noData || it->artifact != CatalogItem::Artifact::None) return refuse();
  const CityState& cityState = economy_.city(msg->city);
  EconomyTable now, before;
  now.city = before.city = msg->city;
  now.low = cityState.buy;
  now.high = cityState.sell;
  before.low = cityState.prevBuy;
  before.high = cityState.prevSell;
  std::array<int, 4> parts{};
  int amount = 0;
  bool priceOk = false;
  // the client prices goods with a mission of this city at the mission price (FUN_0047f120): the running mission, one
  // ended since the last check (the client may not have had the 0x74 yet) or none (nor the 0x72 yet) are accepted
  std::vector<std::vector<sarac::CityMission>> missionSets = {{}};
  for (const auto* list : {&cityState.missions, &cityState.ended})
    for (const CityMissionState& ms : *list)
      if (ms.ware != 0 && ms.ware == msg->item)
        missionSets.push_back({sarac::CityMission{msg->city, ms.ware, ms.price, ms.rest}});
  auto anyTable = [&](const std::function<bool()>& check) {
    for (const EconomyTable* table : {&now, &before})
      for (const auto& set : missionSets) {
        ScopedEconomy useTable(*table);
        ScopedMissions ms(set);
        if (check()) return true;
      }
    return false;
  };
  inv::Item* own = nullptr;
  inv::ShipPart* shipPart = nullptr;
  if (msg->kind == 0) {  // bought
    parts = buyParts(*it);
    amount = it->fillMax > 0 ? it->fillMax : 0;
    priceOk = anyTable([&] { return msg->price == buyPrice(*it, false) || msg->price == buyPrice(*it, true); }) &&
              msg->price <= sender.player.account;
  } else if (msg->slot >= 0) {  // sold / refilled from a cargo bay
    for (inv::Item& item : sender.items)
      if (item.bay == msg->slot) own = &item;
    if (!own || own->id != msg->item || own->fill != msg->fill || own->ammo != msg->ammo) return refuse();
    Player player = game_.emptyPlayer(sender.player.saracType);
    if (!inv::apply(player, cat, sender.items)) return refuse();
    Shop shop(cat, player);
    parts = shop.bayParts(msg->slot, msg->kind);
    const int fill = cargo::fill(player, cat, msg->slot);
    amount = msg->kind == 1 ? (it->fillMax > 0 ? fill : 0) : it->fillMax - fill;
    priceOk = anyTable([&] {
      if (msg->kind == 1) return msg->price == shop.bayValue(msg->slot);
      for (bool abroad : {false, true}) {
        shop.setCity(msg->city, abroad);
        if (msg->price == shop.bayRefillPrice(msg->slot)) return true;
      }
      return false;
    });
  } else {  // a plate or tank of the ship
    const bool tank = ShipSystems::tankFromItem(*it).kind >= 0;
    if (!tank && ShipSystems::armorFromItem(*it).type < 0) return refuse();
    if (msg->fill < -1 || (tank && msg->fill > it->fillMax)) return refuse();
    // A275: with the server's view of the ship (A258) the part must be there - a plate / tank of this item
    // (and fill) whose price with its own damage is the reported one (FUN_0042b270: repair cost deducted); sold, it
    // leaves the server's ship, refilled its fill becomes full. Without that view (an old record): as before, at most
    // the new value.
    if (sender.shipKnown) {
      for (inv::ShipPart& part : sender.ship) {
        if (part.id != msg->item || part.kind != (tank ? 2 : 1) || (tank && part.fill != msg->fill)) continue;
        if (msg->kind == 1 &&
            !anyTable([&] { return msg->price == sellPrice(*it, tank ? part.fill : -1, part.damage); }))
          continue;
        shipPart = &part;
        break;
      }
      if (!shipPart) return refuse();
    }
    if (msg->kind == 1) {
      parts = sellParts(*it, tank ? msg->fill : -1);
      amount = tank ? msg->fill : 0;
      priceOk = msg->price >= 0 && anyTable([&] { return msg->price <= sellPrice(*it, tank ? msg->fill : -1, 0); });
    } else {
      if (!tank) return refuse();
      parts = refillParts(*it, msg->fill);
      amount = it->fillMax - std::max(msg->fill, 0);
      priceOk = anyTable([&] {
        return msg->price == refillPrice(*it, msg->fill, false) || msg->price == refillPrice(*it, msg->fill, true);
      });
    }
  }
  if (!priceOk || msg->amount != amount) return refuse();
  for (int k = 0; k < 4; ++k)
    if (msg->parts[size_t(k)] != parts[size_t(k)]) return refuse();
  // sold goods count against the city's missions for them (the original server: byte 0x15 ware, 16-bit amount)
  // points: mission goods of this city sold (FUN_004f1320 -> FUN_0047f0e0 -> 0x1A with the amount)
  const bool missionGoods = msg->kind == 1 && missionSets.size() > 1;
  economy_.trade(msg->city, msg->kind == 1, parts, msg->item, amount);
  ++cityTrades_;
  sendMissionEvents();  // a fulfilled mission: 0x74 to all
  if (missionGoods) addScore(sender, 0x1A, amount, false);
  // the server's view until the client's cargo report (A221: that report still sets the account)
  sender.player.account += msg->kind == 1 ? msg->price : -msg->price;
  // A275: a sold beacon brings the points of FUN_004f1320 from the server's copy of it
  if (own && msg->kind == 1)
    if (const CatalogItem* bi = cat.find(own->id); bi && cargo::isBeacon(*bi)) beaconSold(sender, *own, msg->city);
  if (own && msg->kind == 1) std::erase_if(sender.items, [&](const inv::Item& item) { return item.bay == msg->slot; });
  if (shipPart) {  // the server's ship follows the sale / refill
    if (msg->kind == 1) {
      const inv::ShipPart gone = *shipPart;
      std::erase_if(sender.ship, [&](const inv::ShipPart& part) { return part == gone; });
    } else {
      shipPart->fill = it->fillMax;
    }
  }
  if (msg->kind == 0) grant(sender, {0, msg->item, 0, -1, -1, 0, 0, 0});  // bought: new and full
  if (own && msg->kind == 2) own->fill = -1;
  // the original server: at an outpost every box whose player is online earns round(price * remote structure bonus
  // of his rank (score table) / 1000), paid with his salary (the original server)
  if (outpost >= 0 && scores_.loaded()) {
    bool earned = false;
    for (OutpostSlot& slot : outposts_.state(outpost).slots)
      if (slot.station && slot.box) {
        slot.income += std::llround(double(msg->price) * (double(scores_.rank(slot.rank).values[6]) / 1000.0));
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
void Server::onSalary(Session& sender, const std::vector<uint8_t>& data) {
  constexpr int64_t kHourMs = 3600 * 1000, kSalaryGrace = 60 * 1000;
  const auto msg = decodeSalaryRequest(data);
  if (!msg || msg->hours == 0 || cfg_.combat() || sender.player.city < 1 || sender.player.city > 4 ||
      !scores_.loaded()) {
    ++refusedSalary_;
    return;
  }
  const int64_t have = (sender.salaryMs + kSalaryGrace) / kHourMs;
  if (int64_t{msg->hours} > have) {
    ++refusedSalary_;
    return;
  }
  sender.salaryMs = std::max<int64_t>(sender.salaryMs - int64_t{msg->hours} * kHourMs, 0);
  const int rank = scores_.rankOf(uint32_t(std::max(sender.player.score, 0)));
  // + the outposts' income (12 outposts x 8 boxes of this player, set to 0)
  const int64_t income = outposts_.takeIncome(sender.player.index);
  if (income) saveOutpost(-1);
  const int64_t pay = int64_t{scores_.rank(rank).salary()} * msg->hours + income;
  const int32_t amount = int32_t(std::min<int64_t>(pay, INT32_MAX));
  sender.player.account += amount;
  t_.send(sender.conn, encode(Money{0x25, 5, amount, 0, {}}), Delivery::Reliable);
}

// at the login, like the original server: every MoneyTransactions row of the
// player as 0xA5 (type, amount, time, name), then the rows are deleted. Own (A249): the server books the amounts on
// its account (the original client adds them to its own, which then reports it).
void Server::sendOfflineMoney(Session& session) {
  try {
    const auto rows = players_.moneyTransactions(session.player.index);
    if (rows.empty()) return;
    PlayerRecord record = session.player;
    for (const MoneyTransaction& transaction : rows) record.account += transaction.amount;
    {  // booked and deleted together, then sent: nothing is paid twice
      db::Transaction tr(db_);
      players_.deleteMoneyTransactions(session.player.index);
      players_.update(record);
      tr.commit();
    }
    session.player = record;
    for (const MoneyTransaction& transaction : rows)
      t_.send(session.conn,
              encode(Money{0xA5, uint8_t(transaction.type), transaction.amount, transaction.time,
                           transaction.name.substr(0, 32)}),
              Delivery::Reliable);
  } catch (const db::Error&) {
    // stays in the table: delivered at the next login
  }
}

// the original server (asm Linux): expel (full game) -> expelled bit of the home city,
// home -> last home, home 0; points = the original server (combat games / 5); kill events (< 4, 8, 9, 10) of a recruit
// 2nd class (index 0) count nothing unless one is one oneself; event 8 as a recruit 2nd class *adds* a tenth of the
// score (unsigned division, asm); score >= 0; 0x91 with the score to the player; rank = the original server; rank or
// home changed -> player info to all (the original server).
void Server::addScore(Session& session, int event, int index, bool expel) {
  if (!scores_.loaded()) return;
  const int rank0 = session.player.rank, city0 = session.player.city;
  const bool full = !cfg_.combat();
  if (expel && full) expelFromHome(session.player);  // homes 1..6 like the original (A276)
  int64_t pts = scores_.scoreByAction(event, index);
  if (!full) pts /= 5;
  if ((event < 4 || event == 8 || event == 9 || event == 10) && index == 0 && session.player.rank != 0)
    pts = 0;
  else if (event == 8 && session.player.rank == 0)
    pts = uint32_t(session.player.score) / 10;
  session.player.score = int(std::clamp<int64_t>(int64_t{session.player.score} + pts, 0, INT32_MAX));
  t_.send(session.conn, encode(Score{session.player.score}), Delivery::Reliable);
  session.player.rank = scores_.rankOf(uint32_t(session.player.score));
  if (session.player.rank != rank0 || session.player.city != city0) {
    sendToAll(encode(playerInfo(session)));
    outpostPlayerChanged(session);  // the original server: 0x7B for his boxes
    if (session.player.city != city0) sendToAll(encode(cityInfo()));
  }
  try {
    players_.update(session.player);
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
  auto atWar = [&](int fromCity, int toCity) {
    return economy_.loaded() && fromCity >= 1 && fromCity <= CityEconomy::kCities && toCity >= 1 && toCity <= 6 &&
           economy_.city(fromCity).war[size_t(toCity - 1)];
  };
  auto banned = [](const Session& x, int city) {
    return city >= 1 && city <= 4 && ((x.player.cityFlags >> (city - 1)) & 1);
  };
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
void Server::onScoreEvent(Session& sender, const std::vector<uint8_t>& data) {
  const auto msg = decodeScoreEvent(data);
  if (!msg || !sender.started || !scores_.loaded()) {
    ++refusedScores_;
    return;
  }
  const int event = msg->event;
  // A275: towing points FUN_004bffc0 - entering a city gate (FUN_00421cb0) while towing a SARAC whose
  // home is that city: 0x1C when the city is at war with anybody (FUN_00422540 for cities 1..6), else 0x1B, index
  // = the towed one's rank. Checked against the server's tow pair, the towed player's home / rank, the
  // reporter at that city and the war table; once per tow.
  if (event == 0x1B || event == 0x1C) {
    Session* towed = sessionOf(sender.towing);
    const int towedCity = towed ? towed->player.city : 0;
    bool war = false;
    for (int k = 1; k <= 6; ++k) war = war || cityWar(k, towedCity);
    if (!towed || towed->towedBy != sender.station || sender.towScored || cfg_.combat() || towedCity < 1 ||
        towedCity > 6 || !nearCity(sender, towedCity) || msg->index != towed->player.rank ||
        event != (war ? 0x1C : 0x1B)) {
      ++refusedScores_;
      return;
    }
    sender.towScored = true;
    ++towScores_;
    return addScore(sender, event, msg->index, false);
  }
  // A276: the refinery unit events 0xB..0xE are the server's too (onRefineryBox, applyRefineryDamage)
  // the towed one's penalty 0x1D / 0x1E as well (onCityEntered): every event the server computes is refused here
  const bool serverSide = event < 8 || event == 8 || event == 9 || event == 10 || (event >= 0xB && event <= 0x1A) ||
                          event == 0x1D || event == 0x1E;
  if (serverSide || scores_.scoreByAction(event, msg->index) > 0) {
    ++refusedScores_;
    return;
  }
  addScore(sender, event, msg->index, msg->expel);
}

}  // namespace sarac::server
