#include "server/city_economy.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <vector>

namespace sarac::server {

const std::array<const char*, CityEconomy::kCities> CityEconomy::kFiles = {"passage", "gabriel", "janus",
                                                                           "demeter", "pirate1", "pirate2"};

namespace {
// ROUND of the server (x87 fistp, round to nearest even)
int32_t roundi(double value) { return static_cast<int32_t>(std::nearbyint(value)); }

using Keys = std::map<std::string, std::vector<std::string>>;  // lower-case key -> values

// "Key value [value ...]" lines, ';' comment (own configuration format)
bool readKeys(const std::filesystem::path& dir, const std::string& name, Keys& out, std::string* err) {
  std::filesystem::path path = dir / (name + ".cfg");
  if (!std::filesystem::exists(path)) path = dir / (name + ".dat");
  std::ifstream in(path);
  if (!in) {
    if (err) *err = "economy file missing: " + (dir / (name + ".cfg")).string();
    return false;
  }
  std::string line;
  while (std::getline(in, line)) {
    if (const size_t comment = line.find(';'); comment != std::string::npos) line.resize(comment);
    std::istringstream ss(line);
    std::string key, word;
    if (!(ss >> key)) continue;
    std::transform(key.begin(), key.end(), key.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
    std::vector<std::string> vals;
    while (ss >> word) vals.push_back(word);
    out[key] = std::move(vals);
  }
  return true;
}

struct Reader {
  const Keys& k;
  std::string file;
  std::string* err;
  bool ok = true;
  const std::vector<std::string>* get(const char* key, size_t count) {
    std::string lk = key;
    std::transform(lk.begin(), lk.end(), lk.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
    const auto it = k.find(lk);
    if (it == k.end() || it->second.size() < count) {
      if (ok && err) *err = file + ": key " + key + " missing or incomplete";
      ok = false;
      return nullptr;
    }
    return &it->second;
  }
  int num(const char* key, size_t index = 0, size_t count = 1) {
    const auto* values = get(key, count);
    return values ? std::atoi((*values)[index].c_str()) : 0;
  }
};
// resource.cfg: "N Type Name O Ob P Pb C Cb F Fb Restore" per line, entry N
bool readResources(const std::filesystem::path& dir, std::array<ResourceInfo, CityEconomy::kResources>& out,
                   std::string* err) {
  std::filesystem::path path = dir / "resource.cfg";
  std::ifstream in(path);
  if (!in) {
    if (err) *err = "economy file missing: " + (dir / "resource.cfg").string();
    return false;
  }
  out = {};
  std::string line;
  while (std::getline(in, line)) {
    if (const size_t comment = line.find(';'); comment != std::string::npos) line.resize(comment);
    std::istringstream ss(line);
    int number = 0;
    ResourceInfo resource;
    if (!(ss >> number)) continue;
    int basic[4] = {};
    if (!(ss >> resource.type >> resource.name >> resource.share[0] >> basic[0] >> resource.share[1] >> basic[1] >>
          resource.share[2] >> basic[2] >> resource.share[3] >> basic[3] >> resource.restore) ||
        number < 0 || number >= CityEconomy::kResources) {
      if (err) *err = "resource: bad line \"" + line + "\"";
      return false;
    }
    for (int k = 0; k < 4; ++k) resource.basic[size_t(k)] = basic[k] != 0;
    out[size_t(number)] = std::move(resource);
  }
  return true;
}
}  // namespace

CityEconomy::CityEconomy(std::function<int(int, int)> random) : random_(std::move(random)) {
  if (!random_) random_ = [](int lo, int hi) { return lo + std::rand() % (hi - lo + 1); };
}

bool CityEconomy::load(const std::string& dir, std::string* err) {
  loaded_ = false;
  Keys pk;
  if (!readKeys(dir, "prices", pk, err)) return false;
  Reader reader{pk, "prices", err};
  PriceParams prices;
  for (int i = 0; i < 5; ++i) {
    const std::string key = "Range" + std::to_string(i + 1);
    prices.rangeAmount[size_t(i)] = uint32_t(reader.num(key.c_str(), 0, 2));
    prices.rangePercent[size_t(i)] = reader.num(key.c_str(), 1, 2);
  }
  prices.maxRangePercent = reader.num("MaxRange");
  prices.war = reader.num("MaxXwar");
  prices.random = reader.num("MaxXrandom");
  prices.adjust = reader.num("MaxXadjust");
  prices.food = reader.num("MaxXfood");
  prices.cityUsed = reader.num("MaxXCityUsed");
  prices.missionStart = uint32_t(reader.num("MissionStartAmount"));
  prices.missionStop = uint32_t(reader.num("MissionStopAmount"));
  prices.missionMin = reader.num("MissionPercentage", 0, 2);
  prices.missionMax = reader.num("MissionPercentage", 1, 2);
  prices.refineryBonus = reader.num("RefineryBonus");
  prices.refinedKoeff = reader.num("RefinedMaterialPriceKoeff");
  prices.transportOwn = reader.num("RefineryTransport", 0, 2);
  prices.transportOther = reader.num("RefineryTransport", 1, 2);
  for (int i = 0; i < 6; ++i) prices.upgradePrices[size_t(i)] = reader.num("UpgradePrices", size_t(i), 6);
  // CalcSeconds: own key (the 900 s are code in the original server); the original price file has none
  prices.calcSeconds = pk.count("calcseconds") ? std::max(1, reader.num("CalcSeconds")) : 900;
  // BonusSeconds / BonusKeepDays: own keys (the original server: s per day, CITIES ring of 0xB4 days)
  prices.bonusSeconds = pk.count("bonusseconds") ? std::max(1, reader.num("BonusSeconds")) : 86400;
  prices.bonusKeepDays = pk.count("bonuskeepdays") ? std::max(1, reader.num("BonusKeepDays")) : 180;
  if (!reader.ok) return false;
  std::array<ResourceInfo, kResources> res{};
  if (!readResources(dir, res, err)) return false;
  std::array<CityState, kCities> cs{};
  for (int c = 0; c < kCities; ++c) {
    Keys ck;
    if (!readKeys(dir, kFiles[size_t(c)], ck, err)) return false;
    Reader cr{ck, kFiles[size_t(c)], err};
    CityState& city = cs[size_t(c)];
    if (const auto* name = cr.get("Name", 1)) city.name = (*name)[0];
    city.resources = uint32_t(cr.num("Resources"));
    city.base = {cr.num("Oxidant"), cr.num("Catalist"), cr.num("Compound"), cr.num("Food")};
    city.usage = 0;  // the original server: = 0, then the logged-in players of the city (Server::countCityPlayers)
    city.stock.fill(city.resources);
    if (!cr.ok) return false;
  }
  params = prices;
  cities_ = cs;
  resources_ = res;
  events_.clear();
  loaded_ = true;
  calc();
  for (CityState& city : cities_) {  // no earlier prices yet
    city.prevBuy = city.buy;
    city.prevSell = city.sell;
  }
  checkMissions(false);
  return true;
}

int CityEconomy::basicIdent(int kind) {
  if (kind < 0 || kind > 3) return 0;
  bool any = false;
  for (const ResourceInfo& resource : resources_) any = any || resource.basic[size_t(kind)];
  if (!any) return 0;
  int steps = std::max(1, random_(1, 30)), ware = 0;  // own guard: a test random outside 1..30 must not loop forever
  while (steps != 0) {  // the first step leaves entry 0; after 255 the walk starts again at 0
    ware = ware < kResources - 1 ? ware + 1 : 0;
    if (resources_[size_t(ware)].basic[size_t(kind)]) --steps;
  }
  return ware;
}

int32_t CityEconomy::missionPrice(const CityState& city, int ware) {
  double worth = 0.0;
  for (int k = 0; k < 4; ++k) worth += double(resource(ware).share[size_t(k)]) * city.buy[size_t(k)];
  const int percent = random_(params.missionMin, params.missionMax);
  return roundi(worth / 100.0 * percent / 100.0 + worth / 100.0);
}

void CityEconomy::checkMissions(bool report) {
  for (int c = 0; c < kMissionCities; ++c) {
    CityState& city = cities_[size_t(c)];
    city.ended = {};
    for (int k = 0; k < 4; ++k) {
      CityMissionState& mission = city.missions[size_t(k)];
      if (mission.rest < 1 && mission.ware != 0) {  // fulfilled
        if (report) events_.push_back({c + 1, mission.ware, true, 0, 0});
        mission = {};
      } else if (city.stock[size_t(k)] < params.missionStart && mission.ware == 0) {
        const int ware = basicIdent(k);
        const int share = resource(ware).share[size_t(k)];
        if (ware == 0 || share == 0) continue;  // own guard: no goods for k (the original divides by the share)
        mission.ware = uint8_t(ware);
        mission.rest = roundi(double(int32_t(params.missionStop - city.stock[size_t(k)])) * 100.0 / share);
        mission.price = missionPrice(city, ware);
        if (report) events_.push_back({c + 1, mission.ware, false, mission.rest, mission.price});
      } else if (mission.rest != 0 && report) {  // running: announced again
        events_.push_back({c + 1, mission.ware, false, mission.rest, mission.price});
      }
    }
  }
  ++changes_;
}

// the original server (server)
void CityEconomy::calc() {
  const PriceParams& prices = params;
  for (int c = 0; c < kCities; ++c) {
    CityState& city = cities_[size_t(c)];
    bool atWar = false;
    for (bool cityWar : city.war) atWar = atWar || cityWar;
    const double war = atWar ? prices.war / 100.0 + 1.0 : 1.0;
    const int spread = c < 4 ? prices.random : prices.random * 2;  // pirate cities (index 4, 5): twice
    const double randomFactor = random_(-spread, spread) / 100.0 + 1.0;
    double adjust = prices.adjust / 100.0;
    if (c > 3) adjust += adjust;
    const double foodFactor =
        city.stock[3] < prices.rangeAmount[0] ? prices.food / 100.0 + 1.0 : 1.0;  // food before the consumption
    for (int k = 0; k < 4; ++k) {
      uint32_t& st = city.stock[size_t(k)];
      st -= static_cast<uint32_t>(roundi(double(st) * (double(city.usage) * prices.cityUsed / 10000.0)));
      // **assumption** A245: above Range5 the MaxRange factor (the loop's fall-through leaves 0 in the decompilation)
      int rangePercent = prices.maxRangePercent;
      for (int i = 0; i < 5; ++i)
        if (st < prices.rangeAmount[size_t(i)]) {
          rangePercent = prices.rangePercent[size_t(i)];
          break;
        }
      const double basePrice = double(city.base[size_t(k)]) * rangePercent / 100.0;
      double buy = (1.0 - adjust) * basePrice * randomFactor, sell = (adjust + 1.0) * basePrice * randomFactor;
      if (k == 2) {
        buy *= war;
        sell *= foodFactor * war;
      }   // compound: war (both), food shortage (sell)
      else if (k == 3) {
        buy *= foodFactor;
        sell *= foodFactor * foodFactor;
      }  // food: shortage on the buy, twice on the sell
      else
        sell *= foodFactor;
      city.prevBuy[size_t(k)] = city.buy[size_t(k)];
      city.prevSell[size_t(k)] = city.sell[size_t(k)];
      city.buy[size_t(k)] = roundi(buy);
      city.sell[size_t(k)] = roundi(sell);
    }
  }
  ++changes_;
}

int64_t CityEconomy::transportRevenue(int sel, const std::vector<std::pair<int, int>>& goods) {
  if (sel < 1 || sel > kCities) return 0;
  double sum = 0;
  for (const auto& [id, units] : goods) {
    if (units <= 0) continue;
    const CityState& city = cities_[size_t(sel - 1)];
    double price = 0;
    for (int k = 0; k < 4; ++k) {
      const int32_t unitPrice = city.missions[size_t(k)].ware != 0 && city.missions[size_t(k)].ware == (id & 0xFF)
                                    ? city.missions[size_t(k)].price
                                    : city.buy[size_t(k)];
      price += double(units) * double(resource(id).share[size_t(k)]) * double(unitPrice) / 10000.0;
    }
    sum += double(std::llround(price)) * double(params.refinedKoeff) / 10.0;
    trade(sel, true, {}, id & 0xFF, units);  // the missions only (parts 0)
  }
  return sum > 0 ? std::llround(sum) : 0;
}

void CityEconomy::trade(int sel, bool sold, const std::array<int, 4>& parts, int ware, int amount) {
  if (sel < 1 || sel > kCities) return;
  CityState& city = cities_[size_t(sel - 1)];
  if (sold && ware != 0)
    for (CityMissionState& mission : city.missions)
      if (mission.ware == ware) {
        if (mission.rest - (amount & 0xFFFF) < 1) {  // the 16-bit amount of the message
          events_.push_back({sel, mission.ware, true, 0, 0});
          for (CityMissionState& ended : city.ended)
            if (ended.ware == 0) {
              ended = mission;
              break;
            }
          mission = {};
        } else {
          mission.rest -= amount & 0xFFFF;
        }
      }
  for (int k = 0; k < 4; ++k) {
    const int64_t stock = int64_t(city.stock[size_t(k)]) + (sold ? 1 : -1) * int64_t(parts[size_t(k)]);
    city.stock[size_t(k)] = uint32_t(std::clamp<int64_t>(stock, 0, int64_t{UINT32_MAX}));
  }
  ++changes_;
}

bool CityEconomy::tick(int64_t wallSeconds) {
  if (!loaded_) return false;
  if (lastCalc_ < 0) lastCalc_ = wallSeconds;
  if (wallSeconds - lastCalc_ > params.calcSeconds) {  // 900 < now -
    calc();
    checkMissions(true);
    lastCalc_ = wallSeconds;
    return true;
  }
  return false;
}

}  // namespace sarac::server
