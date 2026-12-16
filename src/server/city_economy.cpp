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
int32_t roundi(double v) { return static_cast<int32_t>(std::nearbyint(v)); }

using Keys = std::map<std::string, std::vector<std::string>>;  // lower-case key -> values

// "Key value [value ...]" lines, ';' comment (own configuration format)
bool readKeys(const std::filesystem::path& dir, const std::string& name, Keys& out, std::string* err) {
  std::filesystem::path p = dir / (name + ".cfg");
  if (!std::filesystem::exists(p)) p = dir / (name + ".dat");
  std::ifstream in(p);
  if (!in) {
    if (err) *err = "economy file missing: " + (dir / (name + ".cfg")).string();
    return false;
  }
  std::string line;
  while (std::getline(in, line)) {
    if (const size_t c = line.find(';'); c != std::string::npos) line.resize(c);
    std::istringstream ss(line);
    std::string key, v;
    if (!(ss >> key)) continue;
    std::transform(key.begin(), key.end(), key.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
    std::vector<std::string> vals;
    while (ss >> v) vals.push_back(v);
    out[key] = std::move(vals);
  }
  return true;
}

struct Reader {
  const Keys& k;
  std::string file;
  std::string* err;
  bool ok = true;
  const std::vector<std::string>* get(const char* key, size_t n) {
    std::string lk = key;
    std::transform(lk.begin(), lk.end(), lk.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
    const auto it = k.find(lk);
    if (it == k.end() || it->second.size() < n) {
      if (ok && err) *err = file + ": key " + key + " missing or incomplete";
      ok = false;
      return nullptr;
    }
    return &it->second;
  }
  int num(const char* key, size_t i = 0, size_t n = 1) {
    const auto* v = get(key, n);
    return v ? std::atoi((*v)[i].c_str()) : 0;
  }
};
// resource.cfg: "N Type Name O Ob P Pb C Cb F Fb Restore" per line, entry N
bool readResources(const std::filesystem::path& dir, std::array<ResourceInfo, CityEconomy::kResources>& out,
                   std::string* err) {
  std::filesystem::path p = dir / "resource.cfg";
  std::ifstream in(p);
  if (!in) {
    if (err) *err = "economy file missing: " + (dir / "resource.cfg").string();
    return false;
  }
  out = {};
  std::string line;
  while (std::getline(in, line)) {
    if (const size_t c = line.find(';'); c != std::string::npos) line.resize(c);
    std::istringstream ss(line);
    int n = 0;
    ResourceInfo r;
    if (!(ss >> n)) continue;
    int b[4] = {};
    if (!(ss >> r.type >> r.name >> r.share[0] >> b[0] >> r.share[1] >> b[1] >> r.share[2] >> b[2] >> r.share[3] >> b[3] >>
          r.restore) ||
        n < 0 || n >= CityEconomy::kResources) {
      if (err) *err = "resource: bad line \"" + line + "\"";
      return false;
    }
    for (int k = 0; k < 4; ++k) r.basic[size_t(k)] = b[k] != 0;
    out[size_t(n)] = std::move(r);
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
  Reader r{pk, "prices", err};
  PriceParams p;
  for (int i = 0; i < 5; ++i) {
    const std::string key = "Range" + std::to_string(i + 1);
    p.rangeAmount[size_t(i)] = uint32_t(r.num(key.c_str(), 0, 2));
    p.rangePercent[size_t(i)] = r.num(key.c_str(), 1, 2);
  }
  p.maxRangePercent = r.num("MaxRange");
  p.war = r.num("MaxXwar");
  p.random = r.num("MaxXrandom");
  p.adjust = r.num("MaxXadjust");
  p.food = r.num("MaxXfood");
  p.cityUsed = r.num("MaxXCityUsed");
  p.missionStart = uint32_t(r.num("MissionStartAmount"));
  p.missionStop = uint32_t(r.num("MissionStopAmount"));
  p.missionMin = r.num("MissionPercentage", 0, 2);
  p.missionMax = r.num("MissionPercentage", 1, 2);
  p.refineryBonus = r.num("RefineryBonus");
  p.refinedKoeff = r.num("RefinedMaterialPriceKoeff");
  p.transportOwn = r.num("RefineryTransport", 0, 2);
  p.transportOther = r.num("RefineryTransport", 1, 2);
  for (int i = 0; i < 6; ++i) p.upgradePrices[size_t(i)] = r.num("UpgradePrices", size_t(i), 6);
  // CalcSeconds: own key (the 900 s are code in the original server); the original price file has none
  p.calcSeconds = pk.count("calcseconds") ? std::max(1, r.num("CalcSeconds")) : 900;
  // BonusSeconds / BonusKeepDays: own keys (the original server: s per day, CITIES ring of 0xB4 days)
  p.bonusSeconds = pk.count("bonusseconds") ? std::max(1, r.num("BonusSeconds")) : 86400;
  p.bonusKeepDays = pk.count("bonuskeepdays") ? std::max(1, r.num("BonusKeepDays")) : 180;
  if (!r.ok) return false;
  std::array<ResourceInfo, kResources> res{};
  if (!readResources(dir, res, err)) return false;
  std::array<CityState, kCities> cs{};
  for (int c = 0; c < kCities; ++c) {
    Keys ck;
    if (!readKeys(dir, kFiles[size_t(c)], ck, err)) return false;
    Reader cr{ck, kFiles[size_t(c)], err};
    CityState& s = cs[size_t(c)];
    if (const auto* n = cr.get("Name", 1)) s.name = (*n)[0];
    s.resources = uint32_t(cr.num("Resources"));
    s.base = {cr.num("Oxidant"), cr.num("Catalist"), cr.num("Compound"), cr.num("Food")};
    s.usage = 0;  // the original server: = 0, then the logged-in players of the city (Server::countCityPlayers)
    s.stock.fill(s.resources);
    if (!cr.ok) return false;
  }
  params = p;
  cities_ = cs;
  resources_ = res;
  events_.clear();
  loaded_ = true;
  calc();
  for (CityState& c : cities_) {  // no earlier prices yet
    c.prevBuy = c.buy;
    c.prevSell = c.sell;
  }
  checkMissions(false);
  return true;
}

int CityEconomy::basicIdent(int k) {
  if (k < 0 || k > 3) return 0;
  bool any = false;
  for (const ResourceInfo& r : resources_) any = any || r.basic[size_t(k)];
  if (!any) return 0;
  int n = std::max(1, random_(1, 30)), i = 0;  // own guard: a test random outside 1..30 must not loop forever
  while (n != 0) {  // the first step leaves entry 0; after 255 the walk starts again at 0
    i = i < kResources - 1 ? i + 1 : 0;
    if (resources_[size_t(i)].basic[size_t(k)]) --n;
  }
  return i;
}

int32_t CityEconomy::missionPrice(const CityState& c, int ware) {
  double q = 0.0;
  for (int k = 0; k < 4; ++k) q += double(resource(ware).share[size_t(k)]) * c.buy[size_t(k)];
  const int r = random_(params.missionMin, params.missionMax);
  return roundi(q / 100.0 * r / 100.0 + q / 100.0);
}

void CityEconomy::checkMissions(bool report) {
  for (int c = 0; c < kMissionCities; ++c) {
    CityState& s = cities_[size_t(c)];
    s.ended = {};
    for (int k = 0; k < 4; ++k) {
      CityMissionState& m = s.missions[size_t(k)];
      if (m.rest < 1 && m.ware != 0) {  // fulfilled
        if (report) events_.push_back({c + 1, m.ware, true, 0, 0});
        m = {};
      } else if (s.stock[size_t(k)] < params.missionStart && m.ware == 0) {
        const int w = basicIdent(k);
        const int share = resource(w).share[size_t(k)];
        if (w == 0 || share == 0) continue;  // own guard: no goods for k (the original divides by the share)
        m.ware = uint8_t(w);
        m.rest = roundi(double(int32_t(params.missionStop - s.stock[size_t(k)])) * 100.0 / share);
        m.price = missionPrice(s, w);
        if (report) events_.push_back({c + 1, m.ware, false, m.rest, m.price});
      } else if (m.rest != 0 && report) {  // running: announced again
        events_.push_back({c + 1, m.ware, false, m.rest, m.price});
      }
    }
  }
  ++changes_;
}

// the original server (server)
void CityEconomy::calc() {
  const PriceParams& p = params;
  for (int c = 0; c < kCities; ++c) {
    CityState& s = cities_[size_t(c)];
    bool atWar = false;
    for (bool w : s.war) atWar = atWar || w;
    const double war = atWar ? p.war / 100.0 + 1.0 : 1.0;
    const int spread = c < 4 ? p.random : p.random * 2;  // pirate cities (index 4, 5): twice
    const double r = random_(-spread, spread) / 100.0 + 1.0;
    double a = p.adjust / 100.0;
    if (c > 3) a += a;
    const double f = s.stock[3] < p.rangeAmount[0] ? p.food / 100.0 + 1.0 : 1.0;  // food before the consumption
    for (int k = 0; k < 4; ++k) {
      uint32_t& st = s.stock[size_t(k)];
      st -= static_cast<uint32_t>(roundi(double(st) * (double(s.usage) * p.cityUsed / 10000.0)));
      // **assumption** A245: above Range5 the MaxRange factor (the loop's fall-through leaves 0 in the decompilation)
      int m = p.maxRangePercent;
      for (int i = 0; i < 5; ++i)
        if (st < p.rangeAmount[size_t(i)]) { m = p.rangePercent[size_t(i)]; break; }
      const double b = double(s.base[size_t(k)]) * m / 100.0;
      double buy = (1.0 - a) * b * r, sell = (a + 1.0) * b * r;
      if (k == 2) { buy *= war; sell *= f * war; }   // compound: war (both), food shortage (sell)
      else if (k == 3) { buy *= f; sell *= f * f; }  // food: shortage on the buy, twice on the sell
      else sell *= f;
      s.prevBuy[size_t(k)] = s.buy[size_t(k)];
      s.prevSell[size_t(k)] = s.sell[size_t(k)];
      s.buy[size_t(k)] = roundi(buy);
      s.sell[size_t(k)] = roundi(sell);
    }
  }
  ++changes_;
}

int64_t CityEconomy::transportRevenue(int sel, const std::vector<std::pair<int, int>>& goods) {
  if (sel < 1 || sel > kCities) return 0;
  double sum = 0;
  for (const auto& [id, units] : goods) {
    if (units <= 0) continue;
    const CityState& c = cities_[size_t(sel - 1)];
    double price = 0;
    for (int k = 0; k < 4; ++k) {
      const int32_t p = c.missions[size_t(k)].ware != 0 && c.missions[size_t(k)].ware == (id & 0xFF)
                            ? c.missions[size_t(k)].price
                            : c.buy[size_t(k)];
      price += double(units) * double(resource(id).share[size_t(k)]) * double(p) / 10000.0;
    }
    sum += double(std::llround(price)) * double(params.refinedKoeff) / 10.0;
    trade(sel, true, {}, id & 0xFF, units);  // the missions only (parts 0)
  }
  return sum > 0 ? std::llround(sum) : 0;
}

void CityEconomy::trade(int sel, bool sold, const std::array<int, 4>& parts, int ware, int amount) {
  if (sel < 1 || sel > kCities) return;
  CityState& c = cities_[size_t(sel - 1)];
  if (sold && ware != 0)
    for (CityMissionState& m : c.missions)
      if (m.ware == ware) {
        if (m.rest - (amount & 0xFFFF) < 1) {  // the 16-bit amount of the message
          events_.push_back({sel, m.ware, true, 0, 0});
          for (CityMissionState& e : c.ended)
            if (e.ware == 0) {
              e = m;
              break;
            }
          m = {};
        } else {
          m.rest -= amount & 0xFFFF;
        }
      }
  for (int k = 0; k < 4; ++k) {
    const int64_t v = int64_t(c.stock[size_t(k)]) + (sold ? 1 : -1) * int64_t(parts[size_t(k)]);
    c.stock[size_t(k)] = uint32_t(std::clamp<int64_t>(v, 0, int64_t{UINT32_MAX}));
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
