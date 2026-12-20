// Player economy state and the warehouse ("Warenlager") screen on top of the original dialog
// DLG\BUYSELL\SHOP24.DLG. Original handler React7.cpp FUN_004f1320 (docs/formats/catalog.md):
//   widget 224 buy (selection mode 3 = item from the goods list), 225 sell (mode 1 = one bay, mode 2 =
//   all bays of the same kind, selected with modifier flag 4), 226 refill, 227 rotate, 228 exit;
//   500 categories, 501 goods (list windows with the arrows 239/240 and 241/242), 453 credits, 454 title, 304 name, 510/511 price lines;
//   mask regions 131..154 = cargo bays, 25..48 = ship components, 183/209 = weapon bays?
// Not yet modelled: multi-cell goods placement/rotation, refill (needs fill levels), weapon bays.
#pragma once
#include <array>
#include <functional>
#include <string>
#include <vector>

#include "core/catalog.h"
#include "game/refineries.h"
#include "game/ship.h"
#include "game/ui.h"

namespace sarac {

struct Player {
  int credits = 15000;                // Player +0x3C8 = 15000 (FUN_004b61b0); new agent: FUN_00476db0 (flow)
  std::vector<int> cargo = std::vector<int>(24, -1);  // catalogue ids per bay (Barracuda: 24 bays), every cell
  std::vector<int> cargoAnchor;       // per bay: anchor bay of the item there (-1 = bay itself), game/cargo.h
  std::vector<int> cargoState;        // per bay: shape state of that item (0 = w x h, 1 = rotated)
  std::vector<int> cargoFill;         // per bay (anchor counts): fill level +0xAC, -1 = full (cargo::fill)
  std::vector<int> cargoAmmo;         // launchers: catalogue id of the loaded cartridge (+0xB0), -1 = "+C" default
  std::vector<int> cargoDamage;       // damage (+0x28, units 1/10000) of cargo devices with durability
  std::vector<int> cargoUpgrades;     // installed weapon upgrades of a cartridge (bit i = level i, +0x78..); for a
                                      // launcher: those of its loaded cartridge
  std::vector<int> cargoPacked;       // goods containers: +0xC8 (taken from a refinery, FUN_0042dd90): fill = units
  int activeWeapon = 1;               // *DAT_006036f8: weapon slot 1..4 (start 1, FUN_0040de10, A77)
  int reloadCursor[4] = {-1, -1, -1, -1};  // FUN_00417690 cycling index per slot (in_ECX + 0x14)
  // refineries changed by the player (ownership +0x54 and unit level per place), applied by World::setPlayer
  // eco: contents / production of an own refinery (docs/gameplay/13_refineries.md "Wirtschaft")
  struct RefineryState { int index = 0, state = 0; std::vector<int> levels; RefineryEconomy eco;
                         std::vector<int> damages;
                         std::vector<long long> placed;  // unit placing time +0x40 (s) per place
                         int ownerCity = 0;
                         long account = 0;  // +0x84 refinery account (OWNERBOR 492/493, FUN_004faa50)
                         bool autoTransport = false;
                         std::array<int, 6> upgradePrices{};  // +0x128.. own upgrade prices (0x83)
                         bool upgradePricesKnown = false; };  // +0x78 (OWNERBOR check box 511; the transports are server side)  // state 3: SEL_CITY id (+0x5C, sale to the city FUN_00517ce0)  // per place: torpedo tower damage (+0x38, savegame "refdamage")
  std::vector<RefineryState> refineries;
  // outposts changed by the player: control box city per platform (savegame "outpost")
  struct OutpostState { int index = 0; std::vector<int> boxes; };
  // remote cameras (DAT_00642a64 list, original file "cameras" FUN_004b4260): name (+0x3C), position, view direction
  // rows (FUN_004b3c70 params 4..12): forward +0x80, up +0x8C, side +0x98 of the SARAC at the time (1024 long)
  struct Camera { std::string name; float x = 0, y = 0, z = 0, yaw = 0, pitch = 0; int f[3] = {0, 0, 1024}, u[3] = {0, 1024, 0},
                  s[3] = {1024, 0, 0}; };
  std::vector<Camera> cameras;
  std::vector<OutpostState> outposts;
  // carcasses of killed animals and beacons lying in the world (OpenSARAC savegame "carcass"; the original keeps them
  // only for the session)
  struct SavedCarcass { int itemId = -1; float x = 0, y = 0, z = 0, yaw = 0; int bPoints = -1, bHome = 0, bBanned = 0;
                        bool full = false; float ux = 0, uy = 1, uz = 0, dx = 0, dy = 0, dz = 1; int variant = 0;
                        int damage = 0; };
  std::vector<SavedCarcass> carcasses;
  // mines in the world (World::mines_), own addition to the savegame **assumption** A138 (the original has no savegame;
  // the net is not kept: it lives only ~12 s)
  struct SavedMine { int kind = 0; float x = 0, y = 0, z = 0, dx = 0, dz = 0; int hspeed = 0, vspeed = 0, timer = 0,
                     damage = 30; bool settled = false, fixed = false, manual = false, smart = false;
                     int tag = -2; };  // friend tag when laid, -2 = not saved (older saves)
  std::vector<SavedMine> mines;
  // transport ships in flight (World::transports_), own addition to the savegame **assumption** A97 (the original has no
  // savegame): refinery, destination city, elapsed ms, damage points - the route is rebuilt by FUN_00550740
  struct SavedTransport { int refinery = -1; int t = 0, damage = 0; std::string city; std::vector<std::pair<int, int>> goods; };
  std::vector<SavedTransport> transports;
  ShipSystems ship;                   // standard devices + damage (load() before use)
  int shipClass = 0;                  // index into TRN\PLAYER.GX$ classes (DAT_00642d90 + 0x9C90)
  long points = 0;                    // Player +0x3C4 -> rank (CITY\RANKS.GX$); start 0 (FUN_004b61b0 +0x3C4, A51)
  bool capsule = false;               // Player +0x388: escape capsule, no SARAC until one is bought
  // DAT_006036f8 +0x530: debug flag (cheat word text 615, set in the demo mode by FUN_00474b00): purchases, repairs,
  // teleports and transports cost nothing, no rank needed for a ship, debug keys of group 9. Not saved (runtime).
  bool debug = false;
  // dormant mode (Ruhemodus): the session ended at sea; the next start continues there (+0x3CC = 0, FUN_00476000)
  bool dormant = false, dormantDeep = false;
  int banned = 0;                     // +0x3CF: bit (city - 1) = expelled from that city (entry fee ASK2PAY)
  int lastHome = 0;                   // +0x3CE: last home city (kept after an expulsion)
  int salaryRest = 0;                 // +0x3DC: seconds at sea not yet paid (FUN_004c4590, < 3600)
  float seaX = 0, seaY = 0, seaZ = 0, seaYaw = 0;
  long long dormantSince = 0;         // +0x3D8: real time (ms since epoch) when the session ended
  int freeBay() const;
  RefineryState& refinery(int index);  // entry of refinery `index` (created when missing)
};

class Shop {
 public:
  int selectedItemId() const;  // DAT_006036f8 +4 (+0x34): selected cargo item, installed plate / tank or good of the list, -1
  Shop(const Catalog& cat, Player& player) : cat_(cat), player_(player) {}
  // sale value of the item in `bay`: launchers add the value of their loaded cartridge (FUN_0042e660 / FUN_0042b270:
  // own value + magazine vtable +0x3C/+0x40 = price * shots / 12, FUN_0042a490)
  int bayValue(int bay) const;
  int bayFill(int bay) const;  // fill / loaded shots / burst emitter shots (+0xB0, 10 when new)
  // the main record and, for devices with contents (+0x11C), the continuation record (kind | 0x80) - FUN_004f1320
  void logMoney(int kind, const CatalogItem& it, int fill, int capacity, bool packed, int price) const;
  int bayRefillPrice(int bay) const;  // FUN_0042a4d0 + launchers: the loaded cartridge (FUN_0042e690)
  // foreign: the current city is not the agent's home city (+10 % on buy prices, FUN_004300b0)
  void attach(DialogView& v, const std::string& cityName, bool foreign);
  // Returns true if the click was consumed. `widget` = hit widget; shift = select all bays of that kind.
  bool click(Ui& ui, DialogView& v, int x, int y, int widget, bool shift = false);
  bool drop(DialogView& v, int srcMask, int dstMask);  // event 0x2D (cargo::dragDrop)
  void redraw(DialogView& v) { refresh(v); }  // event 0x22 (new city prices online)
  std::string message;                // last action result
  int cityId = 0;                     // SEL_CITY id of the docked city (+0x3CC, else +0x3CE)
  // FUN_004f1320 sell: points events (game/points.h) - mission goods of this city (FUN_0047f0e0 -> 0x1A)
  std::function<void(int event, int index)> onPoints;
  // money records (FUN_004c3430): a = city, b = text, kind, unit, amount, sum
  std::function<void(const std::string&, const std::string&, int, int, int, int)> onMoney;
  std::function<int(long points)> rankOf;  // FUN_004c5230
  // trade with the city for the server (original 0x20 FUN_004ac610 at the four places of FUN_004f1320:
  // buy 0x4f1bef, sell 0x4f1e80, sell all of a kind 0x4f22ff, refill 0x4f24be). kind 0 bought, 1 sold, 2 refilled;
  // slot = cargo bay of the item, -1 = ship slot (plate / tank); fill / ammo as before the trade; amount = contents
  // (original +0xAC of a goods container, word 0x16); parts = component amounts (buyParts / sellParts / refillParts)
  struct CityTradeOut {
    int kind = 0, item = -1, slot = -1, ammo = -1, fill = -1, amount = 0, price = 0;
    std::array<int, 4> parts{};
  };
  std::function<void(const CityTradeOut&)> onCityTrade;
  std::array<int, 4> bayParts(int bay, int kind) const;  // kind 1 sold, 2 refilled; bay = any cell of the item
  void setCity(int city, bool foreign) { cityId = city; foreign_ = foreign; }  // the server prices without a dialog

 private:
  void refresh(DialogView& v);
  void showArrows(DialogView& v) const;
  bool arrow(DialogView& v, int widget);
  void setCategory(DialogView& v, int category);
  void pickField(DialogView& v, int bay, int slot);
  void takeGood(const CatalogItem* good);
  std::vector<const CatalogItem*> goodsOf(int category) const;
  bool fieldPicked() const { return pickBay_ >= 0 || pickSlot_ >= 0; }  // selection mode 3 (DAT_0064345c)
  bool fitsField(const CatalogItem& it) const;
  int fieldState(const CatalogItem& it, int state) const;
  int firstFitting(int category) const;
  int cargoDamageAt(int bay) const;

  std::vector<int> selectedBays() const;
  static constexpr GoodsCategory kOrder[8] = {GoodsCategory::Equipment, GoodsCategory::Weapons,
                                              GoodsCategory::ControlUnits, GoodsCategory::Plants,
                                              GoodsCategory::Minerals, GoodsCategory::Fish,
                                              GoodsCategory::BioResources, GoodsCategory::Metals};
  const Catalog& cat_;
  Player& player_;
  std::string city_;
  bool foreign_ = false;
  int category_ = -1;                     // DAT_006434b8 (0-based), -1 = none chosen yet
  std::vector<const CatalogItem*> shown_;
  const CatalogItem* good_ = nullptr;     // DAT_0064349c: last good of the list, kept outside mode 3
  const CatalogItem* selItem_ = nullptr;  // from the goods list (buy, mode 3)
  int newState_ = 0;                      // device state (+0x10) of selItem_
  int selBay_ = -1;                       // from the cargo bay (sell, mode 1)
  bool selAll_ = false;                   // mode 2: all bays holding the same item
  int selArmor_ = -1;                     // installed armor plate (slot 5..10, layer 1)
  // empty field clicked in the cargo view (FUN_00410200: +8 set -> place +0xC): place of the purchase;
  // set = selection mode 3, the only one with the lists; ends with the purchase or a click on an object
  int pickBay_ = -1, pickSlot_ = -1;
};

}  // namespace sarac
