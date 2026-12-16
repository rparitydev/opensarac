// Own-refinery screens (docs/gameplay/13_refineries.md "Bildschirme"). Dispatcher FUN_00478b80 (state DAT_0062009c):
//   7 hub DLG\MANPL\OWNERBOR.DLG (FUN_004faa50), 3 raw goods = class RefOwnerDialog (rfown24, FUN_00508b10),
//   5 factory DLG\MANPL\rfmanpl.dlg (FUN_004f6c90), 6 storage = class RefManPlantOwnerDialog (rfmpow24,
//   FUN_0050b0a0), 4 messages refmess.dlg (FUN_005038f0), 8 map refmap.dlg (FUN_0050ecc0).
// Buttons on every screen: 207 exit, 208 hub, 210 messages, 211 raw goods, 212 storage, 214 factory, 215 map.
// The trade functions work on the player's cargo and the refinery economy (SDL-free, tested headless).
#pragma once
#include <array>
#include <string>
#include <vector>

#include "core/catalog.h"
#include "game/inventory.h"
#include "game/refineries.h"
#include "game/shop.h"
#include "game/ui.h"

namespace sarac {

namespace reftrade {
// FUN_0042ddc0(-1): refinery units of the container in `bay` (fill, halved unless packed +0xC8); -1 = no goods
int unitsOf(const Player& p, const Catalog& cat, int bay);
// FUN_00508b10 button 204 "put": the container in `bay` (all = every container of that kind, modifier flag 4)
// goes into the refinery; clipped to the free capacity (the last container keeps the rest, FUN_0042de10).
// Returns the deposited units; 0 = refinery full (text 358), -1 = no goods container.
int put(Player& p, const Catalog& cat, RefineryEconomy& e, int bay, bool all);
// button 203 "get" (selection mode 3 = contents entry): a packed container with min(units, capacity) is placed in
// the cargo (FUN_0040fa70, FUN_00510810). false = no room (text 230) or bad entry.
// field = the selected empty field (FUN_00410200); -1 = search everywhere (tests / callers without a field)
bool get(Player& p, const Catalog& cat, RefineryEconomy& e, size_t entry, int field = -1);
// button 205 "fill" (FUN_00510940): a packed, not full container is filled from the entry of the same kind
bool fill(Player& p, const Catalog& cat, RefineryEconomy& e, int bay);
// storage FUN_0050b0a0 button 203: one piece of produced entry `index` into the cargo (FUN_00511310)
bool takeProduced(Player& p, const Catalog& cat, RefineryEconomy& e, size_t index, int field = -1);
int factoryUpgradeLevels(const Catalog& cat, const CatalogItem& it);  // vtable +0x58 levels as a bit mask
void setMadeUpgrades(Player& p, const Catalog& cat, const CatalogItem& it, int anchor, int mask);  // +0x98
// factory list (FUN_004184a0): catalogue templates with vtable +0x180 != 0 = every device (goods containers 0)
std::vector<const CatalogItem*> producible(const Catalog& cat);
// Customer screen FUN_0050c9c0 (rfcus24). Sell 204 (FUN_00430210 / FUN_004186a0): only goods the refinery of
// effective level `level` processes and no packed containers (vtable +0x178, refineryAccepts(.., customer)); price = vtable +0x40 (city sell price) and, unless the refinery belongs to a city (+0x54 == 3), x
// (regulator[type] + 100) / 100 (FUN_00517670) and paid from the refinery account +0x84 (text 357 if short).
// Returns the credits received, -1 = nothing sellable, -2 = account too small, -3 = refinery full (the
// server's the original server refuses a stock above 0x5460; `stock` = the server's goods take the
// units, `capacityLeft` >= 0 = the client's check against the stock total of 0x5E).
long sellToRefinery(Player& p, const Catalog& cat, int bay, bool all, bool cityOwned, int regulatorPct, long* account,
                    int level = 5, RefineryEconomy* stock = nullptr, int capacityLeft = -1);
// Goods_RegulatorIndex FUN_00430190 (goods type 0..5 -> 2, 4, 3, 3, 1, 5) - 1: the regulator of +0x88.. (hub "Level
// 1..4"); -1 = none (refined goods, type 5, would read past the four)
int regulatorIndex(const CatalogItem& it);
// Buy 203 (vtable +0x17c = FUN_0042a000 -> FUN_004302a0): buy price x (piece price % +0x18 + 100) / 100;
// credits -> refinery account; one piece leaves the produced list (FUN_00511310). 0 ok, 235 no credits, 230 no room.
// + vtable +0x240 = FUN_0042a040: per installed level k (+0x78 + 4k) the refinery's upgrade price k (+0x148, 0x83)
// x the object's base value k (+0x90 + 4k, CatalogItem::upgradeBase); `upgradePrices` null = none (single player)
int buyFromRefinery(Player& p, const Catalog& cat, RefineryEconomy& e, size_t index, int piecePct, long* account,
                    int field = -1, const std::array<int, 6>* upgradePrices = nullptr);
// FUN_0042a040 for a made piece with the level mask `mask`
long upgradeSurcharge(const CatalogItem& it, int mask, const std::array<int, 6>& prices);
// the price of a made piece for a customer (FUN_0042a000): buy price x (piece % + 100) / 100 + upgradeSurcharge
long piecePrice(const Catalog& cat, const RefineryOrder& o, int piecePct, const std::array<int, 6>* upgradePrices);
}  // namespace reftrade

class RefineryScreens {
 public:
  enum class Screen { Hub, Raw, Factory, Storage, Messages, Map, Customer };
  RefineryScreens(const Catalog& cat, Player& player) : cat_(cat), player_(player) {}
  // dialog file of a screen for the given ship class dialogs
  static std::string dialogFor(Screen s, const std::string& refOwnerDialog, const std::string& refManPlantDialog);
  void attach(DialogView& v, Screen s, RefineryEconomy& eco);
  bool cityOwned = true;  // customer screen: refinery of a city (+0x54 == 3, no account limit / regulators)
  // online: the goods actions also go to the server (0x77 / 0x76 FUN_004ad220 / FUN_004ad280) with the
  // cargo before them (the server repeats them on that copy); the customer's sale uses 0x5E of the server (regulators
  // +0x88.., account +0x84, stock total for the capacity). Production waits for the server's factory (A256).
  bool online = false;
  struct GoodsOp { int op = 0, bay = 0, item = 0, field = -1; bool all = false; inv::Items before; int creditsBefore = 0; };
  std::vector<GoodsOp> goodsOps;
  int regulators[4] = {0, 0, 0, 0};
  std::array<int, 6> upgradePrices{};  // 0x83 of the visited refinery (FUN_004a82e0 -> +0x148)
  // the own refinery's prices (+0x128.., factory rows 670..696, edit 681..686 -> 0x83 FUN_004ad600); online only
  std::array<int, 6>* ownUpgradePrices = nullptr;
  int priceEdit = -1;      // 681..686 being edited
  std::string priceText;
  bool upgradePricesKnown = false;
  long customerAccount = 0;
  int stockTotal = -1;  // -1 = unknown (offline)
  // automatic production (REFINERY +0x7C / +0x170, check box 661 = 0x295 of rfmanpl, FUN_004f6c90 events
  // 0x2B/0x2C -> FUN_00518430 / 0x89); only online (offline the timer +0x174 is not modelled)
  bool autoProduction = false;
  int autoProductionOut = -1;  // 0 / 1 to send
  int activeLevel = 5;    // FUN_00516ce0(1) of the refinery (vtable +0x178 acceptance)
  bool click(Ui& ui, DialogView& v, int x, int y, int widget, bool shift = false);
  Screen screen() const { return screen_; }
  void redraw(DialogView& v) { if (eco_) refresh(v); }  // the server changed stock / sell info
  void setFactorySelection(DialogView& v, int list, int line) {  // tests: like a click on a line of 501/502/503
    activeList_ = list;
    (list == 1 ? selProduct_ : list == 2 ? selQueue_ : selProduced_) = line;
    refresh(v);
  }
  void setCategory(DialogView& v, int line) { category_ = line; selEntry_ = -1; refresh(v); }  // 660 line (tests)
  std::string message;

 private:
  void refresh(DialogView& v);
  std::string freeText(int used) const;
  void notProcessed(DialogView& v);
  static std::string fmtCredits(const std::string& fmt, long v);
  void refreshCargo(DialogView& v);
  const RefineryOrder* upgradeEntry() const;  // selected entry of 502 / 503 (upgrade options)
  const Catalog& cat_;
  Player& player_;
  RefineryEconomy* eco_ = nullptr;
  Screen screen_ = Screen::Hub;
  int category_ = 0;                // raw goods: 660 line
  std::vector<size_t> shownGoods_;  // 661 line -> contents entry
  int selEntry_ = -1, selBay_ = -1;
  int pickBay_ = -1;  // selected empty field (cargo +8/+0xC, FUN_004101d0), cleared when a screen opens
  bool selAll_ = false;
  std::vector<const CatalogItem*> products_;  // factory 501
  int selProduct_ = -1, selQueue_ = -1, amount_ = 1, selProduced_ = -1;
  int activeList_ = 0;
 public:
  // F11 object (FUN_00464d30 callers): factory = the entry of the list last selected (FUN_004f6c90), else the
  // selected cargo item
  int describedItem() const;
  const int* licences = nullptr;  // DAT_00643920[6] as bits (FrontEnd::licences_, bought in the drydock 998)
 private:  // DAT_006434ec: factory list last selected (1 = 501, 2 = 502, 3 = 503)
};

}  // namespace sarac
