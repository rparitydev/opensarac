// Cargo space layout (original Cargo.cpp, docs/gameplay/06_cargo.md): goods and devices occupy w x h bays.
// Shapes per device state (FUN_0042aa40 / FUN_0042a080): state 0 = w x h ("_h" icon), state 1 = h x w ("_v", only if
// w != h), state 2 = installed (not handled here). Test FUN_0040f2f0: from the anchor the width is walked along slot
// table entry [3] (next column), the height along [4] (next row); every cell must exist, carry flag 1 and be free.
// Placement FUN_0040fa70: current state at the preferred bay, search, then the other states. Rotate FUN_0040ecd0.
#pragma once
#include <string>
#include <vector>

#include "core/catalog.h"
#include "game/shop.h"
#include "game/ui.h"

namespace sarac::cargo {

struct Shape {
  int w = 1, h = 1;
};
Shape shapeOf(const CatalogItem& it, int state);   // state 0/1/2
// selection marks of the cargo screens (FUN_004f49f0 / FUN_005070f0): OBJECT\ICO\GALKA at the anchor of the item in
// `selBay` (cells = height of its current shape), with `all` also at every other anchor of the same kind (mode 2,
// vtable +0x198); OBJECT\ICO\BAKSIK (cells 1) at the selected field `pickBay` while it is empty
// vtable +0x198 (FUN_0042e060 for the goods containers, 0 for every other device): b is a goods container of the
// same type (+0x34) and the same packed flag (+0xC8) as anchor a
bool compatible(const Player& p, const Catalog& cat, int a, int b);
// selection mode 2 (Shift, FUN_004f1320 / FUN_00508b10 / FUN_0050c9c0): vtable +0x194 (goods containers) and another
// compatible item in the cargo space (FUN_00418560)
bool multiSelectable(const Player& p, const Catalog& cat, int a);
void addMarkers(const Player& p, const Catalog& cat, DialogView& v, int selBay, bool all, int pickBay);
// FUN_00410310 for a caught object (FUN_00537e60): goods are created with fill 300 (FUN_0042d6b0 -> FUN_0042a080
// param 15: full for 1x1, half for 2x1) and first go into an accepting container of the same kind (vtable +0xE0 =
// FUN_0042dec0: fill sum <= capacity, bay order); otherwise a free place of their shape. Returns the anchor or -1.
int addCaught(Player& p, const Catalog& cat, const CatalogItem& item);
constexpr int kCaughtGoodsFill = 300;  // FUN_0042d6b0 via FUN_0042a080 param 15: contents of a caught goods object
// FUN_00410310 search: vtable +0x19C (FUN_00403250 = 1) picks the straight slot sequence, else the bay columns from the
// last one (GetAddContentsSequence FUN_004183a0 / FUN_004182e0); installed state first, then slot by slot
bool addsStraight(const CatalogItem& it);
std::vector<int> addSequence(const Player& p, bool straight);
int placeCaught(Player& p, const CatalogItem& it);  // anchor or -1
std::string iconOf(const Player& p, const Catalog& cat, int bay);  // icon of the item in `bay` (state)
// FUN_00411620: product of the speed factors (+0xA8, vtable +0x244 = FUN_0042ebe0) of all installed
// KLP_RELAX_SPEED_DEVICEs (armor plates, ducts); no energy or damage check
double relaxSpeed(const Player& p, const Catalog& cat);
void sync(Player& p);                               // sizes cargoAnchor/cargoState like cargo
int anchorOf(const Player& p, int bay);             // -1 for an empty bay
std::vector<int> cellsOf(const Player& p, int bay); // all bays of the item in `bay`
// bays covered by the shape at `anchor` (empty if it leaves the grid or hits a non-cargo slot)
std::vector<int> footprint(const Player& p, int anchor, Shape s);
bool fits(const Player& p, int anchor, Shape s, int ignoreAnchor = -1);
// FUN_0040fa70: true if placed (bay order search **approximation** of the neighbourhood search FUN_0040f5a0)
// state -1 = the item's initial state (2 = installed for weapon-bay devices, else 0)
int initialState(const CatalogItem& it);  // device state of a new object (FUN_0042abc0 param 16)
bool place(Player& p, const CatalogItem& it, int preferred = -1, int state = -1, int* anchor = nullptr);
// Cargo_StartEquipment FUN_004169f0(1): layer-1 objects out (FUN_00415b30(1)), main oxygen balloon / power storage at
// slots 0x11 / 0x13 (combat also 0x10 / 0x12), light torpedo launcher in bay 0 (full game and combat), net array
// launcher in bay 1 (full game, rank 0); slot numbers of cargo type 1 converted to the own type (FUN_00417ed0);
// all devices repaired (FUN_00416540). fullGame = not combat and not demo. demo (DAT_0063971c == 4): the own
// list of asm 0x416a86..0x416b4f instead of the full-game launchers. FUN_0040e9a0(1) before the placements only puts
// a device held on the cursor (cargo +4) back (FUN_0040e760(0)) - nothing is held at the callers here.
void startEquipment(Player& p, const Catalog& cat, const Vfs& vfs, bool combat, bool fullGame, bool rank0,
                    bool demo = false);
// FUN_0040e930: FindFreeSpace around `field` in exactly `state` (no other states); new anchor or -1
int placeAround(Player& p, const CatalogItem& it, int field, int state);
bool installsInBays(const CatalogItem& it);  // install mask 0x10: state 2 anchored in a weapon bay
void remove(Player& p, int bay);                    // whole item
// "Aktiviere" / "Lagern" of the sea cargo screen (FUN_0040ebd0 mode 0 / 1 with vtable +0xB0 / +0xB4): the first other
// state with the installed flag (mode 0: state 2) or without it (mode 1: 0, then 1 if w != h), tried at every bay in
// order (FUN_0040e8d0 -> FUN_0040f5a0, bay order **approximation** as place()); returns the new anchor or -1
int changeState(Player& p, const Catalog& cat, int bay, bool install);
// FUN_00417a00(cartridge, 1): load the cartridge into the first launcher in an installed state that takes it
// (FUN_00417290); false = text 228
bool loadIntoInstalled(Player& p, const Catalog& cat, int cartridgeBay);
bool isCartridge(const CatalogItem& it);  // the concrete *_CARTRIDGE classes (vtable +0x24C = 1)
int rotate(Player& p, const Catalog& cat, int bay);  // FUN_0040ecd0 / FUN_0040ef00: new anchor, -1 = no room
// icons of all items, drawn over the bounding box of their bays (state 1: "_h" -> "_v")
void addIcons(const Player& p, const Catalog& cat, DialogView& v);
int itemCount(const Player& p);                     // number of items (anchors)
// fill level of the item in `bay` (+0xAC; vtable +0xE4 refills to +0xA8); -1 stored = full
int fill(const Player& p, const Catalog& cat, int bay);
void setFill(Player& p, int bay, int value);
// Event 0x2D (drag and drop, FUN_004f1320 / FUN_004f4e30): the item grabbed at bay `src` dropped on bay `dst`.
// Free target (or the item itself): FUN_0040fa70 places it there (grab offset DAT_006201a0/a4 kept; installed state
// in a weapon bay that carries its install mask) and FUN_0040e930 moves it; another item there: a launcher takes a
// fitting cartridge (FUN_00417290), otherwise both swap places (FUN_0040f020, sizes must match). Returns the new
// anchor of the dragged item, -1 if nothing happened.
int dragDrop(Player& p, const Catalog& cat, int src, int dst, int reserved = -1);  // reserved = selected field
// BEACON (FUN_005596c0): in OpenSARAC its fields travel in the cargo attributes of the item - points (+0xA8) in
// cargoDamage, home city (+0xAC) | expulsion bits (+0xB0) << 8 in cargoPacked
bool isBeacon(const CatalogItem& it);
int beaconPoints(const Player& p, int bay);
int beaconHome(const Player& p, int bay);
// FUN_00416f60: bit (city - 1) for every beacon in the cargo space with a home city
int beaconCityMask(const Player& p, const Catalog& cat);
// Description lines (vtable +0xA4 FUN_0042fbf0 then +0xA8 FUN_00429a80, split at '\n' into widgets 601..605 by
// FUN_004eb4e0): "%s: %d%%" (159 Schaden, only with durability) + "   ", state 352 "Verlade-Status." / 353 "Aktiver
// Status." + " " (only items with an installed state), 354 "Größe" + "%ldx%ld" (current state) "\n"; weapon upgrades:
// [383 Smart] ["   "] [384 Manuell gezündet] "\n", [385] "\n", [386] "\n", [387 Gelenkt] ["   "] [388] "\n".
// damagePct < 0 = no durability; upgrades = bit mask of installed levels (0 = none)
// Fill line of the container classes (vtable +0xA4 = FUN_0042a340 / FUN_0042b660 / FUN_0042c4b0 / FUN_0042cbf0, not
// Japanese): after the base text "%ld " fill, "kg" + " " when +0x30 = 0 (goods only), then "%s (%ld %s)\n" = name,
// capacity, text 165 "max."; it comes before the upgrade lines (+0xA8)
struct FillLine { long fill = 0; bool kg = false; std::string name; long capacity = 0; };
std::vector<std::string> describe(const Catalog& cat, const CatalogItem& it, int damagePct, int state, int upgrades,
                                  const FillLine* fill = nullptr);
// The fill line of the item at `bay` (anchor), false for classes without one (devices, armor, ducts, artefacts...):
// goods (vtables 0x591484 / 0x5916ec ...): fill +0xAC, kg, name +0xB8 or "Raffiniert <name>" (+0xBC, text 361) when
// packed (+0xC8), capacity +0xA8 (meat FUN_0042e250: packed and not 1x1 -> / w / h); cartridges: name = text 523..530
// of the class (FUN_0055a060..); launchers FUN_0042b660: loaded shots +0x15C, name "cartridge" (0x5ACB54), capacity of
// the built-in cartridge; oxygen / power tanks (+0x30 = 1): text 246 / 247
bool fillLineOf(const Player& p, const Catalog& cat, int bay, FillLine& out);
// a new item of the shop list: the template object (goods 300, else full)
bool fillLineNew(const Catalog& cat, const CatalogItem& it, FillLine& out);
FillLine tankFillLine(const Catalog& cat, int kind, int fill, int max);  // installed oxygen (0) / power (1) tank
// FUN_00418750 (selection mode 2 on a goods container): only "%ld " sum of the fills (+0xAC) of the selected goods,
// "kg" (+0x30 = 0) and " %s\n" (vtable +0x1EC name); false if the item at `bay` is no good
bool goodsSumLine(const Player& p, const Catalog& cat, int bay, const std::vector<int>& bays, std::string& out);

}  // namespace sarac::cargo
