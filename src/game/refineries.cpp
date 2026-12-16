#include "game/refineries.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>

#include "core/catalog.h"
#include "core/textfile.h"

namespace sarac {

bool toggleFastLevelDelays() {
  static bool fast = false;  // DAT_00643908
  fast = !fast;
  static const int kSlow[4] = {0x2A30, 0x5460, 0xA8C0, 0x15180};
  for (int i = 0; i < 4; ++i) kLevelDelayS[i + 1] = fast ? 0x3C : kSlow[i];
  return fast;
}


bool loadRefineries(const Vfs& vfs, RefineryData& out) {
  out = {};
  auto lines = loadTextLines(vfs, "OBJECT\\REFINERY\\REFINERY.TXT");
  if (!lines) return false;
  Refinery* r = nullptr;
  for (const std::string& raw : *lines) {
    std::istringstream ss(raw);
    std::string k;
    if (!(ss >> k)) continue;
    if (k == "MainRefineryObjectName") ss >> out.mainObject;
    else if (k == "RefinBoxLevel0ObjectName") ss >> out.boxLevel0Object;
    else if (k == "RefinBoxLevelLargeObjectName") ss >> out.boxLargeObject;
    else if (k == "RefinTorpedoPlatformPresTowerObjectName") ss >> out.towerObject;
    else if (k == "RefinTorpedoPlatformNonPresTowerObjectName") ss >> out.platformObject;
    else if (k == "BeginRefinery") { out.refineries.push_back({}); r = &out.refineries.back(); }
    else if (!r) continue;
    else if (k == "X") { int v = 0; ss >> v; r->x = v * 100; }
    else if (k == "Z") { int v = 0; ss >> v; r->z = v * 100; }
    else if (k == "DirXZ") {  // "(dx,dz)", normalised to 1024 (FUN_00553290(10))
      std::string rest;
      std::getline(ss, rest);
      int dx = 0, dz = 0;
      if (const auto q = rest.find('('); q != std::string::npos) std::sscanf(rest.c_str() + q, "( %d , %d )", &dx, &dz);
      const double l = std::sqrt(double(dx) * dx + double(dz) * dz);
      if (l > 0) { r->dirX = int(std::lround(dx * 1024.0 / l)); r->dirZ = int(std::lround(dz * 1024.0 / l)); }
    } else if (k == "RefineryName") ss >> r->name;
    else if (k == "RefinBoxPlace" || k == "TorpedoPlatformPlace") {
      int a = 0, b = 0;
      ss >> a >> b;
      RefineryPlace p;
      p.torpedo = k == "TorpedoPlatformPlace";
      if (!p.torpedo && !(ss >> p.level)) p.level = 0;
      const int ox = r->dirX * b * 100 + r->dirZ * a * 100, oz = r->dirX * a * 100 - r->dirZ * b * 100;
      p.x = r->x + (ox >> 10);
      p.z = r->z + (oz >> 10);
      if (r->places.size() < 30) r->places.push_back(p);  // "0x1d < count" -> error (30 incl. the main object)
    } else if (k == "OwnCity") {
      for (int c; ss >> c;) r->ownerMask |= 1u << (c - 1);
    } else if (k == "EndRefinery") r = nullptr;
  }
  return !out.refineries.empty();
}

namespace {
const RefineryPlace* unitOfLevel(const Refinery& r, int level) {  // FUN_00517a50
  for (const RefineryPlace& p : r.places)
    if (!p.torpedo && p.level == level) return &p;
  return nullptr;
}
}  // namespace

int Refinery::level() const {
  int l = 0;
  while (l < 5 && unitOfLevel(*this, l + 1)) ++l;
  return l;
}

int Refinery::activeLevel(long long nowS) const {
  const RefineryPlace* first = unitOfLevel(*this, 1);
  if (!first) return 0;
  long long ready = first->placedS;
  for (int i = 0; i < 5; ++i) {
    const RefineryPlace* u = unitOfLevel(*this, i + 1);
    if (!u) return i;
    if (u->placedS > nowS) return i;  // set in the future ("Bad SetTime in REFINERY_BOX_PLATFORM" beyond 30 s)
    ready = std::max(ready, u->placedS) + kLevelDelayS[i];
    if (nowS < ready) return i;
  }
  return 5;
}

bool canSellToCity(const Refinery& r, int homeCity, long long nowS) {  // FUN_00517bb0
  return r.state == 1 && r.activeLevel(nowS) > 3 && homeCity >= 1 && homeCity <= 4 &&
         ((r.ownerMask >> (homeCity - 1)) & 1);
}

int refineryGroup(const CatalogItem& it) {
  switch (goodsTypeCode(it)) {
    case 0: return 2;
    case 1: return 4;
    case 2: case 3: return 3;
    case 4: return 1;
    case 5: return 5;
    default: return -1;
  }
}

bool refineryAccepts(const CatalogItem& it, bool packed, bool customer, int level) {
  if (packed && customer) return false;
  const int g = refineryGroup(it);
  return g >= 0 && g <= level;
}

// FUN_00517c00: 225000 at level 5, else 175000, minus the repair price of every unit (FUN_00514b80), except a
// level-5 unit costing 50000 or more; at least 1. Account +0x84 = 0 offline.
int cityPrice(const Refinery& r, const Catalog& cat) {
  if (r.state != 1) return -1;
  const int level = r.level();
  int price = level == 5 ? 225000 : 175000;
  for (const RefineryPlace& p : r.places) {
    if (p.torpedo || p.level == 0 || p.level > level) continue;
    int rate = 0;
    const std::string kw = "REFINERY_BOX_" + std::to_string(p.level);
    for (const CatalogItem& it : cat.items)
      if (it.keyword == kw) rate = it.numbers.empty() ? 0 : it.numbers[0];
    const int d = boxRepairPrice(p, rate);
    if (p.level != 5 || d < 50000) price -= d;
  }
  return std::max(1, price);
}

int boxRepairPrice(const RefineryPlace& p, int rate) {
  if (p.torpedo || p.level == 0) return -1;
  const int pts = p.damage / 10000;
  if (pts == 0) return 0;
  return std::max(1, 500 * pts * rate / 100);
}

bool damageBox(Refinery& r, int place, int points, bool* lostOwn, int maxPoints) {
  if (lostOwn) *lostOwn = false;
  if (place < 0 || place >= int(r.places.size())) return false;
  RefineryPlace& p = r.places[size_t(place)];
  if (p.torpedo || p.level == 0 || points <= 0) return false;
  const int d = p.damage / 10000 + points;
  if (d < maxPoints) {
    p.damage = d * 10000;
    return false;
  }
  if (p.level == 1) {  // FUN_00517430(0) + FUN_00514300: the refinery is free again
    if (lostOwn) *lostOwn = r.state == 1;
    r.state = 0;
    r.ownerCity = 0;
  }
  p.level = 0;
  p.damage = 0;
  return true;
}

void sellToCity(Refinery& r, int homeCity) {
  r.state = 3;
  r.ownerCity = homeCity;
  for (RefineryPlace& p : r.places)
    if (!p.torpedo && p.level == 5) p.level = 0;
}

int placeRefineryBox(Refinery& r, int place, int boxLevel, bool stopped, bool* claimed, long long nowS) {
  if (claimed) *claimed = false;
  if (place < 0 || place >= int(r.places.size()) || r.places[size_t(place)].torpedo) return 216;
  if (r.places[size_t(place)].level != 0) return 218;  // +0x3C != 0: "Gewählte Plattform ... wird bereits genutzt"
  if (!stopped) return 140;                           // Player+0x154 != 0: "Du mußt anhalten, ..."
  if (r.state != 0 && r.state != 1) return 227;      // network: "Raffinerie wird bereits genutzt"
  for (const RefineryPlace& p : r.places)             // a unit of this level is there already
    if (!p.torpedo && p.level == boxLevel) return 225;
  if (boxLevel != 1 && r.state != 1) return 602;     // REFINERY_BOX_1 first (texts 602/603)
  r.places[size_t(place)].level = boxLevel;           // REFIN_BOX_WEAPON reaches the platform (FUN_0051a110)
  r.places[size_t(place)].placedS = nowS;             // FUN_00516e90 -> FUN_00514730(level, FUN_0045adf0())
  if (r.state == 0 && boxLevel == 1) {                // FUN_005173b0(1, 1): the player owns the refinery
    r.state = 1;
    if (claimed) *claimed = true;
  }
  return 0;
}

int placeTorpedoTower(Refinery& r, int place, bool stopped) {
  if (place < 0 || place >= int(r.places.size()) || !r.places[size_t(place)].torpedo) return 240;
  if (r.places[size_t(place)].level != 0) return 241;  // platform +0x4C: tower present
  if (!stopped) return 140;                            // Player+0x154
  if (r.state == 0) return 602;                        // "Eine Level-1-Kontrolleinheit muß plaziert sein, ..."
  if (r.state != 1) return 227;                        // single player: only the own refinery
  return 0;                                            // the tower weapon object is launched (World)
}

bool towerArrived(Refinery& r, int place, int damagePoints) {
  if (place < 0 || place >= int(r.places.size()) || r.state != 1) return false;
  RefineryPlace& p = r.places[size_t(place)];
  if (!p.torpedo || p.level != 0) return false;
  p.level = 1;
  p.damage = std::clamp(damagePoints, 0, kTowerHitPoints - 1) * 10000;
  return true;
}

bool damageTower(Refinery& r, int place, int points, int maxPoints) {
  if (place < 0 || place >= int(r.places.size())) return false;
  RefineryPlace& p = r.places[size_t(place)];
  if (!p.torpedo || p.level == 0 || points <= 0) return false;
  const int d = p.damage / 10000 + points;
  if (d < maxPoints) {  // the original server: damage + hit < MaxTorpedoTowerDamage
    p.damage = d * 10000;
    return false;
  }
  p.level = 0;  // FUN_005160e0: tower object removed, empty platform model
  p.damage = 0;
  return true;
}

int towerRepairPrice(const RefineryPlace& p, int repairRate) {
  if (!p.torpedo || p.level == 0) return -1;
  const int pts = p.damage / 10000;
  if (pts == 0) return 0;
  // FUN_005161d0: a WEAPON_TORPEDO_TOWER device (factory code 0x44 = KLP ordinal + 26, like REFINERY_BOX_1 = 0x3B)
  // gets damage durability (vtable +0x1B0 = 150) * pts / DAT_005d991c (150) * 10000 = pts * 10000 -> its repair price
  const int price = 500 * pts * repairRate / 100;
  return std::max(1, price);
}

int RefineryEconomy::deposit(int itemId, int units) {
  units = std::min(units, kCapacity - totalUnits());  // FUN_00508b10: clipped to the free capacity
  if (units <= 0) return 0;
  for (auto& g : goods)
    if (g.first == itemId) { g.second += units; return units; }
  if (int(goods.size()) >= kMaxGoods) return 0;
  goods.push_back({itemId, units});
  return units;
}

int RefineryEconomy::totalUnits() const {
  int n = 0;
  for (const auto& g : goods) n += g.second;
  return n;
}

int RefineryEconomy::take(size_t entry, int units) {
  if (entry >= goods.size() || units <= 0) return 0;
  const int n = std::min(units, goods[entry].second);
  goods[entry].second -= n;
  if (goods[entry].second <= 0) goods.erase(goods.begin() + long(entry));
  return n;
}

int RefineryEconomy::resource(const Catalog& cat, int k) const {
  // FUN_00510150: the entry is split into containers (fill <= capacity +0x244), each packed (+0xC8 = 1,
  // FUN_0042dd90): +0x184 = FUN_0042dc90 = p_k (+0x1B8.., stored x w*h*3) * 2 * fill / capacity
  long long sum = points[k];
  for (const auto& [id, units] : goods)
    if (const CatalogItem* it = cat.find(id); it && it->fillMax > 0) {
      const long long stored = (long long)it->price[size_t(k)] * 3 * it->w * it->h;
      for (int rest = units; rest > 0;) {
        const int chunk = std::min(rest, it->fillMax);
        sum += stored * 2 * chunk / it->fillMax;
        rest -= chunk;
      }
    }
  return int(sum);
}

int RefineryEconomy::cost(const Catalog& cat, const CatalogItem& product, int k) {
  int c = product.price[size_t(k)];  // KLP group 1 (+0x38..)
  // launchers (vtable 0x59619c +0x184 = FUN_0042e7f0): own +0x1B8 + built-in magazine (+0xB0, vtable 0x590d70) +0x1C8
  // -> FUN_0042a7c0: LAUNCHER_DEVICE template of the owner +0x278 -> KLP_UPGRADED_SIMPLE_CARTRIDGE template +0x1B8
  if (product.launcher)
    if (const CatalogItem* cart = cat.find(product.cartridgeId)) c += cart->price[size_t(k)];
  return c;
}

void RefineryEconomy::order(int itemId, int count) {
  if (count > 0) queue.push_back({itemId, count});
}

int RefineryEconomy::producedCount() const {
  int n = 0;
  for (const auto& o : produced) n += o.count;
  return n;
}

bool RefineryEconomy::produce(const Catalog& cat, bool* full, int refinedMaterialId) {
  if (full) *full = false;
  if (queue.empty()) return false;
  int r[3] = {resource(cat, 0), resource(cat, 1), resource(cat, 2)};
  bool any = false;
  auto addProduced = [&](int id, int n, int mask) {  // FUN_005110c0: merge with an equal entry (id, mask, +0x18)
    for (auto& o : produced)
      if (o.itemId == id && o.mask == mask) { o.count += n; return; }
    produced.push_back({id, n, mask});
  };
  while (!queue.empty()) {
    if (producedCount() >= kMaxProduced) { if (full) *full = true; break; }  // FUN_00511150(1) >= 0x48
    RefineryOrder& o = queue.front();
    const CatalogItem* it = cat.find(o.itemId);
    if (!it) { queue.erase(queue.begin()); continue; }
    const int c[3] = {cost(cat, *it, 0), cost(cat, *it, 1), cost(cat, *it, 2)};
    if (r[0] >= c[0] * o.count && r[1] >= c[1] * o.count && r[2] >= c[2] * o.count) {  // the whole order
      for (int k = 0; k < 3; ++k) r[k] -= c[k] * o.count;
      addProduced(o.itemId, o.count, o.mask);
      queue.erase(queue.begin());
      any = true;
      continue;
    }
    int made = 0;  // piece by piece (FUN_00511390(1) / FUN_005113f0(1))
    while (made < o.count && r[0] >= c[0] && r[1] >= c[1] && r[2] >= c[2]) {
      for (int k = 0; k < 3; ++k) r[k] -= c[k];
      ++made;
    }
    if (made > 0) {
      addProduced(o.itemId, made, o.mask);
      o.count -= made;
      any = true;
    }
    break;
  }
  if (!any) return false;
  // FUN_00510a50: the raw goods are used up; p1..p3 leftovers kept (+0x118..); p4 of the goods (except refined
  // material itself, type 0x20) + leftover -> refined material units p4 / 2 (FUN_00510c90 / FUN_0042ddc0)
  long long p4 = points[3];
  int refinedUnits = 0;
  for (const auto& [id, units] : goods) {
    if (id == refinedMaterialId) { refinedUnits += units; continue; }
    if (const CatalogItem* g = cat.find(id); g && g->fillMax > 0) p4 += (long long)g->price[3] * 6 * g->w * g->h * units / g->fillMax;
  }
  goods.clear();
  for (int k = 0; k < 3; ++k) points[k] = r[k];
  points[3] = 0;
  refinedUnits += int(p4 / 2);
  if (refinedUnits > 0) goods.push_back({refinedMaterialId, refinedUnits});
  return true;
}

}  // namespace sarac
