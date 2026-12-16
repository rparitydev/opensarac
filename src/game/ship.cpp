#include "game/ship.h"

#include "core/catalog.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <sstream>

#include "core/textfile.h"
#include "core/vfs.h"

namespace sarac {
namespace {
// FUN_00417d70: GetCargoSpaceDef tables (11 ints per slot) in SARAC.EXE, read at runtime.
struct SlotTable { uint32_t va; int count; };
constexpr SlotTable kSlotTables[] = {{0x5a8988, 0x2a}, {0x5a8040, 0x36}, {0x5a90c0, 0x42}, {0x5a9c18, 0x42}};
constexpr int kHullSlot = 0x14;
constexpr int kFirstBaySlot = 30;  // slots 30.. = cargo bays (12/24/36 = FUN_004b46d0 for table sizes 42/54/66)
// FUN_0042f320: DAT_00642824 [7] + [8] + [9] (125 + 125 + 250 in the single player)
int buyWeightSum() { const auto& h = economy().high; return h[0] + h[1] + h[2]; }
}  // namespace

bool ShipSystems::load(const Vfs& vfs, int cargoType, int hitPointsFactor) {
  hpFactor_ = hitPointsFactor * 0.01;
  cargoType_ = cargoType;
  defs_.clear();
  slots_.clear();
  const SlotTable& t = kSlotTables[(cargoType >= 0 && cargoType < 4) ? cargoType : 1];
  for (int i = 0; i < t.count; ++i) {
    int32_t e[11];
    if (!vfs.readExe(t.va + uint32_t(i) * 0x2c, e, sizeof e)) return false;
    SlotDef d{e[1], e[2], e[3], e[4], e[5], e[10], e[0], {e[6], e[7], e[8], e[9]}};
    d.convert[size_t(cargoType_ >= 0 && cargoType_ < 4 ? cargoType_ : 1)] = i;  // own type: the slot itself
    slots_.push_back(d);
  }
  devices_.assign(slots_.size(), std::nullopt);
  armor_.assign(slots_.size(), std::nullopt);
  tanks_.assign(slots_.size(), std::nullopt);
  auto lines = loadTextLines(vfs, vfs.local("TRN\\DEVICES.TXT"));
  if (!lines) return false;
  defs_.reserve(lines->size());
  for (const std::string& l : *lines) {
    std::istringstream ss(l);
    DeviceDef d;
    int n[11];
    if (!(ss >> d.name >> d.shortName)) continue;
    bool ok = true;
    for (int& v : n) ok = ok && bool(ss >> v);
    if (!ok) continue;
    for (char& c : d.name)
      if (c == '@') c = ' ';
    d.durability = n[0];
    d.repairRate = n[1];
    // FUN_004305b0 stores n3..n9 at +0x40..+0x58; FUN_004309e0 maps zone -> field:
    // 0 -> +0x58 (n9), 1 -> +0x50 (n7), 2 -> +0x54 (n8), 3 -> +0x40 (n3), 4 -> +0x4C (n6), 5 -> +0x44 (n4), 6 -> +0x48 (n5)
    const int z[7] = {n[8], n[6], n[7], n[2], n[5], n[3], n[4]};
    for (int k = 0; k < 7; ++k) d.zoneWeight[k] = z[k];
    d.slot = n[9];
    d.essential = n[10] != 0;
    defs_.push_back(d);
  }
  for (size_t i = 0; i < defs_.size(); ++i)
    if (defs_[i].slot >= 0 && defs_[i].slot < int(devices_.size())) devices_[size_t(defs_[i].slot)] = Device{int(i), 0};
  return true;
}

ShipSystems::Device* ShipSystems::device(int slot) {
  return (slot >= 0 && slot < int(devices_.size()) && devices_[size_t(slot)]) ? &*devices_[size_t(slot)] : nullptr;
}
const ShipSystems::Device* ShipSystems::device(int slot) const {
  return (slot >= 0 && slot < int(devices_.size()) && devices_[size_t(slot)]) ? &*devices_[size_t(slot)] : nullptr;
}

int ShipSystems::damagePercent(int slot) const {
  const Device* d = device(slot);
  if (!d || def(*d).durability == 0) return 0;
  return d->damage * 100 / maxDamage(*d);
}

double ShipSystems::efficiency(int slot) const {  // FUN_00430020
  const Device* d = device(slot);
  if (!d || def(*d).durability == 0) return 1.0;
  const int pct = damagePercent(slot);
  if (pct <= 50) return 1.0;
  if (pct >= 100) return 0.0;
  return (100.0 - pct) * 0.02;
}

int ShipSystems::hullPercent() const { return damagePercent(kHullSlot); }

void ShipSystems::takeDamage(int amount, int zone, int type, std::vector<KlpRef>* extra) {
  if (zone == 0) {  // spread over all zones (FUN_00410f60 recursion)
    amount = (amount + 3) / 6;
    for (int z : {1, 2, 5, 6, 3}) takeDamage(amount, z, type, extra);
    zone = 4;
  }
  const double scaled = double(amount) * 10000.0;
  const int full = scaled <= 1073741823.5 ? int(scaled) : 0x3fffffff;
  // armor of the zone (FUN_00411430) absorbs FUN_0042c3f0(full, 1) and takes it as damage (FUN_0042c290)
  int remaining = full;
  if (const int as = armorSlotForZone(zone); as >= 0 && armor_[size_t(as)]) {
    Armor& a = *armor_[size_t(as)];
    const double k = a.upgraded() ? a.kUpgraded : a.k;  // +0xB8 / +0xB0
    const int absorbed = std::min(int((1.0 - k) * full), a.max + 1 - a.damage);
    const int before = a.damage;
    if (double(a.max) <= double(absorbed)) a.damage = a.max;
    else a.damage = std::min(a.max, a.damage + absorbed);
    if (before / 10000 != a.damage / 10000) a.changed = true;
    remaining = full - absorbed;
  }
  if (type != 0xe && type != 0xf) {
    // FUN_00410f60 first loop: the rest is shared by all KLP objects with durability (vtable +0x100: armor plates,
    // tanks, cargo devices, launchers); each takes share * zone factor (FUN_0042fed0: zones 0/1/4 0.1, 2 0.15,
    // 3 0.05, 5/6 0.075), capped at its maximum
    std::vector<KlpRef> klp;
    for (auto& a : armor_)
      if (a && a->max > 0) klp.push_back({&a->damage, a->max});
    for (auto& t : tanks_)
      if (t && t->maxDamage > 0) klp.push_back({&t->damage, t->maxDamage});
    if (extra) klp.insert(klp.end(), extra->begin(), extra->end());
    if (!klp.empty()) {
      const int share = remaining / int(klp.size());
      static const double kZone[7] = {0.1, 0.1, 0.15, 0.05, 0.1, 0.075, 0.075};
      const double f = zone >= 0 && zone <= 6 ? kZone[zone] : 1.0;
      for (KlpRef& k : klp) {
        if (*k.damage >= k.max) { *k.damage = k.max; continue; }
        const double dmg = double(share) * f;
        *k.damage = dmg < double(k.max) ? std::min(k.max, *k.damage + int(dmg)) : k.max;
      }
    }
  }
  for (size_t s = 0; s < devices_.size(); ++s) {
    if (!devices_[s]) continue;
    Device& d = *devices_[s];
    if (def(d).durability == 0) continue;                            // vtable +0x1B0(10000) == 0
    if ((type == 0xe || type == 0xf) && !def(d).essential) continue;  // vtable +0x104
    const int a = (slots_[s].flags & 0x40) ? remaining : full;
    const int max = maxDamage(d);
    if (d.damage >= max) { d.damage = max; continue; }
    double dmg = double(a);
    if (zone >= 0 && zone <= 6) dmg = def(d).zoneWeight[zone] * dmg * 0.01;  // FUN_004309e0
    const int before = d.damage;
    if (dmg < max) {
      d.damage += int(dmg);
      if (d.damage > max) d.damage = max;
    } else {
      d.damage = max;
    }
    if (before / 10000 != d.damage / 10000) d.changed = true;
  }
}

int ShipSystems::repairPrice(int slot, bool foreign) const {  // FUN_00430720 (armor: FUN_004291e0, layer 1)
  const Device* d = device(slot);
  if (const Tank* t = d ? nullptr : tank(slot); t && t->damage > 0 && t->maxDamage > 0) {  // KLP tank (FUN_00430720)
    const int units = t->damage / 10000 + (t->damage % 10000 != 0 ? 1 : 0);
    int p = buyWeightSum() * units * t->repairRate / 100;
    if (foreign) p = int(p * 1.1);
    return p;
  }
  if (!d) {
    const Armor* a = armor(slot);
    if (!a || a->max / 10000 == 0 || a->damage == 0) return 0;
    const int units = a->damage / 10000 + (a->damage % 10000 != 0 ? 1 : 0);
    int p = a->repairRate * buyWeightSum() * units / 100;  // rate(+0x58) * (kauf1+kauf2+kauf3) * ceil / 100
    if (foreign) p = int(p * 1.1);
    return p;
  }
  if (def(*d).durability == 0 || damagePercent(slot) == 0) return 0;
  const int units = d->damage / 10000 + (d->damage % 10000 != 0 ? 1 : 0);
  int p = buyWeightSum() * units * def(*d).repairRate / 100;
  if (foreign) p = int(p * 1.1);  // mode 2 (mode 1 = 0.9 is not used by the dry dock)
  return p;
}

int ShipSystems::totalRepairPrice(bool foreign, bool withArmor) const {  // FUN_00416620 (layers 0 and 1)
  int sum = 0;
  for (size_t s = 0; s < devices_.size(); ++s)
    if (withArmor || devices_[s]) sum += repairPrice(int(s), foreign);
  return sum;
}

int ShipSystems::slotForMask(int maskId) const {
  for (size_t s = 0; s < slots_.size(); ++s)
    if (slots_[s].maskId == maskId) return int(s);
  return -1;
}

bool ShipSystems::takeChanged(int slot) {
  if (slot >= 0 && slot < int(armor_.size()) && armor_[size_t(slot)] && armor_[size_t(slot)]->changed) {
    armor_[size_t(slot)]->changed = false;
    return true;
  }
  Device* d = device(slot);
  if (!d || !d->changed) return false;
  d->changed = false;
  return true;
}

void ShipSystems::repair(int slot) {
  if (Device* d = device(slot)) d->damage = 0;
  else if (slot >= 0 && slot < int(armor_.size()) && armor_[size_t(slot)]) armor_[size_t(slot)]->damage = 0;
  if (Tank* t = tank(slot)) t->damage = 0;
}

void ShipSystems::repairAll() {  // FUN_004165d0: both layers
  for (auto& d : devices_)
    if (d) d->damage = 0;
  for (auto& a : armor_)
    if (a) a->damage = 0;
  for (auto& t : tanks_)
    if (t) t->damage = 0;
}

void ShipSystems::repairTick(int ms) {
  for (auto& d : devices_)
    if (d) {
      const long long max = maxDamage(*d);
      if (max <= 0) continue;
      d->damage = std::max(0, d->damage - int(max * ms / 600000));
    }
  for (auto& a : armor_)
    if (a && a->max > 0) a->damage = std::max(0, a->damage - int((long long)a->max * ms / 600000));
}

// FUN_00430c70: +0x28 = 0, +0x24 = ftol(n1 (+0x5C) * factor) * 10000
int ShipSystems::maxDamage(const Device& d) const { return int(def(d).durability * hpFactor_) * 10000; }

void ShipSystems::setHitPointsFactor(int percent) {  // FUN_00416580(HitPointsFactor * 0.01): all level-0 devices
  hpFactor_ = percent * 0.01;
  for (auto& d : devices_)
    if (d) d->damage = 0;
}

ShipSystems::Armor ShipSystems::armorFromItem(const CatalogItem& it) {
  Armor a;
  a.type = it.keyword == "LIGHT_ARMOR" ? 0 : it.keyword == "MEDIUM_ARMOR" ? 1 : it.keyword == "HARD_ARMOR" ? 2 : -1;
  if (a.type < 0) return a;
  a.itemId = it.id;
  a.repairRate = it.numbers.size() > 0 ? it.numbers[0] : 0;
  a.max = (it.numbers.size() > 1 ? it.numbers[1] : 0) * 10000;  // FUN_0042f090 parameter 5 (+0xC0)
  a.maxUpgraded = (it.numbers.size() > 2 ? it.numbers[2] : 0) * 10000;  // +0xC4
  static const double kK[3][2] = {{0.75, 0.6}, {0.5, 0.35}, {0.25, 0.1}};
  static const int kBase[3] = {3, 5, 8};  // in_ECX[0x27] in the three Create functions
  a.k = kK[a.type][0];
  a.kUpgraded = kK[a.type][1];
  a.upgradeBase = kBase[a.type];
  static const double kSpeed[3] = {0.9825932, 0.9684465, 0.9531843};  // FUN_0042c100 param 17/18
  a.speedFactor = kSpeed[a.type];
  return a;
}

int ShipSystems::armorSlotForZone(int zone) {
  static const int kSlot[7] = {-1, 5, 6, 9, 10, 7, 8};
  return zone >= 0 && zone <= 6 ? kSlot[zone] : -1;
}
bool ShipSystems::isArmorSlot(int slot) const {
  return slot >= 0 && slot < int(slots_.size()) && (slots_[size_t(slot)].flags & 2);
}
const ShipSystems::Armor* ShipSystems::armor(int slot) const {
  return slot >= 0 && slot < int(armor_.size()) && armor_[size_t(slot)] ? &*armor_[size_t(slot)] : nullptr;
}
int ShipSystems::freeArmorSlot() const {
  for (int s = 0; s < int(slots_.size()); ++s)
    if (isArmorSlot(s) && !armor_[size_t(s)]) return s;
  return -1;
}
bool ShipSystems::installArmor(int slot, const Armor& a) {
  if (!isArmorSlot(slot) || armor_[size_t(slot)]) return false;
  armor_[size_t(slot)] = a;
  return true;
}
void ShipSystems::removeArmor(int slot) {
  if (slot >= 0 && slot < int(armor_.size())) armor_[size_t(slot)].reset();
}
int ShipSystems::armorPercent(int slot) const {
  const Armor* a = armor(slot);
  return a && a->max > 0 ? int((long long)a->damage * 100 / a->max) : 0;
}
std::string ShipSystems::armorIcon(int slot) const {
  const Armor* a = armor(slot);
  if (!a || slot < 5 || slot > 10 || a->type < 0 || a->type > 2) return "";
  return armorIcons[size_t(a->type)][size_t(slot - 5)];  // slots 5..10 = sides f k r l t b (FUN_00558150 order)
}

bool ShipSystems::canUpgrade(int slot, int level, int cityId) const {
  if (level < 0 || level > 5) return false;
  const Armor* a = armor(slot);  // layer-0 standard devices have no upgrades (vtable +0x74 = FUN_00407ae0 -> 0)
  if (!a || !(a->upgradeMask >> level & 1) || (a->upgrades >> level & 1)) return false;  // +0x68 (FUN_00407d30)
  return cityId >= 1 && cityId <= 8 && (kUpgradeLevels[level].cityMask >> (cityId - 1) & 1);  // FUN_00553220
}
int ShipSystems::upgradePrice(int slot, int level, bool foreign) const {
  const Armor* a = armor(slot);
  if (!a || level < 0 || level > 5 || !(a->upgradeMask >> level & 1)) return 0;  // +0x58
  const int base = level == 3 ? a->upgradeBase : 0;  // +0x90 + 4*level (armor sets only +0x9C)
  const int p = base * kUpgradeLevels[level].factor;
  return foreign ? int(p * 1.1) : p;  // mode 2 (FUN_004300b0), ftol truncates
}
bool ShipSystems::applyUpgrade(int slot, int level) {
  if (slot < 0 || slot >= int(armor_.size()) || !armor_[size_t(slot)] || level < 0 || level > 5) return false;
  Armor& a = *armor_[size_t(slot)];
  if (!(a.upgradeMask >> level & 1)) return false;
  a.upgrades |= 1 << level;  // FUN_00429840: state[level] = level
  if (level == 3) a.max = a.maxUpgraded;  // FUN_0042c450(3, 1): +0x24 = +0xC4 * 10000 (damage stays)
  a.damage = std::min(a.damage, a.max);
  a.changed = true;
  return true;
}

int ShipSystems::bayCount() const { return std::max(0, int(slots_.size()) - kFirstBaySlot); }
int ShipSystems::bayMask(int bay) const {
  const int s = kFirstBaySlot + bay;
  return bay >= 0 && s < int(slots_.size()) ? slots_[size_t(s)].maskId : 0;
}
int ShipSystems::bayNeighbour(int bay, bool nextColumn) const {
  const int s = kFirstBaySlot + bay;
  if (bay < 0 || s >= int(slots_.size())) return -1;
  const int n = nextColumn ? slots_[size_t(s)].nextX : slots_[size_t(s)].nextY;
  return n >= kFirstBaySlot && n < int(slots_.size()) ? n - kFirstBaySlot : -1;
}
int ShipSystems::bayCode(int bay) const {
  const int s = kFirstBaySlot + bay;
  return bay >= 0 && s < int(slots_.size()) ? slots_[size_t(s)].code : -1;
}
int ShipSystems::bayForCode(int code) const {
  if (code < kFirstBaySlot || code >= kFirstBaySlot + bayCount()) return -1;  // 0x1D < code < FUN_00417cf0 + 0x1E
  for (int b = 0; b < bayCount(); ++b)
    if (slots_[size_t(kFirstBaySlot + b)].code == code) return b;
  return -1;
}
int ShipSystems::convertSlot(int slot, int toType) const {
  if (slot < 0 || slot >= int(slots_.size()) || toType < 0 || toType > 3) return -1;
  return slots_[size_t(slot)].convert[size_t(toType)];
}
int ShipSystems::bayPrevNeighbour(int bay, bool prevColumn) const {
  const int s = kFirstBaySlot + bay;
  if (bay < 0 || s >= int(slots_.size())) return -1;
  const int n = prevColumn ? slots_[size_t(s)].prevX : slots_[size_t(s)].prevY;
  return n >= kFirstBaySlot && n < int(slots_.size()) ? n - kFirstBaySlot : -1;
}
int ShipSystems::bayFlags(int bay) const {
  const int s = kFirstBaySlot + bay;
  return bay >= 0 && s < int(slots_.size()) ? slots_[size_t(s)].flags : 0;
}
bool ShipSystems::bayIsCargo(int bay) const {
  const int s = kFirstBaySlot + bay;
  return bay >= 0 && s < int(slots_.size()) && (slots_[size_t(s)].flags & 1);
}
int ShipSystems::bayForMask(int maskId) const {
  for (int b = 0; b < bayCount(); ++b)
    if (maskId > 0 && bayMask(b) == maskId) return b;
  return -1;
}

std::vector<std::pair<int, int>> ShipSystems::damageState() const {
  std::vector<std::pair<int, int>> out;
  for (size_t s = 0; s < devices_.size(); ++s)
    if (devices_[s] && devices_[s]->damage) out.push_back({int(s), devices_[s]->damage});
  return out;
}

void ShipSystems::setDamage(int slot, int damage) {
  if (Device* d = device(slot)) d->damage = std::max(0, std::min(damage, maxDamage(*d)));
}

void ShipSystems::setArmorDamage(int slot, int damage) {
  if (slot >= 0 && slot < int(armor_.size()) && armor_[size_t(slot)])
    armor_[size_t(slot)]->damage = std::max(0, std::min(damage, armor_[size_t(slot)]->max));
}

ShipSystems::Tank ShipSystems::tankFromItem(const CatalogItem& it) {
  Tank t;
  const bool accel = it.keyword == "ACCELERATING_DUCTS", stealth = it.keyword == "STEALTH_DUCTS";
  t.kind = it.refill == Refill::Oxygen ? 0 : it.refill == Refill::Power ? 1 : accel || stealth ? 2 : -1;
  if (t.kind < 0) return t;
  t.itemId = it.id;
  t.max = t.fill = t.kind == 2 ? 0 : it.fillMax;
  if (t.kind == 2) t.speedFactor = accel ? 1.2 : 0.9;  // FUN_005585a0 / FUN_005586f0
  t.repairRate = it.numbers.size() > 0 ? it.numbers[0] : 0;
  t.maxDamage = (it.numbers.size() > 1 ? it.numbers[1] : 0) * 10000;
  std::string base = it.icon;
  if (base.size() > 2 && base.compare(base.size() - 2, 2, "_h") == 0) base.resize(base.size() - 2);
  t.icon = "OBJECT\\ICO\\" + base + "_a";
  return t;
}
bool ShipSystems::isTankSlot(int slot, int kind) const {
  return slot >= 0 && slot < int(slots_.size()) && (slots_[size_t(slot)].flags & (kind == 0 ? 8 : kind == 1 ? 4 : 0x100));
}
std::string ShipSystems::tankIcon(int slot) const {
  const Tank* t = tank(slot);
  if (!t) return {};
  if (t->kind == 2) return ductIcons[t->speedFactor > 1.0 ? 0 : 1];
  return t->icon;
}
const ShipSystems::Tank* ShipSystems::tank(int slot) const {
  return slot >= 0 && slot < int(tanks_.size()) && tanks_[size_t(slot)] ? &*tanks_[size_t(slot)] : nullptr;
}
ShipSystems::Tank* ShipSystems::tank(int slot) {
  return slot >= 0 && slot < int(tanks_.size()) && tanks_[size_t(slot)] ? &*tanks_[size_t(slot)] : nullptr;
}
int ShipSystems::freeTankSlot(int kind) const {
  for (int s = 0; s < int(slots_.size()); ++s)
    if (isTankSlot(s, kind) && !tanks_[size_t(s)]) return s;
  return -1;
}
bool ShipSystems::installTank(int slot, const Tank& t) {
  if (t.kind < 0 || !isTankSlot(slot, t.kind) || tanks_[size_t(slot)]) return false;
  tanks_[size_t(slot)] = t;
  return true;
}
void ShipSystems::removeTank(int slot) {
  if (slot >= 0 && slot < int(tanks_.size())) tanks_[size_t(slot)].reset();
}

bool ShipSystems::usePower(int units) {
  int total = 0;
  for (auto& t : tanks_)
    if (t && t->kind == 1) total += t->fill;
  if (units <= 0 || total < units) return false;
  for (auto& t : tanks_) {
    if (!t || t->kind != 1) continue;
    const int take = std::min(units, t->fill);
    t->fill -= take;
    units -= take;
    if (units == 0) break;
  }
  return true;
}

int ShipSystems::tankDamagePercent(int slot) const {
  const Tank* t = tank(slot);
  return t && t->maxDamage > 0 ? int((long long)t->damage * 100 / t->maxDamage) : 0;
}

int ShipSystems::leakTick() {
  int lost = 0;
  for (auto& t : tanks_) {
    if (!t || t->fill <= 0 || t->maxDamage <= 0) continue;  // +0xAC != 0
    const int d = int((long long)t->damage * 100 / t->maxDamage);
    double v = d;
    if (d > 80) v = double(d - 80) * v;
    v = v * 20.0 / 60000.0 * 0.01;  // DAT_005ac3b8 = 60000
    if (v > t->fill) v = t->fill;
    t->leak += v;
    while (t->leak >= 1.0) { t->leak -= 1.0; --t->fill; ++lost; }
  }
  return lost;
}

}  // namespace sarac
