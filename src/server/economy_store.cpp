#include "server/economy_store.h"

#include <string>
#include <vector>

namespace sarac::server {

namespace {
constexpr const char* kColumns =
    "CityIndex, Name, Stock1, Stock2, Stock3, Stock4, Usage, WarFlags, Buy1, Buy2, Buy3, Buy4, Sell1, Sell2, Sell3, "
    "Sell4, LastCalc";
}

bool loadEconomy(db::Connection& c, CityEconomy& e) {
  std::array<bool, CityEconomy::kCities> seen{};
  std::array<CityState, CityEconomy::kCities> rows{};
  int64_t last = -1;
  auto st = c.prepare(std::string("SELECT ") + kColumns + " FROM Cities ORDER BY CityIndex");
  while (st->step()) {
    int k = 0;
    const int idx = static_cast<int>(st->integer(k++));
    if (idx < 1 || idx > CityEconomy::kCities) continue;
    CityState& s = rows[size_t(idx - 1)];
    ++k;  // Name: from the economy file
    for (auto& v : s.stock) v = static_cast<uint32_t>(st->integer(k++));
    s.usage = static_cast<uint32_t>(st->integer(k++));
    const int64_t war = st->integer(k++);
    for (int i = 0; i < 6; ++i) s.war[size_t(i)] = (war >> i) & 1;
    for (auto& v : s.buy) v = static_cast<int32_t>(st->integer(k++));
    for (auto& v : s.sell) v = static_cast<int32_t>(st->integer(k++));
    last = st->integer(k++);
    seen[size_t(idx - 1)] = true;
  }
  for (bool b : seen)
    if (!b) return false;
  std::array<std::array<CityMissionState, 4>, CityEconomy::kCities> ms{};
  auto mst = c.prepare("SELECT CityIndex, Slot, Ware, Rest, Price FROM CityMissions");
  while (mst->step()) {
    const int idx = static_cast<int>(mst->integer(0)), slot = static_cast<int>(mst->integer(1));
    if (idx < 1 || idx > CityEconomy::kCities || slot < 0 || slot > 3) continue;
    CityMissionState& m = ms[size_t(idx - 1)][size_t(slot)];
    m.ware = static_cast<uint8_t>(mst->integer(2));
    m.rest = static_cast<int32_t>(mst->integer(3));
    m.price = static_cast<int32_t>(mst->integer(4));
  }
  for (int i = 0; i < CityEconomy::kCities; ++i) {
    CityState& s = e.city(i + 1);  // name, base prices and Resources stay those of the economy files
    s.stock = rows[size_t(i)].stock;
    s.usage = rows[size_t(i)].usage;
    s.war = rows[size_t(i)].war;
    s.buy = rows[size_t(i)].buy;
    s.sell = rows[size_t(i)].sell;
    s.prevBuy = s.buy;  // not stored: after a restart the stored prices are the only ones
    s.prevSell = s.sell;
    s.missions = ms[size_t(i)];
    s.ended = {};
  }
  e.setLastCalc(last);
  return true;
}

void saveEconomy(db::Connection& c, const CityEconomy& e) {
  db::Transaction t(c);
  c.run("DELETE FROM Cities");
  auto st = c.prepare(std::string("INSERT INTO Cities (") + kColumns +
                      ") VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)");
  for (int i = 1; i <= CityEconomy::kCities; ++i) {
    const CityState& s = e.city(i);
    int64_t war = 0;
    for (int b = 0; b < 6; ++b)
      if (s.war[size_t(b)]) war |= int64_t{1} << b;
    std::vector<db::Value> v = {int64_t{i}, s.name};
    for (uint32_t x : s.stock) v.push_back(int64_t{x});
    v.push_back(int64_t{s.usage});
    v.push_back(war);
    for (int32_t x : s.buy) v.push_back(int64_t{x});
    for (int32_t x : s.sell) v.push_back(int64_t{x});
    v.push_back(int64_t{e.lastCalc()});
    for (size_t k = 0; k < v.size(); ++k) st->bind(int(k) + 1, v[k]);
    st->step();
    st->reset();
  }
  c.run("DELETE FROM CityMissions");
  auto mst = c.prepare("INSERT INTO CityMissions (CityIndex, Slot, Ware, Rest, Price) VALUES (?, ?, ?, ?, ?)");
  for (int i = 1; i <= CityEconomy::kCities; ++i)
    for (int k = 0; k < 4; ++k) {
      const CityMissionState& m = e.city(i).missions[size_t(k)];
      if (m.ware == 0) continue;
      const std::vector<db::Value> v = {int64_t{i}, int64_t{k}, int64_t{m.ware}, int64_t{m.rest}, int64_t{m.price}};
      for (size_t j = 0; j < v.size(); ++j) mst->bind(int(j) + 1, v[j]);
      mst->step();
      mst->reset();
    }
  t.commit();
}

}  // namespace sarac::server
