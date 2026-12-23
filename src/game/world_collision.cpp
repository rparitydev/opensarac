// World (game/world.h), collisions, the terrain scan and messages.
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

// vtable +0x1C of the faceted objects = FUN_004b0fd0: the point into object coordinates (rows +0x98 / +0x8C / +0x80,
// >> 10) and the model box FUN_004b1550 (+0x14..+0x24 min / max), then the box list +0xD0 (tag 0x88, A195). The building stands with its lowest point on the ground at its origin (type 4 vtable +0x28 FUN_004b04e0) -
// the original levels no terrain, so a ground point on a slope may lie below the box as there.
bool World::insideInstance(int idx, const Vec3& p) const {
  if (idx < 0 || idx >= int(instances_.size()) || !instances_[size_t(idx)].model) return false;
  const Instance& in = instances_[size_t(idx)];
  const ObModel& b = in.model->ob;
  const Vec3 l = in.toLocal(Vec3{p.x - in.pos.x, p.y - in.pos.y, p.z - in.pos.z});
  return l.x >= b.minX && l.x <= b.maxX && l.y >= b.minY && l.y <= b.maxY && l.z >= b.minZ && l.z <= b.maxZ &&
         b.inBoxList(int(std::floor(l.x)), int(std::floor(l.y)), int(std::floor(l.z)));
}

// FUN_00512d40: a segment against an object - FUN_004b1240: the segment clipped against the model box (FUN_004b15a0),
// then against a box of the list +0xD0 when the model has one
bool World::segmentHitsInstance(int idx, const Vec3& a, const Vec3& b) const {
  if (idx < 0 || idx >= int(instances_.size()) || !instances_[size_t(idx)].model) return false;
  const ObModel& m = instances_[size_t(idx)].model->ob;
  const float lo[3] = {float(m.minX), float(m.minY), float(m.minZ)}, hi[3] = {float(m.maxX), float(m.maxY), float(m.maxZ)};
  if (!segmentHitsBox(idx, a, b, lo, hi)) return false;
  if (m.boxes.empty()) return true;
  for (const ObBox& x : m.boxes) {  // FUN_004b1240: then a box of the list +0xD0 (tag 0x88, A195)
    const float blo[3] = {float(x.minX), float(x.minY), float(x.minZ)}, bhi[3] = {float(x.maxX), float(x.maxY), float(x.maxZ)};
    if (segmentHitsBox(idx, a, b, blo, bhi)) return true;
  }
  return false;
}

// FUN_00512d40 (FUN_00518550 with param_3 = 1: refinery unit FUN_00511590, tower FUN_00559990): the model box
// (FUN_004b1240), then the column under the building (FUN_005128f0, ECX = the main object): x / z -517..517 in object
// coordinates, y from the lowest terrain height (vtable +0x6C) of the points (+-517, 0, +-517) - object y up to +0xC4
// (lowest model y); FUN_004b15a0 clips the segment against it
bool World::segmentHitsBuilding(int idx, const Vec3& a, const Vec3& b) const {
  if (segmentHitsInstance(idx, a, b)) return true;
  if (idx < 0 || idx >= int(instances_.size()) || !instances_[size_t(idx)].model) return false;
  const Instance& in = instances_[size_t(idx)];
  float g = 1e30f;
  for (const float x : {-517.0f, 517.0f})
    for (const float z : {-517.0f, 517.0f}) g = std::min(g, groundHeight(x, z));  // absolute points (asm 0x5128f0)
  const float lo[3] = {-517.0f, g - in.pos.y, -517.0f}, hi[3] = {517.0f, float(in.model->ob.minY), 517.0f};
  return segmentHitsBox(idx, a, b, lo, hi);
}

// The terrain walk FUN_00544ca0 -> FUN_00544f80 (A140): its first pass (DAT_0064ea8c = 0) prepares the objects of the
// cells (FUN_00548760 -> FUN_00547f10 -> object vtable +4), so the cells' order is the order of new point lights.
// View polygon DAT_00643f08 (FUN_00544ca0, asm 0x544dd4..0x544f28): with the forward row (fx, fy, fz) of the camera
// (DAT_006428f0..f8, scale 1024) and the half side R (terrain +0x6C = DAT_00620378 * DAT_006202b0):
//   |fy| > 900: a = 0, b = R; else L = FUN_00575e72(fx, fz, 0), a = MulDiv(fx, R, L), b = MulDiv(fz, R, L)
//   corners camera + (a - b, a + b), (a + b, b - a), (b - a, -a - b), (-a - b, a - b): a square of half side R
//   around the camera, turned to the heading (no view cone)
// FUN_00544f80: rows along x when |fz| < |fx| (else along z), from the corner with the largest x (z); the two chains
// to the opposite corner (first strict minimum / maximum) go through FUN_00538b00 (cells cut by an edge, z rows in
// "z' = (z >> s) + 1", the terrain's mirrored row index DAT + 0x3C - z') into the buffer DAT_0064a8e0 (callbacks
// FUN_0053a910 / 9b0 / a50 / af0: row index |key - first key|, minimum / maximum, unset -30000); rows = the smaller
// count. Row order and walkers (split only when the camera column lies strictly inside the row's extent):
//   x rows (z walkers FUN_0053add0 / ae60 ascending z', FUN_0053aef0 / af80 descending), k = (cam z >> s) + 1:
//     fz < 0: [min..k-1] ascending, then [k..max] descending; without split [min..max] ascending
//     fz >= 0: [k+1..max] descending, then [min..k] ascending; without split [min..max] descending
//     rows from the corner: fx < 0 ascending x, else descending x
//   z rows (x walkers FUN_0053ab90 / ac20 ascending, FUN_0053acb0 / ad40 descending), k = cam x >> s:
//     fx < 0: [min..k-1] ascending, then [k..max] descending; without split ascending
//     fx >= 0: [k+1..max] descending, then [min..k] ascending; without split descending
//     rows from the corner: fz < 0 ascending z, else descending z
namespace {
constexpr int kScanUnset = -30000;  // 0xFFFF8AD0 (FUN_0053a8e0)
}

std::vector<std::array<int, 2>> World::terrainScan(int camX, int camZ, int fwdX, int fwdY, int fwdZ, int range, int shift) {
  int a, b;
  if (std::abs(fwdY) > 900) {
    a = 0;
    b = range;
  } else {
    const int len = fx::length3(fwdX, fwdZ, 0);
    a = fx::mulDiv(fwdX, range, len);
    b = fx::mulDiv(fwdZ, range, len);
  }
  const int P[4][2] = {{camX + a - b, camZ + a + b}, {camX + a + b, camZ + b - a}, {camX + b - a, camZ - a - b},
                       {camX - a - b, camZ + a - b}};
  const bool xRows = std::abs(fwdZ) < std::abs(fwdX);
  const int ax = xRows ? 0 : 1;  // the row axis
  int hi = 0, lo = 0;            // DAT_00643ef0 / DAT_00643ef8
  for (int k = 1; k < 4; ++k) {
    if (P[k][ax] < P[lo][ax]) lo = k;
    else if (P[hi][ax] < P[k][ax]) hi = k;
  }
  std::vector<int> side[2];  // [0] maximum (DAT_0064e8e8 = 0), [1] minimum
  int count[2] = {0, 0};
  for (int pass = 0; pass < 2; ++pass) {
    const int sd = pass == 0 ? 1 : 0;  // first the minimum
    std::vector<int>& row = side[sd];
    row.assign(0x800, kScanUnset);
    int base = kScanUnset, cnt = 0;
    // x rows: key = x cell, value = z'; z rows: key = z', value = x cell (callback ECX = flag, EDX = x, stack = z')
    auto cb = [&](int flag, int x, int zp) {
      const int key = xRows ? x : zp, val = xRows ? zp : x;
      if (flag == 0 && base == kScanUnset) {
        base = key;
        cnt = 1;
        row[0] = val;
        return;
      }
      const int idx = std::abs(key - base);
      if (idx >= 0x800) return;  // logged by the original
      if (idx >= cnt) cnt = idx + 1;
      int& v = row[size_t(idx)];
      if (v == kScanUnset || (sd == 1 ? v > val : v < val)) v = val;
    };
    // FUN_00538b00 (x0, z0, x1, z1, callback)
    auto edge = [&](int x0, int z0, int x1, int z1) {
      const int cx0 = x0 >> shift, cz0 = (z0 >> shift) + 1, cx1 = x1 >> shift, cz1 = (z1 >> shift) + 1;
      auto between = [](int v, int p, int q) { return (v >= p && v <= q) || (v >= q && v <= p); };
      cb(0, cx0, cz0);
      cb(1, cx1, cz1);
      if (cx0 != cx1) {
        const int step = cx1 > cx0 ? 1 : -1, end = cx1 + step;
        for (int e = cx0 - 1; e + 1 != end; e += step) {
          const int X = (e + 1) * (1 << shift);
          const int z = ((z0 + fx::mulDiv(X - x0, z1 - z0, x1 - x0)) >> shift) + 1;
          if (!between(z, cz0, cz1)) continue;
          if (between(e, cx0, cx1)) cb(2, e, z);
          cb(2, e + 1, z);
        }
      }
      if (cz0 != cz1) {
        const int step = cz1 > cz0 ? 1 : -1, end = cz1 + step;
        for (int e = cz0 + 1; e - 1 != end; e += step) {
          const int Z = (e - 1) * (1 << shift);
          const int x = (x0 + fx::mulDiv(Z - z0, x1 - x0, z1 - z0)) >> shift;
          if (!between(x, cx0, cx1)) continue;
          cb(2, x, e - 1);
          if (between(e, cz0, cz1)) cb(2, x, e);
        }
      }
    };
    // x rows: the minimum chain forward (p + 1), the maximum chain backward; z rows the other way round
    const bool forward = xRows ? sd == 1 : sd == 0;
    for (int p = hi; p != lo;) {
      const int q = forward ? (p + 1) % 4 : (p + 3) % 4;
      edge(P[p][0], P[p][1], P[q][0], P[q][1]);
      p = q;
    }
    count[sd] = cnt;
  }
  const int rows = std::min(std::min(count[0], count[1]), 0x800);  // > 0x7FF: "TerrainScanBuffer overflow"
  std::vector<std::array<int, 2>> out;
  // a walker over the cells of a row: along z' (x rows) or x (z rows), from `from` to `to` inclusive
  auto walk = [&](int rowKey, int from, int to) {
    if (from == kScanUnset || to == kScanUnset) return;  // (not reached with a closed polygon)
    const int stp = to >= from ? 1 : -1;
    for (int v = from;; v += stp) {
      if (xRows) out.push_back({rowKey, v - 1});
      else out.push_back({v, rowKey - 1});
      if (v == to) break;
    }
  };
  auto asc = [&](int rowKey, int lo2, int hi2) { if (hi2 >= lo2) walk(rowKey, lo2, hi2); };
  auto desc = [&](int rowKey, int lo2, int hi2) { if (hi2 >= lo2) walk(rowKey, hi2, lo2); };
  const int base = xRows ? P[hi][0] >> shift : (P[hi][1] >> shift) + 1;
  const int k = xRows ? (camZ >> shift) + 1 : camX >> shift;  // camera column in the row
  const bool negRow = xRows ? fwdX < 0 : fwdZ < 0;                 // rows from the far end of the buffer
  const bool negCol = xRows ? fwdZ < 0 : fwdX < 0;                 // within a row
  for (int i = 0; i < rows; ++i) {
    const int r = negRow ? rows - 1 - i : i;
    const int key = base - r, mn = side[1][size_t(r)], mx = side[0][size_t(r)];
    const bool split = mn < k && k < mx;
    if (negCol) {
      if (split) { asc(key, mn, k - 1); desc(key, k, mx); }
      else asc(key, mn, mx);
    } else {
      if (split) { desc(key, k + 1, mx); asc(key, mn, k); }
      else desc(key, mn, mx);
    }
  }
  return out;
}

// FUN_00548290: corners (0, 0, 0), (w, h, R), (w, -h, R), (-w, -h, R), (-w, h, R) of the view in camera space
// (w = DAT_005fe944 * R / DAT_006412a8, h = DAT_005fe948 * R / DAT_006412ac) turned to the world (FUN_004b3780) and
// moved by the camera; FUN_00548220 puts each on y = 0 (below 0: along the line from the camera); the bounding box
// starts inverted at the map's half sizes; reaching past the map edge makes it twice the map
std::array<int, 4> World::scanCullRect(const std::array<std::array<int, 3>, 5>& pts, const std::array<int, 3>& cam,
                                       int mapW, int mapD) {
  const int hx = mapW / 2, hz = mapD / 2;
  int maxX = -hx, maxZ = -hz, minX = hx, minZ = hz;  // DAT_006494b0 / b4 / b8 / bc
  for (const auto& p0 : pts) {
    int x = p0[0], z = p0[2];
    if (p0[1] < 0 && p0[1] != cam[1]) {  // FUN_00548220 (camera y < 0: assertion)
      const int dy = p0[1] - cam[1];
      x = cam[0] - int(int64_t(x - cam[0]) * cam[1] / dy);
      z = cam[2] - int(int64_t(z - cam[2]) * cam[1] / dy);
    }
    if (x <= minX) minX = x;
    if (z <= minZ) minZ = z;
    if (maxX <= x) maxX = x;
    if (maxZ <= z) maxZ = z;
  }
  if (maxZ > hz || minZ < -hz || maxX > hx || minX < -hx) {
    maxX = hx > 0 ? 2 * hx : hx / 2;
    maxZ = hz > 0 ? 2 * hz : hz / 2;
    minX = -hx < 1 ? -2 * hx : -hx / 2;
    minZ = -hz > 0 ? -hz / 2 : -2 * hz;
  }
  return {minX, minZ, maxX, maxZ};
}

// FUN_00512ed0 (ECX = the main refinery): four vertical segments at refinery x / z + (-0x202, +0x205),
// (-0x202, -0x204), (+0x203, -0x204), (+0x200, +0x205) (world axes, not rotated; asm 0x512ef0..0x512fae), from
// refinery y + lowest model y (+0xC4) down to the terrain height there (DAT_00643bd0 vtable +0x6C)
void World::refineryPillars(std::vector<RefineryPillars>& out) const {
  out.clear();
  static constexpr int kOff[4][2] = {{-0x202, 0x205}, {-0x202, -0x204}, {0x203, -0x204}, {0x200, 0x205}};
  for (const Instance& in : instances_) {
    if (!in.mainRefinery || !in.model) continue;
    RefineryPillars rp;
    rp.cx = in.pos.x;
    rp.cz = in.pos.z;
    {  // FUN_0054c390 for MAIN_REFINERY_DYNAMIC_FACETED_OBJECT (vtable +0xC = 4): the square +- radius +0x18
      const float cs = float(terrain_->cellSize), r = float(in.model->ob.radius);
      rp.cellSize = cs;
      rp.x0 = int(std::floor((in.pos.x - r) / cs));
      rp.x1 = int(std::floor((in.pos.x + r) / cs));
      rp.z0 = int(std::floor((in.pos.z - r) / cs));
      rp.z1 = int(std::floor((in.pos.z + r) / cs));
    }
    for (int i = 0; i < 4; ++i) {
      const float x = float(int(in.pos.x) + kOff[i][0]), z = float(int(in.pos.z) + kOff[i][1]);
      rp.top[i] = {x, float(int(in.pos.y) + in.model->ob.minY), z};
      rp.bottom[i] = {x, float(int(groundHeight(x, z))), z};
    }
    out.push_back(rp);
  }
}

bool World::segmentHitsBox(int idx, const Vec3& a, const Vec3& b, const float lo[3], const float hi[3]) const {
  const Instance& in = instances_[size_t(idx)];
  auto local = [&](const Vec3& p) { return in.toLocal(Vec3{p.x - in.pos.x, p.y - in.pos.y, p.z - in.pos.z}); };
  const Vec3 la = local(a), lb = local(b);
  const float p0[3] = {la.x, la.y, la.z}, d[3] = {lb.x - la.x, lb.y - la.y, lb.z - la.z};
  float t0 = 0, t1 = 1;
  for (int k = 0; k < 3; ++k) {  // slab test
    if (std::abs(d[k]) < 1e-6f) {
      if (p0[k] < lo[k] || p0[k] > hi[k]) return false;
      continue;
    }
    float ta = (lo[k] - p0[k]) / d[k], tb = (hi[k] - p0[k]) / d[k];
    if (ta > tb) std::swap(ta, tb);
    t0 = std::max(t0, ta);
    t1 = std::min(t1, tb);
    if (t0 > t1) return false;
  }
  return true;
}

// FUN_0054a240 per test point: the objects of its terrain cell (every object sits in all cells its extent overlaps,
// FUN_0054c6f0) with vtable +0x24 != 0 ("solid": STATIC/DYNAMIC/REFINERY_DYNAMIC_FACETED_OBJECT, BIG_GROUND_FACETED
// (BigObject), OBJECT_PIECE / SUBMARINE_PIECE (debris), MAAT, TRANSPORT_SHIP, ANIMAL_OBJECT (insideAnimal), not the
// mover itself); Manhattan pre-test |d|1 > (object +0x18 + mover +0x18) * 2 -> skip (FUN_005502d0; not for
// MAIN_REFINERY_DYNAMIC_FACETED_OBJECT), then vtable +0x1C = FUN_004b0fd0: the point in object coordinates (rows
// +0x98 / +0x8C / +0x80) inside the model box (FUN_004b1550) and, if the model has one, in a box of its list +0xD0
// (binary tag 0x88, Ob_ParseGeometry case -0x78; A195 - 67 models: city buildings, outposts, refinery, MAAT, ...)
bool World::insideObject(const Vec3& p, int moverRadius, int excludeBoat, int* hitInst) const {
  if (hitInst) *hitInst = -1;
  auto boxHit = [&](const Instance& in, const int box[6], int radius, bool pretest, const ObModel* list = nullptr) {
    const Vec3 d{p.x - in.pos.x, p.y - in.pos.y, p.z - in.pos.z};
    if (pretest && std::fabs(d.x) + std::fabs(d.y) + std::fabs(d.z) > float((radius + moverRadius) * 2)) return false;
    const Vec3 l = in.toLocal(d);
    if (!(l.x >= box[1] && l.x <= box[0] && l.y >= box[3] && l.y <= box[2] && l.z >= box[5] && l.z <= box[4])) return false;
    return !list || list->inBoxList(int(std::floor(l.x)), int(std::floor(l.y)), int(std::floor(l.z)));  // +0xD0
  };
  auto modelBox = [](const ObModel& b, int out[6]) {
    out[0] = b.maxX; out[1] = b.minX; out[2] = b.maxY; out[3] = b.minY; out[4] = b.maxZ; out[5] = b.minZ;
  };
  int box[6];
  for (size_t ii = 0; ii < instances_.size(); ++ii) {
    const Instance& in = instances_[ii];
    if (!in.model) continue;
    modelBox(in.model->ob, box);
    if (boxHit(in, box, in.model->ob.radius, !in.mainRefinery, &in.model->ob)) {
      if (hitInst) *hitInst = int(ii);
      return true;
    }
  }
  if (terrain_) {  // BigObject ground objects of the point's cell
    std::vector<Spawn> sp;
    spawnsNear(sp, 0, true, &p);
    for (const Spawn& s : sp) {
      if (!s.item || s.item->placeKind != "BigObject" || !s.model) continue;
      modelBox(s.model->ob, box);
      if (boxHit(spawnInstance(s), box, s.model->ob.radius, true, &s.model->ob)) return true;
    }
  }
  for (const Debris& d : debris_) {  // OBJECT_PIECE / SUBMARINE_PIECE: box of the piece's points
    if (d.pts.empty()) continue;
    int b[6] = {INT32_MIN, INT32_MAX, INT32_MIN, INT32_MAX, INT32_MIN, INT32_MAX};
    int r = 0;
    for (const auto& q : d.pts) {
      b[0] = std::max(b[0], q[0]); b[1] = std::min(b[1], q[0]);
      b[2] = std::max(b[2], q[1]); b[3] = std::min(b[3], q[1]);
      b[4] = std::max(b[4], q[2]); b[5] = std::min(b[5], q[2]);
      r = std::max(r, fx::length3(q[0], q[1], q[2]));
    }
    Instance in{nullptr, {float(d.pos[0]), float(d.pos[1]), float(d.pos[2])}, 1, 0, 0, 1};
    in.full = true;
    in.ax = Vec3{float(d.side[0]), float(d.side[1]), float(d.side[2])} * (1.0f / 1024);
    in.ay = Vec3{float(d.up[0]), float(d.up[1]), float(d.up[2])} * (1.0f / 1024);
    in.az = Vec3{float(d.dir[0]), float(d.dir[1]), float(d.dir[2])} * (1.0f / 1024);
    if (boxHit(in, b, r, true)) return true;
  }
  if (policeModel_) {  // MAAT
    modelBox(policeModel_->ob, box);
    for (size_t bi = 0; bi < police_.boats().size(); ++bi) {
      const PoliceBoat& b = police_.boats()[bi];
      if (!b.active || int(bi) == excludeBoat) continue;
      Instance in{policeModel_, b.pos, 1, 0, 0, 1};
      in.full = true;
      in.ax = Vec3{float(b.side[0]), float(b.side[1]), float(b.side[2])} * (1.0f / 1024);
      in.ay = Vec3{float(b.up[0]), float(b.up[1]), float(b.up[2])} * (1.0f / 1024);
      in.az = b.dir;
      if (boxHit(in, box, policeModel_->ob.radius, true, &policeModel_->ob)) return true;
    }
  }
  if (transportModel_) {  // TRANSPORT_SHIP
    modelBox(transportModel_->ob, box);
    for (const Transport& t : transports_) {
      const Instance in{transportModel_, t.pos, std::cos(t.yaw), std::sin(t.yaw), -std::sin(t.yaw), std::cos(t.yaw)};
      if (boxHit(in, box, transportModel_->ob.radius, true, &transportModel_->ob)) return true;
    }
  }
  return false;
}

bool World::insideAnimal(const Vec3& p) const {
  // animal objects (vtable 0x58A3A4 +0x1C = FUN_004b0fd0, same box test) in their frame (FUN_00402b60)
  for (const AnimalPos& ap : animalsNear(25000)) {
    const Model* am = animalModels_[size_t(animals_.animals()[size_t(ap.index)].type)];
    if (!am) continue;
    const ObModel& b = am->ob;
    for (const Vec3& mp : animalMembers(ap.index)) {  // schools: FUN_00407230 tests every member
      const Vec3 d{p.x - mp.x, p.y - mp.y, p.z - mp.z};
      const Vec3 sd = ap.side(), up = ap.up();  // rows +0x98 / +0x8C / +0x80 (FUN_004b0fd0)
      const float lx = sd.x * d.x + sd.y * d.y + sd.z * d.z, ly = up.x * d.x + up.y * d.y + up.z * d.z,
                  lz = ap.dir.x * d.x + ap.dir.y * d.y + ap.dir.z * d.z;
      if (lx >= b.minX && lx <= b.maxX && ly >= b.minY && ly <= b.maxY && lz >= b.minZ && lz <= b.maxZ &&
          b.inBoxList(int(std::floor(lx)), int(std::floor(ly)), int(std::floor(lz)))) {
        hitAnimal_ = ap.index;
        return true;
      }
    }
  }
  return false;
}

void World::animalCollision() {
  // FUN_004b66a0 0x4b768e..0x4b770d: hit object of kind 4 (vtable +0xC) cast to the attack animal (+0x20C), state
  // +0x22 == 1 and no network target (+0xA6 == 0) -> Player vtable +0x48(DAT_006427d8, 0xC, DamagePts (+0x3E),
  // face) and animal vtable +0x4C(now, 1) = end of the attack (FUN_00404810). The impact damage and the stop of
  // the SARAC are the common object collision (Submarine::update).
  const int i = hitAnimal_;
  hitAnimal_ = -1;
  if (i < 0 || i >= int(animals_.animals().size())) return;
  Animal& an = animals_.animals()[size_t(i)];
  if (an.state != 1 || an.target != 0 || !ship_) return;
  const AnimalType& ty = animals_.types()[size_t(an.type)];
  const Model* am = animalModels_[size_t(an.type)];
  int face = 0;
  if (am) {  // FUN_00520650 (vtable +0x44): face of the animal box crossed by centre -> q (FUN_004b15a0)
    const ObModel& b = am->ob;
    AnimalPos ap{-1, {}, 0};
    for (const AnimalPos& a : animalsNear(25000))
      if (a.index == i) ap = a;
    if (ap.index == i) {
      const double cp = std::cos(sub_.pitch);
      const double f[3] = {std::sin(sub_.yaw) * cp, std::sin(sub_.pitch), std::cos(sub_.yaw) * cp};
      // the segment centre -> q = player - fwd * 2 * radius (+0x18) leaves the box through the face it crosses first
      // (shared with the server's referee)
      const int sp[3] = {int(std::lround(sub_.pos.x)), int(std::lround(sub_.pos.y)), int(std::lround(sub_.pos.z))};
      const int sf[3] = {int(std::lround(f[0] * 1024)), int(std::lround(f[1] * 1024)), int(std::lround(f[2] * 1024))};
      const int apos[3] = {int(std::lround(ap.pos.x)), int(std::lround(ap.pos.y)), int(std::lround(ap.pos.z))};
      const int adir[3] = {int(std::lround(ap.dir.x * 1024)), int(std::lround(ap.dir.y * 1024)),
                           int(std::lround(ap.dir.z * 1024))};
      face = chase::hitFace(sp, sf, apos, adir, b);
    }
  }
  // A283: online the server referees the collision and deals the damage (a hit from station 0, type 0xC);
  // the end goes to it marked as the collision
  if (!netRefineries_) damageShip(ty.damagePts, face, 0xC);
  animalEndCollision_ = true;
  endAttack(an, uint32_t(clockMs_));  // vtable +0x4C(now, 1) = FUN_00404810
  animalEndCollision_ = false;
}

std::string World::popMessage() {
  // FUN_0043a880: a different text replaces the window together with its kind and callback
  if (sellQuestion_ >= 0 && !message_.empty() && message_ != sellQuestionText_) sellQuestion_ = -1;
  std::string m = std::move(message_);
  message_.clear();
  messageMs_ = nextMessageMs_;
  nextMessageMs_ = 3000;
  messageSilent_ = nextMessageSilent_;
  nextMessageSilent_ = false;
  return m;
}

void World::playMessageSound() {
  if (mixer_) mixer_->play(Sfx::Warning, 0.8f);  // FUN_0043a880 -> FUN_00459790(0x12), EDX 0
}

void World::setSubYaw(float r) {
  sub_.setAngles(r, sub_.pitch, sub_.roll);
  updateCamera();
}

std::string World::dockHint(const OwnTexts& t) const {
  const DockState s = dockState();
  if (s.city < 0 || s.distance > 40000) return {};
  const int deg = int(std::lround(s.bearing * 57.2958f));
  const std::string name = s.city < int(cities_.size()) ? cities_[size_t(s.city)].name : std::string();
  const std::string dir = std::abs(deg) <= 5 ? t.get("hint.dock.ahead")
                                             : t.get(deg > 0 ? "hint.dock.right" : "hint.dock.left",
                                                     {std::to_string(std::abs(deg))});
  return t.get("hint.dock", {name, std::to_string(std::lround(s.distance / 100)), dir,
                             s.inReach && s.facing <= 0.5f ? t.get("hint.dock.turn") : std::string()});
}

}  // namespace sarac
