#include "game/shop.h"
#include "game/moneylog.h"
#include "game/weapons.h"

#include "game/cargo.h"

#include <algorithm>

#include <cstdio>

namespace sarac {
namespace {
constexpr int kCategories = 500, kGoods = 501, kCredits = 453, kTitle = 454, kName = 304, kPrice = 510, kPrice2 = 511;
constexpr int kBuy = 224, kSell = 225, kRefill = 226, kRotate = 227, kInfo = 601;
constexpr int kCatUp = 239, kCatDown = 240, kGoodsUp = 241, kGoodsDown = 242;  // DAT_005d3d5c..68
constexpr int kShopCategories = 8;
// bays: mask ids from the slot table (Barracuda 131..154, 6x4 grid)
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

int visibleRows(const DialogView& v, int list) {  // +0x7C = field 0 of the text box
  for (const Widget& w : v.dlg.widgets)
    if (w.tag == 'i' && w.id == list && !w.fields.empty()) return std::max(1, w.fields[0]);
  return 1;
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
  category_ = -1;
  good_ = selItem_ = nullptr;
  selBay_ = -1;
  selArmor_ = -1;
  pickBay_ = pickSlot_ = -1;
  selAll_ = false;
  message.clear();
  for (int id : {601, 602, 603, 604, 605, 606, 765}) v.hidden.insert(id);  // runtime-only widgets
  v.lineScroll[kCategories] = v.lineScroll[kGoods] = 0;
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
  // FUN_004f3830: the lists only in selection mode 3 (an empty field is picked)
  for (int id : {kCategories, kGoods})
    if (fieldPicked()) v.hidden.erase(id); else v.hidden.insert(id);
  v.lineHighlight[kCategories] = category_;
  shown_ = goodsOf(category_);
  // FUN_004f1100 / FUN_004f0de0: what does not fit the picked field is dark green (0, 0x40, 0)
  constexpr uint16_t kDark = (0x40 >> 2) << 5;
  v.lineColor[kCategories].clear();
  v.lineColor[kGoods].clear();
  if (fieldPicked()) {
    for (int c = 0; c < kShopCategories; ++c)
      if (firstFitting(c) < 0) v.lineColor[kCategories][c] = kDark;
    for (size_t i = 0; i < shown_.size(); ++i)
      if (!fitsField(*shown_[i])) v.lineColor[kGoods][int(i)] = kDark;
  }
  std::vector<std::string> names;
  for (const CatalogItem* it : shown_) names.push_back(it->name);
  v.linesOverride[kGoods] = names;
  v.lineHighlight[kGoods] = -1;
  for (size_t i = 0; i < shown_.size(); ++i)
    if (shown_[i] == selItem_) v.lineHighlight[kGoods] = int(i);
  showArrows(v);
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
  } else if (selItem_ && !selItem_->icon.empty()) {  // in its state (0x4f34b8: the state that fits the field)
    std::string ic = newState_ == 1 && !selItem_->iconRotated.empty() ? selItem_->iconRotated : selItem_->icon;
    if (newState_ == 2 && cargo::installsInBays(*selItem_))
      ic = selItem_->iconInstalled.empty() ? ic + "_a" : selItem_->iconInstalled;
    v.widgetIcons[303] = "OBJECT\\ICO\\" + ic;
  }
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
    if (it && it->fillMax > 0 && !selAll_) {  // mode 1 only
      const int rp = bayRefillPrice(selBay_);
      if (rp > 0)
        refillLine = fmtPrice(cat_.text(kTxtRefill), "Ladekosten: %ld credits", rp);
    }
  } else if (selItem_) {
    v.textOverride[kName] = selItem_->name;
    v.textOverride[kPrice] = fmtPrice(cat_.text(kTxtBuyPrice), "Kaufpreis: %ld credits", buyPrice(*selItem_, foreign_));
    cargo::FillLine fl;  // new item: the full template object
    const bool hasFill = cargo::fillLineNew(cat_, *selItem_, fl);
    lines = cargo::describe(cat_, *selItem_, selItem_->numbers.size() > 1 ? 0 : -1, newState_, 0, hasFill ? &fl : nullptr);
  } else {
    v.textOverride[kName] = "";
    v.textOverride[kPrice] = "";
  }
  // FUN_004f3830: 224 in mode 3 for a good that fits, 225 in modes 1 / 2, 226 with a refill price (mode 1), 227 for an
  // object that can be turned (vtable +0x150) in modes 1 and 3
  auto show = [&](int id, bool on) { if (on) v.hidden.erase(id); else v.hidden.insert(id); };
  bool turn = fieldPicked() && selItem_ && selItem_->w != selItem_->h;
  if (selBay_ >= 0 && !selAll_) {
    const CatalogItem* it = cat_.find(player_.cargo[size_t(selBay_)]);
    const int a = cargo::anchorOf(player_, selBay_);
    const bool installed = a >= 0 && a < int(player_.cargoState.size()) && player_.cargoState[size_t(a)] == 2;
    turn = it && it->w != it->h && (!installed || cargo::installsInBays(*it));
  }
  show(kBuy, fieldPicked() && selItem_ && fitsField(*selItem_));
  show(kSell, selBay_ >= 0 || selArmor_ >= 0);
  show(kRefill, !refillLine.empty());
  show(kRotate, turn);
  v.textOverride[kPrice2] = refillLine;  // 511: refill cost (text 288) only; messages go to the OK box (A106)
  if (lines.size() > 5) lines.resize(5);
  for (int i = 0; i < 5; ++i) {
    if (i < int(lines.size())) { v.textOverride[kInfo + i] = lines[size_t(i)]; v.hidden.erase(kInfo + i); }
    else v.hidden.insert(kInfo + i);
  }
}

std::vector<const CatalogItem*> Shop::goodsOf(int category) const {
  if (category < 0 || category >= kShopCategories) return {};
  // In single player every catalogue item is offered in every city (BASE_DEVICE::IsBuyable = 1, FUN_004f1210).
  std::vector<const CatalogItem*> out = cat_.inCategory(kOrder[category]);
  // BEACON: buy price FUN_005597f0 = -1 outside the pirate cities (> 4) -> not offered
  std::erase_if(out, [](const CatalogItem* it) { return cargo::isBeacon(*it); });
  return out;
}

// vtable +0xB8 (FUN_0042f430): a device state whose mask meets the flags of the field (FUN_00417d70). States 0 / 1 have
// mask 1 (every cargo bay), state 2 the mask of its slot: plates 2, oxygen 8, power 4, ducts 0x100, launchers 0x10
bool Shop::fitsField(const CatalogItem& it) const {
  if (pickSlot_ >= 0) {
    if (ShipSystems::armorFromItem(it).type >= 0) return player_.ship.isArmorSlot(pickSlot_);
    const int kind = ShipSystems::tankFromItem(it).kind;
    return kind >= 0 && player_.ship.isTankSlot(pickSlot_, kind);
  }
  return pickBay_ >= 0 && (player_.ship.bayFlags(pickBay_) & (1 | it.installMask)) != 0;
}

// vtable +0xBC (FUN_0042f4e0): the current state if it fits the field, else the first one that does
int Shop::fieldState(const CatalogItem& it, int state) const {
  if (pickSlot_ >= 0) return fitsField(it) ? 2 : state;
  return state == 2 && !(player_.ship.bayFlags(pickBay_) & it.installMask) ? 0 : state;
}

int Shop::firstFitting(int category) const {  // FUN_004f0fc0: row of the first good that fits, -1 = none
  const auto goods = goodsOf(category);
  for (size_t i = 0; i < goods.size(); ++i)
    if (fitsField(*goods[i])) return int(i);
  return -1;
}

void Shop::takeGood(const CatalogItem* good) {  // event 0x26 of list 501: a new object of that good (0x4f34ad..0x4f353b)
  good_ = selItem_ = good;
  newState_ = good ? fieldState(*good, cargo::initialState(*good)) : 0;
}

// event 0x1B on an empty field (0x4f2b38 / 0x4f308b from modes 0..2, 0x4f2d65 in mode 3)
void Shop::pickField(DialogView& v, int bay, int slot) {
  if (bay == pickBay_ && slot == pickSlot_) return;
  const bool listOpen = fieldPicked();
  pickBay_ = bay;
  pickSlot_ = slot;
  selBay_ = selArmor_ = -1;
  selAll_ = false;
  message.clear();
  auto last = [&](int list, int n) { return std::max(0, n - visibleRows(v, list)); };
  if (listOpen && selItem_ && fitsField(*selItem_)) {  // the object stays, in a state for the new field
    newState_ = fieldState(*selItem_, newState_);
    refresh(v);
    return;
  }
  int cat = -1, row = -1;
  bool search = true;
  if (!listOpen && category_ >= 0) {  // the last category again: its last good, else its first one that fits
    const auto goods = goodsOf(category_);
    if (good_ && fitsField(*good_)) row = int(std::find(goods.begin(), goods.end(), good_) - goods.begin());
    else row = firstFitting(category_);
    if (row >= 0 && row < int(goods.size())) {
      cat = category_;
      search = false;
      v.lineScroll[kGoods] = std::min(row, last(kGoods, int(goods.size())));  // FUN_00566400
    }
  }
  if (search) {  // FUN_004f11d0: the first category with a good that fits, scrolled until that good is visible
    for (cat = 0; cat < kShopCategories && (row = firstFitting(cat)) < 0;) ++cat;
    if (cat >= kShopCategories) cat = row = 0;
    v.lineScroll[kGoods] = std::max(0, row + 1 - visibleRows(v, kGoods));
  }
  category_ = cat;
  v.lineScroll[kCategories] = std::min(cat, last(kCategories, kShopCategories));
  const auto goods = goodsOf(cat);
  takeGood(row < int(goods.size()) ? goods[size_t(row)] : nullptr);
  refresh(v);
}

// FUN_004f3830 (0x4f412d..0x4f41a7): an arrow is shown while its list's cursor (+0x88) can move that way
void Shop::showArrows(DialogView& v) const {
  auto show = [&](int up, int down, int list, int n) {
    const int row = v.lineHighlight[list];
    if (fieldPicked() && row > 0) v.hidden.erase(up); else v.hidden.insert(up);
    if (fieldPicked() && row >= 0 && row + 1 < n) v.hidden.erase(down); else v.hidden.insert(down);
  };
  show(kCatUp, kCatDown, kCategories, kShopCategories);
  show(kGoodsUp, kGoodsDown, kGoods, int(shown_.size()));
}

// event 0x26 of list 500: another category starts at the top with its first good (DAT_0064349c -1 -> 1), the same one
// keeps its good (FUN_00566400 scrolls to it)
void Shop::setCategory(DialogView& v, int category) {
  const auto goods = goodsOf(category);
  if (category != category_ || !selItem_) {
    category_ = category;
    v.lineScroll[kGoods] = 0;
    takeGood(goods.empty() ? nullptr : goods[0]);
  } else {
    const int row = int(std::find(goods.begin(), goods.end(), selItem_) - goods.begin());
    v.lineScroll[kGoods] = std::min(row, std::max(0, int(goods.size()) - visibleRows(v, kGoods)));
    takeGood(selItem_);
  }
  message.clear();
  refresh(v);
}

// event 0x1C of the arrows: the cursor moves by one line, the window follows when it leaves it (FUN_00564cb0)
bool Shop::arrow(DialogView& v, int widget) {
  if (widget < kCatUp || widget > kGoodsDown) return false;
  if (!fieldPicked()) return true;  // only in mode 3
  const bool up = widget == kCatUp || widget == kGoodsUp, cats = widget == kCatUp || widget == kCatDown;
  const int list = cats ? kCategories : kGoods, n = cats ? kShopCategories : int(shown_.size());
  const int vis = visibleRows(v, list), row = v.lineHighlight[list], next = row + (up ? -1 : 1);
  if (row < 0 || next < 0 || next >= n) return true;
  int& first = v.lineScroll[list];
  if (next < first) first = next;
  if (next >= first + vis) first = next - vis + 1;
  if (cats) {
    setCategory(v, next);
  } else {
    takeGood(shown_[size_t(next)]);
    message.clear();
    refresh(v);
  }
  return true;
}

bool Shop::click(Ui& ui, DialogView& v, int x, int y, int widget, bool shift) {
  if (const int line = fieldPicked() ? ui.textBoxLineAt(v, kCategories, x, y) : -1; line >= 0 && line < kShopCategories) {
    setCategory(v, line);
    return true;
  }
  if (arrow(v, widget)) return true;
  if (const int line = fieldPicked() ? ui.textBoxLineAt(v, kGoods, x, y) : -1; line >= 0) {
    if (size_t(line) < shown_.size()) {
      takeGood(shown_[size_t(line)]);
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
    if (!player_.ship.armor(s) && !player_.ship.tank(s)) {  // empty slot: mode 3
      pickField(v, -1, s);
      return true;
    }
    selArmor_ = s;
    selItem_ = nullptr;
    selBay_ = pickBay_ = pickSlot_ = -1;  // 0x4f2fee: mode 1 ends the field selection (+8 = 0)
    selAll_ = false;
    message.clear();
    refresh(v);
    return true;
  }
  if (const int b = player_.ship.bayForMask(region); b >= 0 && b < int(player_.cargo.size())) {
    if (player_.cargo[size_t(b)] < 0) {  // empty bay: mode 3
      pickField(v, b, -1);
      return true;
    }
    selItem_ = nullptr;
    selArmor_ = pickBay_ = pickSlot_ = -1;  // 0x4f2fee: modes 1 / 2 end the field selection (+8 = 0)
    selBay_ = b;
    selAll_ = shift && cargo::multiSelectable(player_, cat_, selBay_);  // else mode 1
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
      // -> text 230. The purchase ends mode 3 (0x4f1ccb: DAT_0064345c = 0, +8 = 0): no object, no field, no lists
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
          ok = cargo::place(player_, *selItem_, pickBay_, newState_);  // cargo states around the field (state 2 needs mask 0x10)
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
          selItem_ = nullptr;
          pickBay_ = pickSlot_ = -1;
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
  if (widget == kRotate) {  // DAT_005d3d54: mode 1 (one bay) FUN_0040ecd0, fails -> text 231; mode 3 the new object
    if (fieldPicked() && selItem_ && selItem_->w != selItem_->h) newState_ = newState_ == 1 ? 0 : 1;  // FUN_0042f9e0(2)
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
  return selItem_ ? selItem_->id : -1;  // 0x4f353b: the good chosen in the list is the object too
}
}  // namespace sarac
