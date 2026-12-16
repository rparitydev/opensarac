#include "game/shipyard.h"

#include <algorithm>
#include <cstdio>
#include <sstream>

#include "core/textfile.h"
#include "core/vfs.h"
#include "game/cargo.h"

namespace sarac {
namespace {
constexpr int kBuy = 224, kExit = 228, kCredits = 453, kHullList = 500, kVariantList = 501, kPrice = 510;
constexpr int kHullUp = 239, kHullDown = 240, kVarUp = 241, kVarDown = 242, kRank1 = 831, kRank2 = 832;
constexpr int kInfo0 = 600, kRankName = 608;
// texts (index = (address - 0x60E7F0) / 4)
constexpr int kTxtName = 138, kTxtDurability = 312, kTxtManoeuvre = 313, kTxtCargo = 314, kTxtSpeed = 315,
              kTxtNoise = 316, kTxtKmh = 50, kTxtMetre = 60, kTxtPrice = 287, kTxtNoCredits = 235,
              kTxtNoSpace1 = 349, kTxtNoSpace2 = 350, kTxtBought = 393, kTxtSameType = 394;

std::string fmtLd(const std::string& f, const char* fallback, long v) {  // "...%ld..." texts
  const auto p = f.find('%');
  const bool ok = p != std::string::npos && f.compare(p, 3, "%ld") == 0 && f.find('%', p + 1) == std::string::npos;
  char buf[160];
  std::snprintf(buf, sizeof buf, ok ? f.c_str() : fallback, v);
  return buf;
}
}  // namespace

std::vector<Rank> loadRanks(const Vfs& vfs) {
  std::vector<Rank> out;
  auto lines = loadTextLines(vfs, vfs.local("CITY\\RANKS.TXT"));
  if (!lines) return out;
  for (const std::string& l : *lines) {
    std::istringstream ss(l);
    Rank r;
    if (!(ss >> r.name)) continue;
    if (r.name.rfind("Level", 0) == 0) break;  // "Level1".. and the prize lines follow the 13 ranks
    if (!(ss >> r.points)) continue;
    std::replace(r.name.begin(), r.name.end(), '_', ' ');  // FUN_004c4d00: every '_' -> ' ' (no trimming: "Maat ")
    out.push_back(r);
    if (out.size() == 13) break;
  }
  return out;
}

int rankFor(const std::vector<Rank>& ranks, long points) {  // FUN_004c5230: highest rank whose threshold <= points
  for (int i = int(ranks.size()) - 1; i >= 0; --i)
    if (ranks[size_t(i)].points <= points) return i;
  return 0;
}

void ShipYard::attachStart(DialogView& v) {
  attach(v, "", false);
  start_ = true;  // FUN_004cbad0 case 0xD: title 454 = text 347, lists at the current class
  refresh(v);
}

void ShipYard::attach(DialogView& v, const std::string& cityName, bool foreign) {
  foreign_ = foreign;
  start_ = chosen_ = false;
  // title 454 = text 347 "Wähle neues SARAC" (FUN_004ca3f0 case 0xD: STATIC_TEXT 454 -> FUN_00560b10(DAT_0060ed5c),
  // asm 0x4ca6cf; the start choice FUN_004cbad0 does the same at 0x4cbcf7)
  city_ = cityName;
  v.textOverride[454] = cat_.text(347);
  message.clear();
  sel_ = std::clamp(player_.shipClass, 0, std::max(0, int(classes_.size()) - 1));  // DAT_00642ed8 = current + 1
  // widget 1 (60,32 324x276) = 3D preview (FUN_00490fa0 window, event 0x12), drawn by FrontEnd::draw
  v.hidden.insert(996);
  refresh(v);
}

void ShipYard::select(DialogView& v, int cls) {
  // event 0x26: an empty class slot (name[0] == 0) only stores the index (FUN_004ca3f0)
  if (cls < 0 || cls >= int(classes_.size())) return;
  sel_ = cls;
  message.clear();
  refresh(v);
}

int ShipYard::price() const {
  if (sel_ < 0 || sel_ >= int(classes_.size())) return 0;
  // mode 0 (Werft): own class costs nothing; plus the repair price of all damaged devices (FUN_004167d0 with the
  // price mode FUN_004300e0 -> foreign surcharge)
  int p = sel_ == player_.shipClass ? 0 : classes_[size_t(sel_)].cost;
  return p + player_.ship.totalRepairPrice(foreign_, false);  // layer 0 only
}

void ShipYard::refresh(DialogView& v) {
  v.textOverride[kCredits] = std::to_string(player_.credits);
  if (sel_ < 0 || sel_ >= int(classes_.size())) return;
  const ShipClass& c = classes_[size_t(sel_)];
  v.lineHighlight[kHullList] = sel_ / 3;  // list 500 row (FUN_00566400((idx-1)/3+1))
  v.lineHighlight[kVariantList] = sel_ % 3;
  auto line = [&](int text, const std::string& value) { return cat_.text(text) + " : " + value; };
  v.textOverride[kInfo0] = "";  // FUN_004cb190: DAT_00642f54 (bss, never written) - always empty; messages: OK box
  v.textOverride[kInfo0 + 1] = line(kTxtName, c.name);
  v.textOverride[kInfo0 + 2] = line(kTxtDurability, c.durability);
  v.textOverride[kInfo0 + 3] = line(kTxtManoeuvre, c.manoeuvre);
  v.textOverride[kInfo0 + 4] = line(kTxtCargo, std::to_string(c.bays()));
  v.textOverride[kInfo0 + 5] = line(kTxtSpeed, std::to_string((c.maxSpeedI * 36 + 18) / 1000) + " " + cat_.text(kTxtKmh));
  v.textOverride[kInfo0 + 6] = line(kTxtNoise, std::to_string(c.noisePercent * 500 / 100) + " " + cat_.text(kTxtMetre));
  auto show = [&](int id, bool on) { if (on) v.hidden.erase(id); else v.hidden.insert(id); };
  show(kHullUp, sel_ / 3 != 0);
  show(kHullDown, sel_ / 3 != (int(classes_.size()) - 1) / 3);
  show(kVarUp, sel_ % 3 != 0);
  show(kVarDown, sel_ % 3 != 2);
  if (start_) {  // ShowClass returns before rank/price (asm 0x4cb6d8), UpdateButtons without the rank lock (EDX = 1)
    show(kExit, false);
    show(kBuy, true);
    return;
  }
  v.textOverride[kRankName] = c.minRank >= 0 && c.minRank < int(ranks_.size()) ? ranks_[size_t(c.minRank)].name : "";
  v.textOverride[kPrice] = fmtLd(cat_.text(kTxtPrice), "Kaufpreis: %ld credits", price());
  // FUN_004cb8d0: arrows only where the list can move, exit in mode < 2, buy unless the rank is too low
  show(kExit, true);
  const bool rankLow = !player_.debug && rankFor(ranks_, player_.points) < c.minRank;  // +0x530: no rank needed
  show(kBuy, !rankLow);
  show(kRank1, rankLow);
  show(kRank2, rankLow);
}

bool ShipYard::buyClass(int cls) {
  if (cls < 0 || cls >= int(classes_.size())) return false;
  sel_ = cls;
  if (!player_.debug && rankFor(ranks_, player_.points) < classes_[size_t(cls)].minRank) return false;
  return buy();
}

bool ShipYard::buy() {
  if (sel_ == player_.shipClass && !player_.capsule) {  // "Du hast bereits einen SARAC dieses Typs" (not in capsule mode)
    message = cat_.text(kTxtSameType);
    return false;
  }
  if (!player_.debug && player_.credits < price()) {  // FUN_004ca3f0: +0x530 free
    message = cat_.text(kTxtNoCredits);
    return false;
  }
  return change(false);
}

bool ShipYard::change(bool free) {
  const int p = free ? 0 : price();
  const ShipClass& c = classes_[size_t(sel_)];
  // FUN_00418020 (CARGO_SPACE::ConvertCargoSpace): take everything out, then
  //  1. layer-0 objects (cargo items, vtable +0x24 = 0) in slot order: FUN_0040e930 = FindFreeSpace around the
  //     converted slot (FUN_00417ed0, place table entries [6..9]) in their own state; one fails -> all restored, 0;
  //  2. layer-1 objects (armor plates, tanks, ducts): FUN_0040e930 at the converted slot, else FUN_0040e760 (search in
  //     slot order, then the other states - plates can end up 2x2 in the bays); one fails -> restored.
  // The standard devices are rebuilt repaired with the new player object (FUN_00416580).
  constexpr int kBay0 = 30;  // first cargo bay slot in every place table
  const int newType = c.cargoType;
  struct Good { int bay, id, state, fill, ammo, upgrades, packed, damage; };
  std::vector<Good> goods;
  for (int b = 0; b < int(player_.cargo.size()); ++b)
    if (cargo::anchorOf(player_, b) == b)
      goods.push_back({b, player_.cargo[size_t(b)], b < int(player_.cargoState.size()) ? player_.cargoState[size_t(b)] : 0,
                       b < int(player_.cargoFill.size()) ? player_.cargoFill[size_t(b)] : -1,
                       b < int(player_.cargoAmmo.size()) ? player_.cargoAmmo[size_t(b)] : -1,
                       b < int(player_.cargoUpgrades.size()) ? player_.cargoUpgrades[size_t(b)] : 0,
                       b < int(player_.cargoPacked.size()) ? player_.cargoPacked[size_t(b)] : 0,
                       b < int(player_.cargoDamage.size()) ? player_.cargoDamage[size_t(b)] : 0});
  std::vector<std::pair<int, ShipSystems::Armor>> armor;
  std::vector<std::pair<int, ShipSystems::Tank>> tanks;
  for (int s = 0; s < int(player_.ship.slots().size()); ++s) {
    if (const ShipSystems::Armor* a = player_.ship.armor(s)) armor.push_back({s, *a});
    if (const ShipSystems::Tank* t = player_.ship.tank(s)) tanks.push_back({s, *t});
  }
  Player trial = player_;
  trial.ship.load(vfs_, newType, c.hitPointsFactor);
  trial.ship.armorIcons = c.armorIcons;
  trial.ship.ductIcons = c.ductIcons;
  trial.cargo.assign(size_t(c.bays()), -1);
  trial.cargoAnchor.clear();
  trial.cargoState.clear();
  trial.cargoFill.clear();
  trial.cargoAmmo.clear();
  trial.cargoUpgrades.clear();
  trial.cargoPacked.clear();
  trial.cargoDamage.clear();
  auto fail = [&] {
    message = cat_.text(kTxtNoSpace1) + " " + cat_.text(kTxtNoSpace2);  // "%s %s"
    return false;
  };
  for (const Good& g : goods) {  // pass 1
    const CatalogItem* it = cat_.find(g.id);
    CatalogItem one;  // unknown ids stay single-cell
    one.id = g.id;
    const int to = player_.ship.convertSlot(kBay0 + g.bay, newType) - kBay0;
    const int a = to >= 0 ? cargo::placeAround(trial, it ? *it : one, to, g.state) : -1;
    if (a < 0) return fail();
    cargo::setFill(trial, a, g.fill);
    for (int cl : cargo::cellsOf(trial, a)) {
      trial.cargoAmmo[size_t(cl)] = g.ammo;
      trial.cargoUpgrades[size_t(cl)] = g.upgrades;
      trial.cargoPacked[size_t(cl)] = g.packed;
      trial.cargoDamage[size_t(cl)] = g.damage;
    }
  }
  // pass 2 (slot order): armor and tanks share the slot index space
  struct Held { int slot; const ShipSystems::Armor* a; const ShipSystems::Tank* t; };
  std::vector<Held> held;
  for (const auto& [s, a] : armor) held.push_back({s, &a, nullptr});
  for (const auto& [s, t] : tanks) held.push_back({s, nullptr, &t});
  std::sort(held.begin(), held.end(), [](const Held& x, const Held& y) { return x.slot < y.slot; });
  std::vector<const Held*> later;
  for (const Held& h : held) {
    const int to = player_.ship.convertSlot(h.slot, newType);
    const bool ok = h.a ? trial.ship.installArmor(to, *h.a) : trial.ship.installTank(to, *h.t);
    if (!ok) later.push_back(&h);
  }
  for (const Held* h : later) {  // FUN_0040e760: first free fitting slot, else the cargo states in the bays
    const int f = h->a ? trial.ship.freeArmorSlot() : trial.ship.freeTankSlot(h->t->kind);
    bool ok = f >= 0 && (h->a ? trial.ship.installArmor(f, *h->a) : trial.ship.installTank(f, *h->t));
    // the same object moves (FUN_0040e760 -> FUN_0040e930): its damage (+0x28), upgrades (+0x78..) and fill (+0xAC) stay
    int at = -1;
    if (!ok)
      if (const CatalogItem* it = cat_.find(h->a ? h->a->itemId : h->t->itemId)) ok = cargo::place(trial, *it, -1, 0, &at);
    if (!ok) return fail();
    if (at >= 0) {
      for (int cl : cargo::cellsOf(trial, at)) {
        trial.cargoDamage[size_t(cl)] = h->a ? h->a->damage : h->t->damage;
        trial.cargoUpgrades[size_t(cl)] = h->a ? h->a->upgrades : 0;
      }
      if (h->t) cargo::setFill(trial, at, h->t->fill);
    }
  }
  if (!player_.debug) player_.credits -= p;
  if (p > 0 && onMoney) onMoney(city_, cat_.text(348), 0, 1, 0, p);
  player_.shipClass = sel_;
  player_.ship = trial.ship;  // new player object, devices repaired (FUN_00416580) with the moved plates / tanks
  player_.cargo = trial.cargo;
  player_.cargoAnchor = trial.cargoAnchor;
  player_.cargoState = trial.cargoState;
  player_.cargoFill = trial.cargoFill;
  player_.cargoAmmo = trial.cargoAmmo;
  player_.cargoUpgrades = trial.cargoUpgrades;
  player_.cargoPacked = trial.cargoPacked;
  player_.cargoDamage = trial.cargoDamage;
  player_.capsule = false;  // a SARAC again (Player+0x388 = 0)
  message = cat_.text(kTxtBought);  // "SARAC wurde gekauft" (log entry 348 not modelled)
  return true;
}

bool ShipYard::click(Ui& ui, DialogView& v, int x, int y, int widget) {
  const int rows = std::max(1, (int(classes_.size()) + 2) / 3);
  int hull = sel_ / 3, var = sel_ % 3;
  bool changed = false;
  if (widget == kHullUp && hull > 0) { --hull; changed = true; }
  else if (widget == kHullDown && hull < rows - 1) { ++hull; changed = true; }
  else if (widget == kVarUp && var > 0) { --var; changed = true; }
  else if (widget == kVarDown && var < 2) { ++var; changed = true; }
  else if (const int l = ui.textBoxLineAt(v, kHullList, x, y); l >= 0 && l < rows) { hull = l; changed = true; }
  else if (const int l2 = ui.textBoxLineAt(v, kVariantList, x, y); l2 >= 0 && l2 < 3) { var = l2; changed = true; }
  if (changed) {
    select(v, hull * 3 + var);
    return true;
  }
  if (widget == kBuy && start_) {
    // FUN_004cbad0 0x1D/0xE0: class for free, also the current one; **approximation** A224: goods that do not fit the
    // new space keep the old class (the original changes the class first and only logs the failed conversion)
    if (sel_ == player_.shipClass || change(true)) chosen_ = true;
    message.clear();
    return true;
  }
  if (widget == kBuy) {
    if (buy()) bought.push_back(sel_);
    refresh(v);
    return true;
  }
  return false;
}

}  // namespace sarac
