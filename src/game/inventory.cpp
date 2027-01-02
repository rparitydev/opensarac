#include "game/inventory.h"

#include <algorithm>
#include <cstdio>
#include <map>
#include <set>
#include <sstream>

#include "game/cargo.h"

namespace sarac::inv {

Items itemsOf(const Player& p) {
  Items out;
  for (int b = 0; b < int(p.cargo.size()); ++b) {
    if (cargo::anchorOf(p, b) != b) continue;
    auto at = [&](const std::vector<int>& v, int def) { return b < int(v.size()) ? v[size_t(b)] : def; };
    out.push_back({b, p.cargo[size_t(b)], at(p.cargoState, 0), at(p.cargoFill, -1), at(p.cargoAmmo, -1),
                   at(p.cargoDamage, 0), at(p.cargoUpgrades, 0), at(p.cargoPacked, 0)});
  }
  return out;
}

bool apply(Player& p, const Catalog& cat, const Items& items) {
  Player t = p;
  std::fill(t.cargo.begin(), t.cargo.end(), -1);
  t.cargoAnchor.assign(t.cargo.size(), -1);
  cargo::sync(t);
  std::fill(t.cargoState.begin(), t.cargoState.end(), 0);
  std::fill(t.cargoFill.begin(), t.cargoFill.end(), -1);
  std::fill(t.cargoAmmo.begin(), t.cargoAmmo.end(), -1);
  std::fill(t.cargoDamage.begin(), t.cargoDamage.end(), 0);
  std::fill(t.cargoUpgrades.begin(), t.cargoUpgrades.end(), 0);
  std::fill(t.cargoPacked.begin(), t.cargoPacked.end(), 0);
  for (const Item& e : items) {
    const CatalogItem* it = cat.find(e.id);
    if (!it || it->noData || e.state < 0 || e.state > 2 || e.bay < 0 || e.bay >= int(t.cargo.size())) return false;
    if (e.state == 1 && it->w == it->h) return false;  // rotated only if w != h (FUN_0042aa40)
    if (e.state == 2 && (!cargo::installsInBays(*it) || !(t.ship.bayFlags(e.bay) & 0x10))) return false;
    if (e.ammo >= 0 && !cat.find(e.ammo)) return false;
    // a beacon carries the points of its player in the damage field (+0xA8), any size; a cargo device with
    // durability takes up to numbers[1] * 10000 (FUN_00410f60 via World::damageShip / applyDamage)
    const int maxDamage = it->numbers.size() > 1 && !it->artifactLifeMs ? std::max(10000, it->numbers[1] * 10000) : 10000;
    if (e.damage < 0 || (e.damage > maxDamage && !cargo::isBeacon(*it)) || e.fill < -1) return false;
    const std::vector<int> cells = cargo::footprint(t, e.bay, cargo::shapeOf(*it, e.state));
    if (cells.empty()) return false;
    for (int c : cells)
      if (t.cargo[size_t(c)] >= 0) return false;
    for (int c : cells) {
      const size_t k = size_t(c);
      t.cargo[k] = e.id;
      t.cargoAnchor[k] = e.bay;
      t.cargoState[k] = e.state;
      t.cargoFill[k] = e.fill;
      t.cargoAmmo[k] = e.ammo;
      t.cargoDamage[k] = e.damage;
      t.cargoUpgrades[k] = e.upgrades;
      t.cargoPacked[k] = e.packed;
    }
  }
  p = std::move(t);
  return true;
}

std::string toText(const Items& items) {
  std::string s;
  char b[128];
  for (const Item& e : items) {
    std::snprintf(b, sizeof b, "%d:%d:%d:%d:%d:%d:%d:%d;", e.bay, e.id, e.state, e.fill, e.ammo, e.damage, e.upgrades,
                  e.packed);
    s += b;
  }
  return s;
}

bool fromText(const std::string& s, Items& out) {
  out.clear();
  std::stringstream ss(s);
  std::string rec;
  while (std::getline(ss, rec, ';')) {
    if (rec.find_first_not_of(' ') == std::string::npos) continue;
    Item e;
    char tail = 0;
    if (std::sscanf(rec.c_str(), "%d:%d:%d:%d:%d:%d:%d:%d%c", &e.bay, &e.id, &e.state, &e.fill, &e.ammo, &e.damage,
                    &e.upgrades, &e.packed, &tail) != 8)
      return false;
    out.push_back(e);
  }
  return true;
}

Ship shipOf(const Player& p) {
  Ship out;
  const ShipSystems& sh = p.ship;
  for (const auto& [slot, dmg] : sh.damageState())
    if (dmg > 0) out.push_back({0, slot, -1, dmg, 0, 0});
  for (int slot = 0; slot < int(sh.slots().size()); ++slot)
    if (const ShipSystems::Armor* a = sh.armor(slot)) out.push_back({1, slot, a->itemId, a->damage, 0, a->upgrades});
  for (int slot = 0; slot < int(sh.slots().size()); ++slot)
    if (const ShipSystems::Tank* t = sh.tank(slot)) out.push_back({2, slot, t->itemId, t->damage, t->fill, 0});
  return out;
}

bool applyShip(Player& p, const Catalog& cat, const Ship& ship) {
  ShipSystems sh = p.ship;
  for (int slot = 0; slot < int(sh.slots().size()); ++slot) {
    if (sh.armor(slot)) sh.removeArmor(slot);
    if (sh.tank(slot)) sh.removeTank(slot);
    if (sh.device(slot)) sh.setDamage(slot, 0);
  }
  for (const ShipPart& e : ship) {
    if (e.slot < 0 || e.slot >= int(sh.slots().size()) || e.damage < 0) return false;
    if (e.kind == 0) {
      const ShipSystems::Device* d = sh.device(e.slot);
      if (!d || e.damage > sh.maxDamage(*d)) return false;
      sh.setDamage(e.slot, e.damage);
      continue;
    }
    const CatalogItem* it = cat.find(e.id);
    if (!it || e.kind < 1 || e.kind > 2) return false;
    if (e.kind == 1) {
      ShipSystems::Armor a = ShipSystems::armorFromItem(*it);
      if (a.type < 0 || e.upgrades < 0 || e.upgrades > 0x3F || !sh.installArmor(e.slot, a)) return false;
      for (int l = 0; l < 6; ++l)
        if (e.upgrades >> l & 1 && !sh.applyUpgrade(e.slot, l)) return false;
      const ShipSystems::Armor* ia = sh.armor(e.slot);
      if (!ia || e.damage > ia->max) return false;
      sh.setArmorDamage(e.slot, e.damage);
    } else {
      ShipSystems::Tank t = ShipSystems::tankFromItem(*it);
      if (t.kind < 0 || e.fill < 0 || e.fill > t.max || e.damage > t.maxDamage) return false;
      t.fill = e.fill;
      t.damage = e.damage;
      if (!sh.installTank(e.slot, t)) return false;
    }
  }
  p.ship = std::move(sh);
  return true;
}

std::string shipText(const Ship& ship) {
  std::string s;
  char b[96];
  for (const ShipPart& e : ship) {
    std::snprintf(b, sizeof b, "%d:%d:%d:%d:%d:%d;", e.kind, e.slot, e.id, e.damage, e.fill, e.upgrades);
    s += b;
  }
  return s;
}

bool shipFromText(const std::string& s, Ship& out) {
  out.clear();
  std::stringstream ss(s);
  std::string rec;
  while (std::getline(ss, rec, ';')) {
    if (rec.find_first_not_of(' ') == std::string::npos) continue;
    ShipPart e;
    char tail = 0;
    if (std::sscanf(rec.c_str(), "%d:%d:%d:%d:%d:%d%c", &e.kind, &e.slot, &e.id, &e.damage, &e.fill, &e.upgrades, &tail) != 6)
      return false;
    out.push_back(e);
  }
  return true;
}

namespace {
using A = CatalogItem::Artifact;
const CatalogItem* artifactOf(const Catalog& cat, const Item& e) {
  const CatalogItem* it = cat.find(e.id);
  return it && it->artifact != A::None ? it : nullptr;
}
int usedOf(const Item& e) { return std::max(0, e.fill); }  // World::updateArtifacts: max(0, used)
bool alive(const CatalogItem& it, const Item& e) { return it.artifactLifeMs <= 0 || usedOf(e) <= it.artifactLifeMs; }
}  // namespace

bool quietPossible(const Items& items, const Catalog& cat, int msSinceShot) {
  bool sonar = false, damper = false;
  for (const Item& e : items) {
    if (e.state != 2) continue;  // installed state only
    const CatalogItem* it = artifactOf(cat, e);
    if (!it || !alive(*it, e)) continue;
    sonar = sonar || it->artifact == A::Sonar;
    damper = damper || it->artifact == A::Damper;
  }
  return sonar && !damper && msSinceShot >= 60000;
}

bool artifactInstalled(const Items& items, const Catalog& cat, CatalogItem::Artifact kind) {
  for (const Item& e : items) {
    if (e.state != 2) continue;  // installed state only
    const CatalogItem* it = artifactOf(cat, e);
    if (it && it->artifact == kind && alive(*it, e)) return true;
  }
  return false;
}

bool launcherInstalled(const Items& items, const Catalog& cat, int ammoType, int upgradeLevel) {
  for (const Item& e : items) {
    if (e.state != 2) continue;
    const CatalogItem* it = cat.find(e.id);
    if (it && it->launcher && it->ammoType == ammoType && (upgradeLevel < 0 || (e.upgrades >> upgradeLevel & 1))) return true;
  }
  return false;
}

int launcherAmmoFor(WeaponType netType) {
  switch (netType) {
    case WeaponType::ShockTorpedo: return 2;  // FUN_00555ee0 -> FUN_00524470 / FUN_005251f0(.., 0x13, ..)
    case WeaponType::HeavyTorpedo: return 4;  // FUN_00556670 heavy.ob
    case WeaponType::Harpoon: return 6;       // FUN_00556c00 harpoon.ob
    case WeaponType::NetPackage:
    case WeaponType::Net: return 14;  // FUN_00557eb0 package, then the net
    default: return -1;
  }
}

bool artifactPossible(const Items& items, const Catalog& cat, CatalogItem::Artifact kind, int msSinceShot) {
  if (kind == A::Damper) return artifactInstalled(items, cat, A::Damper);
  if (kind == A::Sonar) return quietPossible(items, cat, msSinceShot);
  if (!artifactInstalled(items, cat, kind) || artifactInstalled(items, cat, A::Damper)) return false;
  return kind != A::Sight || msSinceShot >= 60000;
}

bool useSonarArtifacts(Items& items, const Catalog& cat, int ms) {
  bool gone = false;
  for (auto i = items.begin(); i != items.end();) {
    const CatalogItem* it = i->state == 2 ? artifactOf(cat, *i) : nullptr;
    if (it && it->artifact == A::Sonar) {
      i->fill = usedOf(*i) + ms;
      if (!alive(*it, *i)) {
        i = items.erase(i);
        gone = true;
        continue;
      }
    }
    ++i;
  }
  return gone;
}

bool useArtifacts(Items& items, const Catalog& cat, int ms, int graceMs) {
  bool gone = false;
  for (auto i = items.begin(); i != items.end();) {
    const CatalogItem* it = i->state == 2 ? artifactOf(cat, *i) : nullptr;
    if (it) {
      i->fill = usedOf(*i) + ms;
      if (it->artifactLifeMs > 0 && usedOf(*i) > it->artifactLifeMs + graceMs) {
        i = items.erase(i);
        gone = true;
        continue;
      }
    }
    ++i;
  }
  return gone;
}

bool mergeArtifacts(const Items& known, const std::vector<int>& pickedIds, Items& incoming, const Catalog& cat,
                    bool* fixed, int slackMs) {
  if (fixed) *fixed = false;
  // per kind: the used times the server knows, highest first; picked-up ones are new (used 0)
  std::map<int, std::vector<int>> pool;
  for (const Item& e : known)
    if (artifactOf(cat, e)) pool[e.id].push_back(usedOf(e));
  for (int id : pickedIds)
    if (const CatalogItem* it = cat.find(id); it && it->artifact != A::None) pool[id].push_back(0);
  for (auto& [id, v] : pool) std::sort(v.begin(), v.end(), std::greater<>());
  // an item that stays in its bay keeps its own time; the others take the highest remaining ones
  std::map<int, std::vector<Item*>> moved;
  for (Item& e : incoming) {
    if (!artifactOf(cat, e)) continue;
    auto& v = pool[e.id];
    const auto same = std::find_if(known.begin(), known.end(), [&](const Item& k) { return k.bay == e.bay && k.id == e.id; });
    if (same != known.end()) {
      const auto at = std::find(v.begin(), v.end(), usedOf(*same));
      if (at != v.end()) {
        if (usedOf(e) < *at) {
          if (fixed && *at - usedOf(e) > slackMs) *fixed = true;
          e.fill = *at;
        }
        v.erase(at);
        continue;
      }
    }
    moved[e.id].push_back(&e);
  }
  for (auto& [id, list] : moved) {
    auto& v = pool[id];
    if (list.size() > v.size()) return false;  // more than known + picked up
    for (size_t k = 0; k < list.size(); ++k)
      if (usedOf(*list[k]) < v[k]) {
        if (fixed && v[k] - usedOf(*list[k]) > slackMs) *fixed = true;
        list[k]->fill = v[k];
      }
  }
  return true;
}

namespace {
struct Tally {
  std::map<int, long long> count, fill;
  std::map<std::pair<int, int>, int> bits;  // (id, bit) -> objects with that upgrade bit
};
int contents(int fill, int max) { return fill < 0 ? max : std::min(fill, max); }
void addBits(Tally& t, int id, int upgrades) {
  for (int k = 0; k < 16; ++k)
    if (upgrades >> k & 1) ++t.bits[{id, k}];
}
void tallyItem(Tally& t, const Catalog& cat, const Item& e) {
  const CatalogItem* it = cat.find(e.id);
  if (!it || it->artifact != CatalogItem::Artifact::None) return;
  ++t.count[e.id];
  int unit = e.id;
  if (it->launcher) {
    const int c = e.ammo >= 0 ? e.ammo : it->cartridgeId;
    if (c >= 0) {
      unit = c;
      ++t.count[c];
      t.fill[c] += contents(e.fill, it->fillMax);
    }
  } else if (it->refill == Refill::Goods || it->refill == Refill::Cartridge) {
    t.fill[e.id] += contents(e.fill, it->fillMax);
  }
  addBits(t, unit, e.upgrades);
}
Tally tally(const Catalog& cat, const Items& items, const Ship& ship) {
  Tally t;
  for (const Item& e : items) tallyItem(t, cat, e);
  for (const ShipPart& s : ship)
    if (s.kind != 0 && s.id >= 0) {
      ++t.count[s.id];
      addBits(t, s.id, s.upgrades);
    }
  return t;
}
}  // namespace

bool conserved(const Catalog& cat, const Items& known, const Ship& knownShip, const Items& granted,
               const Items& incoming, const Ship& incomingShip, int* why) {
  Tally have = tally(cat, known, knownShip);
  for (const Item& g : granted) tallyItem(have, cat, g);
  const Tally now = tally(cat, incoming, incomingShip);
  auto over = [&](const auto& n, const auto& h, auto idOf) {
    for (const auto& [k, v] : n) {
      const auto f = h.find(k);
      if (v > (f == h.end() ? 0 : f->second)) {
        if (why) *why = idOf(k);
        return true;
      }
    }
    return false;
  };
  auto plain = [](int k) { return k; };
  auto first = [](const std::pair<int, int>& k) { return k.first; };
  return !over(now.count, have.count, plain) && !over(now.fill, have.fill, plain) && !over(now.bits, have.bits, first);
}

bool beaconsKept(const Catalog& cat, const Items& known, const Items& granted, const Items& incoming) {
  std::multiset<std::pair<int, int>> pool;
  auto beacon = [&](const Item& e) {
    const CatalogItem* it = cat.find(e.id);
    return it && cargo::isBeacon(*it);
  };
  for (const Items* l : {&known, &granted})
    for (const Item& e : *l)
      if (beacon(e)) pool.insert({e.damage, e.packed});
  for (const Item& e : incoming) {
    if (!beacon(e)) continue;
    const auto f = pool.find({e.damage, e.packed});
    if (f == pool.end()) return false;
    pool.erase(f);
  }
  return true;
}

void applyDamage(Player& p, const Catalog& cat, int amount, int zone, DamageKind kind, int klpPad) {
  std::vector<ShipSystems::KlpRef> extra;
  std::vector<int> pad(size_t(std::max(klpPad, 0)), 0);
  for (int& d : pad) extra.push_back({&d, 0x3fffffff});
  cargo::sync(p);
  for (int b = 0; b < int(p.cargo.size()); ++b) {
    if (cargo::anchorOf(p, b) != b) continue;
    const CatalogItem* it = cat.find(p.cargo[size_t(b)]);
    const int max = it && it->numbers.size() > 1 && !it->artifactLifeMs ? it->numbers[1] * 10000 : 0;
    if (max > 0) extra.push_back({&p.cargoDamage[size_t(b)], max});
  }
  p.ship.takeDamage(amount, zone, kind, &extra);
  for (int b = 0; b < int(p.cargo.size()); ++b)  // multi-cell items: copy the anchor value to all cells
    if (const int a = cargo::anchorOf(p, b); a >= 0 && a != b) p.cargoDamage[size_t(b)] = p.cargoDamage[size_t(a)];
}

bool damageKept(const Catalog& cat, const Items& known, const Ship& knownShip, const Items& granted,
                const Items& incoming, const Ship& incomingShip, int* why) {
  using Lists = std::map<int, std::vector<int>>;
  auto add = [&](Lists& l, const Items& items, const Ship& ship) {
    for (const Item& e : items)
      if (const CatalogItem* it = cat.find(e.id); it && it->artifact == CatalogItem::Artifact::None)
        l[e.id].push_back(e.damage);
    for (const ShipPart& p : ship)
      if (p.kind != 0 && p.id >= 0) l[p.id].push_back(p.damage);
  };
  Lists was, now;
  add(was, known, knownShip);
  add(was, granted, {});
  add(now, incoming, incomingShip);
  for (auto& [id, d] : now) {
    std::vector<int>& w = was[id];
    std::sort(d.begin(), d.end());
    std::sort(w.begin(), w.end());
    // the lowest reported damages against the lowest known ones (more objects than known: conserved refuses)
    for (size_t i = 0; i < d.size() && i < w.size(); ++i)
      if (d[i] < w[i]) {
        if (why) *why = id;
        return false;
      }
  }
  return true;
}

}  // namespace sarac::inv
