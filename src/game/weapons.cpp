#include "game/weapons.h"

#include <set>
#include <tuple>

#include "game/cargo.h"

namespace sarac::weapons {

int weaponBay(const Player& p, int slot) {
  if (slot < 1 || slot > 4) return -1;
  const int first = p.ship.cargoType() == 2 ? 1 : 0;  // FUN_00417d50: 0x1F for cargo type 2, else 0x1E
  const int b = first + slot - 1;
  return b < int(p.cargo.size()) ? b : -1;
}

const CatalogItem* weaponAt(const Player& p, const Catalog& cat, int slot) {
  const int b = weaponBay(p, slot);
  if (b < 0 || cargo::anchorOf(p, b) != b || b >= int(p.cargoState.size()) || p.cargoState[size_t(b)] != 2) return nullptr;
  const CatalogItem* it = cat.find(p.cargo[size_t(b)]);
  return it && (it->installMask & 0x10) ? it : nullptr;  // WEAPON_DEVICE (launchers, refinery units, ...)
}

int ammo(const Player& p, const Catalog& cat, int slot) {
  const CatalogItem* w = weaponAt(p, cat, slot);
  return w && w->launcher ? cargo::fill(p, cat, weaponBay(p, slot)) : 0;
}

int loadedCartridge(const Player& p, const Catalog& cat, int slot) {
  const CatalogItem* w = weaponAt(p, cat, slot);
  if (!w) return -1;
  const int b = weaponBay(p, slot);
  const int id = b < int(p.cargoAmmo.size()) ? p.cargoAmmo[size_t(b)] : -1;
  return id >= 0 ? id : w->cartridgeId;
}

bool accepts(const CatalogItem& launcher, const CatalogItem& cart) {
  if (!launcher.launcher || cart.launcher || cart.ammoType < 0) return false;
  switch (launcher.ammoType) {
    case 0:
    case 2: return cart.ammoType == 0 || cart.ammoType == 2;  // FUN_0055a280
    case 8:
    case 10:
    case 12: return cart.ammoType == 8 || cart.ammoType == 10 || cart.ammoType == 12;  // FUN_0055a800
    default: return cart.ammoType == launcher.ammoType;
  }
}

bool select(Player& p, const Catalog& cat, int slot) {
  if (slot < 1 || slot > 4) return false;
  if (p.activeWeapon == slot) {  // FUN_004178d0(1)
    reload(p, cat);
    return true;
  }
  if (!weaponAt(p, cat, slot)) return false;  // FUN_00410750 == 0 -> the old slot stays
  p.activeWeapon = slot;
  return true;
}

void selectNext(Player& p, const Catalog& cat) {
  int s = p.activeWeapon;
  do {
    if (++s == 5) s = 1;
  } while (s != p.activeWeapon && !weaponAt(p, cat, s));
  if (weaponAt(p, cat, s)) p.activeWeapon = s;
}

// FUN_00417290 (CARGO_SPACE::RechargeLauncherFromCartridge): the launcher takes the cartridge, its old cartridge goes to
// that place; upgrades travel with the cartridge object
bool recharge(Player& p, const Catalog& cat, int launcherBay, int cartridgeBay) {
  const int wb = cargo::anchorOf(p, launcherBay), cb = cargo::anchorOf(p, cartridgeBay);
  if (wb < 0 || cb < 0 || wb == cb) return false;
  const CatalogItem* w = cat.find(p.cargo[size_t(wb)]);
  const CatalogItem* c = cat.find(p.cargo[size_t(cb)]);
  if (!w || !c || !accepts(*w, *c)) return false;  // vtable +0x258
  const int curId = p.cargoAmmo[size_t(wb)] >= 0 ? p.cargoAmmo[size_t(wb)] : w->cartridgeId;
  const int curFill = cargo::fill(p, cat, wb);
  const int cId = p.cargo[size_t(cb)], cFill = cargo::fill(p, cat, cb);
  const int cUp = cb < int(p.cargoUpgrades.size()) ? p.cargoUpgrades[size_t(cb)] : 0;
  const int wUp = wb < int(p.cargoUpgrades.size()) ? p.cargoUpgrades[size_t(wb)] : 0;
  for (int k : cargo::cellsOf(p, cb)) {
    p.cargo[size_t(k)] = curId;
    p.cargoAmmo[size_t(k)] = -1;
  }
  cargo::setFill(p, cb, curFill);
  for (int k : cargo::cellsOf(p, wb)) p.cargoAmmo[size_t(k)] = cId;
  cargo::setFill(p, wb, cFill);
  for (int k : cargo::cellsOf(p, cb)) p.cargoUpgrades[size_t(k)] = wUp;
  for (int k : cargo::cellsOf(p, wb)) p.cargoUpgrades[size_t(k)] = cUp;
  return true;
}

bool canReload(const Player& p, const Catalog& cat, int slot) {
  const CatalogItem* w = weaponAt(p, cat, slot);
  if (!w || !w->launcher) return false;
  for (int b = 0; b < int(p.cargo.size()); ++b) {
    if (cargo::anchorOf(p, b) != b) continue;
    const CatalogItem* c = cat.find(p.cargo[size_t(b)]);
    if (c && accepts(*w, *c)) return true;
  }
  return false;
}

bool reload(Player& p, const Catalog& cat) {
  const int slot = p.activeWeapon;
  const CatalogItem* w = weaponAt(p, cat, slot);
  if (!w || !w->launcher) return false;
  const int wb = weaponBay(p, slot);
  const int curFill = cargo::fill(p, cat, wb), curId = loadedCartridge(p, cat, slot);
  const CatalogItem* cur = cat.find(curId);
  // FUN_00417690: candidates = accepted cartridges (anchors) that differ in count or type, one per (count, type)
  std::vector<int> cand(p.cargo.size(), -1);
  std::set<std::tuple<int, int>> seen;
  for (int b = 0; b < int(p.cargo.size()); ++b) {
    if (cargo::anchorOf(p, b) != b) continue;
    const CatalogItem* c = cat.find(p.cargo[size_t(b)]);
    if (!c || !accepts(*w, *c)) continue;
    const int f = cargo::fill(p, cat, b);
    if (f == curFill && cur && c->ammoType == cur->ammoType) continue;
    if (!seen.insert({f, c->ammoType}).second) continue;
    cand[size_t(b)] = b;
  }
  int& cursor = p.reloadCursor[slot - 1];
  const int n = int(p.cargo.size());
  for (int k = 0, i = cursor; k < n; ++k) {
    if (++i >= n) i = 0;
    if (cand[size_t(i)] < 0) continue;
    cursor = i;
    return recharge(p, cat, wb, i);
  }
  return false;
}

namespace {
const CatalogItem* upgradeItem(const Player& p, const Catalog& cat, int bay, int* anchor) {
  const int a = cargo::anchorOf(p, bay);
  if (a < 0) return nullptr;
  *anchor = a;
  const CatalogItem* it = cat.find(p.cargo[size_t(a)]);
  if (it && it->launcher && a < int(p.cargoAmmo.size())) {  // the loaded cartridge object
    const int ammo = p.cargoAmmo[size_t(a)];
    if (const CatalogItem* c = cat.find(ammo >= 0 ? ammo : it->cartridgeId)) return c;
  }
  return it;
}
}  // namespace

bool hasUpgrade(const Player& p, int bay, int level) {
  const int a = cargo::anchorOf(p, bay);
  return a >= 0 && a < int(p.cargoUpgrades.size()) && (p.cargoUpgrades[size_t(a)] >> level & 1);
}

int damagePercent(const Player& p, const Catalog& cat, int bay) {
  const int a = cargo::anchorOf(p, bay);
  if (a < 0 || a >= int(p.cargoDamage.size())) return 0;
  const CatalogItem* it = cat.find(p.cargo[size_t(a)]);
  const int max = it && it->numbers.size() > 1 ? it->numbers[1] * 10000 : 0;
  return max > 0 ? int((long long)p.cargoDamage[size_t(a)] * 100 / max) : 0;
}

double efficiency(int d) {
  if (d >= 80) return 0;
  if (d > 50) return 1.0 - d * 0.01;
  if (d < 25) return 1.0 - d * 0.02;
  return 0.5;
}

double accuracy(int d, bool emitter) {
  if (d >= 80) return 0;
  if (emitter) {
    if (d > 50) return 0.5 - d * 0.005;
    if (d < 25) return 1.0 - d * 0.02;
    return 0.75 - d * 0.01;  // FUN_005591a0
  }
  if (d > 50) return 1.0 - d * 0.01;
  if (d < 26) return 1.0;
  return 1.5 - d * 0.02;
}

bool canUpgrade(const Player& p, const Catalog& cat, int bay, int level, int cityId) {
  int a = -1;
  const CatalogItem* it = level >= 0 && level < 6 ? upgradeItem(p, cat, bay, &a) : nullptr;
  if (!it || !(it->upgradeMask >> level & 1) || hasUpgrade(p, a, level)) return false;
  return cityId >= 1 && cityId <= 8 && (kUpgradeLevels[level].cityMask >> (cityId - 1) & 1);
}

int upgradePrice(const Player& p, const Catalog& cat, int bay, int level, bool foreign) {
  int a = -1;
  const CatalogItem* it = level >= 0 && level < 6 ? upgradeItem(p, cat, bay, &a) : nullptr;
  if (!it || !(it->upgradeMask >> level & 1)) return 0;
  const int pr = it->upgradeBase[level] * kUpgradeLevels[level].factor;  // FUN_00429ca0
  return foreign ? int(pr * 1.1) : pr;
}

int refillSurcharge(const Player& p, const Catalog& cat, int bay, int missing, bool foreign) {
  int sum = 0;
  for (int l = 0; l < 6; ++l) {
    int a = -1;
    if (!upgradeItem(p, cat, bay, &a) || !hasUpgrade(p, a, l)) continue;
    sum += upgradePrice(p, cat, bay, l, foreign) * missing;
  }
  return sum;
}

bool refillAllowed(const Player& p, const Catalog& cat, int bay, int cityId) {
  for (int l = 0; l < 6; ++l) {
    int a = -1;
    if (!upgradeItem(p, cat, bay, &a) || !hasUpgrade(p, a, l)) continue;
    if (!(cityId >= 1 && cityId <= 8 && (kUpgradeLevels[l].cityMask >> (cityId - 1) & 1))) return false;
  }
  return true;
}

bool applyUpgrade(Player& p, const Catalog& cat, int bay, int level) {
  int a = -1;
  const CatalogItem* it = level >= 0 && level < 6 ? upgradeItem(p, cat, bay, &a) : nullptr;
  if (!it || !(it->upgradeMask >> level & 1)) return false;
  cargo::sync(p);
  for (int c : cargo::cellsOf(p, a)) p.cargoUpgrades[size_t(c)] |= 1 << level;  // FUN_00429840
  return true;
}

Shot baseShot(int ammoType, bool u5, bool u2) {
  Shot s;
  const int vmax = u2 ? kProjectileSpeedUpgraded : kProjectileSpeed;
  switch (ammoType) {
    case 0: s = {true, u5 ? 45 : 30, u2 ? 40000 : 25000, vmax, "object\\weapon\\torpedo\\torpedo.ob"}; break;
    case 2: s = {true, u5 ? 20 : 10, u2 ? 40000 : 25000, vmax, "object\\weapon\\torpedo\\torpedo.ob"}; break;
    case 4: s = {true, u5 ? 130 : 100, u2 ? 50000 : 35000, vmax, "object\\weapon\\heavtorp\\heavy.ob"}; break;
    case 6: s = {true, u5 ? 40 : 25, u2 ? 25000 : 15000, vmax, "object\\weapon\\harpoon\\harpoon.ob"}; break;
    case 8: s.mine = 0; s.damage = u5 ? 45 : 30; break;
    case 10: s.mine = 1; s.damage = u5 ? 45 : 30; break;
    case 12: s.mine = 2; s.damage = u5 ? 60 : 45; break;
    case 14: s.net = true; s.damage = 30; s.range = 5000; s.maxSpeed = 2000; break;
    default: break;
  }
  return s;
}

bool fire(Player& p, const Catalog& cat, Shot* shot) {
  const int slot = p.activeWeapon;
  const CatalogItem* w = weaponAt(p, cat, slot);
  if (!w || !w->launcher) return false;  // other weapon devices have their own vtable +0xAC
  const int wb = weaponBay(p, slot);
  const int f = cargo::fill(p, cat, wb);
  if (f <= 0) return false;  // +0x15C == 0
  cargo::setFill(p, wb, f - 1);  // FUN_0042a670(1) on the built-in cartridge
  if (shot) {
    *shot = Shot{};
    // efficiency (vtable +0x10C) and accuracy (+0x26C) = 1: launchers take no damage yet. Upgrades of the loaded
    // cartridge (FUN_00555790 & co.): 5 -> damage, 2 -> range and max speed 9000, 1 -> +0x14C, 4 -> guided, 0 -> smart
    const bool u5 = hasUpgrade(p, wb, 5), u2 = hasUpgrade(p, wb, 2);
    *shot = baseShot(w->ammoType, u5, u2);
    // FUN_00555790 & co.: damage = ftol(e * D), range = ftol(a * R) with the launcher's own damage
    const int d = damagePercent(p, cat, wb);
    const double e = efficiency(d), acc = accuracy(d, false);
    shot->damage = int(e * shot->damage);
    shot->range = int(acc * shot->range);
    shot->manual = hasUpgrade(p, wb, 1);
    shot->smart = hasUpgrade(p, wb, 0);
    shot->stealth = (shot->projectile || shot->mine == 2) && u2;  // depth charge: FUN_005579e0 -> +0x148
    shot->guided = shot->projectile && hasUpgrade(p, wb, 4);
  }
  return true;
}

}  // namespace sarac::weapons
