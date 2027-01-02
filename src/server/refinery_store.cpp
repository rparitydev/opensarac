#include "server/refinery_store.h"

#include <algorithm>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace sarac::server {

namespace {
std::string pointsText(const RefineryEconomy& e) {
  return std::to_string(e.points[0]) + " " + std::to_string(e.points[1]) + " " + std::to_string(e.points[2]) + " " +
         std::to_string(e.points[3]);
}
}  // namespace

bool loadRefineries(db::Connection& c, RefineryBoard& board) {
  std::map<int, RefineryOwner> owners;
  std::map<int, std::array<int, 4>> points;
  std::map<int, std::vector<RefineryPlace>> places;
  auto st = c.prepare("SELECT RefineryIndex, OwnerIndex, OwnerName, OwnerCity, CityOwned, Account, AutoTransport, Regulators, AutoProduction, Points, Name, UpgradePrices FROM Refineries");
  while (st->step()) {
    RefineryOwner o;
    const int r = static_cast<int>(st->integer(0));
    o.player = static_cast<uint32_t>(st->integer(1));
    o.name = st->text(2);
    o.city = static_cast<int>(st->integer(3));
    o.cityOwned = st->integer(4) != 0;
    o.account = std::max<int64_t>(st->integer(5), 0);
    o.autoTransport = st->integer(6) != 0;
    std::istringstream rs(st->text(7));
    for (int& v : o.regulators)
      if (!(rs >> v) || v < -100 || v > 999) v = 0;
    o.autoProduction = st->integer(8) != 0;
    std::istringstream pts(st->text(9));
    std::array<int, 4> pv{};
    for (int& v : pv)
      if (!(pts >> v) || v < 0) v = 0;
    points[r] = pv;
    o.refName = st->text(10).substr(0, 31);
    std::istringstream us(st->text(11));
    for (int& v : o.upgradePrices)
      if (!(us >> v) || v < 0 || v > 0xFFFFFF) v = 0;
    owners[r] = o;
  }
  auto ps = c.prepare("SELECT RefineryIndex, Place, Level, Damage, PlacedTime, Ammo, Upgrades FROM RefineryPlaces ORDER BY RefineryIndex, Place");
  while (ps->step()) {
    const int r = static_cast<int>(ps->integer(0)), k = static_cast<int>(ps->integer(1));
    if (r < 0 || r >= board.count() || k < 0 || k >= int(board.refinery(r).places.size())) continue;
    auto& v = places[r];
    if (v.empty()) v = board.refinery(r).places;
    RefineryPlace& p = v[size_t(k)];
    p.level = static_cast<int>(ps->integer(2));
    p.damage = static_cast<int>(ps->integer(3));
    p.placedS = ps->integer(4);
    p.ammo = static_cast<int>(std::clamp<int64_t>(ps->integer(5), -1, 255));
    p.upgrades = static_cast<int>(ps->integer(6)) & 0x3F;
    if (p.level < 0 || p.level > 5) p.level = 0;  // foreign values
    if (p.torpedo && p.level > 1) p.level = 1;
  }
  for (const auto& [r, o] : owners)
    if (r >= 0 && r < board.count()) board.restore(r, o, places.count(r) ? places[r] : board.refinery(r).places);
  for (const auto& [r, v] : places)
    if (!owners.count(r)) board.restore(r, RefineryOwner{}, v);
  std::map<int, std::vector<RefineryNote>> notes;
  auto ms = c.prepare("SELECT RefineryIndex, Time, Name, Body FROM RefineryMessages ORDER BY RefineryIndex, Seq");
  while (ms->step()) {
    const int r = static_cast<int>(ms->integer(0));
    if (r >= 0 && r < board.count()) notes[r].push_back({ms->integer(1), ms->text(2), ms->text(3)});
  }
  for (auto& [r, v] : notes) board.restoreNotes(r, std::move(v));
  bool goods = false;
  auto gs = c.prepare("SELECT RefineryIndex, ItemId, Units FROM RefineryGoods ORDER BY RefineryIndex, Seq");
  while (gs->step()) {
    const int r = static_cast<int>(gs->integer(0)), id = static_cast<int>(gs->integer(1)),
              u = static_cast<int>(gs->integer(2));
    if (r >= 0 && r < board.count() && u > 0) board.stock(r).deposit(id, u);  // capacity and 100 kinds as the client
    goods = true;
  }
  for (const auto& [r, pv] : points)
    if (r >= 0 && r < board.count())
      for (int i = 0; i < 4; ++i) board.stock(r).points[i] = pv[size_t(i)];
  auto os = c.prepare("SELECT RefineryIndex, List, ItemId, Count, Mask FROM RefineryOrders ORDER BY RefineryIndex, List, Seq");
  while (os->step()) {
    const int r = static_cast<int>(os->integer(0));
    const RefineryOrder o{static_cast<int>(os->integer(2)), static_cast<int>(os->integer(3)),
                          static_cast<int>(os->integer(4)) & 0x3F};
    if (r < 0 || r >= board.count() || o.count <= 0) continue;
    auto& v = os->integer(1) == 0 ? board.stock(r).queue : board.stock(r).produced;
    if (v.size() < size_t(RefineryEconomy::kMaxProduced)) v.push_back(o);
  }
  return !owners.empty() || !places.empty() || goods;
}

void saveRefineries(db::Connection& c, const RefineryBoard& board, int refinery) {
  db::Transaction t(c);
  auto del = c.prepare("DELETE FROM Refineries WHERE RefineryIndex = ?");
  auto delp = c.prepare("DELETE FROM RefineryPlaces WHERE RefineryIndex = ?");
  auto ins = c.prepare("INSERT INTO Refineries (RefineryIndex, OwnerIndex, OwnerName, OwnerCity, CityOwned, Account, AutoTransport, Regulators, "
                      "AutoProduction, Points, Name, UpgradePrices) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)");
  auto delm = c.prepare("DELETE FROM RefineryMessages WHERE RefineryIndex = ?");
  auto insm = c.prepare("INSERT INTO RefineryMessages (RefineryIndex, Seq, Time, Name, Body) VALUES (?, ?, ?, ?, ?)");
  auto delo = c.prepare("DELETE FROM RefineryOrders WHERE RefineryIndex = ?");
  auto inso = c.prepare("INSERT INTO RefineryOrders (RefineryIndex, List, Seq, ItemId, Count, Mask) VALUES (?, ?, ?, ?, ?, ?)");
  auto delg = c.prepare("DELETE FROM RefineryGoods WHERE RefineryIndex = ?");
  auto insg = c.prepare("INSERT INTO RefineryGoods (RefineryIndex, Seq, ItemId, Units) VALUES (?, ?, ?, ?)");
  auto insp = c.prepare("INSERT INTO RefineryPlaces (RefineryIndex, Place, Level, Damage, PlacedTime, Ammo, Upgrades) VALUES (?, ?, ?, ?, ?, ?, ?)");
  for (int r = 0; r < board.count(); ++r) {
    if (refinery >= 0 && r != refinery) continue;
    for (auto* s : {del.get(), delp.get(), delm.get(), delg.get(), delo.get()}) {
      s->bind(1, int64_t{r});
      s->step();
      s->reset();
    }
    const RefineryOwner& o = board.owner(r);
    // a free refinery keeps its name and leftover points after a loss (A256): the row stays then as well
    const RefineryEconomy& e = board.stockOf(r);
    const bool leftover = !o.refName.empty() || e.points[0] || e.points[1] || e.points[2] || e.points[3];
    if (o.player || o.cityOwned || leftover) {
      const std::vector<db::Value> v = {int64_t{r}, int64_t{o.player}, o.name, int64_t{o.city}, int64_t{o.cityOwned},
                                        int64_t{o.account}, int64_t{o.autoTransport},
                                        std::to_string(o.regulators[0]) + " " + std::to_string(o.regulators[1]) + " " +
                                            std::to_string(o.regulators[2]) + " " + std::to_string(o.regulators[3]),
                                        int64_t{o.autoProduction}, pointsText(board.stockOf(r)), o.refName,
                                        [&] {
                                          std::string t;
                                          for (int v : o.upgradePrices) t += (t.empty() ? "" : " ") + std::to_string(v);
                                          return t;
                                        }()};
      for (size_t i = 0; i < v.size(); ++i) ins->bind(int(i) + 1, v[i]);
      ins->step();
      ins->reset();
    }
    const auto& pl = board.refinery(r).places;
    for (size_t k = 0; k < pl.size(); ++k) {
      const std::vector<db::Value> v = {int64_t{r}, int64_t(k), int64_t{pl[k].level}, int64_t{pl[k].damage},
                                        int64_t{pl[k].placedS}, int64_t{pl[k].ammo}, int64_t{pl[k].upgrades}};
      for (size_t i = 0; i < v.size(); ++i) insp->bind(int(i) + 1, v[i]);
      insp->step();
      insp->reset();
    }
    for (int list = 0; list < 2; ++list) {
      const auto& orders = list == 0 ? board.stockOf(r).queue : board.stockOf(r).produced;
      for (size_t k = 0; k < orders.size(); ++k) {
        const std::vector<db::Value> v = {int64_t{r}, int64_t{list}, int64_t(k), int64_t{orders[k].itemId},
                                          int64_t{orders[k].count}, int64_t{orders[k].mask}};
        for (size_t i = 0; i < v.size(); ++i) inso->bind(int(i) + 1, v[i]);
        inso->step();
        inso->reset();
      }
    }
    const auto& goods = board.stockOf(r).goods;
    for (size_t k = 0; k < goods.size(); ++k) {
      const std::vector<db::Value> v = {int64_t{r}, int64_t(k), int64_t{goods[k].first}, int64_t{goods[k].second}};
      for (size_t i = 0; i < v.size(); ++i) insg->bind(int(i) + 1, v[i]);
      insg->step();
      insg->reset();
    }
    const auto& notes = board.mailbox(r);
    for (size_t k = 0; k < notes.size(); ++k) {
      const std::vector<db::Value> v = {int64_t{r}, int64_t(k), notes[k].time, notes[k].name, notes[k].text};
      for (size_t i = 0; i < v.size(); ++i) insm->bind(int(i) + 1, v[i]);
      insm->step();
      insm->reset();
    }
  }
  t.commit();
}

std::vector<RefineryBonusRow> loadRefineryBonus(db::Connection& c) {
  std::vector<RefineryBonusRow> v;
  auto st = c.prepare("SELECT Time, City, Amount FROM RefineryBonus ORDER BY Time, City");
  while (st->step()) v.push_back({st->integer(0), static_cast<int>(st->integer(1)), st->integer(2)});
  return v;
}

void addRefineryBonus(db::Connection& c, const std::vector<RefineryBonusRow>& rows, int64_t dropBefore) {
  db::Transaction t(c);
  auto del = c.prepare("DELETE FROM RefineryBonus WHERE Time < ?");
  del->bind(1, dropBefore);
  del->step();
  auto ins = c.prepare("INSERT INTO RefineryBonus (Time, City, Amount) VALUES (?, ?, ?)");
  for (const RefineryBonusRow& r : rows) {
    ins->bind(1, r.time);
    ins->bind(2, int64_t{r.city});
    ins->bind(3, r.amount);
    ins->step();
    ins->reset();
  }
  t.commit();
}

}  // namespace sarac::server
