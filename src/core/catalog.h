// Goods/equipment catalogue from the "KLP" lists TRN\SARAC0x.KLP (edition variant: German .GLP, compiled GL$), parsed in the
// original by Cargo.cpp FUN_004116c0. Spec: docs/formats/catalog.md
//   Organics (Mineral/Vegetable/Meat/Metal/...): "<name> <q> <p1> <p2> <p3> <p4> [w h]"
//   Tools: "<KEYWORD> [+C<id>] [+L<id>] (p1 p2 p3 p4) [(u1 u2 u3 u4)] [a b]"
// The four values are price *components*, weighted by the economy table (FUN_004aeb00; fixed in single
// player): buy = (125 p1 + 125 p2 + 250 p3 + 125 p4)/100, sell = (75 p1 + 75 p2 + 150 p3 + 75 p4)/100,
// +10 % outside the agent's home city. Organics are priced per 100 units of capacity 300*w*h.
#pragma once
#include <array>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace sarac {
class Vfs;

enum class GoodsCategory { Equipment, Weapons, ControlUnits, Plants, Minerals, Fish, BioResources, Metals, Other };

// Refill price kind (vtable +0x44): Cartridge/Goods FUN_0042a4d0, Launcher FUN_0042e690 (built-in cartridge),
// Oxygen FUN_0042c8d0, Power FUN_0042d340
enum class Refill { None, Cartridge, Launcher, Oxygen, Power, Goods };

struct CatalogItem {
  int id = 0;
  std::string kind;          // file category: Tool, Mineral, Vegetable, Meat, Metal, MetStone, ...
  std::string keyword;       // tools: LIGHT_TORPEDO_LAUNCHER ...; organics: raw name
  std::string name;          // display name (cp1252)
  std::string model;         // object\...\x.ob
  std::string icon;          // object\ico\... (without extension)
  std::string iconRotated;   // icon of the rotated state 1 (empty = same)
  std::string iconInstalled; // icon of the installed state 2 (FUN_0042f160(2, ..)); usually "<base>_a"
  GoodsCategory category = GoodsCategory::Other;
  std::array<int, 4> price{};    // raw price components p1..p4 (see header comment)
  std::array<int, 4> upgrade{};  // tools: second group = minimum (scrap) value when selling (FUN_0042b270)
  bool launcher = false;         // has a +C cartridge: buy price includes the built-in (empty) cartridge
  int cartridgeId = -1;          // launchers: "+C<id>" built-in cartridge type
  // alien artifacts (ARTIFACT_DEVICE FUN_004074f0, created in FUN_004116c0): effect, lifetime (+0xBC, ms) and the name
  // shown in the alien font (+0xB4, German version); installed in a weapon bay (mask 0x10) they work while energy lasts
  enum class Artifact { None, Dummy, Sonar, Sight, Copy, Afterburner, Repair, DeepHull, Shield, Blind, Chaff, Damper };
  Artifact artifact = Artifact::None;
  int artifactLifeMs = 0;
  std::string artifactName;
  // weapon upgrades of cartridges (KLP_BASE_DEVICE FUN_00429710 mask, base values +0x90 + 4*i set by the cartridge
  // constructors FUN_00555630 / FUN_00555db0 / FUN_00556500 / FUN_00556ac0 / FUN_00557020 / FUN_00557480 / FUN_005578c0)
  int upgradeMask = 0;
  int upgradeBase[6] = {0, 0, 0, 0, 0, 0};
  int ammoType = -1;             // cartridges / launchers: 0 light, 2 shock, 4 heavy, 6 harpoon, 8/10/12 mines, 14 net
  // tools: loose integers after the last group, e.g. LIGHT_ARMOR "4 180 240" = repair rate (+0x58), durability
  // (+0x24 / 10000), +0xC4 (FUN_005580c0 / FUN_0042c100)
  std::vector<int> numbers;
  int w = 1, h = 1;          // cargo cells of state 0 (tools: Create functions, see kTools; organics: KLP w h)
  int installMask = 0;       // tools: slot flags of the installed state 2 (0 = cargo only)
  int q = 0;                 // organics: first number of the data line (FUN_0042e0b0 -> FUN_0042d6b0 +0xC0; meat
                             // weight factor of the Socrates info, FUN_004407c0)
  int fillMax = 0;           // fill level when full (+0xA8): shots, oxygen/energy units, goods units (300 per cell)
  Refill refill = Refill::None;
  bool noData = false;       // header without data line (151..153): object class only, not traded
  // Placement (same KLP line, FUN_00544520): "(zone weight)" pairs; zone = ground texture of the cell (cell word >> 12, FUN_00548ce0; A01 confirmed)
  std::vector<std::pair<int, int>> zones;
  std::string placeKind;     // Face, Plane, Object, BigObject, ...
  // FUN_00544520 -> FUN_00542120: model variants (+0x08, file name with a counted 2-digit number), fixed variants
  // (+0x24), count per cell min / max (+0x0C / +0x10), depth in m min / max (+0x14 / +0x18), distance to the nearest
  // city in m min / max (+0x1C / +0x20); defaults 1 0 1 1 0 0 0 0, max 0 -> 100000
  int place[8] = {1, 0, 1, 1, 0, 100000, 0, 100000};
};

struct Catalog {
  std::vector<CatalogItem> items;
  std::vector<CatalogItem> decor;  // "Useless" placement types (grass, corals, ...): placed, not traded
  const CatalogItem* find(int id) const;
  std::vector<const CatalogItem*> inCategory(GoodsCategory c) const;
  // TRN\KLPHELP.GX$ (FUN_00464a80, F11 descriptions): ".IND <type>" sections -> raw lines (".ENDPAR" kept);
  // 1001 / 1002 / 1003 = help of the shop / dry dock / cargo screen
  std::map<int, std::vector<std::string>> itemHelp;
  std::map<int, std::string> texts;   // TEXT\TEXTS.GX$ (names and shop messages, e.g. 230, 235, 286, 287)
  std::string text(int idx) const;
};

Catalog loadCatalog(const Vfs& vfs);

// Placement list of another terrain variant (Trn_LoadObjectLists FUN_00544520 with "trn\\saracc" in the combat games:
// TRN\SARACC00.GLP only). Every header line whose type is known in `base` yields a copy of that type with the list's
// placement (kind, the 8 numbers, the "(zone weight)" pairs); "Useless" types go to `decor`.
struct PlacementList {
  std::vector<CatalogItem> items, decor;
};
PlacementList loadPlacementList(const Vfs& vfs, const Catalog& base, const std::string& name);
bool organic(const CatalogItem& it);
// Economy table DAT_00642824 (Netprice.cpp): percent weights per component oxygen, power, compound, food. Single
// player FUN_004aeb00: valid, city 1, low 75/75/150/75 (what the city pays, [2..5]), high 125/125/250/125 (what it
// charges, [7..10]), bonus 0. Online FUN_004aeb00 only clears `valid`; FUN_004aeb90 stores the server's answer 0x1F.
struct EconomyTable {
  bool valid = true;
  int city = 1;                               // [1] SEL_CITY of the prices
  std::array<int, 4> low{75, 75, 150, 75};    // [2..5]
  std::array<int, 4> high{125, 125, 250, 125};  // [7..10]
  bool operator==(const EconomyTable&) const = default;
};
EconomyTable& economy();  // process-wide like the original global
void resetEconomy();      // FUN_004aeb00 single player values
// FUN_004a45a0 -> FUN_004aeb90: the server's prices of `city`; true = changed (FUN_004aed60 compare -> event 0x22)
bool setEconomy(int city, const std::array<int, 4>& low, const std::array<int, 4>& high);
// The process-wide table replaced for one computation and restored afterwards: the multiplayer server prices an item
// with the table of a city (single thread; the selftest runs client and server in one process).
class ScopedEconomy {
public:
  explicit ScopedEconomy(const EconomyTable& t) : saved_(economy()) { economy() = t; }
  ~ScopedEconomy() { economy() = saved_; }
  ScopedEconomy(const ScopedEconomy&) = delete;
  ScopedEconomy& operator=(const ScopedEconomy&) = delete;
private:
  EconomyTable saved_;
};
// Component amounts of the city trade (original 0x20, FUN_004ac610; the server adds them to / takes them from the
// stocks of the city), KLP_BASE_DEVICE vtable:
// - buy +0x1F0..+0x1FC (FUN_00407c20..: vtable +0x1B8..+0x1C4 = +0x38..+0x44) = the raw price components p1..p4;
// - sell +0x204..+0x210: devices with contents (FUN_00419150) p * fill (+0xAC) / capacity (+0xA8, vtable +0x244
//   FUN_00419110); launchers (FUN_0042e6b0) own p + the sell parts of the loaded cartridge (+0xB0); others p;
// - refill +0x218..+0x224: contents (FUN_00419210) p * (capacity - fill) / capacity; launchers (FUN_0042e770) those of
//   the cartridge; others 0 (FUN_00403260).
// fill < 0 = full. **assumption** A247: "devices with contents" = catalogue items with fillMax > 0 (the vtables with
// FUN_00419150 are the containers, cartridges and tanks).
std::array<int, 4> buyParts(const CatalogItem& it);
std::array<int, 4> sellParts(const CatalogItem& it, int fill, const CatalogItem* cartridge = nullptr);
std::array<int, 4> refillParts(const CatalogItem& it, int fill, const CatalogItem* cartridge = nullptr);
// Shop prices of a full item (FUN_0042db00/FUN_00429020/FUN_0042b1e0 buy, FUN_0042d9e0/FUN_00428f90/
// FUN_0042b270 sell). `foreign` = current city is not the agent's home city (FUN_004300b0).
int buyPrice(const CatalogItem& it, bool foreign);
int sellPrice(const CatalogItem& it);
// partly filled (fill < fillMax): goods "anteilig" (FUN_0042d9e0), cartridges FUN_0042a490 = price (vtable +0x28)
// x fill (+0xAC) / vtable +0x244 (FUN_00419110 = +0xA8 = fillMax of this cartridge, for every capacity)
int sellPrice(const CatalogItem& it, int fill);
// FUN_0042b270 with damage (+0x28): tools max(sell value - repair cost FUN_004291e0(mode 0), scrap value);
// repair cost = 500 * ceil(damage / 10000) * rate (first loose number, +0x58) / 100
int sellPrice(const CatalogItem& it, int fill, int damage);
// packed goods container (+0xC8, from a refinery; fill = units): FUN_0042d9e0 unit price x 2.6 (0x5916d8, ftol) ->
// x capacity / 100 -> FUN_0042a490 x fill (+0xAC) / capacity (+0x244)
int packedSellPrice(const CatalogItem& it, int units);
// goods type code = vtable +0x20 of the containers (factory FUN_004116c0): Mineral 0, Metal/MetStone 1 (METAL_CONTAINER),
// SmallFish 2, Meat/Crawling 3 (LARGE_ANIMAL_CONTAINER), Vegetable 4, RefinedFood / refinery ware (type 0x20,
// FUN_00419a60) 5; -1 = no goods
int goodsTypeCode(const CatalogItem& it);
int repairCost(const CatalogItem& it, int damage);
// refill ("Laden", warehouse 226), vtable +0x44 with mode FUN_004300b0: 0 = full, min. 1 otherwise; -1 = none.
// Cartridge/Goods FUN_0042a4d0: (max - fill) * buy price / max (+ upgrade prices per missing unit, none modelled);
// Launcher: the built-in cartridge has no prices -> 1; Oxygen/Power: (max - fill) * economy +0x1C/+0x20 (125) / 100,
// x1.1 abroad (FUN_0042c8d0 / FUN_0042d340, single-player table FUN_004aeb00)
int refillPrice(const CatalogItem& it, int fill, bool foreign);
// City missions (Missions.cpp, list DAT_006398c4, at most 24 entries {key = SEL_CITY, goods id, price per 100 units,
// amount}): goods with a mission of the price table's city (FUN_0047f120(economy [1], id)) trade at the mission price
// (sell FUN_0042d9e0, buy FUN_0042db00). Single player: one entry {1, 40, 1000, 25000} at game start (FUN_0047f1d0 when
// DAT_005c6010 == 0; economy city 1 -> everywhere), never removed. Online: the server's 0x72 adds / updates
// (FUN_004a7ae0 -> FUN_0047f140), 0x74 removes (FUN_004a7b50 -> FUN_0047f210).
struct CityMission {
  int city = 0, id = 0, price = 0, amount = 0;
  bool operator==(const CityMission&) const = default;
};
std::vector<CityMission>& missions();                      // process-wide like the original global
void resetMissions(bool singlePlayer);                     // empty, single player with the start entry
void setMission(const CityMission& m);                     // FUN_0047f140: same city + id replaced, else appended
void removeMission(int city, int id);                      // FUN_0047f210
// the same on any list (the server keeps each client's list this way): one entry per city + id (FUN_0047f0e0), so of
// two missions of a city for the same ware the client holds the one announced last, at the place of the first
void setMission(std::vector<CityMission>& list, const CityMission& m);
void removeMission(std::vector<CityMission>& list, int city, int id);
const CityMission* findMission(int city, int id);          // FUN_0047f0e0
int missionPrice(const CatalogItem& it);                   // FUN_0047f120 for the price table's city: -1 = none
class ScopedMissions {  // like ScopedEconomy: the server prices with a city's missions
public:
  explicit ScopedMissions(std::vector<CityMission> m) : saved_(missions()) { missions() = std::move(m); }
  ~ScopedMissions() { missions() = saved_; }
  ScopedMissions(const ScopedMissions&) = delete;
  ScopedMissions& operator=(const ScopedMissions&) = delete;
private:
  std::vector<CityMission> saved_;
};

}  // namespace sarac
