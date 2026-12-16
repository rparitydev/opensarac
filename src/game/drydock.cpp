#include "game/drydock.h"
#include "game/moneylog.h"

#include "game/cargo.h"
#include "game/weapons.h"

#include <algorithm>
#include <cstdio>

namespace sarac {
namespace {
constexpr int kCredits = 453, kTitle = 454, kName = 304, kPrice = 510, kUpgradePrice = 511, kTotal = 512;
constexpr int kRepair = 224, kRepairAll = 225, kUpgrade = 226, kRotate = 227, kLevels = 500, kLevelUp = 239, kLevelDown = 240;
constexpr int kTxtDryDock = 49, kTxtNoCredits = 235, kTxtTotal = 318, kTxtPrice = 319, kTxtUpgradePrice = 320;
constexpr uint16_t kLevelOff = 0x0200;  // (0, 0x40, 0) in RGB565 (FUN_004f4d10)

std::string fmt(const std::string& f, long v) {  // original "...%ld..." texts (catalog); other texts stay as they are
  const auto p = f.find('%');
  const bool ok = p != std::string::npos && f.compare(p, 3, "%ld") == 0 && f.find('%', p + 1) == std::string::npos;
  if (!ok) return f;
  char buf[160];
  std::snprintf(buf, sizeof buf, f.c_str(), v);
  return buf;
}
}  // namespace

void DryDock::attach(DialogView& v, const std::string& cityName, bool foreign, int cityId) {
  city_ = cityName;
  foreign_ = foreign;
  cityId_ = cityId;
  slot_ = -1;
  level_ = 0;  // FUN_004f4e30 0xD: FUN_00566400(1, 0) = first line selected, list scrolled to the top
  message.clear();
  // runtime-only widgets (descriptions 601..606, 765); 303 = icon box; the licences 998 only in a city (FUN_004f4e30
  // 0xD hides it when Player +0x3CD = refinery drydock)
  for (int id : {601, 602, 603, 604, 605, 606, 765}) v.hidden.insert(id);
  if (cityId <= 0) v.hidden.insert(998);
  refresh(v);
}

// upgrades of the selected object: armor plate (ShipSystems) or a cargo item (cartridge / launcher, weapons::)
// cargo devices with durability (KLP, FUN_00430720 via FUN_00416620 over all cargo objects): 500 * units * rate / 100
int DryDock::cargoRepairPrice(int bay) const {
  const int a = cargo::anchorOf(player_, bay);
  if (a < 0 || a >= int(player_.cargoDamage.size()) || player_.cargoDamage[size_t(a)] <= 0) return 0;
  const CatalogItem* it = cat_.find(player_.cargo[size_t(a)]);
  if (!it || it->numbers.empty()) return 0;
  const int dmg = player_.cargoDamage[size_t(a)];
  const int units = dmg / 10000 + (dmg % 10000 != 0 ? 1 : 0);
  int p = 500 * units * it->numbers[0] / 100;
  if (foreign_) p = int(p * 1.1);
  return p;
}
int DryDock::cargoRepairTotal() const {
  int sum = 0;
  for (int b = 0; b < int(player_.cargo.size()); ++b)
    if (cargo::anchorOf(player_, b) == b) sum += cargoRepairPrice(b);
  return sum;
}
void DryDock::repairCargo(int bay) {
  const int a = cargo::anchorOf(player_, bay);
  if (a < 0) return;
  for (int c : cargo::cellsOf(player_, a))
    if (c < int(player_.cargoDamage.size())) player_.cargoDamage[size_t(c)] = 0;
}

int DryDock::bay() const {  // cargo bay of the selected slot (FUN_00410210), -1 if none
  const auto& sl = player_.ship.slots();
  return slot_ >= 0 && slot_ < int(sl.size()) ? player_.ship.bayForMask(sl[size_t(slot_)].maskId) : -1;
}
bool DryDock::canUp(int l) const {
  if (!allowUpgrade) return false;  // FUN_004f4850: 226 locked
  return player_.ship.canUpgrade(slot_, l, cityId_) || weapons::canUpgrade(player_, cat_, bay(), l, cityId_);
}
int DryDock::upPrice(int l) const {
  if (player_.ship.armor(slot_)) return player_.ship.upgradePrice(slot_, l, foreign_);
  return weapons::upgradePrice(player_, cat_, bay(), l, foreign_);
}
void DryDock::selectedMoney(std::string& name, int& pct, std::string& upName, int& upQty) const {
  const ShipSystems& sh = player_.ship;
  name.clear(); upName.clear(); pct = 0; upQty = 1;
  if (const ShipSystems::Device* d = sh.device(slot_)) {
    name = sh.def(*d).name;
    pct = sh.damagePercent(slot_);
  } else if (const ShipSystems::Armor* a = sh.armor(slot_)) {
    if (const CatalogItem* it = cat_.find(a->itemId)) name = it->name;
    pct = sh.armorPercent(slot_);
  } else if (const ShipSystems::Tank* tk = sh.tank(slot_)) {
    if (const CatalogItem* it = cat_.find(tk->itemId)) name = it->name;
    pct = sh.tankDamagePercent(slot_);
  } else if (const int a = cargo::anchorOf(player_, bay()); a >= 0) {
    if (const CatalogItem* it = cat_.find(player_.cargo[size_t(a)])) {
      const bool pk = a < int(player_.cargoPacked.size()) && player_.cargoPacked[size_t(a)] != 0;
      const DeviceMoney dm = deviceMoney(cat_, *it, cargo::fill(player_, cat_, a), it->fillMax, pk);
      name = dm.name;
      const int max = it->numbers.size() > 1 ? it->numbers[1] * 10000 : 0;
      pct = max > 0 ? int((long long)player_.cargoDamage[size_t(a)] * 100 / max) : 0;
      if (dm.sub) { upName = dm.subName; upQty = dm.amount; }  // +0x130 -> +0x1EC, +0x134 = fill / loaded shots
    }
  }
  if (upName.empty()) upName = name;  // +0x130 = FUN_00407a90 -> +0xC, +0x134 = 1
}

int DryDock::actionPrice(int act, int level) const {
  const ShipSystems& sh = player_.ship;
  int price = -1;
  if (act == kActRepair && allowRepair) {
    const bool cargoItem = !sh.device(slot_) && !sh.armor(slot_) && !sh.tank(slot_) && bay() >= 0;
    price = cargoItem ? cargoRepairPrice(bay()) : sh.repairPrice(slot_, foreign_);
  } else if (act == kActRepairAll && allowRepair) {
    price = sh.totalRepairPrice(foreign_) + cargoRepairTotal();
  } else if (act == kActUpgrade && level >= 0 && level < 6 && canUp(level)) {
    return upPrice(level);
  }
  return price > 0 ? price : -1;
}

int DryDock::perform(int act, int level) {
  const int price = actionPrice(act, level);
  if (price < 0) return 1;
  if (!player_.debug && player_.credits < price) return 2;  // FUN_004f4e30 +0x530: free
  if (!player_.debug) player_.credits -= price;
  ShipSystems& sh = player_.ship;
  if (act == kActRepair) {
    if (!sh.device(slot_) && !sh.armor(slot_) && !sh.tank(slot_) && bay() >= 0) repairCargo(bay());
    else sh.repair(slot_);
  } else if (act == kActRepairAll) {
    sh.repairAll();
    for (int& d : player_.cargoDamage) d = 0;
  } else {
    applyUp(level);  // vtable +0x60(level, 1)
  }
  done.push_back({act, slot_, level});
  return 0;
}

void DryDock::applyUp(int l) {
  if (player_.ship.armor(slot_)) player_.ship.applyUpgrade(slot_, l);
  else weapons::applyUpgrade(player_, cat_, bay(), l);
}

void DryDock::firstAvailableLevel() {
  for (int l = 0; l < 6; ++l)
    if (canUp(l)) {
      level_ = l;
      return;
    }
}

void DryDock::refresh(DialogView& v) {
  const std::string t = cat_.text(kTxtDryDock);
  v.textOverride[kTitle] = city_ + " " + (t.empty() ? "Trockendock" : t);
  v.textOverride[kCredits] = std::to_string(player_.credits);
  // cargo bay icons as in the warehouse
  v.regionIcons.clear();
  v.spanIcons.clear();
  cargo::addIcons(player_, cat_, v);
  const ShipSystems& sh = player_.ship;
  for (int s = 0; s < int(sh.slots().size()); ++s)
    if (const std::string ic = sh.armorIcon(s); !ic.empty()) v.regionIcons[sh.slots()[size_t(s)].maskId] = ic;
    else if (sh.tank(s)) v.regionIcons[sh.slots()[size_t(s)].maskId] = sh.tankIcon(s);
  // FUN_004f49f0 (DAT_00643458 = 2): galka only on the selected device (cargo +4) at its anchor; no baksik
  v.markers.clear();
  if (slot_ >= 0 && slot_ < int(sh.slots().size())) {
    if (const int b = bay(); b >= 0) cargo::addMarkers(player_, cat_, v, b, false, -1);
    else if (sh.device(slot_) || sh.armor(slot_) || sh.tank(slot_))
      v.markers.push_back({sh.slots()[size_t(slot_)].maskId, 1, "OBJECT\\ICO\\GALKA"});
  }
  v.widgetIcons.erase(303);  // icon box 303 (FUN_004f4850: vtable +0xD8 GetIcon of the selected device)
  if (slot_ >= 0) {
    if (const std::string ic = sh.armorIcon(slot_); !ic.empty()) v.widgetIcons[303] = ic;
    else if (sh.tank(slot_)) v.widgetIcons[303] = sh.tankIcon(slot_);
    else if (const int b = sh.bayForMask(sh.slots()[size_t(slot_)].maskId); b >= 0)
      if (const std::string ic = cargo::iconOf(player_, cat_, b); !ic.empty()) v.widgetIcons[303] = ic;
  }
  // descriptions 601..605 (FUN_004f3830 -> FUN_0042fe80 -> FUN_004eb4e0), 606 = artifact name (alien font)
  std::vector<std::string> lines;
  v.hidden.insert(606);
  auto itemLines = [&](const CatalogItem* it, int pct, int state, int ups, const cargo::FillLine* fl = nullptr) {
    if (it) lines = cargo::describe(cat_, *it, pct, state, ups, fl);
  };
  if (const ShipSystems::Device* d = sh.device(slot_)) {
    v.textOverride[kName] = sh.def(*d).name;
    // standard devices (vtable 0x591B34): +0xA4 = FUN_00430b30 "%s : %d%%" (text 159, damage +0x28 * 100 / +0x24)
    // only with durability (+0x24 >= 10000), no size / state line; +0xA8 = FUN_0042e4f0 adds nothing. (Its estimated
    // range "%s : %d%%-%d%%" by rank, FUN_004c56b0, needs parameter 2 = 1 - only the info view of React6 passes it.)
    if (sh.maxDamage(*d) >= 10000) {
      char buf[64];
      std::snprintf(buf, sizeof buf, "%s : %d%%", cat_.text(159).c_str(), sh.damagePercent(slot_));
      lines.push_back(buf);
    }
    v.textOverride[kPrice] = fmt(cat_.text(kTxtPrice), sh.repairPrice(slot_, foreign_));
  } else if (const ShipSystems::Armor* a = sh.armor(slot_)) {  // armor plate (layer 1, installed)
    const CatalogItem* it = cat_.find(a->itemId);
    v.textOverride[kName] = it ? it->name : "";
    itemLines(it, sh.armorPercent(slot_), 2, 0);
    v.textOverride[kPrice] = fmt(cat_.text(kTxtPrice), sh.repairPrice(slot_, foreign_));
  } else if (const ShipSystems::Tank* tk = sh.tank(slot_)) {  // installed tank
    const CatalogItem* it = cat_.find(tk->itemId);
    v.textOverride[kName] = it ? it->name : "";
    const cargo::FillLine fl = cargo::tankFillLine(cat_, tk->kind, tk->fill, tk->max);  // FUN_0042c4b0 / FUN_0042cbf0
    itemLines(it, tk->maxDamage > 0 ? sh.tankDamagePercent(slot_) : -1, 2, 0, tk->kind < 2 ? &fl : nullptr);
    v.textOverride[kPrice] = fmt(cat_.text(kTxtPrice), sh.repairPrice(slot_, foreign_));
  } else if (const int a = cargo::anchorOf(player_, bay()); a >= 0) {  // cargo item (damage, weapon upgrades)
    const CatalogItem* it = cat_.find(player_.cargo[size_t(a)]);
    v.textOverride[kName] = it ? it->name : "";
    const int max = it && it->numbers.size() > 1 ? it->numbers[1] * 10000 : 0;
    const int st = a < int(player_.cargoState.size()) ? player_.cargoState[size_t(a)] : 0;
    const int ups = a < int(player_.cargoUpgrades.size()) ? player_.cargoUpgrades[size_t(a)] : 0;
    cargo::FillLine fl;
    const bool hasFill = cargo::fillLineOf(player_, cat_, a, fl);
    itemLines(it, max > 0 ? int((long long)player_.cargoDamage[size_t(a)] * 100 / max) : -1, st, ups,
              hasFill ? &fl : nullptr);
    v.textOverride[kPrice] = max > 0 ? fmt(cat_.text(kTxtPrice), cargoRepairPrice(a)) : "";
    if (it && it->artifact != CatalogItem::Artifact::None && !it->artifactName.empty()) {
      v.textOverride[606] = it->artifactName;  // type 10 with +0xB4 -> FUN_004eb470(606)
      v.hidden.erase(606);
    }
  } else {
    v.textOverride[kName] = "";
    v.textOverride[kPrice] = "";
  }
  for (int i = 0; i < 5; ++i) {
    if (i < int(lines.size())) { v.textOverride[601 + i] = lines[size_t(i)]; v.hidden.erase(601 + i); }
    else v.hidden.insert(601 + i);
  }
  v.textOverride[kTotal] = fmt(cat_.text(kTxtTotal), sh.totalRepairPrice(foreign_) + cargoRepairTotal());
  if (!allowRepair) {  // FUN_004f3830: repair price lines only with DAT_005d3db0
    v.textOverride[kPrice] = "";
    v.textOverride[kTotal] = "";
  }
  // upgrade list 500 (FUN_004f4d10) and 511 / 226 (FUN_004f49f0, FUN_004f4850: 226 only when vtable +0x74 holds)
  auto& colors = v.lineColor[kLevels];
  colors.clear();
  for (int l = 0; l < 6; ++l)
    if (!canUp(l)) colors[l] = kLevelOff;
  v.lineHighlight[kLevels] = level_;
  const bool can = canUp(level_);
  // FUN_004f4850: locked buttons get the plain picture (FUN_004eb410 with DAT_006434a8.. = repair1/repall1/upgrad1)
  if (can) v.disabled.erase(kUpgrade);
  else v.disabled.insert(kUpgrade);
  for (int id : {kRepair, kRepairAll}) {
    if (allowRepair) v.disabled.erase(id);
    else v.disabled.insert(id);
  }
  v.textOverride[kUpgradePrice] =
      can ? fmt(cat_.text(kTxtUpgradePrice), upPrice(level_))
            : "";
  if (sea) seaRefresh(v);
}

int DryDock::selAnchor() const { return cargo::anchorOf(player_, bay()); }

bool DryDock::hasSelectedObject() const {
  if (selAnchor() >= 0) return true;
  if (slot_ < 0 || slot_ >= int(player_.ship.slots().size())) return false;
  const ShipSystems& sh = player_.ship;
  return sh.device(slot_) || sh.armor(slot_) || sh.tank(slot_);
}

int DryDock::selectedItemId() const {
  if (const int a = selAnchor(); a >= 0) return player_.cargo[size_t(a)];
  if (slot_ < 0) return -1;
  if (const ShipSystems::Armor* ar = player_.ship.armor(slot_)) return ar->itemId;
  if (const ShipSystems::Tank* t = player_.ship.tank(slot_)) return t->itemId;
  return -1;
}

bool DryDock::canRotate() const {  // vtable +0x150 (FUN_0042f940), as the rotate button 227
  const int a = selAnchor();
  const CatalogItem* it = a >= 0 ? cat_.find(player_.cargo[size_t(a)]) : nullptr;
  if (!it || it->w == it->h) return false;
  return player_.cargoState[size_t(a)] != 2 || cargo::installsInBays(*it);
}
bool DryDock::canActivate() const {
  // vtable +0x158: FUN_00407b60 -> +0x148 (FUN_0042f7c0: not installed now, an installed state exists); cartridges
  // FUN_00419480: +0x148 or +0x24C (1 for the concrete *_CARTRIDGE classes)
  const int a = selAnchor();
  const CatalogItem* it = a >= 0 ? cat_.find(player_.cargo[size_t(a)]) : nullptr;
  if (!it) return false;
  if (cargo::isCartridge(*it)) return true;
  if (player_.cargoState[size_t(a)] == 2) return false;
  return cargo::installsInBays(*it) || ShipSystems::armorFromItem(*it).type >= 0 ||
         ShipSystems::tankFromItem(*it).kind >= 0;
}
bool DryDock::canStore() const {  // vtable +0x14C (FUN_0042f880): installed now, a state without the flag exists
  const int a = selAnchor();
  if (a >= 0) return player_.cargoState[size_t(a)] == 2;
  return player_.ship.armor(slot_) || (player_.ship.tank(slot_) && player_.ship.tank(slot_)->kind < 2);
}
bool DryDock::canOverboard() const {  // vtable +0xFC: 1 for every KLP object (cargo items, armor plates, tanks)
  return selAnchor() >= 0 || player_.ship.armor(slot_) || player_.ship.tank(slot_);
}

void DryDock::selectBay(int anchor) {
  for (size_t s = 0; s < player_.ship.slots().size(); ++s)
    if (player_.ship.bayForMask(player_.ship.slots()[s].maskId) == anchor) slot_ = int(s);
}

void DryDock::seaRefresh(DialogView& v) {  // FUN_004eb7f0 mode 1: buttons by vtable checks, F11 lines 831 / 832
  auto show = [&](int id, bool on) {  // FUN_004eb2f0: vtable +0x14 (show) and +0x18 (enable)
    if (on) v.hidden.erase(id);
    else v.hidden.insert(id);
  };
  show(235, canRotate());
  show(237, canActivate());
  show(236, canStore());
  show(238, canOverboard());
  show(240, true);
  // 831 / 832 "Drücke F11 ..." only with a description of the type (FUN_00464bf0) - the F11 text is CLOSEOUT 35
  show(831, false);
  show(832, false);
}

bool DryDock::seaButton(DialogView& v, int id) {
  const int a = selAnchor();
  const CatalogItem* it = a >= 0 ? cat_.find(player_.cargo[size_t(a)]) : nullptr;
  ShipSystems& sh = player_.ship;
  message.clear();
  if (id == 235) {  // FUN_0040ecd0 + FUN_0040ef00, no room -> OK box text 231
    if (!canRotate()) return true;
    if (const int na = cargo::rotate(player_, cat_, bay()); na >= 0) selectBay(na);
    else message = cat_.text(231);
  } else if (id == 237) {
    if (!canActivate() || !it) return true;
    if (cargo::isCartridge(*it)) {  // vtable +0x148 = 0: FUN_00417a00(item, 1), else text 228
      if (!cargo::loadIntoInstalled(player_, cat_, a)) message = cat_.text(228);
    } else if (cargo::installsInBays(*it)) {  // FUN_0040ebd0(0); weapons (vtable +0x15C = 1): text 229
      if (const int na = cargo::changeState(player_, cat_, a, true); na >= 0) selectBay(na);
      else message = cat_.text(229);
    } else {  // armor plate / tank: into a free ship slot of its kind (state 2), else text 230
      const ShipSystems::Armor ar = ShipSystems::armorFromItem(*it);
      ShipSystems::Tank tk = ShipSystems::tankFromItem(*it);
      int s = -1;
      if (ar.type >= 0) s = sh.freeArmorSlot();
      else if (tk.kind >= 0) s = sh.freeTankSlot(tk.kind);
      bool ok = false;
      if (s >= 0 && ar.type >= 0) {
        ShipSystems::Armor x = ar;
        x.damage = player_.cargoDamage[size_t(a)];
        ok = sh.installArmor(s, x);
      } else if (s >= 0) {
        if (tk.kind < 2) tk.fill = cargo::fill(player_, cat_, a);
        tk.damage = player_.cargoDamage[size_t(a)];
        ok = sh.installTank(s, tk);
      }
      if (ok) {
        cargo::remove(player_, a);
        slot_ = s;
      } else {
        message = cat_.text(230);
      }
    }
  } else if (id == 236) {  // FUN_0040ebd0(1), no room -> text 231
    if (!canStore()) return true;
    if (a >= 0) {
      if (const int na = cargo::changeState(player_, cat_, a, false); na >= 0) selectBay(na);
      else message = cat_.text(231);
    } else {  // installed armor plate / tank: back into the cargo bays (states 0, 1)
      const ShipSystems::Armor* ar = sh.armor(slot_);
      const ShipSystems::Tank* tk = sh.tank(slot_);
      const CatalogItem* ci = cat_.find(ar ? ar->itemId : tk ? tk->itemId : -1);
      int na = -1;
      if (ci && cargo::place(player_, *ci, -1, 0, &na)) {
        const int dmg = ar ? ar->damage : tk->damage, fl = tk ? tk->fill : -1;
        for (int c : cargo::cellsOf(player_, na)) player_.cargoDamage[size_t(c)] = dmg;
        if (tk) cargo::setFill(player_, na, fl);
        if (ar) sh.removeArmor(slot_);
        else sh.removeTank(slot_);
        selectBay(na);
      } else {
        message = cat_.text(231);
      }
    }
  } else if (id == 238) {  // FUN_00415580(0): the object(s) into the sea (FUN_00521ab0), the device is deleted
    if (!canOverboard()) return true;
    if (it) {
      // goods (KLP_GOODS_CONTAINER): +0x248 objects = fill / unit (+0xC0), packed (+0xC8): one object 152
      // (DAT_00603700, refined.ob); other KLP objects: one of their own type (+0x34)
      const bool packed = player_.cargoPacked[size_t(a)] != 0;
      int count = 1, type = it->id;
      if (packed) type = 152;
      else if (it->q > 0 && it->refill == Refill::Goods) count = cargo::fill(player_, cat_, a) / it->q;
      if (count > 0) overboard.push_back({type, count, player_.cargoDamage[size_t(a)]});
      cargo::remove(player_, a);
    } else if (const ShipSystems::Armor* ar = sh.armor(slot_)) {
      overboard.push_back({ar->itemId, 1, ar->damage});
      sh.removeArmor(slot_);
    } else if (const ShipSystems::Tank* tk = sh.tank(slot_)) {
      overboard.push_back({tk->itemId, 1, tk->damage});
      sh.removeTank(slot_);
    }
  } else {
    return false;
  }
  refresh(v);
  return true;
}

bool DryDock::click(Ui& ui, DialogView& v, int x, int y, int widget) {
  ShipSystems& sh = player_.ship;
  const int region = ui.maskAt(v, x, y);
  if (region > 0) {
    for (size_t s = 0; s < sh.slots().size(); ++s)  // FUN_00410210: mask id -> slot
      if (sh.slots()[s].maskId == region) {
        const bool changed = slot_ != int(s);
        slot_ = int(s);
        if (changed) firstAvailableLevel();  // event 0x1B -> FUN_004f4d10(device, changed)
        message.clear();
        refresh(v);
        return true;
      }
  }
  if (widget == kRotate) {  // 227 (DAT_005d3d54) as in the warehouse: FUN_0040ecd0, no room -> text 231
    const int b = bay();
    const int a = cargo::anchorOf(player_, b);
    const CatalogItem* it = a >= 0 ? cat_.find(player_.cargo[size_t(a)]) : nullptr;
    // vtable +0x150 (FUN_0042f940) only: installed devices with the shape 1 x 1 are not rotatable, bay-installed ones
    // (launchers) are and leave the installed state (cargo::rotate)
    const bool installed = a >= 0 && a < int(player_.cargoState.size()) && player_.cargoState[size_t(a)] == 2;
    if (it && it->w != it->h && (!installed || cargo::installsInBays(*it))) {
      if (const int na = cargo::rotate(player_, cat_, b); na >= 0) {
        for (size_t s = 0; s < player_.ship.slots().size(); ++s)  // keep the item selected
          if (player_.ship.bayForMask(player_.ship.slots()[s].maskId) == na) slot_ = int(s);
        message.clear();
      } else {
        message = cat_.text(231);
      }
    }
    refresh(v);
    return true;
  }
  if (widget == kLevelUp || widget == kLevelDown) {  // event 0x1C: cursor +-1 within the 6 lines
    level_ = std::clamp(level_ + (widget == kLevelUp ? -1 : 1), 0, 5);
    message.clear();
    refresh(v);
    return true;
  }
  if (const int l = ui.textBoxLineAt(v, kLevels, x, y); l >= 0 && l < 6) {
    level_ = l;
    message.clear();
    refresh(v);
    return true;
  }
  if (widget == kUpgrade) {  // widget 226 (DAT_005d3d88)
    if (canUp(level_)) {
      const int price = upPrice(level_);
      std::string n, un;
      int pct = 0, uq = 1;
      selectedMoney(n, pct, un, uq);
      if (perform(kActUpgrade, level_) == 2) message = cat_.text(kTxtNoCredits);
      else {
        if (onMoney) {  // 0x4f5cd3 / 0x4f5d12: "Ausbau von" + the level line (DAT_0064ead8[level] name) with the price
          onMoney(city_, un, 9, 1, uq, 0);
          onMoney(city_, cat_.text(kUpgradeLevels[level_].nameText), 0x89, 1, 0, price);
        }
        message.clear();
        firstAvailableLevel();  // FUN_004f4d10(device, 1)
      }
    }
    refresh(v);
    return true;
  }
  if ((widget == kRepair || widget == kRepairAll) && !allowRepair) return true;  // FUN_004f4850: 224 / 225 locked
  if (widget == kRepair) {  // FUN_004f4e30 widget 224
    const int price = actionPrice(kActRepair, 0);
    if (price > 0) {
      std::string n, un;
      int pct = 0, uq = 1;
      selectedMoney(n, pct, un, uq);  // 0x4f59d3: "Reparieren", amount = damage % (unit 2), before the repair
      if (perform(kActRepair, 0) == 2) message = cat_.text(kTxtNoCredits);
      else {
        if (onMoney) onMoney(city_, n, 2, 2, pct, price);
        message.clear();
      }
    }
    refresh(v);
    return true;
  }
  if (widget == kRepairAll) {  // widget 225
    const int price = actionPrice(kActRepairAll, 0);
    if (price > 0) {
      if (perform(kActRepairAll, 0) == 2) message = cat_.text(kTxtNoCredits);
      else {
        if (onMoney) onMoney(city_, "", 10, 1, 0, price);  // 0x4f5b34: text DAT_006434d0 (bss, never written) = ""
        message.clear();
      }
    }
    refresh(v);
    return true;
  }
  return false;
}

bool DryDock::drop(DialogView& v, int srcMask, int dstMask) {
  const int src = player_.ship.bayForMask(srcMask), dst = player_.ship.bayForMask(dstMask);
  if (src < 0 || dst < 0) return false;
  const int a = cargo::dragDrop(player_, cat_, src, dst);
  if (a < 0) return false;
  for (size_t s = 0; s < player_.ship.slots().size(); ++s)  // keep the moved item selected
    if (player_.ship.bayForMask(player_.ship.slots()[s].maskId) == a) slot_ = int(s);
  message.clear();
  refresh(v);
  return true;
}

}  // namespace sarac

