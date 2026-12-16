#include "game/refinery_ui.h"

#include <algorithm>
#include <cstdio>

#include "game/cargo.h"

namespace sarac {
namespace reftrade {

int unitsOf(const Player& p, const Catalog& cat, int bay) {
  const int a = cargo::anchorOf(p, bay);
  const CatalogItem* it = a >= 0 ? cat.find(p.cargo[size_t(a)]) : nullptr;
  if (!it || it->refill != Refill::Goods) return -1;
  const int f = cargo::fill(p, cat, a);
  const bool packed = a < int(p.cargoPacked.size()) && p.cargoPacked[size_t(a)] != 0;
  return packed ? f : f / 2;
}

int put(Player& p, const Catalog& cat, RefineryEconomy& e, int bay, bool all) {
  cargo::sync(p);
  const int a = cargo::anchorOf(p, bay);
  if (unitsOf(p, cat, a) < 0) return -1;
  const int id = p.cargo[size_t(a)];
  // mode 2: the other containers of that kind first, the clicked one last (FUN_00508b10)
  std::vector<int> bays;
  if (all)
    for (int b = 0; b < int(p.cargo.size()); ++b)
      if (b != a && cargo::anchorOf(p, b) == b && cargo::compatible(p, cat, a, b)) bays.push_back(b);
  bays.push_back(a);
  int want = 0;
  for (int b : bays) want += unitsOf(p, cat, b);
  const int got = e.deposit(id, want);
  if (got <= 0) return 0;
  int left = got;
  for (int b : bays) {
    if (left <= 0) break;
    const int u = unitsOf(p, cat, b);
    if (u <= left) {
      cargo::remove(p, b);
      left -= u;
    } else {  // FUN_0042de10(rest, 1): the container keeps the rest (raw: fill - 2 * rest)
      const bool packed = p.cargoPacked[size_t(b)] != 0;
      cargo::setFill(p, b, cargo::fill(p, cat, b) - (packed ? left : 2 * left));
      left = 0;
    }
  }
  return got;
}

bool get(Player& p, const Catalog& cat, RefineryEconomy& e, size_t entry, int field) {
  if (entry >= e.goods.size()) return false;
  const CatalogItem* it = cat.find(e.goods[entry].first);
  if (!it || it->fillMax <= 0) return false;
  cargo::sync(p);
  const std::vector<int> before = p.cargo;
  if (!cargo::place(p, *it, field)) return false;  // FUN_0040fa70 at the field
  int placed = -1;  // the new anchor (its bays were empty before)
  for (int b = 0; b < int(p.cargo.size()) && placed < 0; ++b)
    if (before[size_t(b)] < 0 && p.cargo[size_t(b)] >= 0) placed = cargo::anchorOf(p, b);
  const int n = e.take(entry, it->fillMax);  // FUN_00510660 -> FUN_0050ffe0: fill = min(units, capacity)
  if (placed >= 0) {
    cargo::setFill(p, placed, n);
    for (int c : cargo::cellsOf(p, placed)) p.cargoPacked[size_t(c)] = 1;  // FUN_0042dd90(1)
  }
  return true;
}

bool fill(Player& p, const Catalog& cat, RefineryEconomy& e, int bay) {
  cargo::sync(p);
  const int a = cargo::anchorOf(p, bay);
  const CatalogItem* it = a >= 0 ? cat.find(p.cargo[size_t(a)]) : nullptr;
  if (!it || p.cargoPacked[size_t(a)] == 0) return false;  // only packed containers (+0xC8)
  const int f = cargo::fill(p, cat, a);
  if (f >= it->fillMax) return false;
  for (size_t i = 0; i < e.goods.size(); ++i)
    if (e.goods[i].first == it->id) {
      cargo::setFill(p, a, f + e.take(i, it->fillMax - f));
      return true;
    }
  return false;
}

int factoryUpgradeLevels(const Catalog& cat, const CatalogItem& it) {
  // levels the made object allows (vtable +0x58 = +0x60 + 4k, KLP_BASE_DEVICE FUN_00429710 mask): cartridges their
  // mask, launchers that of the built-in cartridge (FUN_0042e960 -> +0xB0), armour plates level 3 (ShipSystems)
  if (it.launcher)
    if (const CatalogItem* c = cat.find(it.cartridgeId)) return c->upgradeMask;
  if (it.keyword == "LIGHT_ARMOR" || it.keyword == "MEDIUM_ARMOR" || it.keyword == "HARD_ARMOR") return 8;
  return it.upgradeMask;
}

void setMadeUpgrades(Player& p, const Catalog& cat, const CatalogItem& it, int anchor, int mask) {
  // vtable +0x98 (FUN_00429a20): all levels off, then every bit of the mask the object allows
  if (anchor < 0) return;
  cargo::sync(p);
  const int m = mask & factoryUpgradeLevels(cat, it) & 0x3F;
  for (int c : cargo::cellsOf(p, anchor)) p.cargoUpgrades[size_t(c)] = m;
}

bool takeProduced(Player& p, const Catalog& cat, RefineryEconomy& e, size_t index, int field) {
  if (index >= e.produced.size()) return false;
  const CatalogItem* it = cat.find(e.produced[index].itemId);
  if (!it) return false;
  // armor plates / tanks go into the cargo like bought ones in their cargo state (FUN_0040fa70 at the field, as in
  // the warehouse FUN_004f1320); the made object carries the entry's upgrade mask (FUN_00510d70 -> vtable +0x98)
  int a = -1;
  if (!cargo::place(p, *it, field, -1, &a)) return false;
  setMadeUpgrades(p, cat, *it, a, e.produced[index].mask);
  if (--e.produced[index].count <= 0) e.produced.erase(e.produced.begin() + long(index));
  return true;
}

std::vector<const CatalogItem*> producible(const Catalog& cat) {
  // FUN_004184a0: every template (DAT_006032f8, catalogue order) whose vtable +0x180 is FUN_00403250 (returns 1);
  // read from the RTTI vtables: launchers/cartridges except the shock torpedo, floating mine and depth charge
  // launchers, armour, ducts, oxygen/power tanks, ANNO_DOMINI, resonator, emitter, kingpin, torpedo tower and the
  // anti-artifact weapon. Goods, artifacts, control/refinery boxes, decoders and the beacon scanner return 0.
  static const char* const kMade[] = {
      "LIGHT_TORPEDO_LAUNCHER", "LIGHT_TORPEDO_CARTRIDGE", "SHOCK_TORPEDO_CARTRIDGE", "HEAVY_TORPEDO_LAUNCHER",
      "HEAVY_TORPEDO_CARTRIDGE", "HARPOON_LAUNCHER", "HARPOON_CARTRIDGE", "COMBAT_MINES_LAUNCHER",
      "COMBAT_MINES_CARTRIDGE", "FLOATING_MINES_CARTRIDGE", "DEPTH_CHARGER_CARTRIDGE", "NET_ARRAY_LAUNCHER",
      "NET_ARRAY_CARTRIDGE", "WEAPON_TORPEDO_TOWER", "LIGHT_ARMOR", "MEDIUM_ARMOR", "HARD_ARMOR", "ACCELERATING_DUCTS",
      "STEALTH_DUCTS", "MAIN_OXYGEN_BALLOON", "SMALL_OXYGEN_BALLOON", "MAIN_POWER_STORAGE", "SMALL_POWER_STORAGE",
      "ANNO_DOMINI", "SONIC_RESONATOR", "BURST_EMITTER", "DEVICE_KINGPIN", "ANTI_ARTIFACT_WEAPON"};
  std::vector<const CatalogItem*> out;
  for (const CatalogItem& it : cat.items)
    if (it.kind == "Tool")
      for (const char* k : kMade)
        if (it.keyword == k) { out.push_back(&it); break; }
  return out;
}

int regulatorIndex(const CatalogItem& it) {
  static const int kIndex[6] = {2, 4, 3, 3, 1, 5};  // jump table 0x4301c4
  const int t = goodsTypeCode(it);
  if (t < 0 || t > 5 || kIndex[t] > 4) return -1;
  return kIndex[t] - 1;
}

long sellToRefinery(Player& p, const Catalog& cat, int bay, bool all, bool cityOwned, int regulatorPct, long* account,
                    int level, RefineryEconomy* stock, int capacityLeft) {
  cargo::sync(p);
  const int a = cargo::anchorOf(p, bay);
  const CatalogItem* it = a >= 0 ? cat.find(p.cargo[size_t(a)]) : nullptr;
  const auto packedAt = [&](int b) { return b < int(p.cargoPacked.size()) && p.cargoPacked[size_t(b)] != 0; };
  if (!it || it->refill != Refill::Goods || !refineryAccepts(*it, packedAt(a), true, level)) return -1;  // +0x178
  std::vector<int> bays;
  if (all)
    for (int b = 0; b < int(p.cargo.size()); ++b)
      if (cargo::anchorOf(p, b) == b && p.cargo[size_t(b)] == it->id && !packedAt(b)) bays.push_back(b);
  if (bays.empty()) bays.push_back(a);
  long price = 0;
  for (int b : bays) price += sellPrice(*it, cargo::fill(p, cat, b));
  if (!cityOwned) price = long(price * (regulatorPct + 100) * 0.01);
  if (!cityOwned && account && *account < price) return -2;
  int units = 0;
  for (int b : bays) units += unitsOf(p, cat, b);
  if (capacityLeft >= 0 && units > capacityLeft) return -3;
  if (stock) {
    if (stock->totalUnits() + units > RefineryEconomy::kCapacity) return -3;
    if (stock->deposit(it->id, units) != units) return -3;  // 100 kinds (FUN_00510490)
  }
  for (int b : bays) cargo::remove(p, b);
  p.credits += int(price);
  if (!cityOwned && account) *account -= price;
  return price;
}

long upgradeSurcharge(const CatalogItem& it, int mask, const std::array<int, 6>& prices) {
  long sum = 0;  // FUN_0042a040: for k in 0..5: installed (+0x78 + 4k) -> sum += price_k (+0x148 + 4k) * base_k (+0x90 + 4k)
  for (int k = 0; k < 6; ++k)
    if (mask >> k & 1) sum += long(prices[size_t(k)]) * it.upgradeBase[k];
  return sum;
}

long piecePrice(const Catalog& cat, const RefineryOrder& o, int piecePct, const std::array<int, 6>* upgradePrices) {
  const CatalogItem* it = cat.find(o.itemId);
  if (!it) return -1;
  const long base = long(buyPrice(*it, false) * (piecePct + 100) * 0.01);  // FUN_004302a0 (__ftol)
  return base + (upgradePrices ? upgradeSurcharge(*it, o.mask, *upgradePrices) : 0);
}

int buyFromRefinery(Player& p, const Catalog& cat, RefineryEconomy& e, size_t index, int piecePct, long* account,
                    int field, const std::array<int, 6>* upgradePrices) {
  if (index >= e.produced.size()) return -1;
  const CatalogItem* it = cat.find(e.produced[index].itemId);
  if (!it) return -1;
  const int price = int(piecePrice(cat, e.produced[index], piecePct, upgradePrices));
  if (!p.debug && p.credits < price) return 235;  // DAT_0060eb9c (FUN_0050c9c0: not with +0x530)
  int a = -1;
  if (!cargo::place(p, *it, field, -1, &a)) return 230;  // FUN_0040fa70 at the field
  setMadeUpgrades(p, cat, *it, a, e.produced[index].mask);
  if (!p.debug) {  // +0x530: neither paid nor credited to the refinery (+0x84)
    p.credits -= price;
    if (account) *account += price;
  }
  if (--e.produced[index].count <= 0) e.produced.erase(e.produced.begin() + long(index));
  return 0;
}

}  // namespace reftrade

namespace {
// widget ids
constexpr int kExit = 207, kHub = 208, kMessages = 210, kRaw = 211, kStorage = 212, kFactory = 214, kMap = 215;
constexpr int kGet = 203, kPut = 204, kFill = 205, kRotate = 206;
constexpr int kCats = 660, kList = 661, kFree = 715, kName = 304;
constexpr int kAdd = 79, kProduce = 121, kDelete = 144, kCountUp = 157, kCountDown = 158;
constexpr int kProducts = 501, kQueue = 502, kProduced = 503;
constexpr int kHave[3] = {491, 492, 493}, kNeed[3] = {481, 482, 483};
constexpr int kTxtNoSpace = 230, kTxtFactoryEmpty = 339, kTxtFull = 358, kTxtNoResources = 362;
const char* kResName[3] = {"Sauerstoff:", "Energie:", "Lager:"};  // dialog labels of p1..p3

// 660 lines (PFLANZEN, MINERALIEN, FISCHE, TIERISCHE RESSOURCEN, METALLE, NAHRUNG): FUN_005086a0 lists the goods
// containers (RTTI KLP_GOODS_CONTAINER) whose type code (vtable +0x20) is FUN_00417be0(line) = 4, 0, 2, 3, 1, 5
bool inCategory(const CatalogItem& it, int line) {
  static const int kCode[6] = {4, 0, 2, 3, 1, 5};
  return line >= 0 && line < 6 && goodsTypeCode(it) == kCode[line];
}
}  // namespace

std::string RefineryScreens::dialogFor(Screen s, const std::string& refOwnerDialog, const std::string& refManPlantDialog) {
  switch (s) {
    case Screen::Hub: return "DLG\\MANPL\\OWNERBOR.DLG";
    case Screen::Raw: return refOwnerDialog;
    case Screen::Factory: return "DLG\\MANPL\\rfmanpl.dlg";
    case Screen::Storage: return refManPlantDialog;
    case Screen::Messages: return "DLG\\MANPL\\refmess.dlg";
    case Screen::Map: return "DLG\\MANPL\\refmap.dlg";
    case Screen::Customer: return {};  // class RefCustomerDialog
  }
  return {};
}

void RefineryScreens::attach(DialogView& v, Screen s, RefineryEconomy& eco) {
  screen_ = s;
  eco_ = &eco;
  selEntry_ = selBay_ = selProduct_ = selQueue_ = selProduced_ = pickBay_ = -1;
  activeList_ = 0;
  selAll_ = false;
  message.clear();
  if (s == Screen::Factory) products_ = reftrade::producible(cat_);
  for (int id : {kCats, kList, kProducts, kQueue, kProduced}) v.lineScroll[id] = 0;  // list windows
  for (int id : {601, 602, 603, 604, 605, 606, 765, 303}) v.hidden.insert(id);  // runtime-only widgets
  if (s != Screen::Hub) for (int id : {531, 532}) v.hidden.insert(id);  // hub: 531 = control unit "Level 2"
  // factory: the upgrade price rows 671..696 (FUN_004f8b60 per bought licence: name, own price +0x128 + 4i (edit
  // 681+i, FUN_004f6c90 -> sent FUN_004ad600, received FUN_004a6050) and the level factor 691+i) only concern other
  // players' purchases; amount and price per piece not modelled yet
  if (s == Screen::Factory)
    for (int id : {420, 421, 422, 423, 424, 425, 641, 642, 643, 644, 645, 651, 652, 653, 654, 655, 661, 662, 670, 671,
                   672, 673, 674, 675, 676, 681, 682, 683, 684, 685, 686, 691, 692, 693, 694, 695, 696, 607, 608, 609})
      v.hidden.insert(id);
  refresh(v);
}

void RefineryScreens::refreshCargo(DialogView& v) {
  v.regionIcons.clear();
  v.spanIcons.clear();
  cargo::addIcons(player_, cat_, v);
  // FUN_005070f0: galka on the selected item, on the raw goods / customer screens (DAT_006435e4 7 / 9) with mode 2
  // (DAT_006435d0) also on all of that kind; baksik on the selected empty field (screens 7, 8, 9)
  v.markers.clear();
  cargo::addMarkers(player_, cat_, v, selBay_, selAll_ && (screen_ == Screen::Raw || screen_ == Screen::Customer),
                    pickBay_);
}

// FUN_004fc480 (modes 1/2): a selected container the refinery does not process (vtable +0x178(level, 0) == 0)
// -> 531 / 532 texts 355 / 356 "Die Raffinerie verarbeitet" / "diese Rohstoffe nicht"
void RefineryScreens::notProcessed(DialogView& v) {
  const CatalogItem* it = selBay_ >= 0 ? cat_.find(player_.cargo[size_t(selBay_)]) : nullptr;
  if (it && it->refill == Refill::Goods && !refineryAccepts(*it, false, false, activeLevel)) {
    v.textOverride[531] = cat_.text(355);
    v.textOverride[532] = cat_.text(356);
    v.hidden.erase(531);
    v.hidden.erase(532);
  } else {
    v.hidden.insert(532);
  }
}

std::string RefineryScreens::freeText(int used) const {  // FUN_00517b30: text 676 "Freier Raum %d kg"
  char buf[96];
  std::snprintf(buf, sizeof buf, cat_.text(676).c_str(), std::max(0, RefineryEconomy::kCapacity - used));
  return buf;
}

std::string RefineryScreens::fmtCredits(const std::string& fmt, long v) {
  char buf[128];
  std::snprintf(buf, sizeof buf, fmt.c_str(), v);
  return buf;
}

void RefineryScreens::refresh(DialogView& v) {
  if (!eco_) return;
  RefineryEconomy& e = *eco_;
  if (screen_ == Screen::Raw) {
    v.lineHighlight[kCats] = category_;
    shownGoods_.clear();
    std::vector<std::string> lines;
    for (size_t i = 0; i < e.goods.size(); ++i)
      if (const CatalogItem* it = cat_.find(e.goods[i].first); it && inCategory(*it, category_)) {
        shownGoods_.push_back(i);
        // FUN_005086a0: name (at most 49 characters) | "%d %s" with the units (+4) and text 344 (DAT_0060ed50, "kg")
        lines.push_back(it->name.substr(0, 49) + "\t" + std::to_string(e.goods[i].second) + " " + cat_.text(344));
      }
    v.linesOverride[kList] = lines;
    v.lineHighlight[kList] = -1;
    for (size_t k = 0; k < shownGoods_.size(); ++k)
      if (int(shownGoods_[k]) == selEntry_) v.lineHighlight[kList] = int(k);
    v.textOverride[kFree] = freeText(e.totalUnits());
    refreshCargo(v);
    std::string name;
    if (selBay_ >= 0) {
      if (const CatalogItem* it = cat_.find(player_.cargo[size_t(selBay_)])) name = it->name;
    } else if (selEntry_ >= 0 && size_t(selEntry_) < e.goods.size()) {
      if (const CatalogItem* it = cat_.find(e.goods[size_t(selEntry_)].first)) name = it->name;
    }
    v.textOverride[kName] = name;  // messages: OK box (FUN_004357a0)
    v.hidden.insert(531);
    notProcessed(v);
  } else if (screen_ == Screen::Factory) {
    std::vector<std::string> lines;
    for (const CatalogItem* it : products_) lines.push_back(it->name);
    v.linesOverride[kProducts] = lines;
    v.lineHighlight[kProducts] = selProduct_;
    lines.clear();
    for (const RefineryOrder& o : e.queue)
      if (const CatalogItem* it = cat_.find(o.itemId)) lines.push_back(it->name + "  " + std::to_string(o.count));
    v.linesOverride[kQueue] = lines;
    v.lineHighlight[kQueue] = selQueue_;
    lines.clear();
    for (const RefineryOrder& o : e.produced)
      if (const CatalogItem* it = cat_.find(o.itemId)) lines.push_back(it->name + "  " + std::to_string(o.count));
    v.linesOverride[kProduced] = lines;
    v.lineHighlight[kProduced] = selProduced_;
    // upgrade options (FUN_004f8b60, lists 502/503 selected): row r = r-th level k the made object allows (vtable
    // +0x90 / +0x94) with a bought licence: 641+r name, check box 651+r = level installed (+0x5C); 425 = its name
    v.checks.clear();
    if (online) {  // 661: automatic production
      v.hidden.erase(661);
      v.checks[661] = autoProduction;
    }
    for (int r = 0; r < 5; ++r) { v.hidden.insert(641 + r); v.hidden.insert(651 + r); }
    v.hidden.insert(425);
    if (const RefineryOrder* o = upgradeEntry()) {
      if (const CatalogItem* it = cat_.find(o->itemId)) {
        v.hidden.erase(425);
        v.textOverride[425] = it->name;
        int r = 0;
        for (int k = 0; k < 6 && r < 5; ++k) {
          if (!(reftrade::factoryUpgradeLevels(cat_, *it) >> k & 1) || !licences || !(*licences >> k & 1)) continue;
          v.hidden.erase(641 + r);
          v.hidden.erase(651 + r);
          v.textOverride[641 + r] = cat_.text(kUpgradeLevels[k].nameText);
          v.checks[651 + r] = (o->mask >> k & 1) != 0;
          ++r;
        }
      }
    }
    // price rows (FUN_004f8b60, +0x128 + 4i): the own refinery online from level 5; per level i with a bought licence
    // (DAT_00643920[i]) the edit 681+i with the own price ("%d") and 691+i the reference price (DAT_0064eaf0 + 7i, the
    // drydock factor of the level); without the licence the row stays hidden
    for (int id : {670, 671, 672, 673, 674, 675, 676, 681, 682, 683, 684, 685, 686, 691, 692, 693, 694, 695, 696})
      v.hidden.insert(id);
    if (online && ownUpgradePrices && activeLevel >= 5) {
      v.hidden.erase(670);
      for (int i = 0; i < 6; ++i) {
        if (!licences || !(*licences >> i & 1)) continue;
        for (int id : {671 + i, 681 + i, 691 + i}) v.hidden.erase(id);
        v.textOverride[681 + i] = priceEdit == 681 + i ? priceText : std::to_string((*ownUpgradePrices)[size_t(i)]);
        v.textOverride[691 + i] = std::to_string(kUpgradeLevels[i].factor);
      }
    }
    const CatalogItem* sel = selProduct_ >= 0 && size_t(selProduct_) < products_.size() ? products_[size_t(selProduct_)] : nullptr;
    for (int k = 0; k < 3; ++k) {
      v.textOverride[kHave[k]] = kResName[k] + std::to_string(e.resource(cat_, k));
      v.textOverride[kNeed[k]] = sel ? kResName[k] + std::to_string(RefineryEconomy::cost(cat_, *sel, k)) : "";
    }
    v.textOverride[kName] = sel ? sel->name : "";  // messages: OK box
  } else if (screen_ == Screen::Customer) {
    std::vector<std::string> lines;
    for (const RefineryOrder& o : e.produced)
      if (const CatalogItem* it = cat_.find(o.itemId))
        lines.push_back(it->name + "  " + std::to_string(o.count));
    v.linesOverride[kList] = lines;
    v.lineHighlight[kList] = selProduced_;
    refreshCargo(v);
    v.textOverride[453] = std::to_string(player_.credits);
    std::string name, priceLine;
    if (selProduced_ >= 0 && size_t(selProduced_) < e.produced.size()) {
      if (const CatalogItem* it = cat_.find(e.produced[size_t(selProduced_)].itemId)) {
        name = it->name;
        // FUN_004fc480 mode 3: vtable +0x17c (FUN_0042a000, piece % 0 offline) with text 287 (DAT_0060ec6c)
        priceLine = fmtCredits(cat_.text(287), int(reftrade::piecePrice(cat_, e.produced[size_t(selProduced_)], 0,
                                                                         online && upgradePricesKnown ? &upgradePrices : nullptr)));
      }
    } else if (selBay_ >= 0) {
      if (const CatalogItem* it = cat_.find(player_.cargo[size_t(selBay_)])) {
        name = it->name;
        // FUN_004fc480: vtable +0x178(level, 1) -> FUN_00430210 price into 531 with text 367 (DAT_0060edac)
        const bool pk = selBay_ < int(player_.cargoPacked.size()) && player_.cargoPacked[size_t(selBay_)] != 0;
        if (it->refill == Refill::Goods && refineryAccepts(*it, pk, true, activeLevel))
          priceLine = fmtCredits(cat_.text(367), sellPrice(*it, cargo::fill(player_, cat_, selBay_)));
      }
    }
    v.textOverride[kName] = name;  // messages: OK box (FUN_004357a0)
    v.textOverride[531] = priceLine;
    if (priceLine.empty()) v.hidden.insert(531); else v.hidden.erase(531);
    v.textOverride[kFree] = freeText(0);  // FUN_00517af0: foreign refinery +0x98, only set by the network (0 offline)
    notProcessed(v);
  } else if (screen_ == Screen::Storage) {
    std::vector<std::string> lines;
    for (const RefineryOrder& o : e.produced)
      if (const CatalogItem* it = cat_.find(o.itemId)) lines.push_back(it->name + "  " + std::to_string(o.count));
    v.linesOverride[kList] = lines;
    v.lineHighlight[kList] = selProduced_;
    refreshCargo(v);
    const CatalogItem* it = selProduced_ >= 0 && size_t(selProduced_) < e.produced.size()
                                ? cat_.find(e.produced[size_t(selProduced_)].itemId) : nullptr;
    v.textOverride[kName] = it ? it->name : "";  // messages: OK box
  }
}

const RefineryOrder* RefineryScreens::upgradeEntry() const {  // FUN_00425990(+0x88 - 1) of list 502 / 503
  if (!eco_) return nullptr;
  if (activeList_ == 2 && selQueue_ >= 0 && size_t(selQueue_) < eco_->queue.size()) return &eco_->queue[size_t(selQueue_)];
  if (activeList_ == 3 && selProduced_ >= 0 && size_t(selProduced_) < eco_->produced.size())
    return &eco_->produced[size_t(selProduced_)];
  return nullptr;
}

bool RefineryScreens::click(Ui& ui, DialogView& v, int x, int y, int widget, bool shift) {
  if (!eco_) return false;
  RefineryEconomy& e = *eco_;
  message.clear();
  // online: remember the cargo before a goods action (sent ahead of it, so the server repeats it on the same cargo)
  const inv::Items before = online ? inv::itemsOf(player_) : inv::Items{};
  const int creditsBefore = player_.credits;
  auto record = [&](int op, int bay, bool all, int item, int field) {
    if (online) goodsOps.push_back({op, bay, item, field, all, before, creditsBefore});
  };
  // factory arrows (FUN_004f6c90 event 0x1C): 53/66 -> 501, 131/132 -> 502, 105/106 -> 503 (DAT_005d4a14..28). On
  // the list last selected (DAT_006434ec, event 0x26: 1/2/3) they move the selection by one and keep it visible,
  // otherwise they scroll while lines remain below (first + visible < count)
  if (screen_ == Screen::Factory) {
    static const struct { int up, down, list, active; } kArrows[] = {
        {53, 66, kProducts, 1}, {131, 132, kQueue, 2}, {105, 106, kProduced, 3}};
    for (const auto& a : kArrows) {
      if (widget != a.up && widget != a.down) continue;
      const bool up = widget == a.up;
      int& first = v.lineScroll[a.list];
      const auto lo = v.linesOverride.find(a.list);
      const int n = lo != v.linesOverride.end() ? int(lo->second.size()) : 0, vis = ui.textBoxRows(v, a.list);
      int& sel = a.active == 1 ? selProduct_ : a.active == 2 ? selQueue_ : selProduced_;
      if (activeList_ == a.active) {
        if (up ? sel <= 0 : sel + 1 >= n) return true;
        sel += up ? -1 : 1;
        if (up && sel < first) --first;
        if (!up && sel >= first + vis) ++first;
        refresh(v);
      } else if (up ? first >= 1 : n > vis + first) {
        first += up ? -1 : 1;
      }
      return true;
    }
  }
  // scroll arrows: raw/storage 216/217 -> 660, 218/219 -> 661 (FUN_00507550 / FUN_00508b10)
  static const struct { Screen s; int up, down, list; } kScroll[] = {
      {Screen::Raw, 216, 217, kCats},          {Screen::Raw, 218, 219, kList},
      {Screen::Storage, 218, 219, kList},      {Screen::Customer, 218, 219, kList}};
  for (const auto& sc : kScroll)
    if (sc.s == screen_ && (widget == sc.up || widget == sc.down)) {
      int& first = v.lineScroll[sc.list];
      const auto lo = v.linesOverride.find(sc.list);
      const int n = lo != v.linesOverride.end() ? int(lo->second.size()) : 0;
      first = std::clamp(first + (widget == sc.up ? -1 : 1), 0, std::max(0, n - 1));
      return true;
    }
  if (screen_ == Screen::Raw) {
    if (const int l = ui.textBoxLineAt(v, kCats, x, y); l >= 0 && l < 6) {
      category_ = l;
      selEntry_ = -1;
    } else if (const int l2 = ui.textBoxLineAt(v, kList, x, y); l2 >= 0) {
      selEntry_ = size_t(l2) < shownGoods_.size() ? int(shownGoods_[size_t(l2)]) : -1;  // selection mode 3
      selBay_ = -1;
    } else if (const int b = player_.ship.bayForMask(ui.maskAt(v, x, y)); b >= 0 && b < int(player_.cargo.size())) {
      selBay_ = player_.cargo[size_t(b)] >= 0 ? cargo::anchorOf(player_, b) : -1;  // mode 1 / 2 (shift)
      selAll_ = selBay_ >= 0 && shift && cargo::multiSelectable(player_, cat_, selBay_);  // FUN_00418560
      if (selBay_ < 0) pickBay_ = b;  // empty: selected field (FUN_004101d0)
      else selEntry_ = -1;
    } else if (widget == kPut && selBay_ >= 0) {
      // FUN_00508b10: vtable +0x178(FUN_00516ce0(1), 0) == 0 -> nothing happens
      const CatalogItem* sel = cat_.find(player_.cargo[size_t(selBay_)]);
      if (!sel || !refineryAccepts(*sel, false, false, activeLevel)) return true;
      const int putBay = selBay_;
      const int r = reftrade::put(player_, cat_, e, selBay_, selAll_);
      if (r == 0) message = cat_.text(kTxtFull);
      if (r > 0) record(0, putBay, selAll_, 0, -1);
      if (r > 0) selBay_ = player_.cargo[size_t(selBay_)] >= 0 ? selBay_ : -1;
    } else if (widget == kGet && selEntry_ >= 0) {
      // FUN_00508b10: FUN_0040fa70 at the selected field only (no field -> text 230)
      const int getItem = size_t(selEntry_) < e.goods.size() ? e.goods[size_t(selEntry_)].first : -1;
      if (pickBay_ < 0 || !reftrade::get(player_, cat_, e, size_t(selEntry_), pickBay_)) message = cat_.text(kTxtNoSpace);
      else record(1, 0, false, getItem, pickBay_);
      selEntry_ = -1;
    } else if (widget == kFill && selBay_ >= 0) {
      if (reftrade::fill(player_, cat_, e, selBay_)) record(2, selBay_, false, 0, -1);
    } else if (widget == kRotate && selBay_ >= 0) {
      const int nb = cargo::rotate(player_, cat_, selBay_);
      if (nb >= 0) selBay_ = nb;
    } else {
      return false;
    }
    refresh(v);
    return true;
  }
  if (screen_ == Screen::Factory) {
    // check boxes 651..655 (FUN_004f6c90 0x2B/0x2C) only on a queue entry (DAT_006434ec = 2): row r -> the r-th level
    // k with vtable +0x58(k) and licence k; on -> FUN_00510ea0 (+0x14 |= 1 << k), off -> FUN_00510ec0
    for (const Widget& w : v.dlg.widgets) {
      if (w.tag == 'k' && w.id == 661 && online && !v.hidden.count(w.id) && x >= w.x && x < w.x + 16 && y >= w.y &&
          y < w.y + 16) {  // automatic production
        autoProduction = !autoProduction;
        autoProductionOut = autoProduction ? 1 : 0;
        refresh(v);
        return true;
      }
      if (w.tag != 'k' || w.id < 651 || w.id > 655 || v.hidden.count(w.id) || x < w.x || x >= w.x + 16 || y < w.y ||
          y >= w.y + 16)
        continue;
      if (activeList_ != 2 || selQueue_ < 0 || size_t(selQueue_) >= e.queue.size()) return true;
      RefineryOrder& o = e.queue[size_t(selQueue_)];
      const CatalogItem* it = cat_.find(o.itemId);
      for (int k = 0, r = 0; it && k < 6; ++k) {
        if (!(reftrade::factoryUpgradeLevels(cat_, *it) >> k & 1) || !licences || !(*licences >> k & 1)) continue;
        if (r++ == w.id - 651) { o.mask ^= 1 << k; break; }
      }
      refresh(v);
      return true;
    }
    if (const int l = ui.textBoxLineAt(v, kProducts, x, y); l >= 0) {
      selProduct_ = size_t(l) < products_.size() ? l : -1;
      activeList_ = 1;
    } else if (const int l2 = ui.textBoxLineAt(v, kQueue, x, y); l2 >= 0) {
      selQueue_ = size_t(l2) < e.queue.size() ? l2 : -1;
      activeList_ = 2;
    } else if (const int l3 = ui.textBoxLineAt(v, kProduced, x, y); l3 >= 0) {
      selProduced_ = size_t(l3) < e.produced.size() ? l3 : -1;
      activeList_ = 3;
    } else if (widget == kAdd && selProduct_ >= 0) {  // FUN_00511060: new chain entry, amount 1 (FUN_00510fd0 / FUN_00511020 -> FUN_00510f70(.., 1, ..))
      e.order(products_[size_t(selProduct_)]->id, 1);
      selQueue_ = int(e.queue.size()) - 1;
    } else if (widget == kDelete && selQueue_ >= 0) {
      e.queue.erase(e.queue.begin() + selQueue_);
      selQueue_ = -1;
    } else if (widget == kCountUp && selQueue_ >= 0) {  // +0x10 + 1, limited by the store (FUN_00511150(1))
      if (e.producedCount() + e.queue[size_t(selQueue_)].count < RefineryEconomy::kMaxProduced) ++e.queue[size_t(selQueue_)].count;
    } else if (widget == kCountDown && selQueue_ >= 0) {
      if (e.queue[size_t(selQueue_)].count > 1) --e.queue[size_t(selQueue_)].count;
    } else if (widget == kProduce) {  // FUN_00518090
      bool full = false;
      const bool had = !e.queue.empty();
      if (e.queue.empty()) message = cat_.text(kTxtFactoryEmpty);
      else if (!e.produce(cat_, &full)) message = full ? cat_.text(kTxtFull) : cat_.text(kTxtNoResources);
      if (had) record(4, 0, false, 0, -1);  // online: the server produces as well (0x85)
      selQueue_ = -1;
    } else {
      return false;
    }
    refresh(v);
    return true;
  }
  if (screen_ == Screen::Customer) {
    if (const int l = ui.textBoxLineAt(v, kList, x, y); l >= 0) {  // selection mode 3
      selProduced_ = size_t(l) < e.produced.size() ? l : -1;
      selBay_ = -1;
    } else if (const int b = player_.ship.bayForMask(ui.maskAt(v, x, y)); b >= 0 && b < int(player_.cargo.size())) {
      selBay_ = player_.cargo[size_t(b)] >= 0 ? cargo::anchorOf(player_, b) : -1;
      selAll_ = selBay_ >= 0 && shift && cargo::multiSelectable(player_, cat_, selBay_);  // FUN_00418560
      if (selBay_ < 0) pickBay_ = b;  // empty: selected field (FUN_004101d0)
      else selProduced_ = -1;
    } else if (widget == kGet && selProduced_ >= 0) {  // 203 "buy"
      // FUN_0050c9c0: at the selected field only (no field -> text 230)
      // online (0x87 FUN_004ad7c0): the price goes to the refinery account of a player's refinery
      const int idx = selProduced_;
      const int r = pickBay_ < 0 ? 230
                                 : reftrade::buyFromRefinery(player_, cat_, e, size_t(selProduced_), 0,
                                                             online && !cityOwned ? &customerAccount : nullptr, pickBay_,
                                                             online && upgradePricesKnown ? &upgradePrices : nullptr);
      if (r > 0) message = cat_.text(r);
      if (r == 0) record(6, 0, false, idx, pickBay_);
      if (size_t(selProduced_) >= e.produced.size()) selProduced_ = -1;
    } else if (widget == kPut && selBay_ >= 0) {  // 204 "sell"
      // online (0x5E): regulator of the goods type, the refinery account and the free capacity of the server's stock
      const CatalogItem* sel = cat_.find(player_.cargo[size_t(selBay_)]);
      const int k = sel ? reftrade::regulatorIndex(*sel) : -1;
      const bool net = online && !cityOwned;
      const int sellBay = selBay_;
      const long r = reftrade::sellToRefinery(player_, cat_, selBay_, selAll_, cityOwned, net && k >= 0 ? regulators[k] : 0,
                                              net ? &customerAccount : nullptr, activeLevel, nullptr,
                                              online && stockTotal >= 0 ? RefineryEconomy::kCapacity - stockTotal : -1);
      if (r == -2) message = cat_.text(357);
      if (r == -3) message = cat_.text(kTxtFull);
      if (r >= 0) {
        record(3, sellBay, selAll_, 0, -1);
        selBay_ = -1;
      }
    } else if (widget == kRotate && selBay_ >= 0) {
      const int nb = cargo::rotate(player_, cat_, selBay_);
      if (nb >= 0) selBay_ = nb;
    } else {
      return false;
    }
    refresh(v);
    return true;
  }
  if (screen_ == Screen::Storage) {
    if (const int l = ui.textBoxLineAt(v, kList, x, y); l >= 0) {
      selProduced_ = size_t(l) < e.produced.size() ? l : -1;
    } else if (const int b = player_.ship.bayForMask(ui.maskAt(v, x, y)); b >= 0 && b < int(player_.cargo.size())) {
      if (player_.cargo[size_t(b)] < 0) pickBay_ = b;  // empty: selected field (FUN_0050b0a0 -> FUN_004101d0)
    } else if (widget == kGet && selProduced_ >= 0) {
      // FUN_0050b0a0: at the selected field only (no field -> text 230)
      if (pickBay_ < 0 || !reftrade::takeProduced(player_, cat_, e, size_t(selProduced_), pickBay_))
        message = cat_.text(kTxtNoSpace);
      else record(5, 0, false, selProduced_, pickBay_);  // 0x87 FUN_004ad7c0 from FUN_0050b0a0
      if (size_t(selProduced_) >= e.produced.size()) selProduced_ = -1;
    } else {
      return false;
    }
    refresh(v);
    return true;
  }
  (void)kExit; (void)kHub; (void)kMessages; (void)kRaw; (void)kStorage; (void)kFactory; (void)kMap;
  return false;
}

}  // namespace sarac

namespace sarac {
int RefineryScreens::describedItem() const {
  if (screen_ == Screen::Factory) {
    // FUN_004f6c90 0x16 (F11): the list last selected (DAT_006434ec): 1 = the product of list 501 at its cursor;
    // 2 / 3 = the queue / store entry at the cursor of 502 / 503 -> FUN_00510d70 makes an object of it (vtable +0xC4
    // from the template, upgrade mask +0x98) and describes its type +0x34; no list selected yet -> nothing
    if (activeList_ == 1)
      return selProduct_ >= 0 && selProduct_ < int(products_.size()) && products_[size_t(selProduct_)]
                 ? products_[size_t(selProduct_)]->id : -1;
    const std::vector<RefineryOrder>* list = !eco_ ? nullptr : activeList_ == 2 ? &eco_->queue
                                                             : activeList_ == 3 ? &eco_->produced : nullptr;
    const int sel = activeList_ == 2 ? selQueue_ : selProduced_;
    return list && sel >= 0 && size_t(sel) < list->size() ? (*list)[size_t(sel)].itemId : -1;
  }
  const int a = selBay_ >= 0 ? cargo::anchorOf(player_, selBay_) : -1;
  return a >= 0 ? player_.cargo[size_t(a)] : -1;
}
}  // namespace sarac
