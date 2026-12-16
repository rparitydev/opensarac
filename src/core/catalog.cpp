#include "core/catalog.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <sstream>

#include "core/textfile.h"
#include "core/vfs.h"

namespace sarac {
namespace {
std::string lower(std::string v) {
  for (char& c : v) c = char(std::tolower(static_cast<unsigned char>(c)));
  return v;
}

struct ToolInfo {
  const char* keyword;
  int textIndex;  // TEXT\TEXTS.GX$ line (display name)
  GoodsCategory cat;
  const char* icon;
  int w = 1, h = 1;     // cargo shape of state 0 ("_h" icon; state 1 = rotated "_v" if w != h), Create functions
  int installMask = 0;  // shape of state 2 ("_a", 1 cell is not modelled): slot flag mask (0x10 bay row 0, 2 armor,
                        // 8 oxygen, 4 power, 0x100 ducts; 0 = cargo only), FUN_0042aa40 / FUN_0042a080 / FUN_0042abc0
  int fillMax = 0;      // +0xA8 (vtable +0x244): shots / units; launchers: built-in cartridge (FUN_0042b080 param 13)
  Refill refill = Refill::None;  // vtable +0x44 kind
};
// Display names: TEXTS.GX$ 494..522 (order of the item names there); icons from object\ico.
const ToolInfo kTools[] = {
    {"LIGHT_TORPEDO_LAUNCHER", 494, GoodsCategory::Weapons, "launch_h", 2, 1, 0x10, 12, Refill::Launcher},
    {"LIGHT_TORPEDO_CARTRIDGE", 495, GoodsCategory::Weapons, "l_cart", 1, 1, 0x0, 12, Refill::Cartridge},
    {"SHOCK_TORPEDO_CARTRIDGE", 496, GoodsCategory::Weapons, "l_cart", 1, 1, 0x0, 12, Refill::Cartridge},
    {"SHOCK_TORPEDO_LAUNCHER", 494, GoodsCategory::Weapons, "launch_h", 2, 1, 0x10, 12, Refill::Launcher},
    {"HEAVY_TORPEDO_LAUNCHER", 497, GoodsCategory::Weapons, "heavy_h", 3, 1, 0x10, 1, Refill::Launcher},
    {"HEAVY_TORPEDO_CARTRIDGE", 498, GoodsCategory::Weapons, "hv_crt_h", 2, 1, 0x0, 1, Refill::Cartridge},
    {"HARPOON_LAUNCHER", 499, GoodsCategory::Weapons, "garp_h", 2, 1, 0x10, 12, Refill::Launcher},
    {"HARPOON_CARTRIDGE", 500, GoodsCategory::Weapons, "g_cart", 1, 1, 0x0, 12, Refill::Cartridge},
    {"COMBAT_MINES_LAUNCHER", 501, GoodsCategory::Weapons, "mines_h", 2, 1, 0x10, 5, Refill::Launcher},
    {"COMBAT_MINES_CARTRIDGE", 502, GoodsCategory::Weapons, "m_cart", 1, 1, 0x0, 5, Refill::Cartridge},
    {"FLOATING_MINES_LAUNCHER", 501, GoodsCategory::Weapons, "mines_h", 2, 1, 0x10, 5, Refill::Launcher},
    {"FLOATING_MINES_CARTRIDGE", 503, GoodsCategory::Weapons, "m_cart", 1, 1, 0x0, 5, Refill::Cartridge},
    {"DEPTH_CHARGER_LAUNCHER", 501, GoodsCategory::Weapons, "mines_h", 2, 1, 0x10, 5, Refill::Launcher},
    {"DEPTH_CHARGER_CARTRIDGE", 504, GoodsCategory::Weapons, "m_cart", 1, 1, 0x0, 5, Refill::Cartridge},
    {"NET_ARRAY_LAUNCHER", 505, GoodsCategory::Weapons, "ntlaun_h", 2, 1, 0x10, 3, Refill::Launcher},
    {"NET_ARRAY_CARTRIDGE", 506, GoodsCategory::Weapons, "nt_crt", 1, 1, 0x0, 3, Refill::Cartridge},
    {"WEAPON_TORPEDO_TOWER", 301, GoodsCategory::ControlUnits, "tortow_h", 3, 2, 0x10},
    {"LIGHT_ARMOR", 507, GoodsCategory::Equipment, "bronya_1", 2, 2, 0x2},
    {"MEDIUM_ARMOR", 508, GoodsCategory::Equipment, "bronya_2", 2, 2, 0x2},
    {"HARD_ARMOR", 509, GoodsCategory::Equipment, "bronya_3", 2, 2, 0x2},
    {"ACCELERATING_DUCTS", 510, GoodsCategory::Equipment, "accel_st", 1, 1, 0x100},
    {"STEALTH_DUCTS", 511, GoodsCategory::Equipment, "decel_st", 1, 1, 0x100},
    {"MAIN_OXYGEN_BALLOON", 512, GoodsCategory::Equipment, "o2big_h", 2, 1, 0x8, 150, Refill::Oxygen},
    {"SMALL_OXYGEN_BALLOON", 513, GoodsCategory::Equipment, "o2sm", 1, 1, 0x8, 20, Refill::Oxygen},
    {"MAIN_POWER_STORAGE", 514, GoodsCategory::Equipment, "powbig_h", 2, 1, 0x4, 80, Refill::Power},
    {"SMALL_POWER_STORAGE", 515, GoodsCategory::Equipment, "powsm", 1, 1, 0x4, 20, Refill::Power},
    {"ANNO_DOMINI", 516, GoodsCategory::Equipment, "baksik", 3, 1, 0x10},
    {"SONIC_RESONATOR", 517, GoodsCategory::Equipment, "sonic_h", 2, 1, 0x10},
    {"BURST_EMITTER", 518, GoodsCategory::Equipment, "burst", 1, 1, 0x10},
    {"RADIO_DESCRAMBLER", 519, GoodsCategory::Equipment, "radiodes"},
    {"ALIEN_DECODER", 520, GoodsCategory::Equipment, "radiodes"},
    {"DEVICE_KINGPIN", 521, GoodsCategory::Equipment, "kingpin"},
    {"BEACON_SCANNER", 522, GoodsCategory::Equipment, "beacscan"},
    {"BEACON", -1, GoodsCategory::Equipment, "beacon"},
};

GoodsCategory organicCategory(const std::string& k) {
  if (k == "Mineral") return GoodsCategory::Minerals;
  if (k == "Vegetable") return GoodsCategory::Plants;
  if (k == "Meat" || k == "SmallFish" || k == "Crawling") return GoodsCategory::Fish;
  if (k == "Metal" || k == "MetStone") return GoodsCategory::Metals;
  if (k == "RefinedFood" || k == "RefinedMaterial") return GoodsCategory::BioResources;
  return GoodsCategory::Other;
}
const char* organicIcon(GoodsCategory c) {
  switch (c) {
    case GoodsCategory::Minerals: return "mineral";
    case GoodsCategory::Plants: return "vegetab";
    case GoodsCategory::Fish: return "meat";
    case GoodsCategory::Metals: return "metal";
    case GoodsCategory::BioResources: return "refifood";
    default: return "cont_box";
  }
}

// "(a b c d)" groups and loose integers of a tool line
void parseToolLine(const std::string& line, CatalogItem& it, std::map<int, int>& inheritFrom) {
  std::vector<std::array<int, 4>> groups;
  size_t p = 0;
  while ((p = line.find('(', p)) != std::string::npos) {
    std::array<int, 4> g{};
    std::sscanf(line.c_str() + p, "( %d %d %d %d )", &g[0], &g[1], &g[2], &g[3]);
    groups.push_back(g);
    ++p;
  }
  if (!groups.empty()) it.price = groups[0];
  it.launcher = line.find("+C") != std::string::npos;
  if (const auto c = line.find("+C"); c != std::string::npos) it.cartridgeId = std::atoi(line.c_str() + c + 2);
  if (groups.size() > 1) it.upgrade = groups[1];
  {
    const size_t close = line.rfind(')');
    const size_t from = close != std::string::npos ? close + 1 : line.find_first_of(" \t");
    std::istringstream ts(from == std::string::npos || from > line.size() ? std::string() : line.substr(from));
    for (int n; ts >> n;) it.numbers.push_back(n);
  }
  // +L<id>: inherit prices from that launcher (e.g. SHOCK_TORPEDO_LAUNCHER +L102)
  if (auto l = line.find("+L"); l != std::string::npos && groups.empty()) inheritFrom[it.id] = std::atoi(line.c_str() + l + 2);
}

}  // namespace

const CatalogItem* Catalog::find(int id) const {
  for (const auto& i : items)
    if (i.id == id) return &i;
  return nullptr;
}

std::string Catalog::text(int idx) const {
  auto it = texts.find(idx);
  return it == texts.end() ? std::string() : it->second;
}

std::vector<const CatalogItem*> Catalog::inCategory(GoodsCategory c) const {
  std::vector<const CatalogItem*> out;
  for (const auto& i : items)
    if (i.category == c) out.push_back(&i);
  return out;
}

namespace {
EconomyTable gEconomy;
constexpr size_t kMaxMissions = 24;  // FUN_0047f140 "too many Missions"
std::vector<CityMission> startMissions() { return {{1, 40, 1000, 25000}}; }  // FUN_0047f1d0(1, 0x28, 1000, 25000)
std::vector<CityMission> gMissions = startMissions();
int weighted(const std::array<int, 4>& p, const std::array<int, 4>& w) {
  return (p[0] * w[0] + p[1] * w[1] + p[2] * w[2] + p[3] * w[3]) / 100;
}
int capacity(const CatalogItem& it) { return 300 * it.w * it.h; }  // FUN_0042d6b0: 300 units per cell
}  // namespace

EconomyTable& economy() { return gEconomy; }
void resetEconomy() { gEconomy = EconomyTable{}; }
bool setEconomy(int city, const std::array<int, 4>& low, const std::array<int, 4>& high) {
  EconomyTable t;
  t.city = city;
  t.low = low;
  t.high = high;
  // FUN_004aeb90 only logs "Uncorrect values of ... prices" (low < 1 or high < low) and stores them anyway
  const bool changed = !(t == gEconomy);
  gEconomy = t;
  return changed;
}

namespace {
std::array<int, 4> scaled(const CatalogItem& it, int units) {
  std::array<int, 4> out{};
  for (int k = 0; k < 4; ++k) out[size_t(k)] = int((long long)it.price[size_t(k)] * units / it.fillMax);
  return out;
}
int fullOf(const CatalogItem& it, int fill) { return fill < 0 ? it.fillMax : std::min(fill, it.fillMax); }
}  // namespace

std::array<int, 4> buyParts(const CatalogItem& it) { return it.price; }

std::array<int, 4> sellParts(const CatalogItem& it, int fill, const CatalogItem* cartridge) {
  if (it.refill == Refill::Launcher) {
    std::array<int, 4> out = it.price;
    if (cartridge && cartridge->refill != Refill::Launcher) {
      const auto c = sellParts(*cartridge, fill < 0 ? -1 : std::min(fill, cartridge->fillMax), nullptr);
      for (int k = 0; k < 4; ++k) out[size_t(k)] += c[size_t(k)];
    }
    return out;
  }
  if (it.fillMax > 0) return scaled(it, fullOf(it, fill));
  return it.price;
}

std::array<int, 4> refillParts(const CatalogItem& it, int fill, const CatalogItem* cartridge) {
  if (it.refill == Refill::Launcher)
    return cartridge && cartridge->refill != Refill::Launcher
               ? refillParts(*cartridge, fill < 0 ? -1 : std::min(fill, cartridge->fillMax), nullptr)
               : std::array<int, 4>{};
  if (it.fillMax > 0) return scaled(it, it.fillMax - fullOf(it, fill));
  return {};
}

bool organic(const CatalogItem& it) { return it.kind != "Tool"; }
std::vector<CityMission>& missions() { return gMissions; }
void resetMissions(bool singlePlayer) { gMissions = singlePlayer ? startMissions() : std::vector<CityMission>{}; }
void setMission(std::vector<CityMission>& list, const CityMission& m) {
  for (CityMission& e : list)
    if (e.city == m.city && e.id == m.id) {
      e = m;
      return;
    }
  if (list.size() < kMaxMissions) list.push_back(m);  // the original only logs and writes past the end
}
void removeMission(std::vector<CityMission>& list, int city, int id) {
  std::erase_if(list, [&](const CityMission& e) { return e.city == city && e.id == id; });
}
void setMission(const CityMission& m) { setMission(gMissions, m); }
void removeMission(int city, int id) { removeMission(gMissions, city, id); }
const CityMission* findMission(int city, int id) {
  for (const CityMission& e : gMissions)
    if (e.city == city && e.id == id) return &e;
  return nullptr;
}
int missionPrice(const CatalogItem& it) {
  const CityMission* m = findMission(gEconomy.city, it.id);
  return m ? m->price : -1;
}

int buyPrice(const CatalogItem& it, bool foreign) {
  if (organic(it)) {
    if (const int mp = missionPrice(it); mp >= 0)
      return int(double(mp * capacity(it) / 100) * 1.6666666666666665);  // 0x5916e0
    int unit = weighted(it.price, gEconomy.high);
    if (foreign) unit = int(unit * 1.1);
    if (unit == 0) unit = 1;
    return unit * capacity(it) / 100;
  }
  // tools; a launcher adds its built-in cartridge object, which has no prices -> minimum 1
  int p = weighted(it.price, gEconomy.high);
  if (it.launcher) p += 1;
  else if (p == 0) p = 1;
  if (foreign) p = int(p * 1.1);
  return p == 0 ? 1 : p;
}

int sellPrice(const CatalogItem& it) { return sellPrice(it, -1, 0); }
int sellPrice(const CatalogItem& it, int fill) { return sellPrice(it, fill, 0); }

int repairCost(const CatalogItem& it, int damage) {
  if (damage <= 0 || it.numbers.empty()) return 0;
  const int units = damage / 10000 + (damage % 10000 != 0 ? 1 : 0);
  return 500 * units * it.numbers[0] / 100;
}

int sellPrice(const CatalogItem& it, int fill, int damage) {
  const bool partial = fill >= 0 && it.fillMax > 0 && fill < it.fillMax;
  if (organic(it)) {
    const int mp = missionPrice(it);
    const int unit = mp >= 0 ? mp : weighted(it.price, gEconomy.low);
    return partial ? unit * fill / 100 : unit * capacity(it) / 100;  // "anteilig" (FUN_0042d9e0)
  }
  if (partial && it.refill == Refill::Cartridge) return int((long long)weighted(it.price, gEconomy.low) * fill / it.fillMax);
  // tools (FUN_0042b270): max(sell value - repair cost FUN_004291e0(mode 0), scrap value of the second group)
  return std::max(weighted(it.price, gEconomy.low) - repairCost(it, damage), weighted(it.upgrade, gEconomy.low));
}

int packedSellPrice(const CatalogItem& it, int units) {
  const int cap = capacity(it);
  if (cap <= 0) return 0;
  const int mp = missionPrice(it);
  const int unit = int((mp >= 0 ? mp : weighted(it.price, gEconomy.low)) * 2.6);
  const long long full = (long long)unit * cap / 100;
  return int(full * std::max(units, 0) / cap);
}

int goodsTypeCode(const CatalogItem& it) {
  if (it.kind == "Mineral") return 0;
  if (it.kind == "Metal" || it.kind == "MetStone") return 1;
  if (it.kind == "SmallFish") return 2;
  if (it.kind == "Meat" || it.kind == "Crawling") return 3;
  if (it.kind == "Vegetable") return 4;
  if (it.kind == "RefinedFood" || it.kind == "RefinedMaterial") return 5;
  return -1;
}

int refillPrice(const CatalogItem& it, int fill, bool foreign) {
  if (it.refill == Refill::None || it.fillMax <= 0) return -1;
  if (fill < 0 || fill >= it.fillMax) return 0;
  const int missing = it.fillMax - fill;
  int p = 0;
  switch (it.refill) {
    case Refill::Cartridge:
    case Refill::Goods: p = int((long long)missing * buyPrice(it, foreign) / it.fillMax); break;
    case Refill::Launcher: p = 0; break;  // built-in cartridge: prices 0 (FUN_0042b080 -> FUN_0042a690) -> minimum 1
    case Refill::Oxygen:
    case Refill::Power: {
      constexpr int kEconomy = 125;  // DAT_00642824 +0x1C / +0x20 (FUN_004aeb00)
      p = missing * kEconomy / 100;
      if (foreign) p = int(p * 1.1);
      break;
    }
    default: return -1;
  }
  return p == 0 ? 1 : p;
}

PlacementList loadPlacementList(const Vfs& vfs, const Catalog& base, const std::string& name) {
  PlacementList out;
  auto lines = loadTextLines(vfs, name);
  if (!lines) return out;
  for (const std::string& l0 : *lines) {
    std::istringstream ss(l0);
    int id = 0;
    std::string placeKind, model, kind;
    if (!(ss >> id >> placeKind >> model >> kind) || lower(model).rfind("object\\", 0) != 0) continue;
    const CatalogItem* src = base.find(id);
    if (!src)
      for (const CatalogItem& d : base.decor)
        if (d.id == id) src = &d;
    if (!src) continue;
    CatalogItem it = *src;
    it.placeKind = placeKind;
    it.model = model;
    it.zones.clear();
    std::fill(std::begin(it.place), std::end(it.place), 0);
    it.place[0] = 1;
    it.place[2] = it.place[3] = 1;
    std::string tok;
    for (int k = 0; k < 8 && ss >> tok && tok[0] != '('; ++k) it.place[k] = std::atoi(tok.c_str());
    if (it.place[5] == 0) it.place[5] = 100000;
    if (it.place[7] == 0) it.place[7] = 100000;
    for (size_t q = l0.find('('); q != std::string::npos; q = l0.find('(', q + 1)) {
      int zz = 0, ww = 0;
      if (std::sscanf(l0.c_str() + q, "( %d %d )", &zz, &ww) == 2) it.zones.push_back({zz, ww});
    }
    (kind == "Useless" ? out.decor : out.items).push_back(std::move(it));
  }
  return out;
}

Catalog loadCatalog(const Vfs& vfs) {
  Catalog cat;
  if (auto t = loadTextLines(vfs, vfs.local("TEXT\\TEXTS.TXT")))
    for (const std::string& l : *t)  // lines look like "494:Leichte ..."
      if (const auto c = l.find(':'); c != std::string::npos) cat.texts[std::atoi(l.c_str())] = l.substr(c + 1);
  if (auto h = loadTextLines(vfs, vfs.local("TRN\\KLPHELP.TXT"))) {  // FUN_00464b50: ".Ind" (any case) + number; FUN_00464c60
    std::vector<std::string>* cur = nullptr;
    for (const std::string& l : *h) {
      if (l.size() > 4 && l[0] == '.' && (l[1] | 0x20) == 'i' && (l[2] | 0x20) == 'n' && (l[3] | 0x20) == 'd') {
        size_t i = 4;
        while (i < l.size() && (l[i] == ' ' || l[i] == '\t')) ++i;
        if (i < l.size() && l[i] >= '0' && l[i] <= '9') {
          cur = &cat.itemHelp[std::atoi(l.c_str() + i)];
          continue;
        }
      }
      if (cur) cur->push_back(l);
    }
  }
  auto textAt = [&](int idx) { return cat.text(idx); };
  std::map<int, int> inheritFrom;
  for (int f = 0; f <= 3; ++f) {
    char name[32];
    std::snprintf(name, sizeof name, "TRN\\SARAC%02d.KLP", f);  // FUN_00544520: .klp / .jlp / .glp
    auto lines = loadTextLines(vfs, vfs.local(name));
    if (!lines) continue;
    // header line "<id> <placeKind> <object\\model.ob> <kind> ..."; most kinds are followed by a data line, but
    // "Useless" types and SmallFish / RefinedMaterial / RefinedFood (151..153) have none
    auto isHeader = [](const std::string& l) {
      std::istringstream hs(l);
      int hid = 0;
      std::string pk, mdl;
      return bool(hs >> hid >> pk >> mdl) && lower(mdl).rfind("object\\", 0) == 0;
    };
    for (size_t i = 0; i < lines->size(); ++i) {
      std::istringstream ss((*lines)[i]);
      int id = 0;
      std::string placeKind, model, kind;
      if (!(ss >> id >> placeKind >> model >> kind)) continue;
      const bool hasData = i + 1 < lines->size() && !isHeader((*lines)[i + 1]);
      auto readPlace = [&](CatalogItem& it) {  // the 8 numbers and the "(zone weight)" pairs of the header line
        const std::string& l0 = (*lines)[i];
        std::istringstream ps(l0);
        std::string tok;
        for (int k = 0; k < 4 && ps >> tok; ++k) {}
        for (int k = 0; k < 8 && ps >> tok && tok[0] != '('; ++k) it.place[k] = std::atoi(tok.c_str());
        if (it.place[5] == 0) it.place[5] = 100000;
        if (it.place[7] == 0) it.place[7] = 100000;
        for (size_t q = l0.find('('); q != std::string::npos; q = l0.find('(', q + 1)) {
          int zz = 0, ww = 0;
          if (std::sscanf(l0.c_str() + q, "( %d %d )", &zz, &ww) == 2) it.zones.push_back({zz, ww});
        }
      };
      if (kind == "Useless") {
        CatalogItem d;
        d.id = id;
        d.kind = kind;
        d.model = model;
        d.placeKind = placeKind;
        d.noData = true;
        readPlace(d);
        cat.decor.push_back(std::move(d));
        if (hasData) ++i;
        continue;
      }
      if (!hasData && kind == "RefinedFood") {
        // FUN_004116c0 case 10: a goods container 1x1, name text 248 "Nahrung", q 1, prices (0, 0, 0, 100), icon
        // object\ico\refifood (FUN_0042d6b0) - a real good although the KLP line has no data line
        CatalogItem it;
        it.id = id;
        it.kind = kind;
        it.keyword = kind;
        it.model = model;
        it.placeKind = placeKind;
        it.name = cat.texts.count(248) ? cat.texts[248] : "Nahrung";  // DAT_0060ebd0
        it.q = 1;
        it.price = {0, 0, 0, 100};
        it.category = organicCategory(kind);
        it.icon = "refifood";
        it.fillMax = 300;
        it.refill = Refill::Goods;
        readPlace(it);
        cat.items.push_back(std::move(it));
        continue;
      }
      if (!hasData) {  // classes 8 / 9 (FUN_004116c0): only the id is kept - DAT_006036fc = 151 fish pack, DAT_00603700
        // = 152 refined.ob: world models of goods containers (FUN_00410910, FUN_0042e040 / FUN_0042e4a0: packed +0xC8
        // -> 152, fish -> 151); not a good
        CatalogItem it;
        it.id = id;
        it.kind = kind;
        it.model = model;
        it.placeKind = placeKind;
        it.name = kind;
        it.noData = true;
        it.category = GoodsCategory::Other;
        cat.items.push_back(std::move(it));
        continue;
      }
      CatalogItem it;
      it.id = id;
      it.kind = kind;
      it.model = model;
      it.placeKind = placeKind;
      readPlace(it);
      const std::string& next = (*lines)[i + 1];
      std::istringstream ns(next);
      ns >> it.keyword;
      if (kind == "Tool") {
        it.name = it.keyword;
        it.icon = "cont_box";
        for (const ToolInfo& t : kTools)
          if (it.keyword == t.keyword) {
            it.category = t.cat;
            it.icon = t.icon;
            it.w = t.w;
            it.h = t.h;
            it.installMask = t.installMask;
            it.fillMax = t.fillMax;
            if (it.icon.size() > 2 && it.icon.compare(it.icon.size() - 2, 2, "_h") == 0)
              it.iconRotated = it.icon.substr(0, it.icon.size() - 2) + "_v";  // state 1 icon (FUN_0042f160(1, ..))
            it.refill = t.refill;
            if (t.textIndex >= 0)
              if (auto s = textAt(t.textIndex); !s.empty()) it.name = s;
          }
        {
          std::string base = it.icon;
          if (base.size() > 2 && base.compare(base.size() - 2, 2, "_h") == 0) base.resize(base.size() - 2);
          it.iconInstalled = base + "_a";
        }
        if (it.keyword.rfind("REFINERY_BOX", 0) == 0 || it.keyword.find("CONTROL_BOX") != std::string::npos) {
          it.category = GoodsCategory::ControlUnits;
          it.icon = it.keyword.rfind("REFINERY_BOX", 0) == 0 ? std::string("combox_") + it.keyword.back() : "cont_box";
          // weapon-bay units (FUN_005114b0 -> FUN_0042ad20: install mask 0x10), same icon in both states
          it.installMask = 0x10;
          it.iconInstalled = it.icon;
        }
        if (it.keyword == "ANTI_ARTIFACT_WEAPON") {  // FUN_00559e30: 3 x 1, mask 0x10 (FUN_0042ad20), icons antart_h/_v/_a
          it.w = 3;
          it.h = 1;
          it.installMask = 0x10;
          it.icon = "antart_h";
          it.iconRotated = "antart_v";
          it.iconInstalled = "antart_a";
        }
        if (it.keyword.find("ARTIFACT") != std::string::npos && it.keyword != "ANTI_ARTIFACT_WEAPON") {
          it.category = GoodsCategory::Other;  // not traded in cities
          using A = CatalogItem::Artifact;
          // FUN_004116c0: keyword -> class, lifetime, name (FUN_004074f0 parameters); the name is the English or, in the
          // German edition (DAT_00639754 == 2), the German string of the user's SARAC.EXE
          static const struct { const char* kw; A a; int life; uint32_t vaEn, vaDe; } kArt[] = {
              {"DUMMY1_ARTIFACT", A::Dummy, 3600000, 0x5a7ebc, 0x5a7eb4},       // FALSE / FALSCH
              {"DUMMY2_ARTIFACT", A::Dummy, 3600000, 0x5a7e9c, 0x5a7e94},       // PHONY / OFUNKT
              {"DUMMY3_ARTIFACT", A::Dummy, 3600000, 0x5a7e8c, 0x5a7e84},       // MOCK / WERTLOS
              {"DUMMY4_ARTIFACT", A::Dummy, 3600000, 0x5a7e7c, 0x5a7e74},       // FAKE / SINNLOS
              {"DUMMY5_ARTIFACT", A::Dummy, 3600000, 0x5a7e6c, 0x5a7e6c},       // DUMMY (both)
              {"DUMMY6_ARTIFACT", A::Dummy, 3600000, 0x5a7e64, 0x5a7e5c},       // BOGUS / ATTRAP
              {"DUMMY7_ARTIFACT", A::Dummy, 3600000, 0x5a7e54, 0x5a7e4c},       // USELESS / NUTZLOS
              {"DUMMY8_ARTIFACT", A::Dummy, 3600000, 0x5a7e44, 0x5a7e3c},       // NULL / OWERT
              {"SONAR_ARTIFACT", A::Sonar, 3600000, 0x5a7e34, 0x5a7e2c},        // STEALTH / LEISE
              {"SIGHT_ARTIFACT", A::Sight, 3600000, 0x5a7e24, 0x5a7e1c},        // CLOAK / TARNUNG
              {"COPY_ARTIFACT", A::Copy, 3600000, 0x5a7e14, 0x5a7e0c},          // GHOST / SONOPRO
              {"AFTERBURNER_ARTIFACT", A::Afterburner, 3600000, 0x5a7e04, 0x5a7dfc},  // SPEED / GESCHW
              {"REPAIR_ARTIFACT", A::Repair, 3600000, 0x5a7df4, 0x5a7dec},      // REPAIR / REPAR
              {"DEEP_HULL_ARTIFACT", A::DeepHull, 1800000, 0x5a7de4, 0x5a7ddc},  // DEPTH / STABIL
              {"SHIELD_ARTIFACT", A::Shield, 900000, 0x5a7dd4, 0x5a7dcc},       // SHIELD / SCHILD
              {"BLIND_ARTIFACT", A::Blind, 3600000, 0x5a7dc4, 0x5a7dbc},        // BLIND / ANTISON
              {"CHAFF_ARTIFACT", A::Chaff, 900000, 0x5a7db4, 0x5a7dac},         // DIVERT / DUEPPEL
              {"ANTI_ARTIFACT_ARTIFACT", A::Damper, 1800000, 0x5a7da4, 0x5a7d9c}};  // DAMPER / DAEMM
          for (const auto& k : kArt)
            if (it.keyword == k.kw) {
              it.artifact = k.a;
              it.artifactLifeMs = k.life;
              std::string nm;
              char c = 0;
              for (uint32_t va = vfs.edition() == Edition::German ? k.vaDe : k.vaEn;
                   nm.size() < 16 && vfs.readExe(va, &c, 1) && c; ++va)
                nm += c;
              it.artifactName = nm;
              it.installMask = 0x10;  // weapon bay (docs/gameplay/06_cargo.md)
              it.icon = "artif";      // FUN_0042f160(0, "object\ico\artif") / (2, "artif_a")
              it.iconInstalled = "artif_a";
            }
        }
        parseToolLine(next, it, inheritFrom);
        // cartridge type (vtable +0x1C of the cartridges / +0x278 of the launchers): FUN_00403260 .. FUN_00568780
        static const std::pair<const char*, int> kAmmo[] = {{"LIGHT_TORPEDO_", 0}, {"SHOCK_TORPEDO_", 2},
            {"HEAVY_TORPEDO_", 4}, {"HARPOON_", 6}, {"COMBAT_MINES_", 8}, {"FLOATING_MINES_", 10},
            {"DEPTH_CHARGER_", 12}, {"NET_ARRAY_", 14}};
        for (const auto& [pre, type] : kAmmo)
          if (it.keyword.rfind(pre, 0) == 0) it.ammoType = type;
      } else {
        it.name = it.keyword;
        for (char& c : it.name)
          if (c == '~') c = ' ';
        int q = 0, p[4] = {0, 0, 0, 0};
        ns >> q >> p[0] >> p[1] >> p[2] >> p[3];
        it.q = q;
        // optional size "(w,h)" (only "Schwarzer Witwenmacher" (2,1)); FUN_0042d6b0 shape, FUN_0042e0b0 meat icons
        std::string rest;
        std::getline(ns, rest);
        if (const auto q = rest.find('('); q != std::string::npos) {
          int w = 1, h = 1;
          if (std::sscanf(rest.c_str() + q, "( %d , %d )", &w, &h) == 2 && w > 0 && h > 0) { it.w = w; it.h = h; }
        }
        it.category = organicCategory(kind);
        it.icon = organicIcon(it.category);
        if (kind == "Meat" && it.w * it.h > 1) {  // FUN_0042e0b0: "meat2x1" / rotated "meat1x2"
          it.icon = "meat" + std::to_string(it.w) + "x" + std::to_string(it.h);
          it.iconRotated = "meat" + std::to_string(it.h) + "x" + std::to_string(it.w);
        }
        it.fillMax = 300 * it.w * it.h;  // FUN_0042d6b0: +0xA8 = w * h * 300
        it.refill = Refill::Goods;      // KLP_GOODS_CONTAINER: vtable +0x44 = FUN_0042a4d0
        for (int k = 0; k < 4; ++k) it.price[size_t(k)] = p[k];
      }
      cat.items.push_back(std::move(it));
      ++i;
    }
  }
  // small fish registry TRN\\SM_FISH.GX$ (FUN_00415380): "<id> <name> <q> <p1..p4>", goods container 1x1, icon rybka
  if (auto fish = loadTextLines(vfs, vfs.local("TRN\\SM_FISH.TXT")))
    for (const std::string& l : *fish) {
      std::istringstream fs(l);
      CatalogItem it;
      int q = 0;
      if (!(fs >> it.id >> it.name >> q >> it.price[0] >> it.price[1] >> it.price[2] >> it.price[3]) || it.id < 1) continue;
      for (char& c : it.name)
        if (c == '~') c = ' ';
      it.kind = "SmallFish";
      it.keyword = it.name;
      it.category = GoodsCategory::Fish;
      it.icon = "rybka";
      it.fillMax = 300;
      it.refill = Refill::Goods;
      cat.items.push_back(std::move(it));
    }
  for (auto& it : cat.items)
    if (auto f = inheritFrom.find(it.id); f != inheritFrom.end())
      if (const CatalogItem* src = cat.find(f->second)) {
        it.price = src->price;
        it.upgrade = src->upgrade;
      }
  {
    struct Up { const char* kw; int mask; int base[6]; };
    static const Up kUp[] = {
        {"LIGHT_TORPEDO_CARTRIDGE", 0x36, {0, 1, 2, 0, 2, 2}},  {"SHOCK_TORPEDO_CARTRIDGE", 0x36, {0, 1, 2, 0, 2, 2}},
        {"HEAVY_TORPEDO_CARTRIDGE", 0x26, {0, 1, 6, 0, 0, 6}},  {"HARPOON_CARTRIDGE", 0x34, {0, 0, 1, 0, 1, 1}},
        {"COMBAT_MINES_CARTRIDGE", 0x23, {1, 1, 0, 0, 0, 3}},   {"FLOATING_MINES_CARTRIDGE", 0x23, {1, 1, 0, 0, 0, 3}},
        {"DEPTH_CHARGER_CARTRIDGE", 0x27, {1, 1, 1, 0, 0, 3}}};
    for (CatalogItem& it : cat.items)
      for (const Up& u : kUp)
        if (it.keyword == u.kw) {
          it.upgradeMask = u.mask;
          for (int i = 0; i < 6; ++i) it.upgradeBase[i] = u.base[i];
        }
  }
  for (CatalogItem& it : cat.items)  // artifacts: weapon bay (mask 0x10, docs/gameplay/06_cargo.md), icons artif / artif_a
    if (it.artifact != CatalogItem::Artifact::None) {
      it.installMask = 0x10;
      it.w = it.h = 1;
      it.icon = "artif";
      it.iconRotated.clear();
      it.iconInstalled = "artif_a";
    }
  return cat;
}

}  // namespace sarac
