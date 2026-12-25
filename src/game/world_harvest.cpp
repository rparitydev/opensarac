// World (game/world.h), spawn places, the beam, harvesting and flyers.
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

void World::spawnsNear(std::vector<Spawn>& out, int R, bool withDecor, const Vec3* centre) const {
  // FUN_00548ce0 per visible cell: zone = ground texture (cell word >> 12 & 0xF); for every type with a weight w for it:
  // srand((id * 64 + cell) & 0x7FFF), rand % 100 < w (FUN_0047b280); FUN_00542390: depth ((sea - height) + 30000) / 100
  // in m within [n4, n5] and the distance to the nearest city in m within [n6, n7]; FUN_00542480 seeds again ->
  // count = rand % (n3 - n2 + 1) + n2; FUN_005424b0: variant k < n1 -> k, else random; position random in the cell
  // (FUN_00542950 / FUN_00542c30; big objects alone in a cell are centred). MSVC rand (FUN_0057a9a9).
  const Terrain& t = *terrain_;
  const Vec3& c0 = centre ? *centre : sub_.pos;
  const int ccx = int(worldToCellX(c0.x)), ccz = int(worldToCellZ(c0.z));
  for (int cz = ccz - R; cz <= ccz + R; ++cz)
    for (int cx = ccx - R; cx <= ccx + R; ++cx) {
      if (cx < 0 || cz < 0 || cx >= t.width || cz >= t.depth) continue;
      const int ci = cz * t.width + cx;
      const int zone = t.a[size_t(ci)] >> 12;
      auto zi = zoneItems_.find(zone);
      if (zi == zoneItems_.end()) continue;
      const float x0 = cellToWorldX(float(cx)), z0 = cellToWorldZ(float(cz));
      const float h = float(t.heightRaw(cx, cz)) * t.heightScale;
      const int depthM = int((float(t.seaLevel()) - h + 30000.0f) / 100.0f);
      // FUN_00542390 (asm 0x54241a): min over the six cities of FUN_00576028(cell corner +0x54 - city +0, +0x58 - city
      // +4) / 100 - the distance to the city rectangle's corner
      int cityM = 100000;
      for (const City& c : cities_) {
        const int dx = int(x0) - int(cellToWorldX(float(c.cellX))), dz = int(z0) - int(cellToWorldZ(float(c.cellZ)));
        cityM = std::min(cityM, fx::length2(dx, dz) / 100);
      }
      for (const ZoneEntry& e : zi->second) {
        const CatalogItem* it = e.item;
        if (e.decor && !withDecor) continue;
        uint32_t seed = uint32_t(it->id * 64 + ci) & 0x7FFF;
        auto rnd = [&seed]() { seed = seed * 0x343FDu + 0x269EC3u; return int((seed >> 16) & 0x7FFF); };
        const int r0 = rnd();
        if (r0 % 100 >= e.weight) continue;
        if (depthM < it->place[4] || depthM > it->place[5] || cityM < it->place[6] || cityM > it->place[7]) continue;
        const int lo = std::min(it->place[2], it->place[3]), hi = std::max(it->place[2], it->place[3]);
        const int count = r0 % (hi - lo + 1) + lo;  // same seed, first value again
        // FUN_0047b1f0(a, b): rand % (b - a + 1) + a (spans < 10000)
        auto range = [&](int a, int b) { if (a > b) std::swap(a, b); return rnd() % (b - a + 1) + a; };
        const int S = t.cellSize, nvar = int(e.variants.size());
        for (int k = 0; k < count; ++k) {  // FUN_005424b0 (+ DAT_00644a38: only multiplayer / runtime additions)
          // variant: k < n -> k; n + 1 < variants -> rand(n, variants - 1); else n (asm 0x5424d6..)
          const int n1 = it->place[1];
          int var = k < n1 ? k : (n1 + 1 < nvar ? range(n1, nvar - 1) : n1);
          var = std::clamp(var, 0, nvar - 1);
          const Model* m = e.variants[size_t(var)] ? e.variants[size_t(var)] : e.variants[0];
          const long long key = ((long long)ci * 256 + it->id) * 64 + k;
          Spawn s{it, m, {}, 0.0f, key, e.decor};
          const int r = m ? m->ob.radius : 0;  // object +0x18
          if (it->placeKind == "Face") {  // FACE_GROUND_OBJECT FUN_00542c30: z, x = rand(0, S); not tilted
            const int dz = range(0, S), dx = range(0, S);
            s.pos = {x0 + float(dx), 0, z0 - float(dz)};
            s.tilt = false;
            s.face = true;
          } else if (it->placeKind == "CrawlingPlane") {  // FUN_005431e0: 1000 cm away from the cell edges
            const int dz = range(0, S - r - 2000), dx = range(0, S - r - 2000);
            s.crawl = true;
            s.home[0] = int(x0) + dx + r + 1000;
            s.home[1] = int(z0) - r - dz - 1000;
            s.radB = range(500, 1000);  // +0x148 (z)
            s.radA = range(500, 1000);  // +0x144 (x)
            s.period = range(60, 90);   // +0x140
            (void)range(0, 3);          // +0x13C (not read by the movement)
            crawlPose(s, ci);
          } else if (r < S / 4) {  // FUN_00542950 (Object, BigObject, Plane, Mine, FloatingMine), argument 5 = 1
            const int dz = range(r, S - r), dx = range(r, S - r);
            s.pos = {x0 + float(dx), 0, z0 - float(dz)};
          } else {  // big objects: centre of the cell
            s.pos = {x0 + float(S / 2), 0, z0 - float(S / 2)};
          }
          if (!e.decor && (collected_.count(key) || netTaken_.count(key))) continue;
          // vtable +0x28 = FUN_004b04e0: y = ground (terrain vtable +0x6C) - lowest point y
          if (!s.crawl) s.pos.y = groundHeight(s.pos.x, s.pos.z) - (m ? float(m->ob.minY) : 0.0f);
          out.push_back(s);
        }
      }
    }
  for (const Carcass& c : carcasses_) {  // killed animals
    if (collected_.count(c.key) || !c.model) continue;
    const float dx = (c.pos.x - sub_.pos.x) / float(terrain_->cellSize), dz = (c.pos.z - sub_.pos.z) / float(terrain_->cellSize);
    if (std::abs(dx) <= R + 1 && std::abs(dz) <= R + 1) {
      Spawn sp{c.item, c.model, c.pos, c.yaw, c.key};
      if (c.full) { sp.full = true; sp.axSide = c.side; sp.axUp = c.up; sp.axDir = c.dir; }
      sp.unseen = c.unseen && c.falling;
      out.push_back(sp);
    }
  }
  for (size_t pi = 0; pi < pieces_.size(); ++pi) {  // falling carcass pieces: drawn, not catchable yet (decor)
    const Piece& p = pieces_[pi];
    if (!p.model) continue;
    const float dx = (p.pos.x - sub_.pos.x) / float(terrain_->cellSize), dz = (p.pos.z - sub_.pos.z) / float(terrain_->cellSize);
    if (std::abs(dx) > R + 1 || std::abs(dz) > R + 1) continue;
    Spawn sp{p.item, p.model, p.pos, 0.0f, -(1LL << 40) - (long long)pi, true};
    sp.full = true; sp.axSide = p.side; sp.axUp = p.up; sp.axDir = p.dir;
    out.push_back(sp);
  }
  if (flyer_.on && flyer_.model) {  // the caught object on its way (DAT_0064ea88): direction (0, 0, 1024), not tilted
    Spawn sp{flyer_.item, flyer_.model, flyer_.pos, 0.0f, -(1LL << 41), true};
    sp.tilt = false;
    out.push_back(sp);
  }
}

bool World::beamPoint(Vec3& p) const {
  if (view_ != View::Cockpit && view_ != View::Forward) return false;  // DAT_00634450 == 2 / 4
  if (beam_ && lock_.on) {  // FUN_00536850 in_ECX[6]: the point stays on the locked position
    p = lock_.obj;
    p.y = groundHeight(p.x, p.z);
    return true;
  }
  const int W = 640, H = 480;
  const float u = float((mouseX_ * 4000 + W / 2) / (W - 1) - 2000);
  const float f = float(((H - mouseY_ - 1) * 6000 + H / 2) / (H - 1) + 1500);
  const float dx = std::sin(sub_.yaw), dz = std::cos(sub_.yaw);  // +0x80/+0x88 with y = 0, normalised to 1024
  p.x = sub_.pos.x + dx * f + dz * u;
  p.z = sub_.pos.z + dz * f - dx * u;
  p.y = groundHeight(p.x, p.z);
  return true;
}

bool World::beamCatchable(const Spawn& s) const {
  // FUN_00537e60: object classes 1, 2, 4..10 (FUN_00544520: 1 Vegetable, 2 Mineral, 3 Metal, 4 MetStone, 5 Meat,
  // 6 Tool, 7 Crawling, 8 SmallFish, 9 RefinedMaterial, 10 RefinedFood, 0 other) - Metal and decoration stay
  if (s.decor || !s.model || !s.item || s.item->kind == "Metal") return false;
  return beamCatches(s.pos, float(s.model->ob.radius));
}

bool World::aimBeamAt(const Vec3& t) {
  const float dx = std::sin(sub_.yaw), dz = std::cos(sub_.yaw);
  const float rx = t.x - sub_.pos.x, rz = t.z - sub_.pos.z;
  const float f = rx * dx + rz * dz, u = rx * dz - rz * dx;
  if (std::abs(u) > 2000 || f < 1500 || f > 7500) return false;
  mouseX_ = std::clamp(int(std::lround((u + 2000.0f) * 639.0f / 4000.0f)), 0, 639);
  mouseY_ = std::clamp(int(std::lround(479.0f - (f - 1500.0f) * 479.0f / 6000.0f)), 0, 479);
  return true;
}

bool World::beamCatches(const Vec3& o, float radius) const {
  Vec3 p;
  if (!beamPoint(p)) return false;
  return std::abs(o.x - p.x) + std::abs(o.y - p.y) + std::abs(o.z - p.z) < 2.0f * radius;  // FUN_004b0f80
}

bool World::findSpawn(long long key, Spawn& out) const {
  std::vector<Spawn> sp;
  spawnsNear(sp, 3);
  for (const Spawn& s : sp)
    if (s.key == key && !s.decor) { out = s; return true; }
  return false;
}

bool World::catchFits(const CatalogItem& item) const {
  // FUN_00410310 with the place flag 0: the clone goes into a container or a free place of a copy of the cargo
  if (player_) { Player tmp = *player_; return cargo::addCaught(tmp, catalog_, item) >= 0; }
  return cargo_ && std::find(cargo_->begin(), cargo_->end(), -1) != cargo_->end();
}

void World::toggleBeam() {
  // FUN_00460440 -> FUN_00534ba0. Capsule (+0x388) and silent running (+0x270, FUN_004bdca0): no.
  if (inCapsule() || silentBlocks()) return;
  const bool was = beam_;
  if (beam_ && harvestAll_.phase == 0) {
    beam_ = false;
  } else {
    const int above = terrain_ ? int(sub_.pos.y - groundHeight(sub_.pos.x, sub_.pos.z)) : 0;  // +0x218
    const bool energy = !ship_ || !life_.outOfEnergy(*ship_);                                   // +0x380
    if (above > 4000) {
      message_ = catalog_.text(116) + "\n" + catalog_.text(117);  // "Dein SARAC ist zu weit" / "vom Grund entfernt"
      nextMessageMs_ = 3000;
    } else if (!energy) {
      message_ = catalog_.text(118) + "\n" + catalog_.text(119);  // "Dein SARAC ist" / "ohne Energie"
      nextMessageMs_ = 3000;
    } else {
      // +0x1BC (towed) -> text 3 "SARAC wird abgeschleppt"; a kingpin out (DAT_00643990) -> nothing
      if (towedBy_) {
        message_ = catalog_.text(3);
        nextMessageMs_ = 3000;
        return;
      }
      if (kingpin_.on) return;
      stopHarvestAll(false);  // FUN_005355a0 (ECX 0): ends "Ernte alles" silently, the beam goes off ...
      if (winch_) toggleWinch();  // FUN_00534cc0: the winch mode off (BEEP)
      // ... and on again: FUN_005366a0(0) beam point at (0, 0, 4900) in SARAC coordinates, FUN_00536700 puts the
      // mouse there (FUN_00492070 SetMousePosition: x = ((u + 2000) (W - 1) + 2000) / 4000,
      // y = H - ((f - 1500) (H - 1) + 3000) / 6000 - 1)
      const int W = 640, H = 480;
      mouseX_ = ((0 + 2000) * (W - 1) + 2000) / 4000;
      mouseY_ = H - ((4900 - 1500) * (H - 1) + 3000) / 6000 - 1;
      mouseWarp_ = true;
      lock_ = {};  // +0x18 = 0, +0x54.. = 0
      beam_ = true;
    }
  }
  if (beam_ != was) playOwn(Sfx::Beep, 0.4f);  // FUN_00459590 when DAT_00643ccc changed
}

void World::stopHarvestAll(bool report) {
  // FUN_005355a0: DAT_00643cf0 = 0, cf8 / 649d38 / cd8 = 0, list cleared (FUN_00425e50), beam off (DAT_00643ccc = 0);
  // with ECX != 0 (only the tick FUN_00533d40) and DAT_006439cc: 205 "Es gibt keinen Platz mehr" / 204 "in der
  // Ladebucht" (3000 ms)
  const bool noSpace = harvestAll_.noSpace;
  harvestAll_ = {};
  beam_ = false;
  if (report && noSpace) {
    message_ = catalog_.text(205) + "\n" + catalog_.text(204);
    nextMessageMs_ = 3000;
  }
}

bool World::harvestAllStart() {
  // FUN_00535150. Silent: capsule (+0x388), autopilot (+0x30C), destroyed (+0x190), an open screen (DAT_005dbd40 != 1:
  // the keys reach the world only in the sea view here); silent running (+0x270, FUN_004bdca0)
  if (inCapsule() || autopilot_ || destroyed() || silentBlocks()) return false;
  auto say = [this](int a, int b) {
    message_ = catalog_.text(a) + (b >= 0 ? "\n" + catalog_.text(b) : std::string());
    nextMessageMs_ = 3000;
    return false;
  };
  if (std::lround(sub_.speed) != 0 || std::lround(sub_.vertSpeed) != 0) return say(140, 141);  // +0x154 / +0x21C
  const int above = terrain_ ? int(sub_.pos.y - groundHeight(sub_.pos.x, sub_.pos.z)) : 0;
  if (above > 4000) return say(116, 117);                                                       // +0x218
  if (ship_ && life_.outOfEnergy(*ship_)) return say(118, 119);                                 // +0x380
  if (towedBy_) return say(3, -1);  // +0x1BC (towed): "SARAC wird abgeschleppt"
  if (flyer_.on) return false;                                                                  // DAT_0064ea88
  // 5 x 5 cells around the SARAC (x outer, z inner): ground objects (0x270B) of the classes 1, 2, 4..10 inside the
  // beam field FUN_004c3780: forward 1500 - r .. 7500 + r, sideways -2000 - r .. 2000 + r (r = +0x18) along the
  // horizontal heading; put at the head of the list DAT_00643b98 (FUN_00425cb0 -> FUN_004256b0) without a cargo test.
  // The cell lists are filled at their head too (FUN_0054ca20 -> FUN_0053def0 -> FUN_00425cb0) while FUN_00548ce0
  // creates the objects of a cell (type ids 0..255, then the count): the harvest list starts with the last cell
  // scanned, inside a cell in the order of creation
  std::vector<Spawn> sp;
  spawnsNear(sp, 2);
  const float fx = std::sin(sub_.yaw), fz = std::cos(sub_.yaw);
  std::vector<std::pair<std::pair<int, int>, long long>> found;
  for (const Spawn& s : sp) {
    if (s.decor || !s.model || !s.item || s.item->kind == "Metal") continue;
    const float r = float(s.model->ob.radius), dx = s.pos.x - sub_.pos.x, dz = s.pos.z - sub_.pos.z;
    const float f = dx * fx + dz * fz, u = dx * fz - dz * fx;
    if (f < 1500 - r || f > 7500 + r || u < -2000 - r || u > 2000 + r) continue;
    found.push_back({{int(worldToCellX(s.pos.x)), int(worldToCellZ(s.pos.z))}, s.key});
  }
  std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
  if (found.empty()) return say(142, -1);  // "Nichts zu ernten"
  for (const auto& f : found) harvestAll_.list.push_back(f.second);
  harvestAll_.phase = 1;  // DAT_00643cf0 = 1, beam on
  lock_ = {};             // FUN_00536850 with DAT_00643cf0: in_ECX[6] = 0
  harvestAll_.hasCur = false;
  harvestAll_.noSpace = false;  // DAT_006439cc = 0
  beam_ = true;
  // FUN_00536780: the beam point starts at SARAC + horizontal heading (+0x80 / +0x88, 1024), on the ground
  harvestAll_.point = {sub_.pos.x + fx * 1024.0f, 0, sub_.pos.z + fz * 1024.0f};
  harvestAll_.point.y = groundHeight(harvestAll_.point.x, harvestAll_.point.z);
  return true;
}

bool World::harvestAllNext() {
  // FUN_00535430 (every tick from FUN_00533d40): goes on only while not in the capsule / autopilot / destroyed, at rest
  // (+0x154 = +0x21C = 0) and with energy (+0x380); not the height
  if (harvestAll_.phase == 0 || inCapsule() || autopilot_ || destroyed()) return false;
  if (std::lround(sub_.speed) != 0 || std::lround(sub_.vertSpeed) != 0) return false;
  if (ship_ && life_.outOfEnergy(*ship_)) return false;
  if (flyer_.on) return true;
  if ((harvestAll_.phase == 1 || harvestAll_.phase == 2) && harvestAll_.hasCur) return true;
  while (!harvestAll_.list.empty()) {
    const long long key = harvestAll_.list.front();
    harvestAll_.list.erase(harvestAll_.list.begin());
    Spawn s;  // FUN_00535650: an object that left the terrain meanwhile is no longer in the list
    if (collected_.count(key) || !findSpawn(key, s)) continue;
    if (catchFits(*s.item)) {  // FUN_00410310(.., 0, 1, 0): test without message
      harvestAll_.cur = key;
      harvestAll_.hasCur = true;
      harvestAll_.phase = 1;
      return true;
    }
    harvestAll_.noSpace = true;  // DAT_006439cc = 1
  }
  return false;
}

void World::startFlyer(const Spawn& s) {
  // FUN_0054d230: a "used" copy of the object (FUN_0054d030, direction (0, 0, 1024)) becomes DAT_0064ea88;
  // FUN_0054cd80 takes the ground object out of the terrain. FUN_004ac380 / FUN_004ab780 (type 0x7C): network.
  flyer_ = {};
  flyer_.on = true;
  flyer_.key = s.key;
  flyer_.item = s.item;
  flyer_.model = s.model;
  flyer_.pos = s.pos;
  for (const Carcass& c : carcasses_)
    if (c.key == s.key) { flyer_.carcass = true; flyer_.data = c; }
  collected_.insert(s.key);
  if (s.key < 0) syncCarcasses();
  // reported to the server (original: FUN_004ac380 type 0x7C); carcasses as well (A259)
  pickups_.push_back({s.key, s.item ? s.item->id : -1});
}

bool World::spawnByKey(long long key, int& itemId, Vec3& pos) const {
  if (key < 0 || !terrain_) return false;
  const long long ci = key / (256 * 64);
  if (ci >= (long long)terrain_->width * terrain_->depth) return false;
  const int cx = int(ci % terrain_->width), cz = int(ci / terrain_->width);
  // the centre of that cell: spawnsNear with radius 0 walks exactly this cell
  const Vec3 c{cellToWorldX(float(cx) + 0.5f), 0, cellToWorldZ(float(cz) + 0.5f)};
  std::vector<Spawn> sp;
  spawnsNear(sp, 0, false, &c);
  for (const Spawn& s : sp)
    if (s.key == key && !s.decor && s.item) {
      itemId = s.item->id;
      pos = s.pos;
      return true;
    }
  return false;
}

void World::updateFlyer() {
  if (!flyer_.on) return;
  // FUN_00533d40 0x5340f0..: target T = SARAC + 200 forward (+0x80) - 200 up (+0x8C); the object moves by
  // (T - P) * 20 >> 9 per 20-ms tick; |P - T| < 200 (FUN_00575e72) -> into the cargo (FUN_00410310(.., 1, 1, 1))
  const int* f = sub_.fwdRow();
  const int* u = sub_.upRow();
  const float tx = sub_.pos.x + float((f[0] * 200 - u[0] * 200) >> 10);
  const float ty = sub_.pos.y + float((f[1] * 200 - u[1] * 200) >> 10);
  const float tz = sub_.pos.z + float((f[2] * 200 - u[2] * 200) >> 10);
  Vec3& p = flyer_.pos;
  p.x += float((int(tx - p.x) * 20) >> 9);
  p.y += float((int(ty - p.y) * 20) >> 9);
  p.z += float((int(tz - p.z) * 20) >> 9);
  const float dx = p.x - tx, dy = p.y - ty, dz = p.z - tz;
  if (std::sqrt(dx * dx + dy * dy + dz * dz) >= 200.0f) {
    // FUN_005414c0: lifted by the deepest ground penetration of its box corners (direction (0, 0, 1024))
    if (flyer_.model && terrain_) {
      const auto& ob = flyer_.model->ob;
      float pen = 0;
      for (int cx : {ob.minX, ob.maxX})
        for (int cz : {ob.minZ, ob.maxZ})
          pen = std::max(pen, groundHeight(p.x + float(cx), p.z + float(cz)) - (p.y + float(ob.minY)));
      p.y += pen;
    }
    return;
  }
  flyer_.on = false;
  const CatalogItem& item = *flyer_.item;
  size_t slot = 0;
  int b = -1;
  if (player_) {
    // FUN_00410310: the new object (FUN_00410910: template clone, goods FUN_0042d6b0 with fill 300 = param 15 of
    // FUN_0042a080, i.e. full for 1x1 and half for 2x1; damage 0 via vtable +0x170) first goes into an object of the
    // cargo that accepts it (goods vtable +0xE0 = FUN_0042dec0: same kind +0x34, same order flag +0xC8, fill sum <=
    // capacity - bay order), otherwise to a free place of its shape
    b = cargo::addCaught(*player_, catalog_, item);
  } else if (cargo_) {
    auto free = std::find(cargo_->begin(), cargo_->end(), -1);
    if (free != cargo_->end()) { *free = item.id; b = int(free - cargo_->begin()); }
  }
  if (b < 0) {
    // no place: 203 "Kein Platz" / 204 "in der Ladebucht" (3000 ms), FUN_00521ab0(type, .., 0, 1000, 0, 1): dropped
    // as a salvage object 100 cm below the SARAC
    message_ = catalog_.text(203) + "\n" + catalog_.text(204);
    nextMessageMs_ = 3000;
    Carcass c = flyer_.carcass ? flyer_.data : Carcass{flyer_.item, flyer_.model, {}, 0.0f, 0};
    c.key = nextCarcassKey_--;
    c.full = false;
    dropFromSub(c);
    return;
  }
  slot = size_t(b);
  if (flyer_.carcass && player_) {  // beacon: its data travel in the cargo attributes (cargo::beacon*)
    const Carcass& c = flyer_.data;
    if (c.beaconPoints >= 0) {
      cargo::sync(*player_);
      player_->cargoDamage[slot] = c.beaconPoints;
      player_->cargoPacked[slot] = c.beaconHome | (c.beaconBanned << 8);
    } else if (c.damage > 0) {  // dropped device keeps its damage (+0x28)
      cargo::sync(*player_);
      player_->cargoDamage[slot] = c.damage;
    }
  }
  // success: no message (FUN_00430ef0 refreshes an open cargo screen)
}

void World::updateHarvestAll() {
  // FUN_00536850 with DAT_00643cf0 != 0 (only while the beam is on, DAT_00643ccc)
  HarvestAll& h = harvestAll_;
  if (!beam_ || !h.hasCur || (h.phase != 1 && h.phase != 2)) return;
  Spawn s;
  if (collected_.count(h.cur) || !findSpawn(h.cur, s)) { h.hasCur = false; return; }  // FUN_00535650
  if (h.phase == 1) {
    // pull: d = object - point (FUN_00576028 before the step); < 300 -> BEEP, phase 2, DAT_00643cf4 = now, point =
    // object; else point += d * 40000 / 1000 >> 10 in x / z, y = ground (terrain vtable +0x6C)
    const Vec3 d = s.pos - h.point;
    if (std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z) < 300.0f) {
      playOwn(Sfx::Beep, 0.4f);
      h.phase = 2;
      h.start = clockMs_;
      h.point = s.pos;
      return;
    }
    h.point.x += float((int(d.x) * 40000 / 1000) >> 10);
    h.point.z += float((int(d.z) * 40000 / 1000) >> 10);
    h.point.y = groundHeight(h.point.x, h.point.z);
    return;
  }
  h.point = s.pos;  // 2: on the object (+0x54 = 1, DAT_00643cd8 = object), 1000 ms (0x3E9)
  if (clockMs_ - h.start < 1001) return;
  h.phase = 3;  // DAT_00643cf8 = 0
  h.hasCur = false;
  if (catchFits(*s.item)) startFlyer(s);  // FUN_00410310(.., 0, 1, 0): test without message
}

void World::updateCatch() {
  // FUN_00533d40: "Ernte alles" goes on or ends (FUN_00535430 / FUN_005355a0 with report), then the caught object,
  // then FUN_00536850 (beam on and DAT_00643cf0). Before: the player tick FUN_004b66a0 switches the beam off above
  // 4000 cm over the ground (+0x218, in_ECX[0x86]); the destruction FUN_004be760 does so too.
  if (beam_ && (destroyed() || (terrain_ && sub_.pos.y - groundHeight(sub_.pos.x, sub_.pos.z) > 4000.0f))) beam_ = false;
  if (harvestAll_.phase != 0 && !harvestAllNext()) stopHarvestAll(true);
  updateFlyer();
  if (beam_ && harvestAll_.phase != 0) updateHarvestAll();
}

std::string World::harvest(bool all) {
  if (all) {  // FUN_00460460 -> FUN_00535610: start (a started run ends the winch mode, FUN_00534cc0), or (running)
              // end without message
    if (harvestAll_.phase == 0) {
      if (harvestAllStart() && winch_) toggleWinch();
    }
    else stopHarvestAll(false);
    return "";
  }
  // FUN_00460180 with the beam on: "Ernte alles" running -> 576 (3000 ms); else FUN_00537e60(1, 1, 1)
  if (!beam_) return "";
  if (harvestAll_.phase != 0) {
    message_ = catalog_.text(576);
    nextMessageMs_ = 3000;
    return "";
  }
  if (flyer_.on) return "";  // DAT_0064ea88: one object at a time
  playOwn(Sfx::Beep, 0.4f);  // FUN_00459590 at the player
  // objects of the cell list at the beam point (FUN_0054b470 / FUN_0054b4e0, FUN_004b0f80) of the classes 1, 2, 4..10;
  // FUN_00410310(.., 0, 1, 1) tests each: no place -> 203 / 204 (3000 ms); the first that fits flies (the remembered
  // list +0x6C stays empty: nothing writes it, so the first fitting object is taken)
  std::vector<Spawn> sp;
  spawnsNear(sp, 2);
  for (const Spawn& s : sp) {
    if (!beamCatchable(s)) continue;
    if (!catchFits(*s.item)) {
      message_ = catalog_.text(203) + "\n" + catalog_.text(204);
      nextMessageMs_ = 3000;
      continue;
    }
    startFlyer(s);
    return "";
  }
  return "";
}

bool World::nearestSpawn(Vec3& pos) const {
  std::vector<Spawn> sp;
  spawnsNear(sp, 3);
  float best = 1e30f;
  for (const Spawn& s : sp) {
    const Vec3 d = s.pos - sub_.pos;
    const float dd = d.x * d.x + d.y * d.y + d.z * d.z;
    if (dd < best) { best = dd; pos = s.pos; }
  }
  return best < 1e30f;
}

void World::teleportSub(Vec3 p) {
  sub_.pos = p;
  updateCamera();
}

std::string World::beamInfo(const OwnTexts& t) const {
  if (!beam_) return "";
  std::vector<Spawn> sp;
  spawnsNear(sp, 2);
  const Spawn* bs = nullptr;
  for (const Spawn& s : sp)
    if (beamCatchable(s)) { bs = &s; break; }
  Vec3 p;
  if (!beamPoint(p)) return t.get("hint.beam.view");
  if (!bs) return t.get("hint.beam.none");  // own hint line (A03)
  const Vec3 d = bs->pos - sub_.pos;
  return t.get("hint.beam.target",
               {bs->item->name, std::to_string(std::lround(std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z) / 100))});
}

}  // namespace sarac
