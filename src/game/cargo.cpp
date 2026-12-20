#include "game/cargo.h"
#include "game/weapons.h"

#include <algorithm>
#include <cstring>

namespace sarac::cargo {

Shape shapeOf(const CatalogItem& it, int state) {
  return state == 1 ? Shape{it.h, it.w} : Shape{it.w, it.h};  // FUN_0042aa40: state 1 = (h, w), state 2 = (w, h)
}
bool installsInBays(const CatalogItem& it) { return (it.installMask & 0x10) != 0; }

void sync(Player& p) {
  p.cargoAnchor.resize(p.cargo.size(), -1);
  p.cargoState.resize(p.cargo.size(), 0);
  p.cargoFill.resize(p.cargo.size(), -1);
  p.cargoAmmo.resize(p.cargo.size(), -1);
  p.cargoPacked.resize(p.cargo.size(), 0);
  p.cargoUpgrades.resize(p.cargo.size(), 0);
  p.cargoDamage.resize(p.cargo.size(), 0);
}

int anchorOf(const Player& p, int bay) {
  if (bay < 0 || bay >= int(p.cargo.size()) || p.cargo[size_t(bay)] < 0) return -1;
  const int a = bay < int(p.cargoAnchor.size()) ? p.cargoAnchor[size_t(bay)] : -1;
  // a bay written without layout (harvest, old saves) is a 1x1 item of its own
  return a >= 0 && a < int(p.cargo.size()) && p.cargo[size_t(a)] == p.cargo[size_t(bay)] ? a : bay;
}

std::vector<int> cellsOf(const Player& p, int bay) {
  std::vector<int> out;
  const int a = anchorOf(p, bay);
  if (a < 0) return out;
  for (int b = 0; b < int(p.cargo.size()); ++b)
    if (anchorOf(p, b) == a) out.push_back(b);
  return out;
}

std::vector<int> footprint(const Player& p, int anchor, Shape s) {
  std::vector<int> out;
  int col = anchor;
  for (int x = 0; x < s.w; ++x) {  // FUN_0040f2f0: width along [3], height along [4]
    if (col < 0) return {};
    int cell = col;
    for (int y = 0; y < s.h; ++y) {
      if (cell < 0 || cell >= int(p.cargo.size()) || !p.ship.bayIsCargo(cell)) return {};
      out.push_back(cell);
      cell = p.ship.bayNeighbour(cell, false);
    }
    col = p.ship.bayNeighbour(col, true);
  }
  return out;
}

bool fits(const Player& p, int anchor, Shape s, int ignoreAnchor) {
  const std::vector<int> cells = footprint(p, anchor, s);
  if (cells.empty()) return false;
  for (int c : cells)  // FUN_0040fcf0: cell free (or part of the item being moved)
    if (p.cargo[size_t(c)] >= 0 && (ignoreAnchor < 0 || anchorOf(p, c) != ignoreAnchor)) return false;
  return true;
}

namespace {
void put(Player& p, int itemId, int anchor, Shape s, int state) {
  for (int c : footprint(p, anchor, s)) {
    p.cargo[size_t(c)] = itemId;
    p.cargoAnchor[size_t(c)] = anchor;
    p.cargoState[size_t(c)] = state;
    p.cargoFill[size_t(c)] = -1;  // bought/harvested items are full (FUN_004116c0: cartridges 12 = full)
    p.cargoAmmo[size_t(c)] = -1;  // launchers: built-in "+C" cartridge
    p.cargoPacked[size_t(c)] = 0;
    p.cargoUpgrades[size_t(c)] = 0;
    p.cargoDamage[size_t(c)] = 0;
  }
}
// FUN_00416380: the field moved by the grab offset - code - rows * dx + dy (cargo fields; others only with 0/0)
int translate(const Player& p, int cell, int dx, int dy) {
  if (cell < 0) return -1;
  if (!p.ship.bayIsCargo(cell)) return dx == 0 && dy == 0 ? cell : -1;
  if (dx == 0 && dy == 0) return cell;
  return p.ship.bayForCode(p.ship.bayCode(cell) - p.ship.rowsPerColumn() * dx + dy);
}
// FUN_0040f5a0 (CARGO_SPACE::FindFreeSpace): anchors whose footprint covers `start`. Part 1: w - dx columns back
// along [2] from start; in each h - dy rows back along [5] (the column cell first), then dy rows on along [4].
// Part 2 (dx > 0): dx columns on along [3] from [3](start), rows as in part 1. Every candidate is moved by the grab
// offset (FUN_00416380) and tested (FUN_0040f2f0). mask != 0: the anchor must carry it (installed state).
// reserved: the selected field (FUN_0040fcf0 with p5 = 0 treats it as taken)
int findFreeSpace(const Player& p, int start, Shape s, int ignoreAnchor, int mask, int dx = 0, int dy = 0,
                  int reserved = -1) {
  auto test = [&](int cand) {
    const int a = translate(p, cand, dx, dy);
    if (a < 0 || (mask != 0 && !(p.ship.bayFlags(a) & mask)) || !fits(p, a, s, ignoreAnchor)) return -1;
    if (reserved >= 0)
      for (int c : footprint(p, a, s))
        if (c == reserved) return -1;
    return a;
  };
  auto column = [&](int col) {
    int c = col;
    for (int y = 0; y < s.h - dy && c >= 0; ++y) {
      if (const int a = test(c); a >= 0) return a;
      c = p.ship.bayPrevNeighbour(c, false);
    }
    c = p.ship.bayNeighbour(col, false);
    for (int y = 0; y < dy && c >= 0; ++y) {
      if (const int a = test(c); a >= 0) return a;
      c = p.ship.bayNeighbour(c, false);
    }
    return -1;
  };
  int col = start;
  for (int x = 0; x < s.w - dx && col >= 0; ++x) {
    if (const int a = column(col); a >= 0) return a;
    col = p.ship.bayPrevNeighbour(col, true);
  }
  col = start >= 0 ? p.ship.bayNeighbour(start, true) : -1;
  for (int x = 0; x < dx && col >= 0; ++x) {
    if (const int a = column(col); a >= 0) return a;
    col = p.ship.bayNeighbour(col, true);
  }
  return -1;
}
int search(const Player& p, Shape s, int ignoreAnchor, int mask = 0) {
  // FUN_0040e760 / FUN_0040ecd0: FindFreeSpace around every slot in slot order
  for (int b = 0; b < int(p.cargo.size()); ++b)
    if (const int a = findFreeSpace(p, b, s, ignoreAnchor, mask); a >= 0) return a;
  return -1;
}
}  // namespace

int placeAround(Player& p, const CatalogItem& it, int field, int state) {
  sync(p);
  if (field < 0 || field >= int(p.cargo.size())) return -1;
  if (state == 1 && it.w == it.h) state = 0;
  if (state == 2 && !installsInBays(it)) state = 0;
  const Shape s = shapeOf(it, state);
  const int b = findFreeSpace(p, field, s, -1, state == 2 ? it.installMask : 0);
  if (b >= 0) put(p, it.id, b, s, state);
  return b;
}

// FUN_0040fa70: placement at `field` only; the exact anchor (field moved by the grab offset) in the current state,
// then the states of the same shape; FindFreeSpace around the field in the current state (with the grab offset),
// then the same-shape states and all other states (offset 0/0). {anchor, state} or {-1, -1}.
static std::pair<int, int> placeAtField(const Player& p, const CatalogItem& it, int field, int state, int dx, int dy,
                                 int ignoreAnchor, int reserved) {
  std::vector<int> states = {0};
  if (it.w != it.h) states.push_back(1);
  if (installsInBays(it)) states.push_back(2);
  if (std::find(states.begin(), states.end(), state) == states.end()) state = 0;
  auto maskOf = [&](int st) { return st == 2 ? it.installMask : 0; };
  auto exact = [&](int b, int st) {
    if (b < 0 || (maskOf(st) != 0 && !(p.ship.bayFlags(b) & maskOf(st))) || !fits(p, b, shapeOf(it, st), ignoreAnchor))
      return false;
    if (reserved >= 0)
      for (int c : footprint(p, b, shapeOf(it, st)))
        if (c == reserved) return false;
    return true;
  };
  const Shape cur = shapeOf(it, state);
  auto sameShape = [&](int st) { const Shape s = shapeOf(it, st); return s.w == cur.w && s.h == cur.h; };
  const int at = translate(p, field, dx, dy);  // FUN_00416380
  if (exact(at, state)) return {at, state};
  for (int st : states)
    if (st != state && sameShape(st) && exact(at, st)) return {at, st};
  if (int b = findFreeSpace(p, field, cur, ignoreAnchor, maskOf(state), dx, dy, reserved); b >= 0) return {b, state};
  for (int st : states)
    if (st != state && sameShape(st))
      if (int b = findFreeSpace(p, field, shapeOf(it, st), ignoreAnchor, maskOf(st), 0, 0, reserved); b >= 0)
        return {b, st};
  for (int st : states)
    if (st != state)
      if (int b = findFreeSpace(p, field, shapeOf(it, st), ignoreAnchor, maskOf(st), 0, 0, reserved); b >= 0)
        return {b, st};
  return {-1, -1};
}

// initial state (FUN_0042abc0 param 16 "device state index", passed through by the FUN_004116c0 constructors):
// launchers 2 = installed (weapon bay), sonic resonator 1, burst emitter 1 (state missing for 1x1 -> 0), tower,
// control boxes, refinery units and artifacts 0 -> into the cargo bays; they are installed by dragging (A79)
// (anti-artefact weapon FUN_00559e30 param 12 = 1)
int initialState(const CatalogItem& it) {
  if (it.refill == Refill::Launcher) return installsInBays(it) ? 2 : 0;
  return (it.keyword == "SONIC_RESONATOR" || it.keyword == "ANTI_ARTIFACT_WEAPON") && it.w != it.h ? 1 : 0;
}

bool place(Player& p, const CatalogItem& it, int preferred, int state, int* anchor) {
  sync(p);
  std::vector<int> states = {0};
  if (it.w != it.h) states.push_back(1);
  if (installsInBays(it)) states.push_back(2);
  if (state < 0) state = initialState(it);
  if (std::find(states.begin(), states.end(), state) == states.end()) state = 0;
  auto maskOf = [&](int st) { return st == 2 ? it.installMask : 0; };
  auto done = [&](int b, int st) {
    put(p, it.id, b, shapeOf(it, st), st);
    if (anchor) *anchor = b;
    return true;
  };
  if (preferred >= 0) {  // the selected field (buy: p5 = 1, the field itself is not reserved)
    const auto [b, st] = placeAtField(p, it, preferred, state, 0, 0, -1, -1);
    return b >= 0 && done(b, st);  // no search elsewhere: text 230 "Du mußt Platz für diesen Gegenstand schaffen"
  }
  // no field: FUN_0040e760 (put a device back): every slot in the current state, then the states in order
  // (FUN_0042f340 / FUN_0042f3d0) - the ship yard (FUN_00418020 -> FUN_0040e760); caught objects use placeCaught
  if (int b = search(p, shapeOf(it, state), -1, maskOf(state)); b >= 0) return done(b, state);
  for (int st : states)
    if (st != state)
      if (int b = search(p, shapeOf(it, st), -1, maskOf(st)); b >= 0) return done(b, st);
  return false;
}

void remove(Player& p, int bay) {
  sync(p);
  for (int c : cellsOf(p, bay)) {
    p.cargo[size_t(c)] = -1;
    p.cargoAnchor[size_t(c)] = -1;
    p.cargoState[size_t(c)] = 0;
    p.cargoFill[size_t(c)] = -1;
    p.cargoAmmo[size_t(c)] = -1;
    p.cargoPacked[size_t(c)] = 0;
    p.cargoUpgrades[size_t(c)] = 0;
    p.cargoDamage[size_t(c)] = 0;
  }
}

int rotate(Player& p, const Catalog& cat, int bay) {
  sync(p);
  const int a = anchorOf(p, bay);
  const CatalogItem* it = a >= 0 ? cat.find(p.cargo[size_t(a)]) : nullptr;
  // vtable +0x150 = FUN_0042f940: rotatable if some state has the swapped shape of the current one. Installed (state
  // 2) devices of FUN_0042aa40 / FUN_0042a080 have the shape 1 x 1 (never); the bay-installed ones of FUN_0042abc0
  // (mask 0x10: launchers, tower, ...) keep w x h, so FUN_0042f9e0(2) picks state 1 (h x w, in the cargo): rotating
  // an installed launcher takes it out of its installed state (FUN_0040ecd0 places it like any rotation)
  if (!it || it->w == it->h) return -1;
  const int cur = p.cargoState[size_t(a)];
  if (cur == 2 && !installsInBays(*it)) return -1;
  const int st = cur == 1 ? 0 : 1;
  const Shape s = shapeOf(*it, st);
  // FUN_0040ecd0: search from the item's own bays first, then everywhere (the item's bays count as free)
  int target = -1;
  for (int c : cellsOf(p, a))  // FUN_0040f5a0 around each of its own bays
    if (const int b = findFreeSpace(p, c, s, a, 0); b >= 0) { target = b; break; }
  if (target < 0) target = search(p, s, a);
  if (target < 0) return -1;
  const int id = p.cargo[size_t(a)], f = p.cargoFill[size_t(a)], am = p.cargoAmmo[size_t(a)],
            pk = p.cargoPacked[size_t(a)], up = p.cargoUpgrades[size_t(a)], dm = p.cargoDamage[size_t(a)];
  remove(p, a);
  put(p, id, target, s, st);
  setFill(p, target, f);
  for (int c : cellsOf(p, target)) {
    p.cargoAmmo[size_t(c)] = am;
    p.cargoPacked[size_t(c)] = pk;
    p.cargoUpgrades[size_t(c)] = up;
    p.cargoDamage[size_t(c)] = dm;
  }
  return target;
}

std::string iconOf(const Player& p, const Catalog& cat, int bay) {
  const int b = anchorOf(p, bay);
  const CatalogItem* it = b >= 0 ? cat.find(p.cargo[size_t(b)]) : nullptr;
  if (!it) return "";
  const int st = b < int(p.cargoState.size()) ? p.cargoState[size_t(b)] : 0;
  std::string icon = st == 1 && !it->iconRotated.empty() ? it->iconRotated : it->icon;
  if (st == 2) icon = it->iconInstalled.empty() ? icon + "_a" : it->iconInstalled;  // FUN_0042f160(2, ..)
  return "OBJECT\\ICO\\" + icon;
}

void addIcons(const Player& p, const Catalog& cat, DialogView& v) {
  for (int b = 0; b < int(p.cargo.size()); ++b) {
    if (anchorOf(p, b) != b) continue;
    if (!cat.find(p.cargo[size_t(b)])) continue;
    const std::string icon = iconOf(p, cat, b).substr(11);
    std::vector<int> regions;
    for (int c : cellsOf(p, b)) regions.push_back(p.ship.bayMask(c));
    if (regions.size() == 1) v.regionIcons[regions[0]] = "OBJECT\\ICO\\" + icon;
    else v.spanIcons.push_back({regions, "OBJECT\\ICO\\" + icon});
  }
}

int itemCount(const Player& p) {
  int n = 0;
  for (int b = 0; b < int(p.cargo.size()); ++b)
    if (anchorOf(p, b) == b) ++n;
  return n;
}

int fill(const Player& p, const Catalog& cat, int bay) {
  const int a = anchorOf(p, bay);
  const CatalogItem* it = a >= 0 ? cat.find(p.cargo[size_t(a)]) : nullptr;
  if (!it) return 0;
  const int f = a < int(p.cargoFill.size()) ? p.cargoFill[size_t(a)] : -1;
  return f < 0 ? it->fillMax : std::min(f, it->fillMax);
}

void setFill(Player& p, int bay, int value) {
  sync(p);
  for (int c : cellsOf(p, bay)) p.cargoFill[size_t(c)] = value;
}

std::vector<std::string> describe(const Catalog& cat, const CatalogItem& it, int damagePct, int state, int upgrades,
                                  const FillLine* fill) {
  std::string t;
  char buf[96];
  if (damagePct >= 0) {
    std::snprintf(buf, sizeof buf, "%s: %d%%", cat.text(159).c_str(), damagePct);
    t += buf;
    t += "   ";
  }
  if (it.installMask != 0 || installsInBays(it)) t += cat.text(state == 2 ? 353 : 352) + " ";
  // plates / tanks in their ship slot take one cell (FUN_0042aa40), launchers keep w x h (FUN_0042abc0)
  const Shape sh = state == 2 && !installsInBays(it) ? Shape{1, 1} : shapeOf(it, state < 0 ? 0 : state);
  std::snprintf(buf, sizeof buf, "%dx%d", sh.w, sh.h);
  t += cat.text(354) + buf + "\n";
  if (fill) {  // FUN_0042a340
    std::snprintf(buf, sizeof buf, "%ld ", fill->fill);
    t += buf;
    if (fill->kg) t += cat.text(344) + " ";
    char line[160];
    std::snprintf(line, sizeof line, "%s (%ld %s)\n", fill->name.c_str(), fill->capacity, cat.text(165).c_str());
    t += line;
  }
  auto has = [&](int l) { return (upgrades >> l) & 1; };
  if (has(0) || has(1)) {
    if (has(0)) t += cat.text(383);
    if (has(0) && has(1)) t += "   ";
    if (has(1)) t += cat.text(384);
    t += "\n";
  }
  if (has(2)) t += cat.text(385) + "\n";
  if (has(3)) t += cat.text(386) + "\n";
  if (has(4) || has(5)) {
    if (has(4)) t += cat.text(387);
    if (has(4) && has(5)) t += "   ";
    if (has(5)) t += cat.text(388);
    t += "\n";
  }
  std::vector<std::string> out;  // strtok: empty tokens are skipped, at most 5 lines
  std::string cur;
  for (char c : t) {
    if (c == '\n') { if (!cur.empty()) out.push_back(cur); cur.clear(); }
    else cur += c;
  }
  if (!cur.empty()) out.push_back(cur);
  if (out.size() > 5) out.resize(5);
  return out;
}

namespace {
std::string goodsName(const Player& p, const Catalog& cat, const CatalogItem& it, int a) {  // vtable +0xC (FUN_004194b0)
  const bool packed = a >= 0 && a < int(p.cargoPacked.size()) && p.cargoPacked[size_t(a)] != 0;  // +0xC8
  return packed ? cat.text(361) + " " + it.name : it.name;  // +0xBC "Raffiniert <name>" / +0xB8
}
}  // namespace

namespace {
bool fillLineFor(const Catalog& cat, const CatalogItem& it, long fillValue, bool packed, Shape sh, FillLine& out) {
  out = {};
  out.fill = fillValue;
  out.capacity = it.fillMax;
  switch (it.refill) {
    case Refill::Goods:
      out.kg = true;  // +0x30 = 0 (FUN_0042d6b0 -> FUN_0042a080 parameter 1)
      out.name = packed ? cat.text(361) + " " + it.name : it.name;  // vtable +0xC: +0xC8 ? +0xBC : +0xB8
      if (it.kind == "Meat" && packed && !(sh.w == 1 && sh.h == 1) && sh.w > 0 && sh.h > 0)  // FUN_0042e250
        out.capacity = out.capacity / sh.w / sh.h;
      return true;
    case Refill::Cartridge: {  // vtable +0x1EC of the cartridge classes (FUN_0055a060 ..): texts 523..530
      static const std::pair<const char*, int> kNames[] = {
          {"LIGHT_TORPEDO_CARTRIDGE", 523}, {"SHOCK_TORPEDO_CARTRIDGE", 524}, {"HEAVY_TORPEDO_CARTRIDGE", 525},
          {"HARPOON_CARTRIDGE", 526},       {"COMBAT_MINES_CARTRIDGE", 527},  {"FLOATING_MINES_CARTRIDGE", 528},
          {"DEPTH_CHARGER_CARTRIDGE", 529}, {"NET_ARRAY_CARTRIDGE", 530}};
      for (const auto& [kw, txt] : kNames)
        if (it.keyword == kw) out.name = cat.text(txt);
      return true;
    }
    case Refill::Launcher:  // FUN_0042b660: +0x15C = fill of the loaded cartridge, +0x1EC = "cartridge" (0x5ACB54)
      out.name = "cartridge";
      return true;
    case Refill::Oxygen:
    case Refill::Power:  // +0x30 = 1; FUN_0055b110 / FUN_0055b3f0
      out.name = cat.text(it.refill == Refill::Oxygen ? 246 : 247);
      return true;
    default:
      return false;
  }
}
}  // namespace

bool fillLineOf(const Player& p, const Catalog& cat, int bay, FillLine& out) {
  const int a = anchorOf(p, bay);
  const CatalogItem* it = a >= 0 ? cat.find(p.cargo[size_t(a)]) : nullptr;
  if (!it) return false;
  const bool packed = a < int(p.cargoPacked.size()) && p.cargoPacked[size_t(a)] != 0;
  const int st = a < int(p.cargoState.size()) ? p.cargoState[size_t(a)] : 0;
  return fillLineFor(cat, *it, fill(p, cat, a), packed, shapeOf(*it, st < 0 ? 0 : st), out);
}

bool fillLineNew(const Catalog& cat, const CatalogItem& it, FillLine& out) {
  // templates of FUN_004116c0: goods FUN_0042d6b0(.., 300, ..) (capped at the capacity: a 2x1 good is half full),
  // meat FUN_0042e0b0(.., -1) and cartridges / tanks / launchers with their capacity (or -1) -> full
  const long f = it.refill == Refill::Goods && it.kind != "Meat" ? std::min(300, it.fillMax) : it.fillMax;
  return fillLineFor(cat, it, f, false, shapeOf(it, 0), out);
}

FillLine tankFillLine(const Catalog& cat, int kind, int fill, int max) {
  FillLine f;
  f.fill = fill;
  f.capacity = max;
  f.name = cat.text(kind == 0 ? 246 : 247);
  return f;
}

bool goodsSumLine(const Player& p, const Catalog& cat, int bay, const std::vector<int>& bays, std::string& out) {
  const int a = anchorOf(p, bay);
  const CatalogItem* it = a >= 0 ? cat.find(p.cargo[size_t(a)]) : nullptr;
  if (!it || it->refill != Refill::Goods) return false;  // RTTI KLP_GOODS_CONTAINER
  long sum = 0;
  for (int b : bays) sum += fill(p, cat, b);
  char buf[32];
  std::snprintf(buf, sizeof buf, "%ld ", sum);
  out = buf + cat.text(344) + " " + goodsName(p, cat, *it, a);  // "%ld " + kg + " %s"
  return true;
}

namespace {
struct ItemAttrs { int id, fill, ammo, packed, upgrades, damage; };
ItemAttrs takeOut(Player& p, int a) {
  ItemAttrs t{p.cargo[size_t(a)], p.cargoFill[size_t(a)], p.cargoAmmo[size_t(a)], p.cargoPacked[size_t(a)],
              p.cargoUpgrades[size_t(a)], p.cargoDamage[size_t(a)]};
  remove(p, a);
  return t;
}
void putBack(Player& p, const ItemAttrs& t, int anchor, Shape s, int state) {
  put(p, t.id, anchor, s, state);
  setFill(p, anchor, t.fill);
  for (int c : cellsOf(p, anchor)) {
    p.cargoAmmo[size_t(c)] = t.ammo;
    p.cargoPacked[size_t(c)] = t.packed;
    p.cargoUpgrades[size_t(c)] = t.upgrades;
    p.cargoDamage[size_t(c)] = t.damage;
  }
}
}  // namespace

int changeState(Player& p, const Catalog& cat, int bay, bool install) {
  sync(p);
  const int a = anchorOf(p, bay);
  const CatalogItem* it = a >= 0 ? cat.find(p.cargo[size_t(a)]) : nullptr;
  if (!it) return -1;
  const int cur = p.cargoState[size_t(a)];
  std::vector<int> sts;
  if (install) {
    if (cur != 2 && installsInBays(*it)) sts.push_back(2);
  } else {
    for (int st : {0, 1})
      if (st != cur && (st == 0 || it->w != it->h)) sts.push_back(st);
  }
  if (sts.empty()) return -1;
  const ItemAttrs t = takeOut(p, a);
  for (int st : sts)
    if (const int b = search(p, shapeOf(*it, st), -1, st == 2 ? it->installMask : 0); b >= 0) {
      putBack(p, t, b, shapeOf(*it, st), st);
      return b;
    }
  putBack(p, t, a, shapeOf(*it, cur), cur);
  return -1;
}

bool isCartridge(const CatalogItem& it) {
  return it.keyword.size() > 10 && it.keyword.compare(it.keyword.size() - 10, 10, "_CARTRIDGE") == 0;
}

bool loadIntoInstalled(Player& p, const Catalog& cat, int cartridgeBay) {
  sync(p);
  const int c = anchorOf(p, cartridgeBay);
  if (c < 0) return false;
  for (int b = 0; b < int(p.cargo.size()); ++b)  // anchors in bay order, launcher in an installed state
    if (anchorOf(p, b) == b && p.cargoState[size_t(b)] == 2 && b != c)
      if (const CatalogItem* l = cat.find(p.cargo[size_t(b)]); l && l->launcher && weapons::recharge(p, cat, b, c))
        return true;
  return false;
}

int dragDrop(Player& p, const Catalog& cat, int src, int dst, int reserved) {
  sync(p);
  if (src < 0 || dst < 0 || src >= int(p.cargo.size()) || dst >= int(p.cargo.size()) || src == dst) return -1;
  const int a = anchorOf(p, src);
  if (a < 0) return -1;
  const CatalogItem* it = cat.find(p.cargo[size_t(a)]);
  if (!it) return -1;
  const int b = anchorOf(p, dst);
  if (b >= 0 && b != a) {  // another item at the target
    const CatalogItem* other = cat.find(p.cargo[size_t(b)]);
    if (other && other->launcher && !it->launcher) return weapons::recharge(p, cat, b, a) ? a : -1;  // FUN_00417290
    if (!other) return -1;
    // FUN_0040f020(target, dragged): both taken out; the target goes exactly onto the dragged item's anchor in the
    // first of its states (0, 1, 2 = installed with the mask) whose shape equals the dragged item's current shape
    // (FUN_0040e8d0), then the dragged item onto the target's anchor likewise; otherwise both are put back
    const int sa = p.cargoState[size_t(a)], sb = p.cargoState[size_t(b)];
    const Shape shA = shapeOf(*it, sa), shB = shapeOf(*other, sb);
    const ItemAttrs ta = takeOut(p, a), tb = takeOut(p, b);
    auto stateFor = [&](const CatalogItem& x, Shape want, int at) {
      std::vector<int> sts = {0};
      if (x.w != x.h) sts.push_back(1);
      if (installsInBays(x)) sts.push_back(2);
      for (int st : sts) {
        const Shape sh = shapeOf(x, st);
        if (sh.w != want.w || sh.h != want.h) continue;
        if (st == 2 && !(p.ship.bayFlags(at) & x.installMask)) continue;
        if (fits(p, at, sh)) return st;
      }
      return -1;
    };
    const int stB = stateFor(*other, shA, a);
    if (stB >= 0) {
      putBack(p, tb, a, shapeOf(*other, stB), stB);
      const int stA = stateFor(*it, shB, b);
      if (stA >= 0) {
        putBack(p, ta, b, shapeOf(*it, stA), stA);
        return b;
      }
      takeOut(p, a);
    }
    putBack(p, ta, a, shA, sa);  // FUN_0040f1ea: both back to their places
    putBack(p, tb, b, shB, sb);
    return -1;
  }
  // free target (or the item itself): FUN_0040fa70(dst, item, p5 = 0, DAT_006201a0, DAT_006201a4) with the grab
  // offset of FUN_00416260 (dx = column(grabbed) - column(anchor), dy = row(anchor) - row(grabbed), code / rows);
  // the item's own fields count as free, the selected field as taken. No room: nothing happens.
  const int st0 = p.cargoState[size_t(a)];
  int dx = 0, dy = 0;
  if (p.ship.bayIsCargo(a) && p.ship.bayIsCargo(src)) {
    const int rows = p.ship.rowsPerColumn(), ca = p.ship.bayCode(a) - 30, cs = p.ship.bayCode(src) - 30;
    dx = cs / rows - ca / rows;
    dy = ca % rows - cs % rows;
    if (dx < 0 || dy < 0) dx = dy = 0;  // FUN_00416260 false (cannot happen: codes rise column-wise against [4])
  }
  const auto [anchor, st] = placeAtField(p, *it, dst, st0, dx, dy, a, reserved);
  if (anchor < 0) return -1;
  const ItemAttrs t = takeOut(p, a);
  putBack(p, t, anchor, shapeOf(*it, st), st);
  return anchor;
}

bool isBeacon(const CatalogItem& it) { return it.keyword == "BEACON"; }
int beaconPoints(const Player& p, int bay) {
  const int a = anchorOf(p, bay);
  return a >= 0 && a < int(p.cargoDamage.size()) ? p.cargoDamage[size_t(a)] : 0;
}
int beaconHome(const Player& p, int bay) {
  const int a = anchorOf(p, bay);
  return a >= 0 && a < int(p.cargoPacked.size()) ? (p.cargoPacked[size_t(a)] & 0xFF) : 0;
}
int beaconCityMask(const Player& p, const Catalog& cat) {
  int m = 0;
  for (int b = 0; b < int(p.cargo.size()); ++b) {
    if (anchorOf(p, b) != b) continue;
    const CatalogItem* it = cat.find(p.cargo[size_t(b)]);
    const int h = it && isBeacon(*it) ? beaconHome(p, b) : 0;
    if (h >= 1 && h <= 8) m |= 1 << (h - 1);
  }
  return m;
}


double relaxSpeed(const Player& p, const Catalog&) {
  double f = 1.0;
  for (int s = 0; s < int(p.ship.slots().size()); ++s)  // armor plates (slots 5..10, layer 1)
    if (const ShipSystems::Armor* a = p.ship.armor(s)) f *= a->speedFactor;
  for (int s = 0; s < int(p.ship.slots().size()); ++s)  // ducts (ship slot 27, flag 0x100)
    if (const ShipSystems::Tank* t = p.ship.tank(s); t && t->kind == 2) f *= t->speedFactor;
  return f;
}

bool compatible(const Player& p, const Catalog& cat, int a, int b) {
  const int n = int(p.cargo.size());
  if (a < 0 || b < 0 || a >= n || b >= n || p.cargo[size_t(a)] < 0 || p.cargo[size_t(a)] != p.cargo[size_t(b)]) return false;
  const CatalogItem* it = cat.find(p.cargo[size_t(a)]);
  if (!it || it->refill != Refill::Goods || isBeacon(*it)) return false;  // RTTI KLP_GOODS_CONTAINER
  const auto packed = [&](int x) { return x < int(p.cargoPacked.size()) && p.cargoPacked[size_t(x)] != 0; };
  return packed(a) == packed(b);
}

bool multiSelectable(const Player& p, const Catalog& cat, int a) {
  a = anchorOf(p, a);
  for (int b = 0; b < int(p.cargo.size()); ++b)
    if (b != a && anchorOf(p, b) == b && compatible(p, cat, a, b)) return true;
  return false;
}

void addMarkers(const Player& p, const Catalog& cat, DialogView& v, int selBay, bool all, int pickBay) {
  auto mark = [&](int anchor) {
    const CatalogItem* it = cat.find(p.cargo[size_t(anchor)]);
    const int st = anchor < int(p.cargoState.size()) ? p.cargoState[size_t(anchor)] : 0;
    v.markers.push_back({p.ship.bayMask(anchor), it ? shapeOf(*it, st).h : 1, "OBJECT\\ICO\\GALKA"});
  };
  if (selBay >= 0 && selBay < int(p.cargo.size()) && p.cargo[size_t(selBay)] >= 0) {
    const int a = anchorOf(p, selBay);
    if (a >= 0) {
      mark(a);
      if (all)
        for (int b = 0; b < int(p.cargo.size()); ++b)
          if (b != a && anchorOf(p, b) == b && compatible(p, cat, a, b)) mark(b);  // vtable +0x198
    }
  }
  if (pickBay >= 0 && pickBay < int(p.cargo.size()) && p.cargo[size_t(pickBay)] < 0)
    v.markers.push_back({p.ship.bayMask(pickBay), 1, "OBJECT\\ICO\\BAKSIK"});
}

bool addsStraight(const CatalogItem& it) {
  // vtable +0x19C: FUN_00403250 (1) for launchers, artifacts, Anno Domini, sonic resonator, burst emitter, anti-artefact
  // weapon, refinery and control boxes, torpedo tower (constructors of FUN_004116c0 case 6); FUN_00403260 (0) for
  // goods, containers, cartridges, armor, balloons, storages, ducts, kingpin, scanner, descrambler, decoder, beacon
  const std::string& k = it.keyword;
  auto ends = [&](const char* e) { const size_t n = std::strlen(e); return k.size() >= n && k.compare(k.size() - n, n, e) == 0; };
  return ends("_LAUNCHER") || ends("_ARTIFACT") || k == "ANNO_DOMINI" || k == "SONIC_RESONATOR" || k == "BURST_EMITTER" ||
         k == "ANTI_ARTIFACT_WEAPON" || k.rfind("REFINERY_BOX_", 0) == 0 || k == "WEAPON_TORPEDO_TOWER" ||
         (k.size() == 18 && k.rfind("CITY_", 0) == 0 && k.compare(6, 12, "_CONTROL_BOX") == 0);
}

std::vector<int> addSequence(const Player& p, bool straight) {
  // GetAddContentsSequence FUN_004183a0 (straight: slots 1.., 0) / FUN_004182e0 (the bay columns from the last one,
  // each from its first bay: class 0 = 38..41, 34..37, 30..33); tables DAT_005aab00.. / DAT_005aa770... The slots
  // 1..29 come first in both but hold no cargo fields (flag 1) - only installed armor / balloons / storages / ducts,
  // which are never caught - so only the bays (slot 30 + bay) are listed here.
  const int n = int(p.cargo.size());
  std::vector<int> seq;
  if (straight) {
    for (int b = 0; b < n; ++b) seq.push_back(b);
    return seq;
  }
  int h = p.ship.bayNeighbour(0, true);  // the next column of bay 0 starts at bay h (bays run column by column)
  if (h <= 0 || h > n) h = n;
  for (int c0 = (n - 1) / h * h; c0 >= 0; c0 -= h)
    for (int b = c0; b < std::min(n, c0 + h); ++b) seq.push_back(b);
  return seq;
}

int placeCaught(Player& p, const CatalogItem& it) {
  // FUN_00410310 with the place flag: first the first state with flag +4 = 1 (the installed state 2) at every empty slot
  // of the sequence (FUN_0040e8d0 -> FUN_0040f5a0 FindFreeSpace around it), then slot by slot all other states in order
  sync(p);
  std::vector<int> states = {0};
  if (it.w != it.h) states.push_back(1);
  if (installsInBays(it)) states.push_back(2);
  auto maskOf = [&](int st) { return st == 2 ? it.installMask : 0; };
  const std::vector<int> seq = addSequence(p, addsStraight(it));
  const int first = installsInBays(it) ? 2 : -1;
  if (first >= 0)
    for (int b : seq)
      if (p.cargo[size_t(b)] < 0)
        if (const int a = findFreeSpace(p, b, shapeOf(it, first), -1, maskOf(first)); a >= 0) {
          put(p, it.id, a, shapeOf(it, first), first);
          return a;
        }
  for (int b : seq) {
    if (p.cargo[size_t(b)] >= 0) continue;
    for (int st : states)
      if (st != first)
        if (const int a = findFreeSpace(p, b, shapeOf(it, st), -1, maskOf(st)); a >= 0) {
          put(p, it.id, a, shapeOf(it, st), st);
          return a;
        }
  }
  return -1;
}

int addCaught(Player& p, const Catalog& cat, const CatalogItem& item) {
  sync(p);
  const bool goods = item.refill == Refill::Goods;
  const int newFill = goods ? kCaughtGoodsFill : -1;  // other objects keep the constructor value (-1 = full, FUN_0042a080)
  if (goods)  // the order flag +0xC8 is 0 for both (caught goods are no order goods)
    for (int b = 0; b < int(p.cargo.size()); ++b)
      if (anchorOf(p, b) == b && p.cargo[size_t(b)] == item.id) {
        const int f = fill(p, cat, b);
        if (f + newFill <= item.fillMax) { setFill(p, b, f + newFill); return b; }
      }
  const int slot = placeCaught(p, item);
  if (goods && slot >= 0) setFill(p, slot, newFill);
  return slot;
}

void startEquipment(Player& p, const Catalog& cat, const Vfs& vfs, bool combat, bool fullGame, bool rank0, bool demo) {
  // Cargo_AddDevToFixCargoNum FUN_004188f0(type, slot): clone of the device prototype (vtable +0xC4) at the slot;
  // type ids (vtable +0x1C): 0x15 MAIN_OXYGEN_BALLOON, 0x17 MAIN_POWER_STORAGE, 1 LIGHT_TORPEDO_LAUNCHER,
  // 0xF NET_ARRAY_LAUNCHER. A failed placement is only logged in the original.
  const CatalogItem* oxy = nullptr;
  const CatalogItem* pow = nullptr;
  const CatalogItem* light = nullptr;
  const CatalogItem* net = nullptr;
  for (const auto& it : cat.items) {
    if (it.keyword == "MAIN_OXYGEN_BALLOON") oxy = &it;
    if (it.keyword == "MAIN_POWER_STORAGE") pow = &it;
    if (it.keyword == "LIGHT_TORPEDO_LAUNCHER") light = &it;
    if (it.keyword == "NET_ARRAY_LAUNCHER") net = &it;
  }
  for (int s = 0; s < int(p.ship.slots().size()); ++s) {  // FUN_00415b30(1): every layer-1 object
    if (p.ship.tank(s)) p.ship.removeTank(s);
    if (p.ship.armor(s)) p.ship.removeArmor(s);
  }
  constexpr int kBay0 = 30;  // first cargo bay slot in every place table
  ShipSystems type1;         // the slot numbers are those of cargo type 1
  const bool same = p.ship.cargoType() == 1 || !type1.load(vfs, 1);
  auto slotOf = [&](int s) { return same ? s : type1.convertSlot(s, p.ship.cargoType()); };
  auto tank = [&](const CatalogItem* it, int slot) {
    if (const int s = slotOf(slot); it && s >= 0) p.ship.installTank(s, ShipSystems::tankFromItem(*it));
  };
  auto bay = [&](const CatalogItem* it, int slot) {
    const int s = slotOf(slot);
    if (it && s >= kBay0 && anchorOf(p, s - kBay0) < 0) place(p, *it, s - kBay0);
  };
  tank(oxy, 0x11);
  tank(pow, 0x13);
  if (combat) {
    tank(oxy, 0x10);
    tank(pow, 0x12);
    bay(light, 0x1E);
  } else if (demo) {  // asm 0x416a7d: DAT_0063971c == 4 (type ids = vtable +0x1C of the device classes, RTTI)
    auto kw = [&](const char* k) -> const CatalogItem* {
      for (const auto& it : cat.items)
        if (it.keyword == k) return &it;
      return nullptr;
    };
    bay(kw("HARPOON_LAUNCHER"), 0x1E);         // 7
    bay(light, 0x1F);                          // 1
    bay(kw("HEAVY_TORPEDO_LAUNCHER"), 0x20);   // 5
    bay(net, 0x21);                            // 0xF
    bay(kw("NET_ARRAY_CARTRIDGE"), 0x27);      // 0xE
    tank(kw("ACCELERATING_DUCTS"), 0x1B);      // 0x21: the duct slot (layer 1)
    if (p.ship.cargoType() != 0) {             // cargo +0x28 (cargo type) != 0
      bay(kw("HARPOON_CARTRIDGE"), 0x2E);      // 6
      bay(kw("HARPOON_CARTRIDGE"), 0x2A);
      bay(kw("LIGHT_TORPEDO_CARTRIDGE"), 0x2F);  // 0
      bay(kw("LIGHT_TORPEDO_CARTRIDGE"), 0x2B);
      bay(kw("HEAVY_TORPEDO_CARTRIDGE"), 0x2C);  // 4
      bay(kw("HEAVY_TORPEDO_CARTRIDGE"), 0x2D);
      bay(kw("NET_ARRAY_CARTRIDGE"), 0x26);      // 0xE
    }
  } else if (fullGame) {
    bay(light, 0x1E);
    if (rank0) bay(net, 0x1F);
  }
  for (int s = 0; s < int(p.ship.slots().size()); ++s) p.ship.setDamage(s, 0);  // FUN_00416540: layer 0 damage 0
  std::fill(p.cargoDamage.begin(), p.cargoDamage.end(), 0);
}

}  // namespace sarac::cargo
