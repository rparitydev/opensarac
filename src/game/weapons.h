// Weapon slots (docs/gameplay/07_weapons.md). Original CARGO_SPACE / Cargo.cpp:
//   weapon slot i = 1..4 -> slot FUN_00417d50() - 1 + i (cargo type 2: 31.., else 30.. = bays 0..3, flag 0x10);
//   FUN_00411590(i): WEAPON_DEVICE in layer 1 whose anchor is that slot and whose state is installed (flag 1);
//   active slot *DAT_006036f8; keys 1..4 FUN_0045fc90.. -> FUN_00410630(i, 1): same slot again = reload
//   FUN_004178d0 (RechargeLauncherByActiveNumber: FUN_00417690 picks the next accepted cartridge in the bays that differs
//   from the loaded one, FUN_00417290 swaps it with the launcher's built-in cartridge); key 0 FUN_0045fcd0 cycles
//   1..4 to the next slot with a weapon; Space FUN_00460180 -> FUN_00410140 -> vtable +0xAC(3) (fire).
//   Accepted cartridges (vtable +0x258/+0x254): light/shock launcher 0/2, heavy 4, harpoon 6, mine launchers 8/10/12,
//   net 14.
#pragma once
#include <string>

#include "core/catalog.h"
#include "game/shop.h"

namespace sarac::weapons {

int weaponBay(const Player& p, int slot);  // bay index of weapon slot 1..4 (-1 = none)
// launcher installed in weapon slot 1..4 (anchor bay, state 2), else nullptr
const CatalogItem* weaponAt(const Player& p, const Catalog& cat, int slot);
int ammo(const Player& p, const Catalog& cat, int slot);         // vtable +0x268 (built-in cartridge count)
int loadedCartridge(const Player& p, const Catalog& cat, int slot);  // catalogue id of the loaded cartridge
bool accepts(const CatalogItem& launcher, const CatalogItem& cartridge);  // vtable +0x258
bool select(Player& p, const Catalog& cat, int slot);  // FUN_00410630 (same slot -> reload)
void selectNext(Player& p, const Catalog& cat);        // FUN_0045fcd0
bool recharge(Player& p, const Catalog& cat, int launcherBay, int cartridgeBay);  // FUN_00417290
bool reload(Player& p, const Catalog& cat);            // FUN_004178d0 for the active slot
// FUN_00417530(launcher, 1, 1): a cartridge the active launcher accepts lies in the cargo (anchor; FUN_0042b010 -
// the 0x400 space flag never applies to cargo bays); drives the blinking of the empty active weapon (FUN_004434f0)
bool canReload(const Player& p, const Catalog& cat, int slot);
// FUN_00555790 & co.: max speed of a launched projectile, (-(upgrade 2) & 3000) + 6000
constexpr int kProjectileSpeed = 6000, kProjectileSpeedUpgraded = 9000;
// Launch values of the active launcher (vtable +0x24C, e.g. FUN_00555790): damage = ftol(eff * D), range =
// ftol(accuracy * R) [cm], max speed 6000 cm/s (9000 with upgrade 2); upgraded values with upgrade 5 / 2.
//   light 30/45, 25000/40000; shock 10/20 (FUN_00555ee0); heavy 100/130, 35000/50000 (FUN_00556670);
//   harpoon 25/40, 15000/25000 (FUN_00556c00). Mines/nets have other launch functions (not modelled: no object).
struct Shot {
  bool projectile = false;
  int damage = 0, range = 0, maxSpeed = 6000;
  std::string model;
  int mine = -1;  // 0 combat mine (FUN_00557170, object 127), 1 floating (FUN_005575a0, 132), 2 depth charge
                  // (FUN_005579e0, 128); damage 30 / 30 / 45 (upgrade 5: 45 / 45 / 60)
  bool net = false;  // FUN_00557eb0: net package (range ftol(a * 5000), damage ftol(e * 30), max speed 2000)
  bool manual = false;  // upgrade 1 "Manuelle Zuendung": +0x14C (torpedoes / mines go off on Alt+Space)
  bool smart = false;   // upgrade 0 "Smart": mines carry the home city as friend tag (do not hit the own SARAC)
  bool stealth = false; // upgrade 2 on torpedoes / depth charges: +0x148 (depth charges: invisible on the sonar,
                        // FUN_00522f50; torpedoes: only against other players' sonar)
  bool guided = false;  // upgrade 4 "Leitsystem": guided torpedo FUN_005251f0 (needs a target DAT_00643ce8)
};
// Weapon upgrades of a cargo item (cartridge; a launcher carries those of its loaded cartridge): vtable +0x74
// (mask, not installed, city mask of the level FUN_00553220), +0x7C price (base * factor, x1.1 abroad), +0x60 apply
bool canUpgrade(const Player& p, const Catalog& cat, int bay, int level, int cityId);
int upgradePrice(const Player& p, const Catalog& cat, int bay, int level, bool foreign);
bool applyUpgrade(Player& p, const Catalog& cat, int bay, int level);
// FUN_0042a4d0 surcharge: every installed upgrade adds its price (FUN_00429ca0 via FUN_0042a580) per missing unit
int refillSurcharge(const Player& p, const Catalog& cat, int bay, int missing, bool foreign);
// FUN_0042a5c0 (+0x160): refilling only where every installed upgrade level is offered (city mask FUN_00553220)
bool refillAllowed(const Player& p, const Catalog& cat, int bay, int cityId);
bool hasUpgrade(const Player& p, int bay, int level);
// damaged KLP weapon devices (launcher FUN_00555cb0 / FUN_00555d30, emitter FUN_00559120 / FUN_005591a0; limit +0xAC
// = 80 %): efficiency e: d >= 80 -> 0, d > 50 -> 1 - 0.01d, d < 25 -> 1 - 0.02d, else 0.5; accuracy a (launcher):
// d > 50 -> 1 - 0.01d, d < 26 -> 1, else 1.5 - 0.02d (emitter: d > 50 -> 0.5 - 0.005d, d < 25 -> 1 - 0.02d, else 0.75 - 0.01d)
int damagePercent(const Player& p, const Catalog& cat, int bay);
double efficiency(int d);
double accuracy(int d, bool emitter);
// FUN_00410140 / FUN_0042b380: true if a shot left the launcher (built-in cartridge - 1)
bool fire(Player& p, const Catalog& cat, Shot* shot = nullptr);
// the launch values of a cartridge type (accepted cartridges 0/2/4/6/8/10/12/14) with upgrades 5 / 2, before the
// launcher's damage (fire: the server's flight bounds of the weapon copies, game/weapon_rules.h)
Shot baseShot(int ammoType, bool u5, bool u2);

}  // namespace sarac::weapons
