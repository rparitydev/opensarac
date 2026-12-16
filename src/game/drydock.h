// Dry dock ("Trockendock") on the original dialog DLG\BUYSELL\REP24.DLG. Original handler React7.cpp
// FUN_004f4e30 (docs/gameplay/10_cities.md): click a mask region (= cargo-space slot mask id, FUN_00410210) to select
// a device; 224 "Repariere" (FUN_004291e0/FUN_00430720 price, credits check text 235), 225 "Repariere alles"
// (FUN_00416620 total, FUN_004165d0), 226 "Ausbauen" (upgrade, vtable +0x74/+0x7C/+0x60), 227 rotate, 228 exit.
// Widgets: 454 title ("%s %s" city + text 49), 453 credits, 304 device name, 510 repair price (text 319),
// 511 upgrade price (text 320), 512 total price (text 318), 500 upgrade levels (6 lines, FUN_004f4d10 colours
// available levels in the list colour, the others (0,64,0)), 239/240 move the level cursor (event 0x1C).
#pragma once
#include <functional>
#include <string>
#include <vector>

#include "core/catalog.h"
#include "game/shop.h"
#include "game/ui.h"

namespace sarac {

class DryDock {
 public:
  DryDock(const Catalog& cat, Player& player) : cat_(cat), player_(player) {}
  // cityId = SEL_CITY id of the current city (DAT_006434ac, 1 Passage .. 4 Demeter)
  void attach(DialogView& v, const std::string& cityName, bool foreign, int cityId);
  bool click(Ui& ui, DialogView& v, int x, int y, int widget);
  bool drop(DialogView& v, int srcMask, int dstMask);  // event 0x2D (cargo::dragDrop)
  std::string message;
  // DAT_005d3dac (upgrades) / DAT_005d3db0 (repairs), set only by FUN_004f0d20 when docking at an outpost:
  // kind 2 (Repair) -> (0, 1), kind 3 (Upgrade) -> (1, 0). Nothing sets them back, so the restriction also holds in
  // the city dry docks afterwards (original behaviour, kept for the session)
  bool allowUpgrade = true, allowRepair = true;
  // money records (FUN_004c3430 from FUN_004f4e30): a = city, b = text, kind, unit, amount, sum
  std::function<void(const std::string&, const std::string&, int, int, int, int)> onMoney;
  void redraw(DialogView& v) { refresh(v); }  // FUN_004f4c80 -> FUN_004f3830
  // Sea cargo screen (B, CargoDialog of the class, handler React6 FUN_004ec240, display FUN_004eb7f0 mode 1 shared with
  // this screen): 235 "Drehe" (vtable +0x150), 237 "Aktiviere" (+0x158), 236 "Lagern" (+0x14C), 238 "Über Bord"
  // (+0xFC), 240 "Zurück"; each button only shown while it applies (FUN_004eb2f0). Overboard items go to the world.
  bool sea = false;
  struct Dropped { int itemId; int count; int damage; };
  std::vector<Dropped> overboard;  // FUN_00415580 -> FUN_00521ab0 per object (picked up by the platform)
  bool seaButton(DialogView& v, int id);
  int selectedSlot() const { return slot_; }
  int selectedAnchor() const { return selAnchor(); }  // cargo anchor of the selection, -1 none (trade, FUN_004ed820)
  // a selected object (FUN_004eb7f0: +4 of the screen object): device, armour, tank or cargo item
  bool hasSelectedObject() const;
  int selectedItemId() const;  // cargo item / installed plate or tank of the selection, -1
  int selectedLevel() const { return level_; }  // 0-based (DAT_00643464 + 0x88 - 1)
  // the priced actions without the dialog, shared by the buttons and the server's check (A258)
  enum Act { kActRepair = 1, kActRepairAll = 2, kActUpgrade = 3 };
  void setPlace(bool foreign, int cityId) { foreign_ = foreign; cityId_ = cityId; }
  void selectSlot(int slot) { slot_ = slot; }
  int actionPrice(int act, int level) const;  // price on the selected slot, -1 = not possible
  int perform(int act, int level);            // 0 done (credits taken, not with +0x530), 1 not possible, 2 no credits
  // the last action performed in the dialog (online: sent to the server): kind, ship slot, level; kind 0 = none
  struct Done { int act = 0, slot = -1, level = 0; };
  std::vector<Done> done;

 private:
  void refresh(DialogView& v);
  void seaRefresh(DialogView& v);
  int selAnchor() const;  // cargo anchor of the selection, -1 = none / ship slot
  bool canRotate() const;
  bool canActivate() const;
  bool canStore() const;
  bool canOverboard() const;
  void selectBay(int anchor);
  const Catalog& cat_;
  Player& player_;
  std::string city_;
  void firstAvailableLevel();  // FUN_004f4d10(device, 1)
  // the selected device: name (vtable +0xC), damage % (+0x28 * 100 / +0x1B0), upgrade name (+0x130) and amount (+0x134)
  void selectedMoney(std::string& name, int& pct, std::string& upName, int& upQty) const;
  int bay() const;
  int cargoRepairPrice(int bay) const;
  int cargoRepairTotal() const;
  void repairCargo(int bay);
  bool canUp(int level) const;  // armor plate or cargo item (vtable +0x74)
  int upPrice(int level) const;
  void applyUp(int level);
  bool foreign_ = false;
  int cityId_ = 0;
  int slot_ = -1;
  int level_ = 0;
};

}  // namespace sarac
