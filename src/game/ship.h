// Ship systems: standard devices (TRN\DEVICES.GX$, parser Cargo.cpp FUN_0040df20, device class FUN_004305b0)
// in the cargo-space slots of the ship (slot table in SARAC.EXE, FUN_00417d70), damage distribution
// (FUN_00410f60 / FUN_004309e0), efficiencies (FUN_00430020), hull state (FUN_00415a60) and repair prices
// (FUN_00430720). Spec: docs/gameplay/04_damage_devices.md
#pragma once
#include <array>
#include <optional>
#include <string>
#include <vector>

#include "game/damage_kind.h"

namespace sarac {
class Vfs;

struct DeviceDef {
  std::string name;        // display name ('@' -> ' ')
  std::string shortName;   // e.g. "Masch"
  int durability = 0;      // file n1; device max damage = durability * 10000 (+0x24)
  int repairRate = 0;      // n2 (+0x3C), used by FUN_00430720
  int zoneWeight[7] = {};  // % of the damage taken per hit zone 0..6 (n9, n7, n8, n3, n6, n4, n5)
  int slot = -1;           // n10: cargo-space slot
  bool essential = false;  // n11 (+0x60, vtable +0x104): also hit by damage types 0xE/0xF
};

struct SlotDef {
  int maskId = 0;          // region id in the shop/repair dialog masks
  // neighbours (table entry [2..5]): FUN_0040f2f0 walks the width along [3] and the height along [4]; on the screen
  // [3] is the next column (+x), [4] the next row (+y) - the old names up/down/left/right were wrong
  int prevX = -1, nextX = -1, nextY = -1, prevY = -1;
  int flags = 0;           // 0x40 = protected by armor, 2 = armor slot, ...
  int code = 0;            // entry [0]: 30 + column * rows + row for cargo fields (FUN_00416260 / FUN_00416380)
  int convert[4] = {-1, -1, -1, -1};  // entries [6..9]: the same place in cargo type 0..3 (FUN_00417ed0)
};

struct CatalogItem;

// Upgrade levels ("Ausbau", table DAT_0064ead8 filled by FUN_00553070, 6 entries x 0x1C bytes):
// name text, description text, city mask (bit = SEL_CITY id - 1, FUN_00553220) and price factor (+0x18).
// Price of level i = device base value (+0x90 + 4*i) * factor, x1.1 abroad (vtable +0x7C FUN_00429ca0).
struct UpgradeLevel {
  int nameText, descText;
  int cityMask;
  int factor;
};
inline constexpr UpgradeLevel kUpgradeLevels[6] = {
    {377, 383, 0xFF, 175},  // Smart
    {378, 384, 0xFF, 175},  // Manuelle Zuendung
    {379, 385, 0x08, 250},  // Reichweite/Tarnung (Demeter)
    {380, 386, 0x02, 750},  // Panzerungs-Upgrade (Gabriel)
    {381, 387, 0x04, 350},  // Leitsystem (Janus)
    {382, 388, 0x01, 400},  // Schadenssteigerung (Passage)
};

// FUN_004f67f0: licence price of level i (Smart / manual ignition 300000, the others 700000, +50000 outside the home
// city); shared with the server
inline int licencePrice(int level, bool home) {
  if (level == 0 || level == 1) return 300000;
  return 700000 + (home ? 0 : 50000);
}

class ShipSystems {
 public:
  // cargoType: PLAYER.GXT "CargoType" (Barracuda 1 -> 54 slots).
  // hitPointsFactor: PLAYER.GXT "HitPointsFactor" % of the ship class (FUN_00416580 at load / ship purchase).
  bool load(const Vfs& vfs, int cargoType = 1, int hitPointsFactor = 100);
  int cargoType() const { return cargoType_; }
  void setHitPointsFactor(int percent);  // FUN_00416580: durability = ftol(n1 * f) * 10000, damage cleared
  // cargo bays = slots 30.. of the slot table (confirmed A52: the cargo loops FUN_00417530 / FUN_004188a0 / FUN_00416380 run from slot 0x1E)
  int bayCount() const;
  int bayMask(int bay) const;       // dialog mask id of the bay (0 = none)
  int bayForMask(int maskId) const;
  // bay of the next column (slot table [3]) / next row ([4]); -1 at the edge. Flag 1 = cargo cell (FUN_0040fcf0).
  int bayNeighbour(int bay, bool nextColumn) const;
  int bayPrevNeighbour(int bay, bool prevColumn) const;
  int convertSlot(int slot, int toType) const;
  int bayCode(int bay) const;      // place table entry [0] of the bay
  int bayForCode(int code) const;  // FUN_00416380 search over the cargo fields, -1 = none
  int rowsPerColumn() const { return cargoType_ == 2 ? 6 : 4; }  // FUN_00417d30  // FUN_00417ed0: the place in another cargo type, -1 = none  // table entry [2] (previous column) / [5] (previous row)
  bool bayIsCargo(int bay) const;
  int bayFlags(int bay) const;              // slot flags of the bay (0x10 = weapon bay, FUN_00417d50 / FUN_00411590)
  const std::vector<SlotDef>& slots() const { return slots_; }
  struct Device {
    int defIndex = -1;     // into defs() (index, so ShipSystems stays copyable)
    int damage = 0;        // +0x28, units of 1/10000
    bool changed = false;  // +0x1C: damage crossed a 10000 step (FUN_004309e0), cleared when read (FUN_00430090)
  };
  const DeviceDef& def(const Device& d) const { return defs_[size_t(d.defIndex)]; }
  int maxDamage(const Device& d) const;  // +0x24
  Device* device(int slot);
  const Device* device(int slot) const;
  const std::vector<DeviceDef>& defs() const { return defs_; }

  double efficiency(int slot) const;        // FUN_00430020 (1.0 if the slot is empty)
  int damagePercent(int slot) const;        // damage * 100 / max
  int slotForMask(int maskId) const;        // FUN_00417e90 / FUN_00410210 (-1 if none)
  bool takeChanged(int slot);               // FUN_00416e30(.., 1): read and clear the "changed" flag
  int hullPercent() const;                  // FUN_00415a60 (slot 20 "Hülle")
  bool destroyed() const { return 100 - hullPercent() < 1; }  // FUN_004bf7b0: FUN_004bfa90() < 1
  // FUN_00410f60 (no armor installed yet -> nothing is absorbed). amount = damage points, zone 0..6.
  // KLP objects outside ShipSystems (cargo items with durability) that share the rest damage (vtable +0x100 != 0)
  struct KlpRef { int* damage; int max; };
  void takeDamage(int amount, int zone, DamageKind kind = DamageKind::Collision, std::vector<KlpRef>* extra = nullptr);
  // FUN_0042c980 (oxygen) / FUN_0042ccc0 (power): damaged tanks lose d (d <= 80) or (d - 80) * d (d > 80) * 20 / 60000
  // * 0.01 units per 20-ms tick (d = damage %); returns the units lost
  int leakTick();
  int tankDamagePercent(int slot) const;
  int repairPrice(int slot, bool foreign) const;   // FUN_00430720 with mode FUN_004300e0 (1.1 abroad)
  int totalRepairPrice(bool foreign, bool withArmor = true) const;  // FUN_00416620 (withArmor: layer 1 too)
  void repair(int slot);
  void repairAll();
  // REPAIR_ARTIFACT (cargo +0x24 -> FUN_00417120(20) -> FUN_00430110): every device of both layers with a maximum
  // loses ftol(max * ms / 600000) damage -> fully repaired after 10 minutes
  void repairTick(int ms);

  // Armor (ARMOR_DEVICE, FUN_005580c0 / FUN_0042c100): layer 1 of the armor slots 5..10 (slot flag 2, state mask 2).
  // Zones 1..6 -> slots 5,6,9,10,7,8 (FUN_00411430). Absorbs FUN_0042c3f0: min(ftol(full * (1 - k)), max - damage + 1)
  // with k = +0xB0 (+0xB8 in upgrade state 3); the rest goes to the protected devices (flag 0x40).
  // k per type (FUN_005580c0 / FUN_00558260 / FUN_00558400): light 0.75/0.6, medium 0.5/0.35, hard 0.25/0.1.
  struct Armor {
    int itemId = -1;       // KLP id (107 light, 108 medium, 109 hard)
    int type = 0;          // 0 light, 1 medium, 2 hard (icon set)
    int damage = 0;        // +0x28
    int max = 0;           // +0x24 = durability * 10000 (+0xC0, KLP 2nd loose number; +0xC4 after the upgrade)
    int maxUpgraded = 0;   // +0xC4 * 10000 (KLP 3rd loose number)
    int repairRate = 0;    // +0x58 (KLP 1st loose number)
    double k = 0.75, kUpgraded = 0.6;  // +0xB0 / +0xB8
    double speedFactor = 1.0;          // +0xA8 (KLP_RELAX_SPEED_DEVICE, vtable +0x244 = FUN_0042ebe0)
    int upgradeMask = 8;   // +0x60.. (FUN_00429710 mask): armor = level 3 only
    int upgradeBase = 3;   // +0x9C (level 3 base value): light 3, medium 5, hard 8
    int upgrades = 0;      // +0x78.. applied levels (bit i, vtable +0x5C)
    bool upgraded() const { return upgrades & 8; }  // state 3 -> kUpgraded
    bool changed = false;
  };
  // LIGHT/MEDIUM/HARD_ARMOR KLP item -> armor device (type -1 if the item is no armor)
  static Armor armorFromItem(const CatalogItem& it);
  static int armorSlotForZone(int zone);   // FUN_00411430 (-1 for zone 0)
  bool isArmorSlot(int slot) const;         // slot flag 2
  const Armor* armor(int slot) const;
  int freeArmorSlot() const;                // first free armor slot (FUN_0040fa70 search order), -1 = none
  bool installArmor(int slot, const Armor& a);
  void removeArmor(int slot);
  int armorPercent(int slot) const;
  // icons per armor type and slot 5..10 (PLAYER.GX$ LightArmor_f .. HardArmor_b, FUN_00558150)
  std::string armorIcon(int slot) const;
  std::array<std::array<std::string, 6>, 3> armorIcons;
  std::array<std::string, 2> ductIcons;  // ActiveAccelDucts / ActiveStealthDucts of the class

  // Oxygen balloons / power storages (OXYGEN_BALLOON / POWER_STORAGE) installed in layer 1 (state 2) of the slots with
  // flag 8 (oxygen, Barracuda slots 16/17) / 4 (power, 18/19) - FUN_0040e890(slot, 1), consumed by FUN_00415f30.
  // Ducts (AC_DC_DUCTS, FUN_0042bfa0: mask 0x100, initial state 2) share this slot device as kind 2 (slot 27); they
  // hold nothing (fill/max 0) and only carry the speed factor. Storage choice only (A145 closed): their vtable differs
  // from the tanks by no refill (+0x44 FUN_00407ae0), no fill line, no upgrade levels (mask 0) and +0xA8 / +0x244.
  struct Tank {
    int itemId = -1;
    int kind = 0;   // 0 oxygen, 1 power, 2 ducts
    int fill = 0;   // +0xAC
    int max = 0;    // +0xA8 (150/20 oxygen, 80/20 power)
    int damage = 0, maxDamage = 0;  // +0x28 / +0x24 (durability = 2nd loose KLP number * 10000)
    int repairRate = 0;             // 1st loose KLP number
    double leak = 0;                // +0xB0 leak accumulator (FUN_0042c980 / FUN_0042ccc0)
    std::string icon;  // installed-state icon ("o2big_a", FUN_0042f160(2, ..))
    double speedFactor = 1.0;  // ducts +0xA8 (FUN_0042bfa0 param 12/13): accelerating 1.2, stealth 0.9
  };
  static Tank tankFromItem(const CatalogItem& it);  // kind -1 if the item is no tank
  bool isTankSlot(int slot, int kind) const;  // slot flag 8 / 4 / 0x100
  std::string tankIcon(int slot) const;       // installed icon (ducts: the class icon, FUN_0042f020(2, ..))
  // FUN_004168b0 (CARGO_SPACE::DecreasePower): if the power tanks hold >= units together, take them in slot order
  bool usePower(int units);
  const Tank* tank(int slot) const;
  Tank* tank(int slot);
  int freeTankSlot(int kind) const;
  bool installTank(int slot, const Tank& t);
  void removeTank(int slot);

  // Upgrades ("Ausbau", dry dock widget 226). Only armor plates have upgrades so far (standard devices: vtable
  // +0x74 = 0); the weapon levels 0/1/2/4/5 wait for the weapon devices. cityId = SEL_CITY id.
  bool canUpgrade(int slot, int level, int cityId) const;      // vtable +0x74 (FUN_004298f0)
  int upgradePrice(int slot, int level, bool foreign) const;   // vtable +0x7C (FUN_00429ca0), 0 = none
  bool applyUpgrade(int slot, int level);                      // vtable +0x60 (FUN_0042c450 for armor)

  // savegame helpers
  std::vector<std::pair<int, int>> damageState() const;
  void setDamage(int slot, int damage);
  void setArmorDamage(int slot, int damage);

 private:
  std::vector<DeviceDef> defs_;
  std::vector<SlotDef> slots_;
  std::vector<std::optional<Device>> devices_;  // per slot
  std::vector<std::optional<Armor>> armor_;  // per slot, layer 1
  std::vector<std::optional<Tank>> tanks_;   // per slot, layer 1
  double hpFactor_ = 1.0;
  int cargoType_ = 1;
};

}  // namespace sarac
