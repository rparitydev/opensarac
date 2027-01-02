// City prices of the multiplayer server (original CITIES / CITY, Netprice: docs/protocol.md "Stadtpreise").
// Six cities (SEL_CITY 1..6: Passage, Gabriel, Janus, Demeter, two pirate cities), four components k = oxygen, power,
// compound, food. the original server runs at the start and every CalcSeconds (900);
// the original server answers 0x1E with the city's buy / sell values.
// City missions (after every calculation, as in the original server): per main city one mission
// per component k with goods from the resource table (resource.cfg).
// All values come from the economy files (config/server: prices.cfg + one file per city); the state (stocks, prices, war flags, time of the last calculation) is stored in
// the database (server/economy_store.h) so a restarted server continues where it stopped.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace sarac::server {

// prices.cfg (the original server)
struct PriceParams {
  std::array<uint32_t, 5> rangeAmount{};  // Range1..5 amount limit
  std::array<int, 5> rangePercent{};      // Range1..5 price factor %
  int maxRangePercent = 0;                // MaxRange
  int war = 0, random = 0, adjust = 0, food = 0, cityUsed = 0;  // MaxXwar .. MaxXCityUsed
  uint32_t missionStart = 0, missionStop = 0;                   // MissionStartAmount / MissionStopAmount
  int missionMin = 0, missionMax = 0;                           // MissionPercentage
  int refineryBonus = 0, refinedKoeff = 0;                      // RefineryBonus, RefinedMaterialPriceKoeff
  int transportOwn = 0, transportOther = 0;                     // RefineryTransport
  std::array<int, 6> upgradePrices{};                           // UpgradePrices
  int calcSeconds = 0;                                          // CalcSeconds (own key; 900 in the server code)
  int bonusSeconds = 0, bonusKeepDays = 0;  // BonusSeconds / BonusKeepDays (own keys: 0x15180 and the 180-day ring)
};

// the resource table (256 entries): share of the components per 100 units,
// "basic" flags (the goods a mission for component k may ask for), restore time (15 min units)
struct ResourceInfo {
  std::string type, name;
  std::array<int, 4> share{};
  std::array<bool, 4> basic{};
  int restore = 0;
};

// CITY + k * 0x1C: wanted goods (0 = no mission), amount still wanted, price per 100 units
struct CityMissionState {
  uint8_t ware = 0;
  int32_t rest = 0, price = 0;
  bool operator==(const CityMissionState&) const = default;
};

// a message for all players: 0x72 (mission with the amount still wanted) or 0x74 (done = fulfilled)
struct MissionEvent {
  int city = 0;
  uint8_t ware = 0;
  bool done = false;
  int32_t rest = 0, price = 0;
};

struct CityState {
  std::string name;                          // Name
  std::array<int, 4> base{};                 // Oxidant, Catalist, Compound, Food (BasePrice per 100)
  uint32_t resources = 0;                    // Resources: start stock of every component
  std::array<uint32_t, 4> stock{};           // + k * 0x1C
  uint32_t usage = 0;                        // logged-in players of the city: consumption factor
  std::array<bool, 6> war{};                 // war flags
  std::array<int32_t, 4> buy{}, sell{};      //: the city pays / charges
  // own, not stored: the prices before the last calculation - a client asks every 30 s (FUN_004426e0), so its table
  // may still be the previous one when it trades (Server::onCityTrade accepts both)
  std::array<int32_t, 4> prevBuy{}, prevSell{};
  std::array<CityMissionState, 4> missions{};  // stored
  // own, not stored: missions ended since the last check - a client that sold before it got the 0x74 used their price
  std::array<CityMissionState, 4> ended{};
};

class CityEconomy {
 public:
  static constexpr int kCities = 6;
  static const std::array<const char*, kCities> kFiles;  // passage .. pirate2 (the original server order = SEL_CITY)
  // random(lo, hi): inclusive (the server's Random); default std::rand based
  explicit CityEconomy(std::function<int(int, int)> random = {});
  static constexpr int kMissionCities = 4;  // the original server: the four main cities (SEL_CITY 1..4)
  static constexpr int kResources = 256;
  // reads prices.cfg, resource.cfg and the six city files from `dir` (extension .cfg, else .dat); stocks = Resources,
  // prices calculated (the original server), missions without messages.
  // false + message on a missing file or key
  bool load(const std::string& dir, std::string* err = nullptr);
  bool loaded() const { return loaded_; }
  void calc();
  // true = calculated again (after more than CalcSeconds): the original server, then with messages
  bool tick(int64_t wallSeconds);
  // the original server (part bit 2): per main city and component a fulfilled mission ends (0x74),
  // below MissionStartAmount a new one starts (goods basicIdent(k), amount bringing the stock to MissionStopAmount,
  // price missionPrice) (0x72), a running one is announced again (0x72). report = queue the messages (takeEvents)
  void checkMissions(bool report);
  // the original server: the Random(1, 30)-th goods with the basic flag of k, cyclic
  // over the 256 entries; 0 = none (the original would loop forever)
  int basicIdent(int kind);
  // the original server: Q = sum share_k * buy_k / 100, round(Q * Random(min, max) / 100 + Q)
  int32_t missionPrice(const CityState& city, int ware);
  const ResourceInfo& resource(int ident) const { return resources_[size_t(ident & 0xFF)]; }
  std::vector<MissionEvent> takeEvents() { return std::exchange(events_, {}); }
  int64_t lastCalc() const { return lastCalc_; }
  void setLastCalc(int64_t seconds) { lastCalc_ = seconds; }
  CityState& city(int sel) { return cities_[size_t(sel - 1)]; }  // sel 1..6
  const CityState& city(int sel) const { return cities_[size_t(sel - 1)]; }
  // the original server: sold -> stock + parts, bought / refilled -> stock - parts (the original
  // subtracts without a limit; here the stock stays >= 0, A247). Prices stay until the next calculation. Sold goods
  // `ware` count with `amount` against every mission of the city for that ware: rest - amount < 1 -> ended (0x74 queued)
  void trade(int sel, bool sold, const std::array<int, 4>& parts, int ware = 0, int amount = 0);
  // the original server for a ship arriving in city `sel`: per goods the original server =
  // round(sum_k units * share_k * P_k / 10000), P_k = the price of the city's mission k when it asks for these goods,
  // else its buy price k; the sum * RefinedMaterialPriceKoeff / 10, rounded. The goods count against the missions like a
  // sale (ended -> 0x74 queued). The stock of the city does not change (as in the original).
  int64_t transportRevenue(int sel, const std::vector<std::pair<int, int>>& goods);
  uint64_t changes() const { return changes_; }    // counts state changes (for saving)
  void changed() { ++changes_; }
  PriceParams params;

 private:
  std::array<CityState, kCities> cities_{};
  std::array<ResourceInfo, kResources> resources_{};
  std::vector<MissionEvent> events_;
  std::function<int(int, int)> random_;
  int64_t lastCalc_ = -1;
  uint64_t changes_ = 0;
  bool loaded_ = false;
};

}  // namespace sarac::server
