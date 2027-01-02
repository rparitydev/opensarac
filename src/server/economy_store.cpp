#include "server/economy_store.h"

#include <string>
#include <vector>

namespace sarac::server {

namespace {
constexpr const char* kColumns =
    "CityIndex, Name, Stock1, Stock2, Stock3, Stock4, Usage, WarFlags, Buy1, Buy2, Buy3, Buy4, Sell1, Sell2, Sell3, "
    "Sell4, LastCalc";
}

bool loadEconomy(db::Connection& conn, CityEconomy& economy) {
  std::array<bool, CityEconomy::kCities> seen{};
  std::array<CityState, CityEconomy::kCities> rows{};
  int64_t last = -1;
  auto st = conn.prepare(std::string("SELECT ") + kColumns + " FROM Cities ORDER BY CityIndex");
  while (st->step()) {
    int column = 0;
    const int idx = static_cast<int>(st->integer(column++));
    if (idx < 1 || idx > CityEconomy::kCities) continue;
    CityState& city = rows[size_t(idx - 1)];
    ++column;  // Name: from the economy file
    for (auto& value : city.stock) value = static_cast<uint32_t>(st->integer(column++));
    city.usage = static_cast<uint32_t>(st->integer(column++));
    const int64_t war = st->integer(column++);
    for (int i = 0; i < 6; ++i) city.war[size_t(i)] = (war >> i) & 1;
    for (auto& value : city.buy) value = static_cast<int32_t>(st->integer(column++));
    for (auto& value : city.sell) value = static_cast<int32_t>(st->integer(column++));
    last = st->integer(column++);
    seen[size_t(idx - 1)] = true;
  }
  for (bool cityLoaded : seen)
    if (!cityLoaded) return false;
  std::array<std::array<CityMissionState, 4>, CityEconomy::kCities> ms{};
  auto mst = conn.prepare("SELECT CityIndex, Slot, Ware, Rest, Price FROM CityMissions");
  while (mst->step()) {
    const int idx = static_cast<int>(mst->integer(0)), slot = static_cast<int>(mst->integer(1));
    if (idx < 1 || idx > CityEconomy::kCities || slot < 0 || slot > 3) continue;
    CityMissionState& mission = ms[size_t(idx - 1)][size_t(slot)];
    mission.ware = static_cast<uint8_t>(mst->integer(2));
    mission.rest = static_cast<int32_t>(mst->integer(3));
    mission.price = static_cast<int32_t>(mst->integer(4));
  }
  for (int i = 0; i < CityEconomy::kCities; ++i) {
    CityState& city = economy.city(i + 1);  // name, base prices and Resources stay those of the economy files
    city.stock = rows[size_t(i)].stock;
    city.usage = rows[size_t(i)].usage;
    city.war = rows[size_t(i)].war;
    city.buy = rows[size_t(i)].buy;
    city.sell = rows[size_t(i)].sell;
    city.prevBuy = city.buy;  // not stored: after a restart the stored prices are the only ones
    city.prevSell = city.sell;
    city.missions = ms[size_t(i)];
    city.ended = {};
  }
  economy.setLastCalc(last);
  return true;
}

void saveEconomy(db::Connection& conn, const CityEconomy& economy) {
  db::Transaction transaction(conn);
  conn.run("DELETE FROM Cities");
  auto st = conn.prepare(std::string("INSERT INTO Cities (") + kColumns +
                         ") VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)");
  for (int i = 1; i <= CityEconomy::kCities; ++i) {
    const CityState& city = economy.city(i);
    int64_t war = 0;
    for (int b = 0; b < 6; ++b)
      if (city.war[size_t(b)]) war |= int64_t{1} << b;
    std::vector<db::Value> values = {int64_t{i}, city.name};
    for (uint32_t x : city.stock) values.push_back(int64_t{x});
    values.push_back(int64_t{city.usage});
    values.push_back(war);
    for (int32_t x : city.buy) values.push_back(int64_t{x});
    for (int32_t x : city.sell) values.push_back(int64_t{x});
    values.push_back(int64_t{economy.lastCalc()});
    for (size_t k = 0; k < values.size(); ++k) st->bind(int(k) + 1, values[k]);
    st->step();
    st->reset();
  }
  conn.run("DELETE FROM CityMissions");
  auto mst = conn.prepare("INSERT INTO CityMissions (CityIndex, Slot, Ware, Rest, Price) VALUES (?, ?, ?, ?, ?)");
  for (int i = 1; i <= CityEconomy::kCities; ++i)
    for (int k = 0; k < 4; ++k) {
      const CityMissionState& mission = economy.city(i).missions[size_t(k)];
      if (mission.ware == 0) continue;
      const std::vector<db::Value> values = {int64_t{i}, int64_t{k}, int64_t{mission.ware}, int64_t{mission.rest},
                                             int64_t{mission.price}};
      for (size_t j = 0; j < values.size(); ++j) mst->bind(int(j) + 1, values[j]);
      mst->step();
      mst->reset();
    }
  transaction.commit();
}

}  // namespace sarac::server
