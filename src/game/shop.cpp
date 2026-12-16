#include "game/shop.h"
#include "game/moneylog.h"
#include "game/weapons.h"

#include "game/cargo.h"

#include <algorithm>

#include <cstdio>

namespace sarac {
namespace {
constexpr int kCategories = 500, kGoods = 501, kCredits = 453, kTitle = 454, kName = 304, kPrice = 510, kPrice2 = 511;
constexpr int kBuy = 224, kSell = 225, kRefill = 226, kRotate = 227, kInfo = 601;  // bays: mask ids from the slot table (Barracuda 131..154, 6x4 grid)
// TEXT\TEXTS.GX$ lines used by FUN_004f1320 / FUN_004f3830
constexpr int kTxtWarehouse = 47, kTxtNoSpace = 230, kTxtNoBaySpace = 231, kTxtNoCredits = 235, kTxtSellPrice = 286, kTxtBuyPrice = 287, kTxtRefill = 288;

// Formats an original "...%ld..." text; falls back if the text has any other conversion.
std::string fmtPrice(const std::string& fmt, const char* fallback, long v) {
  const auto p = fmt.find('%');
  const bool ok = p != std::string::npos && fmt.compare(p, 3, "%ld") == 0 && fmt.find('%', p + 1) == std::string::npos;
  char buf[160];
  std::snprintf(buf, sizeof buf, ok ? fmt.c_str() : fallback, v);
  return buf;
}
}  // namespace

// vtable +0x44 for cargo items: FUN_0042a4d0 (cartridges, launchers via their cartridge) with the upgrade surcharge;
// -1 when an installed upgrade is not offered in this city (FUN_0042a5c0, +0x160)
int Shop::bayRefillPrice(int bay) const {
  const CatalogItem* it = cat_.find(player_.cargo[size_t(bay)]);
  if (!it) return -1;
  const int f = cargo::fill(player_, cat_, bay);
  int p = refillPrice(*it, f, foreign_);
  if (it->refill == Refill::Launcher) {  // FUN_0042e690: refill price of the loaded cartridge (+0xB0 vtable +0x44)
    const int a = cargo::anchorOf(player_, bay);
    const int am = a >= 0 && a < int(player_.cargoAmmo.size()) ? player_.cargoAmmo[size_t(a)] : -1;
    if (const CatalogItem* mag = am >= 0 ? cat_.find(am) : nullptr) p = refillPrice(*mag, std::min(f, mag->fillMax), foreign_);
  }
  if (p <= 0) return p;
  if (!weapons::refillAllowed(player_, cat_, bay, cityId)) return -1;
  return p + weapons::refillSurcharge(player_, cat_, bay, it->fillMax - f, foreign_);
}

int Shop::bayValue(int b) const {
  const CatalogItem* it = cat_.find(player_.cargo[size_t(b)]);
  if (!it) return 0;
  const int fill = cargo::fill(player_, cat_, b);
  int v = sellPrice(*it, it->refill == Refill::Launcher ? -1 : fill, cargoDamageAt(b));
  {  // packed goods container (+0xC8): FUN_0042d9e0 x 2.6
    const int a = cargo::anchorOf(player_, b);
    if (a >= 0 && a < int(player_.cargoPacked.size()) && player_.cargoPacked[size_t(a)] != 0) v = packedSellPrice(*it, fill);
  }
  if (it->refill == Refill::Launcher) {  // loaded cartridge (+0xB0); the built-in "+C" one has no prices (A81)
    const int a = cargo::anchorOf(player_, b);
    const int am = a >= 0 && a < int(player_.cargoAmmo.size()) ? player_.cargoAmmo[size_t(a)] : -1;
    if (const CatalogItem* mag = am >= 0 ? cat_.find(am) : nullptr) v += sellPrice(*mag, std::min(fill, mag->fillMax), 0);
  }
  return v;
}

std::array<int, 4> Shop::bayParts(int b, int kind) const {
  const CatalogItem* it = b >= 0 && b < int(player_.cargo.size()) ? cat_.find(player_.cargo[size_t(b)]) : nullptr;
  if (!it) return {};
  const int a = cargo::anchorOf(player_, b);
  const int fill = cargo::fill(player_, cat_, b);
  const CatalogItem* mag = nullptr;
  if (it->refill == Refill::Launcher) {  // loaded cartridge (+0xB0), else the built-in "+C" one
    const int am = a >= 0 && a < int(player_.cargoAmmo.size()) ? player_.cargoAmmo[size_t(a)] : -1;
    mag = cat_.find(am >= 0 ? am : it->cartridgeId);
  }
  return kind == 2 ? refillParts(*it, fill, mag) : sellParts(*it, fill, mag);
}

int Shop::bayFill(int b) const {
  const CatalogItem* it = cat_.find(player_.cargo[size_t(b)]);
  if (it && it->keyword == "BURST_EMITTER") {
    const int a = cargo::anchorOf(player_, b);
    const int f = a >= 0 && a < int(player_.cargoFill.size()) ? player_.cargoFill[size_t(a)] : -1;
    return f < 0 ? 10 : f;
  }
  return cargo::fill(player_, cat_, b);
}

void Shop::logMoney(int kind, const CatalogItem& it, int fill, int capacity, bool packed, int price) const {
  if (!onMoney) return;
  const DeviceMoney d = deviceMoney(cat_, it, fill, capacity, packed);
  onMoney(city_, d.name, kind, d.unit, kind == 8 ? d.refillQty : d.qty, d.sub ? 0 : price);
  if (d.sub) {  // +0x124 / +0x120 / +0x128, 0 -> -1 ("0")
    const int am = kind == 8 ? d.missing : d.amount;
    onMoney(city_, d.subName, kind | 0x80, d.unit, am != 0 ? am : -1, price);
  }
}

int Shop::cargoDamageAt(int bay) const {  // +0x28 of the item in `bay`
  const int a = cargo::anchorOf(player_, bay);
  return a >= 0 && a < int(player_.cargoDamage.size()) ? player_.cargoDamage[size_t(a)] : 0;
}

int Player::freeBay() const {
  for (size_t i = 0; i < cargo.size(); ++i)
    if (cargo[i] < 0) return int(i);
  return -1;
}

Player::RefineryState& Player::refinery(int index) {
  for (RefineryState& r : refineries)
    if (r.index == index) return r;
  refineries.push_back({});
  refineries.back().index = index;
  refineries.back().state = 1;
  return refineries.back();
}

void Shop::attach(DialogView& v, const std::string& cityName, bool foreign) {
  city_ = cityName;
  foreign_ = foreign;
  selItem_ = nullptr;
  selBay_ = -1;
  selArmor_ = -1;
  pickBay_ = pickSlot_ = -1;
  selAll_ = false;
  message.clear();
  for (int id : {601, 602, 603, 604, 605, 606, 765}) v.hidden.insert(id);  // runtime-only widgets
  refresh(v);
}

std::vector<int> Shop::selectedBays() const {
  std::vector<int> out;
  if (selBay_ < 0) return out;
  const int a = cargo::anchorOf(player_, selBay_);
  if (!selAll_) return {a};  // one item (all its bays)
  for (int b = 0; b < int(player_.cargo.size()); ++b)  // mode 2: every item of the same kind (anchors)
    if (cargo::anchorOf(player_, b) == b && (b == a || cargo::compatible(player_, cat_, a, b))) out.push_back(b);
  return out;
}

void Shop::refresh(DialogView& v) {
  const std::string title = cat_.text(kTxtWarehouse);
  v.textOverride[kTitle] = city_ + " " + (title.empty() ? "Warenlager" : title);  // "%s %s" (city, text 47)
  v.textOverride[kCredits] = std::to_string(player_.credits);
  v.lineHighlight[kCategories] = category_;
  // In single player every catalogue item is offered in every city (BASE_DEVICE::IsBuyable = 1, FUN_004f1210).
  shown_ = cat_.inCategory(kOrder[category_]);
  // BEACON: buy price FUN_005597f0 = -1 outside the pirate cities (> 4) -> not offered
  shown_.erase(std::remove_if(shown_.begin(), shown_.end(), [](const CatalogItem* it) { return cargo::isBeacon(*it); }),
               shown_.end());
  std::vector<std::string> names;
  for (const CatalogItem* it : shown_) names.push_back(it->name);
  v.linesOverride[kGoods] = names;
  v.lineHighlight[kGoods] = -1;
  for (size_t i = 0; i < shown_.size(); ++i)
    if (shown_[i] == selItem_) v.lineHighlight[kGoods] = int(i);
  // cargo bay icons; selection frame on the clicked bay (all of a kind: still one frame, **simplified**)
  v.regionIcons.clear();
  v.spanIcons.clear();
  cargo::addIcons(player_, cat_, v);  // multi-bay goods over all their bays
  // armor plates (layer 1 of slots 5..10): class icon per side
  for (int s = 0; s < int(player_.ship.slots().size()); ++s)
    if (const std::string ic = player_.ship.armorIcon(s); !ic.empty()) v.regionIcons[player_.ship.slots()[size_t(s)].maskId] = ic;
    else if (player_.ship.tank(s)) v.regionIcons[player_.ship.slots()[size_t(s)].maskId] = player_.ship.tankIcon(s);
  // icon box 303: the selected item's icon in its current state (FUN_004f4850 / vtable +0xD8 = GetIcon ->
  // FUN_004eb410(0, 1, 1)); a new item from the list: its plain icon
  v.widgetIcons.erase(303);
  if (selBay_ >= 0) { if (const std::string ic = cargo::iconOf(player_, cat_, selBay_); !ic.empty()) v.widgetIcons[303] = ic; }
  else if (selArmor_ >= 0) {
    if (const std::string ic = player_.ship.armorIcon(selArmor_); !ic.empty()) v.widgetIcons[303] = ic;
    else if (player_.ship.tank(selArmor_)) v.widgetIcons[303] = player_.ship.tankIcon(selArmor_);
  } else if (selItem_ && !selItem_->icon.empty()) v.widgetIcons[303] = "OBJECT\\ICO\\" + selItem_->icon;
  // FUN_004f4850 -> FUN_004f49f0 (DAT_00643458 = 1): galka on the selected item (mode 2: all of that kind), on a
  // selected installed plate / tank its slot; baksik on the selected empty field (+8/+0xC)
  v.markers.clear();
  cargo::addMarkers(player_, cat_, v, selBay_, selAll_, pickBay_);
  if (selArmor_ >= 0) v.markers.push_back({player_.ship.slots()[size_t(selArmor_)].maskId, 1, "OBJECT\\ICO\\GALKA"});
  if (pickSlot_ >= 0 && !player_.ship.armor(pickSlot_) && !player_.ship.tank(pickSlot_))
    v.markers.push_back({player_.ship.slots()[size_t(pickSlot_)].maskId, 1, "OBJECT\\ICO\\BAKSIK"});
  // info panel
  std::string refillLine;
  std::vector<std::string> lines;  // descriptions 601..605 (FUN_004f3830 -> FUN_0042fe80 / FUN_00418750)
  v.hidden.insert(606);
  if (const ShipSystems::Armor* a = player_.ship.armor(selArmor_)) {
    const CatalogItem* it = cat_.find(a->itemId);
    v.textOverride[kName] = it ? it->name : "";
    v.textOverride[kPrice] = it ? fmtPrice(cat_.text(kTxtSellPrice), "Verkaufspreis: %ld credits", long(sellPrice(*it, -1, a->damage))) : "";
    if (it) lines = cargo::describe(cat_, *it, player_.ship.armorPercent(selArmor_), 2, 0);
  } else if (const ShipSystems::Tank* t = player_.ship.tank(selArmor_)) {  // installed oxygen / power tank
    const CatalogItem* it = cat_.find(t->itemId);
    v.textOverride[kName] = it ? it->name : "";
    v.textOverride[kPrice] =
        it ? fmtPrice(cat_.text(kTxtSellPrice), "Verkaufspreis: %ld credits", long(sellPrice(*it, t->fill, t->damage))) : "";
    if (it) {
      const int rp = refillPrice(*it, t->fill, foreign_);
      if (rp > 0) refillLine = fmtPrice(cat_.text(kTxtRefill), "Ladekosten: %ld credits", rp);
      // oxygen / power tanks: fill line FUN_0042c4b0 / FUN_0042cbf0 -> FUN_0042a340; ducts (kind 2) FUN_0042fbf0 only
      const cargo::FillLine fl = cargo::tankFillLine(cat_, t->kind, t->fill, t->max);
      lines = cargo::describe(cat_, *it, t->maxDamage > 0 ? player_.ship.tankDamagePercent(selArmor_) : -1, 2, 0,
                              t->kind < 2 ? &fl : nullptr);
    }
  } else if (selBay_ >= 0) {
    const CatalogItem* it = cat_.find(player_.cargo[size_t(selBay_)]);
    const auto bays = selectedBays();
    std::string name = it ? it->name : "";
    if (bays.size() > 1) name += " (" + std::to_string(bays.size()) + "x)";
    v.textOverride[kName] = name;
    long sum = 0;
    for (int b : bays)
      if (const CatalogItem* bi = cat_.find(player_.cargo[size_t(b)])) sum += bayValue(b);
    v.textOverride[kPrice] = it ? fmtPrice(cat_.text(kTxtSellPrice), "Verkaufspreis: %ld credits", sum) : "";
    if (it) {
      const int a = cargo::anchorOf(player_, selBay_);
      const int max = it->numbers.size() > 1 ? it->numbers[1] * 10000 : 0;
      const int st = a >= 0 && a < int(player_.cargoState.size()) ? player_.cargoState[size_t(a)] : 0;
      const int ups = a >= 0 && a < int(player_.cargoUpgrades.size()) ? player_.cargoUpgrades[size_t(a)] : 0;
      const int dmg = a >= 0 && a < int(player_.cargoDamage.size()) && max > 0
                          ? int((long long)player_.cargoDamage[size_t(a)] * 100 / max) : -1;
      // FUN_004f3830: selection mode 2 (DAT_0064345c) -> FUN_00418750: goods only the sum line, others +0xA4 alone
      cargo::FillLine fl;
      const bool hasFill = cargo::fillLineOf(player_, cat_, selBay_, fl);
      std::string sum;
      if (selAll_ && cargo::goodsSumLine(player_, cat_, selBay_, bays, sum)) lines = {sum};
      else lines = cargo::describe(cat_, *it, dmg, st, selAll_ ? 0 : ups, hasFill ? &fl : nullptr);
      if (it->artifact != CatalogItem::Artifact::None && !it->artifactName.empty()) {
        v.textOverride[606] = it->artifactName;
        v.hidden.erase(606);
      }
    }
    // FUN_004f3830: "Ladekosten: %ld credits" (text 288) when vtable +0x160 (not full) and +0x44 != 0/-1
    if (it && it->fillMax > 0) {
      const int rp = bayRefillPrice(selBay_);
      if (rp > 0)
        refillLine = fmtPrice(cat_.text(kTxtRefill), "Ladekosten: %ld credits", rp);
    }
  } else if (selItem_) {
    v.textOverride[kName] = selItem_->name;
    v.textOverride[kPrice] = fmtPrice(cat_.text(kTxtBuyPrice), "Kaufpreis: %ld credits", buyPrice(*selItem_, foreign_));
    cargo::FillLine fl;  // new item: the full template object
    const bool hasFill = cargo::fillLineNew(cat_, *selItem_, fl);
    lines = cargo::describe(cat_, *selItem_, selItem_->numbers.size() > 1 ? 0 : -1, 0, 0, hasFill ? &fl : nullptr);
  } else {
    v.textOverride[kName] = "";
    v.textOverride[kPrice] = "";
  }
  v.textOverride[kPrice2] = refillLine;  // 511: refill cost (text 288) only; messages go to the OK box (A106)
  if (lines.size() > 5) lines.resize(5);
  for (int i = 0; i < 5; ++i) {
    if (i < int(lines.size())) { v.textOverride[kInfo + i] = lines[size_t(i)]; v.hidden.erase(kInfo + i); }
    else v.hidden.insert(kInfo + i);
  }
}

bool Shop::click(Ui& ui, DialogView& v, int x, int y, int widget, bool shift) {
  if (const int line = ui.textBoxLineAt(v, kCategories, x, y); line >= 0 && line < 8) {
    category_ = line;
    selItem_ = nullptr;
    message.clear();
    refresh(v);
    return true;
  }
  if (const int line = ui.textBoxLineAt(v, kGoods, x, y); line >= 0) {
    if (size_t(line) < shown_.size()) {
      selItem_ = shown_[size_t(line)];
      selBay_ = -1;
      selArmor_ = -1;
      message.clear();
    }
    refresh(v);
    return true;
  }
  const int region = ui.maskAt(v, x, y);
  if (const int s = player_.ship.slotForMask(region);
      s >= 0 && (player_.ship.isArmorSlot(s) || player_.ship.isTankSlot(s, 0) || player_.ship.isTankSlot(s, 1) ||
                player_.ship.isTankSlot(s, 2))) {
    // installed plate / tank (layer 1): select for selling and refilling (mode 1)
    selArmor_ = player_.ship.armor(s) || player_.ship.tank(s) ? s : -1;
    if (selArmor_ >= 0) { selItem_ = nullptr; selBay_ = -1; }  // occupied: the field selection +0xC stays
    else { pickSlot_ = s; pickBay_ = -1; }  // empty slot: selected field (FUN_004101d0)
    message.clear();
    refresh(v);
    return true;
  }
  if (const int b = player_.ship.bayForMask(region); b >= 0 && b < int(player_.cargo.size())) {
    selArmor_ = -1;
    selBay_ = player_.cargo[size_t(b)] >= 0 ? b : -1;
    selAll_ = selBay_ >= 0 && shift && cargo::multiSelectable(player_, cat_, selBay_);  // else mode 1
    if (selBay_ >= 0) { selItem_ = nullptr; }  // occupied: the field selection +0xC stays (FUN_004f1320)
    else { pickBay_ = b; pickSlot_ = -1; }  // empty bay: selected field (FUN_004101d0)
    message.clear();
    refresh(v);
    return true;
  }
  if (widget == kBuy) {
    if (!selItem_) {
      message.clear();  // original: button does nothing outside selection mode 3
    } else {
      // FUN_004f1320: credits check (text 235), then FUN_0040fa70 at the selected field FUN_00410200 (Laderaum +8/+0xC,
      // set by clicking an empty field, FUN_004101d0) - there is no search elsewhere: no field or no room around it
      // -> text 230. The selection stays on the field after the purchase (only leaving the shop clears it)
      const int price = buyPrice(*selItem_, foreign_);
      const ShipSystems::Armor armor = ShipSystems::armorFromItem(*selItem_);
      const ShipSystems::Tank tk = ShipSystems::tankFromItem(*selItem_);
      bool ok = false;
      if (!player_.debug && player_.credits < price) message = cat_.text(kTxtNoCredits);  // +0x530: free
      else {
        if (pickSlot_ >= 0) {
          // ship slot (layer 1): ARMOR_DEVICE / tank / ducts start in state 2 (1x1, slot mask 2 / 8 / 4 / 0x100)
          if (armor.type >= 0 && player_.ship.isArmorSlot(pickSlot_) && !player_.ship.armor(pickSlot_))
            ok = player_.ship.installArmor(pickSlot_, armor);
          else if (tk.kind >= 0 && player_.ship.isTankSlot(pickSlot_, tk.kind) && !player_.ship.tank(pickSlot_))
            ok = player_.ship.installTank(pickSlot_, tk);
        } else if (pickBay_ >= 0) {
          ok = cargo::place(player_, *selItem_, pickBay_);  // cargo states around the field (state 2 needs mask 0x10)
        }
        if (ok) {
          if (!player_.debug) player_.credits -= price;
          if (onCityTrade) {  // 0x4f1bef: after the purchase, the new item
            CityTradeOut o;
            o.item = selItem_->id;
            o.slot = pickSlot_ >= 0 ? -1 : cargo::anchorOf(player_, pickBay_);
            o.amount = selItem_->fillMax > 0 ? selItem_->fillMax : 0;
            o.price = player_.debug ? 0 : price;
            o.parts = buyParts(*selItem_);
            onCityTrade(o);
          }
          if (pickSlot_ >= 0) {
            const ShipSystems::Tank* t = player_.ship.tank(pickSlot_);
            logMoney(0, *selItem_, t ? t->fill : 0, t ? t->max : 0, false, price);
          } else {
            const int a = cargo::anchorOf(player_, pickBay_);
            logMoney(0, *selItem_, a >= 0 ? bayFill(a) : 0, selItem_->fillMax, false, price);
          }
          message.clear();
        } else {
          message = cat_.text(kTxtNoSpace);
        }
      }
    }
    refresh(v);
    return true;
  }
  if (widget == kRefill) {  // DAT_005d3d50: only selection mode 1; vtable +0x44 price, +0xE4 fill up
    if (ShipSystems::Tank* t = player_.ship.tank(selArmor_)) {
      if (const CatalogItem* it = cat_.find(t->itemId)) {
        const int price = refillPrice(*it, t->fill, foreign_);
        if (price > 0) {
          if (!player_.debug && player_.credits < price) message = cat_.text(kTxtNoCredits);  // +0x530: free
          else {
            if (!player_.debug) player_.credits -= price;
            logMoney(8, *it, t->fill, t->max, false, price);
            if (onCityTrade) {  // 0x4f24be
              CityTradeOut o;
              o.kind = 2;
              o.item = it->id;
              o.fill = t->fill;
              o.amount = t->max - t->fill;
              o.price = player_.debug ? 0 : price;
              o.parts = refillParts(*it, t->fill);
              onCityTrade(o);
            }
            t->fill = t->max;
            message.clear();
          }
        }
      }
      refresh(v);
      return true;
    }
    if (selBay_ >= 0 && !selAll_)
      if (const CatalogItem* it = cat_.find(player_.cargo[size_t(selBay_)])) {
        const int price = bayRefillPrice(selBay_);
        if (price > 0) {  // 0 (full) / -1 (not here): the original runs through - nothing changes
          if (!player_.debug && player_.credits < price) message = cat_.text(kTxtNoCredits);  // +0x530: free
          else {
            if (!player_.debug) player_.credits -= price;
            {
              const int a = cargo::anchorOf(player_, selBay_);
              const bool pk = a >= 0 && a < int(player_.cargoPacked.size()) && player_.cargoPacked[size_t(a)] != 0;
              logMoney(8, *it, bayFill(selBay_), it->fillMax, pk, price);
              if (onCityTrade) {  // 0x4f24be
                CityTradeOut o;
                o.kind = 2;
                o.item = it->id;
                o.slot = a;
                o.ammo = a >= 0 && a < int(player_.cargoAmmo.size()) ? player_.cargoAmmo[size_t(a)] : -1;
                o.fill = a >= 0 && a < int(player_.cargoFill.size()) ? player_.cargoFill[size_t(a)] : -1;
                o.amount = it->fillMax - cargo::fill(player_, cat_, selBay_);
                o.price = player_.debug ? 0 : price;
                o.parts = bayParts(selBay_, 2);
                onCityTrade(o);
              }
            }
            cargo::setFill(player_, selBay_, -1);
            message.clear();
          }
        }
      }
    refresh(v);
    return true;
  }
  if (widget == kRotate) {  // DAT_005d3d54: only in selection mode 1 (one bay), FUN_0040ecd0; fails -> text 231
    if (selBay_ >= 0 && !selAll_) {
      const CatalogItem* it = cat_.find(player_.cargo[size_t(selBay_)]);
      const int a = cargo::anchorOf(player_, selBay_);
      const bool installed = a >= 0 && a < int(player_.cargoState.size()) && player_.cargoState[size_t(a)] == 2;
      // vtable +0x150 (FUN_0042f940): bay-installed launchers are rotatable and leave the installed state
      if (it && it->w != it->h && (!installed || cargo::installsInBays(*it))) {
        if (const int a = cargo::rotate(player_, cat_, selBay_); a >= 0) {
          selBay_ = a;
          message.clear();
        } else {
          message = cat_.text(kTxtNoBaySpace);
        }
      }
    }
    refresh(v);
    return true;
  }
  if (widget == kSell) {
    if (const ShipSystems::Armor* a = player_.ship.armor(selArmor_)) {
      if (const CatalogItem* it = cat_.find(a->itemId)) {
        const int v = sellPrice(*it, -1, a->damage);  // FUN_0042b270: repair cost deducted
        logMoney(1, *it, 0, 0, false, v);
        player_.credits += v;
        if (onCityTrade) {  // 0x4f1e80
          CityTradeOut o;
          o.kind = 1;
          o.item = it->id;
          o.price = v;
          o.parts = sellParts(*it, -1);
          onCityTrade(o);
        }
      }
      player_.ship.removeArmor(selArmor_);
      selArmor_ = -1;
      message.clear();
      refresh(v);
      return true;
    }
    if (const ShipSystems::Tank* t = player_.ship.tank(selArmor_)) {
      if (const CatalogItem* it = cat_.find(t->itemId)) {
        const int v = sellPrice(*it, t->fill, t->damage);
        logMoney(1, *it, t->fill, t->max, false, v);
        player_.credits += v;
        if (onCityTrade) {  // 0x4f1e80
          CityTradeOut o;
          o.kind = 1;
          o.item = it->id;
          o.fill = t->fill;
          o.amount = t->fill;
          o.price = v;
          o.parts = sellParts(*it, t->fill);
          onCityTrade(o);
        }
      }
      player_.ship.removeTank(selArmor_);
      selArmor_ = -1;
      message.clear();
      refresh(v);
      return true;
    }
    for (int b : selectedBays())
      if (const CatalogItem* it = cat_.find(player_.cargo[size_t(b)])) {
        const int fill = cargo::fill(player_, cat_, b);
        {
          const int a = cargo::anchorOf(player_, b);
          const bool pk = a >= 0 && a < int(player_.cargoPacked.size()) && player_.cargoPacked[size_t(a)] != 0;
          logMoney(1, *it, bayFill(b), it->fillMax, pk, bayValue(b));
        }
        player_.credits += bayValue(b);
        if (onCityTrade) {  // 0x4f1e80 / 0x4f22ff (all of a kind: one report per item here, A247)
          const int a = cargo::anchorOf(player_, b);
          CityTradeOut o;
          o.kind = 1;
          o.item = it->id;
          o.slot = a;
          o.ammo = a >= 0 && a < int(player_.cargoAmmo.size()) ? player_.cargoAmmo[size_t(a)] : -1;
          o.fill = a >= 0 && a < int(player_.cargoFill.size()) ? player_.cargoFill[size_t(a)] : -1;
          o.amount = it->fillMax > 0 ? fill : 0;
          o.price = bayValue(b);
          o.parts = bayParts(b, 1);
          onCityTrade(o);
        }
        // FUN_0047f0e0(docked city +0x3CC / +0x3CE, id): goods with a mission of this city - event 0x1A per item
        if (findMission(cityId, it->id) && onPoints) onPoints(0x1A, fill);
        // FUN_004f1320: a beacon (type 9, price 0) of the docked city -> event 3 (2 if the city is at war, none here)
        // with the rank of its stored points; a beacon of a city at war with this one -> 4 (no wars here)
        if (cargo::isBeacon(*it) && onPoints && rankOf && cityId >= 1 && cargo::beaconHome(player_, b) == cityId)
          onPoints(3, rankOf(cargo::beaconPoints(player_, b)));
        cargo::remove(player_, b);  // the whole item
      }
    selBay_ = -1;
    selAll_ = false;
    message.clear();
    refresh(v);
    return true;
  }
  return false;
}

bool Shop::drop(DialogView& v, int srcMask, int dstMask) {
  const int src = player_.ship.bayForMask(srcMask), dst = player_.ship.bayForMask(dstMask);
  if (src < 0 || dst < 0) return false;
  const int a = cargo::dragDrop(player_, cat_, src, dst, pickBay_);  // FUN_0040fcf0 p5 = 0: the selected field is kept free
  if (a < 0) return false;
  if (selBay_ >= 0) { selBay_ = a; selAll_ = false; }  // FUN_004f1320: the moved item stays selected (mode 1)
  selArmor_ = -1;
  message.clear();
  refresh(v);
  return true;
}

}  // namespace sarac


namespace sarac {
int Shop::selectedItemId() const {
  if (selBay_ >= 0) {
    const int a = cargo::anchorOf(player_, selBay_);
    return a >= 0 ? player_.cargo[size_t(a)] : -1;
  }
  if (selArmor_ >= 0) {
    if (const ShipSystems::Armor* ar = player_.ship.armor(selArmor_)) return ar->itemId;
    if (const ShipSystems::Tank* t = player_.ship.tank(selArmor_)) return t->itemId;
  }
  return -1;
}
}  // namespace sarac
