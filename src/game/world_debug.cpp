// World (game/world.h), cheat words and debug keys.
#include "game/world.h"
#include "game/world_internal.h"

#include "core/own_texts.h"
#include "game/weapon_rules.h"
#include "game/sensor_rules.h"

#include "core/fixmath.h"

#include "game/weapons.h"
#include "game/animal_chase.h"
#include "game/city_news.h"
#include "game/cargo.h"
#include "game/cheats.h"
#include "game/refineries.h"

#include <algorithm>
#include <limits>
#include <chrono>
#include <unordered_map>
#include <set>
#include <cmath>
#include <map>
#include <tuple>
#include <cctype>
#include "core/textfile.h"
#include <cstdio>
#include <cstring>

#include "core/vfs.h"

namespace sarac {
using namespace world_detail;

// ---- cheat words and debug keys (docs/gameplay/17_input.md) ----

void World::cheat(int id) {  // FUN_00473800 (ECX = word id)
  if (!player_) return;
  const bool dbg = player_->debug;  // DAT_006036f8 +0x530
  switch (id) {
    case CheatWords::kWitchOn: case CheatWords::kWitchOff: break;  // DAT_005b3114 = 1 / 0: nothing reads it
    case CheatWords::kDebug:
      // case 0xB: switches outside the AOL mode (DAT_00639768), offline (DAT_005c6010 = 0) or for an admin
      player_->debug = !player_->debug;
      break;
    case CheatWords::kDormantNow:  // case 0xE: dormant run (DAT_00643be4 > 0) -> state 3, +0x464.. = the position now
      if (dbg && dormantMs_ >= 0 && dormantState_ > 0) dormantMs_ = 10000;
      break;
    case CheatWords::kInvulnerable:  // case 0x10: DAT_00639764
      if (dbg) invulnerable_ = !invulnerable_;
      break;
    case CheatWords::kRefineryFast:  // case 0x12 -> FUN_005143b0
      if (dbg) toggleFastLevelDelays();
      break;
    case CheatWords::kFillCargo:  // case 0x14
      // FUN_004108b0(0x28): the registered goods class with id 0x28 (vtable +0xDC: +0x34 == id); for every place i
      // of the cargo (FUN_00417cd0) where it fits in its state (FUN_0040e8d0(i, item, -1, 0)) a new one (vtable +0xC4
      // (-1)) is put there (FUN_0040e930(i, new, 0, 0))
      if (dbg)
        if (const CatalogItem* it = catalog_.find(0x28)) {
          cargo::sync(*player_);
          for (int i = 0; i < int(player_->cargo.size()); ++i)
            if (cargo::fits(*player_, i, cargo::shapeOf(*it, 0))) cargo::place(*player_, *it, i, 0);
        }
      break;
    case CheatWords::kNetLost:  // case 0x15: DAT_0064efdc |= 0x10, DAT_0064f130 = 90, FUN_00474200 (network screen)
    case CheatWords::kNetRefinery:  // case 0x17: FUN_004ad220 network message for the own refinery
      break;
    case CheatWords::kDestroy:  // case 0x16: Player +0x190 = 1
      if (dbg) cheatDestroyed_ = true;
      break;
    case CheatWords::kCredits:  // case 0x1A: Player +0x3C8 = 50000000
      if (dbg) player_->credits = 50000000;
      break;
    default:
      // cases 3..9: Player vtable +0x48 (FUN_004bf7b0)(0, type 0, 100, face 0..6) - no sound, no flash
      if (dbg && id >= CheatWords::kHitFirst && id <= CheatWords::kHitLast)
        damageShip(100, id - CheatWords::kHitFirst, DamageKind::Silent);
      break;  // 10, 0xC, 0xD, 0xF, 0x11, 0x13, 0x18, 0x19: registered without a case
  }
}

void World::debugJump(const Vec3& p, bool halt) {
  // the debug jumps: position, then the redraw flags (DAT_00643c8c +0x2008, DAT_00643c84 particles, FUN_004710c0)
  // and FUN_00521e70 (outpost gun flags +0x17C..+0x18C, recomputed per tick here)
  sub_.pos = p;
  if (halt) sub_.halt();  // FUN_004bc9f0
  ambient_.reset = true;
  updateCamera();
}

void World::debugNextStartPlace() {  // FUN_00460a20
  if (!debugFlag() || !terrain_) return;
  static const int kWorld[] = {3, 0, 1, 2, 4, 5};  // DAT_00639700 slot -> our city index
  const int slot = debugStartPlace_;
  if (++debugStartPlace_ == 6) debugStartPlace_ = 0;
  if (kWorld[slot] >= int(cities_.size())) return;
  const City& ci = cities_[size_t(kWorld[slot])];
  // FUN_004c07f0: corner (x, z), y = ground + 0x200; while an object is there (FUN_0054b3c0) a random point on a
  // random side: side = rand(0..3), t = rand(0..10): 0 (x + w t / 10, z), 1 (x + w t / 10, z + d), 2 (x, z + d t /
  // 10), 3 (x + w, z + d t / 10)
  const float x0 = cellToWorldX(float(ci.cellX)), z0 = cellToWorldZ(float(ci.cellZ));
  const float w = float(ci.cellDX) * terrain_->cellSize, d = float(ci.cellDZ) * terrain_->cellSize;
  auto rnd = [this](int hi) {  // FUN_0047b1f0(0, hi) = rand() % (hi + 1)
    debugRng_ = debugRng_ * 0x343fdu + 0x269ec3u;
    return int((debugRng_ >> 16) & 0x7fffu) % (hi + 1);
  };
  Vec3 p{x0, 0, z0};
  p.y = groundHeight(p.x, p.z) + 0x200;
  for (int tries = 0; tries < 1000 && insideObject(p); ++tries) {  // (the original tries without limit)
    const int side = rnd(3), t = rnd(10);
    if (side == 0) p = {x0 + float(int(w) * t / 10), 0, z0};
    else if (side == 1) p = {x0 + float(int(w) * t / 10), 0, z0 + d};
    else if (side == 2) p = {x0, 0, z0 + float(int(d) * t / 10)};
    else p = {x0 + w, 0, z0 + float(int(d) * t / 10)};
    p.y = groundHeight(p.x, p.z) + 0x200;
  }
  debugJump(p, true);
}

void World::debugNextOutpost() {  // FUN_00460a40
  if (!debugFlag() || outposts_.empty()) return;
  // DAT_00643964: 12 places, empty ones skipped; position +0x10 / +0x14, y = ground (terrain vtable +0x6C) + 1000
  if (debugOutpost_ >= int(outposts_.size())) debugOutpost_ = 0;
  const Outpost& o = outposts_[size_t(debugOutpost_)];
  if (++debugOutpost_ >= int(outposts_.size())) debugOutpost_ = 0;
  debugJump({float(o.x), groundHeight(float(o.x), float(o.z)) + 1000, float(o.z)}, false);
}

void World::debugNextRefinery() {  // FUN_00460a60 -> FUN_004c40a0(DAT_00643954)
  const auto& rs = refineries_.refineries;
  if (!debugFlag() || rs.empty()) return;
  if (debugRefinery_ >= int(rs.size())) debugRefinery_ = 0;
  const Refinery& r = rs[size_t(debugRefinery_)];
  if (++debugRefinery_ >= int(rs.size())) debugRefinery_ = 0;
  // x - 10000, y = ground + 0x200, forward row (0x400, 0, 0) and FUN_004bc090 (pitch / roll 0, yaw from the row)
  const float x = float(r.x) - 10000, z = float(r.z);
  sub_.setAngles(float(M_PI / 2), 0, 0);
  debugJump({x, groundHeight(x, z) + 0x200, z}, false);
}

void World::debugStop() {  // FUN_00460a80: +0x238, +0x1A8, +0x19C, +0x23C, +0x154, +0x15C..+0x168 = 0
  if (debugFlag()) sub_.halt();
}

uint16_t World::debugBoxColour(unsigned n) {
  const int r = int((n & 3) << 6) + 0x1F, g = int(8 * (n & 0x18)) + 0x1F, bl = ((n & 4) ? 0xC0 : 0) + 0x1F;
  return uint16_t((r >> 3) << 11 | (g >> 2) << 5 | (bl >> 3));  // Rgb_To565 (ecx = r, edx = g, push b)
}

void World::debugObjectBoxes(const Instance& in, float nearestZ) {
  // FUN_004af300 -> FUN_004b2160 with DAT_0064ea7c after the object (FUN_004aef90): without a box list (+0xD0 = 0)
  // the model box (+0xA8) in the raw colour 0x000E, else every list box (tag 0x88) in debugBoxColour(n); FUN_004b2220:
  // 8 corners projected, the 12 edges whose two corners are both in front
  if (!in.model || debugSkipBoxes_) return;
  const ObModel& ob = in.model->ob;
  auto box = [&](int x0, int x1, int y0, int y1, int z0, int z1, uint16_t col) {
    Vec3 c[8];
    for (int k = 0; k < 8; ++k)
      c[k] = rast_.toCamera(in.toWorld({float(k & 1 ? x1 : x0), float(k & 2 ? y1 : y0), float(k & 4 ? z1 : z0)}));
    static const int kEdge[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7},
                                     {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    for (const auto& e : kEdge) debugLines_.push_back({c[e[0]], c[e[1]], col, std::max(cam_.nearZ, nearestZ)});
  };
  if (ob.boxes.empty()) {
    box(ob.minX, ob.maxX, ob.minY, ob.maxY, ob.minZ, ob.maxZ, 0x000E);
    return;
  }
  unsigned n = 1;
  for (const ObBox& b : ob.boxes) box(b.minX, b.maxX, b.minY, b.maxY, b.minZ, b.maxZ, debugBoxColour(n++));
}

void World::debugGroundOutline(const RVertex& a, const RVertex& b, const RVertex& c) {
  // FUN_00539060 / FUN_005390d0 (ground facets of Terrain.cpp FUN_0053bbe0) with DAT_0064ea7c: after the fill, every
  // edge point i -> i + 1 whose two points are projected (+0x1C) in DAT_005dc5b0 = 0x000C (FUN_00465960)
  debugLines_.push_back({a.p, b.p, 0x000C, 0});
  debugLines_.push_back({b.p, c.p, 0x000C, 0});
  debugLines_.push_back({c.p, a.p, 0x000C, 0});
}

void World::flushDebugLines() {
  for (const DebugLine& l : debugLines_) rast_.depthLine(l.a, l.b, l.col, l.occZ);
  debugLines_.clear();
}

}  // namespace sarac
