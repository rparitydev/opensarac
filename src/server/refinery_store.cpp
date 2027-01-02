#include "server/refinery_store.h"

#include <algorithm>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace sarac::server {

namespace {
std::string pointsText(const RefineryEconomy& economy) {
  return std::to_string(economy.points[0]) + " " + std::to_string(economy.points[1]) + " " +
         std::to_string(economy.points[2]) + " " + std::to_string(economy.points[3]);
}
}  // namespace

bool loadRefineries(db::Connection& conn, RefineryBoard& board) {
  std::map<int, RefineryOwner> owners;
  std::map<int, std::array<int, 4>> points;
  std::map<int, std::vector<RefineryPlace>> places;
  auto st = conn.prepare(
      "SELECT RefineryIndex, OwnerIndex, OwnerName, OwnerCity, CityOwned, Account, AutoTransport, Regulators, "
      "AutoProduction, Points, Name, UpgradePrices FROM Refineries");
  while (st->step()) {
    RefineryOwner owner;
    const int refinery = static_cast<int>(st->integer(0));
    owner.player = static_cast<uint32_t>(st->integer(1));
    owner.name = st->text(2);
    owner.city = static_cast<int>(st->integer(3));
    owner.cityOwned = st->integer(4) != 0;
    owner.account = std::max<int64_t>(st->integer(5), 0);
    owner.autoTransport = st->integer(6) != 0;
    std::istringstream rs(st->text(7));
    for (int& regulator : owner.regulators)
      if (!(rs >> regulator) || regulator < -100 || regulator > 999) regulator = 0;
    owner.autoProduction = st->integer(8) != 0;
    std::istringstream pts(st->text(9));
    std::array<int, 4> pv{};
    for (int& point : pv)
      if (!(pts >> point) || point < 0) point = 0;
    points[refinery] = pv;
    owner.refName = st->text(10).substr(0, 31);
    std::istringstream us(st->text(11));
    for (int& price : owner.upgradePrices)
      if (!(us >> price) || price < 0 || price > 0xFFFFFF) price = 0;
    owners[refinery] = owner;
  }
  auto ps = conn.prepare(
      "SELECT RefineryIndex, Place, Level, Damage, PlacedTime, Ammo, Upgrades FROM RefineryPlaces ORDER BY "
      "RefineryIndex, Place");
  while (ps->step()) {
    const int refinery = static_cast<int>(ps->integer(0)), slot = static_cast<int>(ps->integer(1));
    if (refinery < 0 || refinery >= board.count() || slot < 0 || slot >= int(board.refinery(refinery).places.size()))
      continue;
    auto& slots = places[refinery];
    if (slots.empty()) slots = board.refinery(refinery).places;
    RefineryPlace& place = slots[size_t(slot)];
    place.level = static_cast<int>(ps->integer(2));
    place.damage = static_cast<int>(ps->integer(3));
    place.placedS = ps->integer(4);
    place.ammo = static_cast<int>(std::clamp<int64_t>(ps->integer(5), -1, 255));
    place.upgrades = static_cast<int>(ps->integer(6)) & 0x3F;
    if (place.level < 0 || place.level > 5) place.level = 0;  // foreign values
    if (place.torpedo && place.level > 1) place.level = 1;
  }
  for (const auto& [refinery, owner] : owners)
    if (refinery >= 0 && refinery < board.count())
      board.restore(refinery, owner, places.count(refinery) ? places[refinery] : board.refinery(refinery).places);
  for (const auto& [refinery, slots] : places)
    if (!owners.count(refinery)) board.restore(refinery, RefineryOwner{}, slots);
  std::map<int, std::vector<RefineryNote>> notes;
  auto ms = conn.prepare("SELECT RefineryIndex, Time, Name, Body FROM RefineryMessages ORDER BY RefineryIndex, Seq");
  while (ms->step()) {
    const int refinery = static_cast<int>(ms->integer(0));
    if (refinery >= 0 && refinery < board.count())
      notes[refinery].push_back({ms->integer(1), ms->text(2), ms->text(3)});
  }
  for (auto& [refinery, list] : notes) board.restoreNotes(refinery, std::move(list));
  bool goods = false;
  auto gs = conn.prepare("SELECT RefineryIndex, ItemId, Units FROM RefineryGoods ORDER BY RefineryIndex, Seq");
  while (gs->step()) {
    const int refinery = static_cast<int>(gs->integer(0)), id = static_cast<int>(gs->integer(1)),
              units = static_cast<int>(gs->integer(2));
    if (refinery >= 0 && refinery < board.count() && units > 0)
      board.stock(refinery).deposit(id, units);  // capacity and 100 kinds as the client
    goods = true;
  }
  for (const auto& [refinery, pv] : points)
    if (refinery >= 0 && refinery < board.count())
      for (int i = 0; i < 4; ++i) board.stock(refinery).points[i] = pv[size_t(i)];
  auto os = conn.prepare(
      "SELECT RefineryIndex, List, ItemId, Count, Mask FROM RefineryOrders ORDER BY RefineryIndex, List, Seq");
  while (os->step()) {
    const int refinery = static_cast<int>(os->integer(0));
    const RefineryOrder order{static_cast<int>(os->integer(2)), static_cast<int>(os->integer(3)),
                              static_cast<int>(os->integer(4)) & 0x3F};
    if (refinery < 0 || refinery >= board.count() || order.count <= 0) continue;
    auto& list = os->integer(1) == 0 ? board.stock(refinery).queue : board.stock(refinery).produced;
    if (list.size() < size_t(RefineryEconomy::kMaxProduced)) list.push_back(order);
  }
  return !owners.empty() || !places.empty() || goods;
}

void saveRefineries(db::Connection& conn, const RefineryBoard& board, int refinery) {
  db::Transaction transaction(conn);
  auto del = conn.prepare("DELETE FROM Refineries WHERE RefineryIndex = ?");
  auto delp = conn.prepare("DELETE FROM RefineryPlaces WHERE RefineryIndex = ?");
  auto ins = conn.prepare(
      "INSERT INTO Refineries (RefineryIndex, OwnerIndex, OwnerName, OwnerCity, CityOwned, Account, AutoTransport, "
      "Regulators, "
      "AutoProduction, Points, Name, UpgradePrices) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)");
  auto delm = conn.prepare("DELETE FROM RefineryMessages WHERE RefineryIndex = ?");
  auto insm =
      conn.prepare("INSERT INTO RefineryMessages (RefineryIndex, Seq, Time, Name, Body) VALUES (?, ?, ?, ?, ?)");
  auto delo = conn.prepare("DELETE FROM RefineryOrders WHERE RefineryIndex = ?");
  auto inso = conn.prepare(
      "INSERT INTO RefineryOrders (RefineryIndex, List, Seq, ItemId, Count, Mask) VALUES (?, ?, ?, ?, ?, ?)");
  auto delg = conn.prepare("DELETE FROM RefineryGoods WHERE RefineryIndex = ?");
  auto insg = conn.prepare("INSERT INTO RefineryGoods (RefineryIndex, Seq, ItemId, Units) VALUES (?, ?, ?, ?)");
  auto insp = conn.prepare(
      "INSERT INTO RefineryPlaces (RefineryIndex, Place, Level, Damage, PlacedTime, Ammo, Upgrades) VALUES (?, ?, ?, "
      "?, ?, ?, ?)");
  for (int r = 0; r < board.count(); ++r) {
    if (refinery >= 0 && r != refinery) continue;
    for (auto* stmt : {del.get(), delp.get(), delm.get(), delg.get(), delo.get()}) {
      stmt->bind(1, int64_t{r});
      stmt->step();
      stmt->reset();
    }
    const RefineryOwner& owner = board.owner(r);
    // a free refinery keeps its name and leftover points after a loss (A256): the row stays then as well
    const RefineryEconomy& economy = board.stockOf(r);
    const bool leftover =
        !owner.refName.empty() || economy.points[0] || economy.points[1] || economy.points[2] || economy.points[3];
    if (owner.player || owner.cityOwned || leftover) {
      const std::vector<db::Value> values = {
          int64_t{r},
          int64_t{owner.player},
          owner.name,
          int64_t{owner.city},
          int64_t{owner.cityOwned},
          int64_t{owner.account},
          int64_t{owner.autoTransport},
          std::to_string(owner.regulators[0]) + " " + std::to_string(owner.regulators[1]) + " " +
              std::to_string(owner.regulators[2]) + " " + std::to_string(owner.regulators[3]),
          int64_t{owner.autoProduction},
          pointsText(board.stockOf(r)),
          owner.refName,
          [&] {
            std::string pricesText;
            for (int price : owner.upgradePrices) pricesText += (pricesText.empty() ? "" : " ") + std::to_string(price);
            return pricesText;
          }()};
      for (size_t i = 0; i < values.size(); ++i) ins->bind(int(i) + 1, values[i]);
      ins->step();
      ins->reset();
    }
    const auto& pl = board.refinery(r).places;
    for (size_t k = 0; k < pl.size(); ++k) {
      const std::vector<db::Value> values = {int64_t{r},
                                             int64_t(k),
                                             int64_t{pl[k].level},
                                             int64_t{pl[k].damage},
                                             int64_t{pl[k].placedS},
                                             int64_t{pl[k].ammo},
                                             int64_t{pl[k].upgrades}};
      for (size_t i = 0; i < values.size(); ++i) insp->bind(int(i) + 1, values[i]);
      insp->step();
      insp->reset();
    }
    for (int list = 0; list < 2; ++list) {
      const auto& orders = list == 0 ? board.stockOf(r).queue : board.stockOf(r).produced;
      for (size_t k = 0; k < orders.size(); ++k) {
        const std::vector<db::Value> values = {int64_t{r},
                                               int64_t{list},
                                               int64_t(k),
                                               int64_t{orders[k].itemId},
                                               int64_t{orders[k].count},
                                               int64_t{orders[k].mask}};
        for (size_t i = 0; i < values.size(); ++i) inso->bind(int(i) + 1, values[i]);
        inso->step();
        inso->reset();
      }
    }
    const auto& goods = board.stockOf(r).goods;
    for (size_t k = 0; k < goods.size(); ++k) {
      const std::vector<db::Value> values = {int64_t{r}, int64_t(k), int64_t{goods[k].first}, int64_t{goods[k].second}};
      for (size_t i = 0; i < values.size(); ++i) insg->bind(int(i) + 1, values[i]);
      insg->step();
      insg->reset();
    }
    const auto& notes = board.mailbox(r);
    for (size_t k = 0; k < notes.size(); ++k) {
      const std::vector<db::Value> values = {int64_t{r}, int64_t(k), notes[k].time, notes[k].name, notes[k].text};
      for (size_t i = 0; i < values.size(); ++i) insm->bind(int(i) + 1, values[i]);
      insm->step();
      insm->reset();
    }
  }
  transaction.commit();
}

std::vector<RefineryBonusRow> loadRefineryBonus(db::Connection& conn) {
  std::vector<RefineryBonusRow> bonus;
  auto st = conn.prepare("SELECT Time, City, Amount FROM RefineryBonus ORDER BY Time, City");
  while (st->step()) bonus.push_back({st->integer(0), static_cast<int>(st->integer(1)), st->integer(2)});
  return bonus;
}

void addRefineryBonus(db::Connection& conn, const std::vector<RefineryBonusRow>& rows, int64_t dropBefore) {
  db::Transaction transaction(conn);
  auto del = conn.prepare("DELETE FROM RefineryBonus WHERE Time < ?");
  del->bind(1, dropBefore);
  del->step();
  auto ins = conn.prepare("INSERT INTO RefineryBonus (Time, City, Amount) VALUES (?, ?, ?)");
  for (const RefineryBonusRow& row : rows) {
    ins->bind(1, row.time);
    ins->bind(2, int64_t{row.city});
    ins->bind(3, row.amount);
    ins->step();
    ins->reset();
  }
  transaction.commit();
}

}  // namespace sarac::server
