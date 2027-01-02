// Refineries (Refinery.cpp, docs/gameplay/13_refineries.md). OBJECT\REFINERY\REFINERY.TX$ (loader FUN_005186f0, one block
// FUN_00516590): object names, then "BeginRefinery ... EndRefinery" blocks: X / Z (metres, x100), DirXZ (1024 vector),
// RefineryName, RefinBoxPlace a b [level] (box platforms, max 30 places incl. torpedo platforms),
// TorpedoPlatformPlace a b, OwnCity c.. (bit c-1 = SEL_CITY id). Places are rotated by DirXZ:
//   x = X + (dx * b + dz * a) * 100 >> 10, z = Z + (dx * a - dz * b) * 100 >> 10.
#pragma once
#include <string>
#include <vector>

#include "game/city_standing.h"

namespace sarac {
class Vfs;
struct Catalog;
struct CatalogItem;

// Contents and production of an own refinery (Refcont.cpp / Refinery.cpp, docs/gameplay/13_refineries.md "Wirtschaft"):
// raw goods (id, units) up to 100 entries (FUN_00510490), resource points = price components p1..p4 of the goods
// (vtable +0x184.. -> +0x1B8.. = KLP group 1, x units / 100), leftovers +0x118/+0x11C/+0x120/+0x124; orders queue
// +0x140, produced +0x144 (max 72 pieces, DAT_005d947c). FUN_00518090 produces when ordering.
// queue / production entry (0x1C, FUN_00510f70): +0xC item, +0x10 count, +0x14 upgrade mask (bit k = level k,
// FUN_00510ea0 / FUN_00510ec0; applied to the made object with vtable +0x98, FUN_00510d70)
struct RefineryOrder {
  int itemId = 0, count = 0, mask = 0;
  bool operator==(const RefineryOrder&) const = default;
};
struct RefineryEconomy {
  std::vector<std::pair<int, int>> goods;  // raw goods: catalogue id, units
  int points[4] = {0, 0, 0, 0};            // leftover resource points
  std::vector<RefineryOrder> queue, produced;
  // units: FUN_0042ddc0 (container fill, halved unless the container is "packed" +0xC8); capacity DAT_005d9474
  static constexpr int kMaxGoods = 100, kMaxProduced = 72, kCapacity = 21600;
  int deposit(int itemId, int units);      // FUN_00510490 ("too many Contents" at 100); returns accepted units
  int totalUnits() const;                  // FUN_005105b0
  int take(size_t entry, int units);       // FUN_00510810: removes up to `units`, returns removed
  int resource(const Catalog& cat, int k) const;  // FUN_00510b70.. + leftover
  static int cost(const Catalog& cat, const CatalogItem& product, int k);  // vtable +0x184.. per piece
  void order(int itemId, int count);
  int producedCount() const;
  // FUN_00518090: returns true if anything was produced; full = production store reached 72 pieces
  bool produce(const Catalog& cat, bool* full = nullptr, int refinedMaterialId = 152);
};

struct RefineryPlace {
  int x = 0, z = 0;   // world position (cm)
  int level = 0;      // boxes: unit level 0 (empty) / 1..5 (REFINERY_BOX_n placed); file: optional third number
  bool torpedo = false;  // TorpedoPlatformPlace (FUN_00514e50) instead of RefinBoxPlace (FUN_00514410)
                         // torpedo places: level 1 = tower present (the original server, +0x4C)
  int damage = 0;     // +0x38: damage points * 10000 (towers max kTowerHitPoints, units kBoxHitPoints; +0x34)
  // +0x40: when the unit was placed (FUN_0045adf0, wall clock seconds; FUN_00514730). Units of the refinery file
  // start with 0 (FUN_00514410 param 9 = 0 in FUN_005186f0) and count at once.
  long long placedS = 0;
  // torpedo towers (server): shots left (the original server: '$' = 36, -1 = not known yet:
  // full) and the tower's level mask (platform +0x50 from byte 10 of 0x57)
  int ammo = 0, upgrades = 0;
};

// FUN_00514370: start-up time of the unit levels 1..5 in seconds (DAT_005d98e0 / 1000 = 10, 1800, 3600, 5400, 7200)
inline int kLevelDelayS[5] = {10, 1800, 3600, 5400, 7200};
// FUN_005143b0 (cheat word vfgf, debug flag): DAT_00643908 switches levels 2..5 to 60 s each, back to 3, 6, 12, 24 h
// (0x2A30 / 0x5460 / 0xA8C0 / 0x15180 - not the start values); level 1 stays. Returns the new state.
bool toggleFastLevelDelays();

// Points for a refinery unit destroyed by the player's own hit. The 0x54 receiver FUN_004a6ab0 (only
// the destroyer: message station = own station, not a mine hit - bit 0x40) calls FUN_004c3ce0(ownerCity, level) for
// the destroyed unit or, when level 1 falls, for every unit of the refinery; the points event index is level - 1.
// ownerCity = Refinery_OwnerCity FUN_00517520: own refinery (+0x54 = 1) -> own home +0x3C1, a player's / a city's
// (2 / 3) -> +0x5C, free -> -1. FUN_004c3ce0: -1 -> none; 0 -> 0xD; home 1..4: home = ownerCity -> 0xE (penalty),
// at war with it (FUN_004c3760 -> FUN_00422540) or expelled from it (FUN_004bfcb0) -> 0xC, else 0xD; pirates (> 4)
// -> 0xC; homeless -> expelled from it 0xC, else 0xD. Returns the event or -1.
inline int refineryBoxPoints(int ownerCity, int home, const CityStanding& standing) {
  if (ownerCity < 0) return -1;
  if (ownerCity == 0) return 0xD;
  if (home >= 1 && home <= 4) {
    if (home == ownerCity) return 0xE;
    return standing.atWar || standing.banned ? 0xC : 0xD;
  }
  if (home > 4) return 0xC;
  return standing.banned ? 0xC : 0xD;
}
// FUN_004a6ab0 after the points: a city's refinery (+0x54 = 3) of the own home, or another player's refinery (2)
// whose city is the own home 1..4 -> expelled from the home (FUN_004bfd10)
inline bool refineryLossExpels(bool cityOwned, bool ownRefinery, int ownerCity, int home) {
  if (ownRefinery) return false;
  if (cityOwned) return home == ownerCity;
  return home >= 1 && home <= 4 && home == ownerCity;
}

struct Refinery {
  std::string name = "NoName";
  int x = 0, z = 0;          // +0x10 / +0x14 (cm)
  int dirX = 0, dirZ = 1024; // +0x18 / +0x20 (normalised to 1024, FUN_00553290(10))
  unsigned ownerMask = 0;    // +0x08: OwnCity bits (SEL_CITY id - 1)
  std::vector<RefineryPlace> places;
  // ownership +0x54 (FUN_00517430 / FUN_005173b0 / FUN_005172e0 / FUN_00517490): 0 free, 1 own (player),
  // 2 other player, 3 city (+0x5C = SEL_CITY id)
  int state = 0;
  int ownerCity = 0;
  std::string ownerName;  // state 2: the other player (FUN_005172e0 name, network only)
  // FUN_00516ce0(0): built level = number of consecutive unit levels 1, 2, .. placed
  int level() const;
  // FUN_00516ce0(1): effective level - level k counts once ready_k = max(ready_k-1, placed_k) + kLevelDelayS[k-1]
  // has passed (ready_0 = placed time of the level-1 unit); hub 402, customer acceptance, city sale, orders
  int activeLevel(long long nowS) const;
};

struct RefineryData {
  std::string mainObject, boxLevel0Object, boxLargeObject, towerObject, platformObject;
  std::vector<Refinery> refineries;
};

bool loadRefineries(const Vfs& vfs, RefineryData& out);
// FUN_00511590 (REFINERY_BOX_n "fired" with the beam on a box platform): 0 = placed, else the message text pair
// (first text index): 218 platform in use, 140 must stop, 602 a level-1 unit first, 225 level already present
int placeRefineryBox(Refinery& r, int place, int boxLevel, bool stopped, bool* claimed = nullptr, long long nowS = 0);
// WEAPON_TORPEDO_TOWER fired with the beam on a torpedo platform (FUN_00559990): 0 placed (FUN_00559b80),
// 240 no torpedo platform selected (texts 240/217), 241 already a tower (241/219), 140 moving (140/242),
// 602 refinery without owner (602/604), 227 foreign refinery. (Blocked platform 599/601 not modelled.)
// Only checks: on 0 the tower weapon object is launched (FUN_00559b80) and flies to the platform; see towerArrived.
int placeTorpedoTower(Refinery& r, int place, bool stopped);
constexpr int kTowerHitPoints = 150;  // DAT_005d991c: platform +0x34 / tower device durability
// FUN_0051a8b0 (tower weapon object reached the platform, single player): own refinery and platform free ->
// FUN_005154a0 (tower present, +0x4C = 1) and +0x38 = tower damage points (device damage share * 150); false = the
// tower falls back into the sea as a device (FUN_0051aa20)
bool towerArrived(Refinery& r, int place, int damagePoints);
// FUN_00516000 (direct hit) / FUN_00516300 (explosion): +0x38 += points; reaching the maximum destroys the tower
// (FUN_005160e0: +0x4C = 0, damage 0). Returns true when destroyed.
bool damageTower(Refinery& r, int place, int points, int maxPoints = kTowerHitPoints);
// Control units (RefinBoxPlace, vtable 0x5947fc): hit points DAT_005d98e0[level] = 250 for the levels 1..5 (+0x34),
// set by REFINERY_BOX_n (FUN_00511cf0.. -> FUN_005114b0 durability DAT_005d98e4..). Hit +0x24 FUN_005147f0 /
// explosion +0x3C FUN_00514d00 (full < 1000 cm = +0x34, a third < 2000 cm = +0x38): damage adds up; at 250 the unit
// is destroyed (+0x28 FUN_005148d0): level 0, damage 0; a level-1 unit takes the refinery with it (FUN_00517430(0):
// owner state 0) - lostOwn = it was the player's (text 557, Player +0x3C8 += account +0x84 = 0 offline)
constexpr int kBoxHitPoints = 250;
// maxPoints: hit points of the unit (the server takes MaxBoxDamages of its refinery.cfg per level)
bool damageBox(Refinery& r, int place, int points, bool* lostOwn = nullptr, int maxPoints = kBoxHitPoints);
// FUN_00514b80: repair price of a unit (REFINERY_BOX_<level> with the damage share points / 250 of its durability
// 250 -> device damage = points * 10000, vtable +0x48 FUN_004291e0 = 500 * points * rate / 100, at least 1);
// -1 = no unit, 0 = undamaged. rate = loose number 0 of REFINERY_BOX_<level> (FUN_005114b0 param 2)
int boxRepairPrice(const RefineryPlace& p, int rate);
// Sale to the home city (OWNERBOR 665): FUN_00517bb0 own (+0x54 = 1), level > 3, player not destroyed, home city 1..4
// in OwnCity (+0x08); price FUN_00517c00 = 175000 (level 5: 225000) minus the repair costs of damaged control units
// (none here), at least 1; FUN_00517ce0: credits += account (+0x84) + price, owner = city (FUN_00517490, contents
// cleared), the level-5 unit is removed (FUN_00517a50(5) -> FUN_00514730(0)).
bool canSellToCity(const Refinery& r, int homeCity, long long nowS);
// FUN_00430190: refinery group of a goods type code (vtable +0x20): 0->2, 1->4, 2/3->3, 4->1, 5->5; -1 = none
int refineryGroup(const CatalogItem& it);
// vtable +0x178 of the goods containers (FUN_0042de60 -> FUN_004301e0): a refinery of effective level `level`
// processes the goods if group <= level; with `customer` (second parameter 1: sale FUN_00430210 / FUN_0050c9c0)
// packed containers (+0xC8) are refused. Devices (vtable +0x178 = FUN_004301e0, group -1) never.
bool refineryAccepts(const CatalogItem& it, bool packed, bool customer, int level);
int cityPrice(const Refinery& r, const Catalog& cat);
void sellToCity(Refinery& r, int homeCity);
// FUN_005161d0: repair price = price of a tower device with damage share dmg/150 (vtable +0x48 = FUN_00430720):
// 500 (buy weights) * ceil(device damage units) * repair rate / 100, at least 1; -1 no tower, 0 undamaged
int towerRepairPrice(const RefineryPlace& p, int repairRate);
// transporter price (FUN_00552d00): 7500 credits for the home city, else 10000
inline int transportPrice(int city, int homeCity) { return city == homeCity ? 7500 : 10000; }

}  // namespace sarac
