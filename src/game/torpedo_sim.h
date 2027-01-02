// The flight of a torpedo / harpoon as shared code: World's torpedo tick (updateTorpedoes) and the
// server, which flies the tower and police torpedoes itself. Original: unguided torpedo
// FUN_005244d0 (+10 per 20-ms tick up to the maximum, step = mean of old / new speed * 20 / 1000, pos += dir * step),
// harpoon FUN_005231f0 (+40, step = speed * 20 / 1000), guided torpedo FUN_00524960 (+40; the direction row +0x80
// turns towards the target by at most sin1024(2) per tick, rows +0x8C / +0x98 rebuilt; integer position
// pos += (dir * step) >> 10). The hold at the launching ship (FUN_00525340, weapon_rules::kHoldMs) and the choice of
// the aim mode (+0x230, chaff / docking device) stay with the caller; the aim offset of the mode is applied here.
// Box points of a mover of type 4 (FUN_0054a240: eight corners, the nose, the centre) and the box test of a SARAC
// (vtable +0x1C, Submarine::insideBox) / its hit face (vtable +0x44 FUN_00520650 -> FUN_004b15a0).
#pragma once
#include <cmath>

#include "core/fixmath.h"
#include "game/tick.h"
#include "game/weapon_rules.h"
#include "render/raster.h"

namespace sarac::torpedo_sim {

struct Flight {
  Vec3 pos, dir;
  float yaw = 0;
  int speed = 0, maxSpeed = 6000, travelled = 0, range = 0;  // +0x154 / +0x158 / +0x214 / +0x218
  int ageMs = 0;  // +0x234: the guidance starts after weapon_rules::kHoldMs
  // guided tick FUN_00524960 (integers): direction / up / side rows +0x80 / +0x8C / +0x98, aim mode +0x230
  bool rows = false;
  int dI[3] = {0, 0, 1024}, uI[3] = {0, 1024, 0}, sI[3] = {1024, 0, 0};
  int aim = 0;
};

// one 20-ms step after the hold; target = the aim point of a guided one (nullptr: no target, it flies straight on);
// returns the step length added to travelled
inline int step(Flight& t, bool guided, bool harpoon, const Vec3* target) {
  int step;
  if (harpoon) {
    if (t.speed < t.maxSpeed) t.speed += weapon_rules::kGuidedAccel;
    step = perTick(t.speed);
    t.pos = t.pos + t.dir * float(step);  // FUN_004b07d0
  } else if (!guided) {
    int v = t.speed;
    if (v < t.maxSpeed) {
      t.speed = std::min(t.maxSpeed, v + weapon_rules::kUnguidedAccel);
      v = (v + t.speed) / 2;
    }
    step = perTick(v);
    t.pos = t.pos + t.dir * float(step);  // FUN_004b07d0
  } else {
    if (t.speed < t.maxSpeed) t.speed += weapon_rules::kGuidedAccel;
    step = perTick(t.speed);
    if (!t.rows) {  // rows of the object (+0x80 / +0x8C / +0x98, 1024)
      t.rows = true;
      int d[3] = {int(std::lround(t.dir.x * 1024)), int(std::lround(t.dir.y * 1024)), int(std::lround(t.dir.z * 1024))};
      fx::norm1024(d);
      for (int k = 0; k < 3; ++k) t.dI[k] = d[k];
      fx::cross1024(t.uI, t.dI, t.sI);
      fx::cross1024(t.dI, t.sI, t.uI);
    }
    if (target) {
      int a[3] = {int(target->x), int(target->y), int(target->z)};
      for (int k = 0; k < 3; ++k)
        a[k] += t.aim == 2 ? t.uI[k] : t.aim == 3 ? -t.uI[k] : t.aim == 4 ? t.sI[k] : t.aim == 5 ? -t.sI[k] : 0;
      int w[3] = {a[0] - int(t.pos.x), a[1] - int(t.pos.y), a[2] - int(t.pos.z)};
      fx::norm1024(w);
      // acos1024((w . dir) >> 10) < 2 or |w - dir| < 1: dir = w; else dir += (w - dir) * sin1024(2) / |w - dir|
      const int c = (w[0] * t.dI[0] + w[1] * t.dI[1] + w[2] * t.dI[2]) >> 10;
      const int l = fx::length3(w[0] - t.dI[0], w[1] - t.dI[1], w[2] - t.dI[2]);
      if (fx::acos1024(c) < 2 || l < 1) {
        for (int k = 0; k < 3; ++k) t.dI[k] = w[k];
      } else {
        const int sn = fx::sin1024(2);
        for (int k = 0; k < 3; ++k) t.dI[k] += ((w[k] - t.dI[k]) * sn) / l;
        fx::norm1024(t.dI);
      }
      fx::cross1024(t.uI, t.dI, t.sI);
      fx::cross1024(t.dI, t.sI, t.uI);
    }
    t.dir = Vec3{float(t.dI[0]), float(t.dI[1]), float(t.dI[2])} * (1.0f / 1024);
    t.yaw = std::atan2(t.dir.x, t.dir.z);
    t.pos.x = float(int(t.pos.x) + ((t.dI[0] * step) >> 10));
    t.pos.y = float(int(t.pos.y) + ((t.dI[1] * step) >> 10));
    t.pos.z = float(int(t.pos.z) + ((t.dI[2] * step) >> 10));
  }
  t.travelled += step;
  return step;
}

// FUN_0054a240 for a mover of type 4: box (maxX minX maxY minY maxZ minZ, or nullptr = the centre only) at pos with
// the rows forward f, side sd, up -> P0..P7 the corners, P8 the nose, P9 the centre; returns the count
inline int boxPoints(const int* box, const Vec3& pos, const Vec3& f, const Vec3& sd, const Vec3& up, Vec3 out[10]) {
  int n = 0;
  if (box) {
    auto at = [&](int sx, int uy, int fz) { return pos + sd * float(sx) + up * float(uy) + f * float(fz); };
    for (int sx : {box[0], box[1]})
      for (int uy : {box[2], box[3]})
        for (int fz : {box[5], box[4]}) out[n++] = at(sx, uy, fz);
    out[n++] = at(0, 0, box[4]);
  }
  out[n++] = pos;
  return n;
}

// Submarine::insideBox: p inside the box (maxX minX maxY minY maxZ minZ) of a SARAC at centre with rows r / u / f
inline bool insideBox(const int box[6], const Vec3& centre, const double r[3], const double u[3], const double f[3],
                      const Vec3& p) {
  const double d[3] = {p.x - centre.x, p.y - centre.y, p.z - centre.z};
  const double lx = d[0] * r[0] + d[1] * r[1] + d[2] * r[2], ly = d[0] * u[0] + d[1] * u[1] + d[2] * u[2];
  const double lz = d[0] * f[0] + d[1] * f[1] + d[2] * f[2];
  return lx >= box[1] && lx <= box[0] && ly >= box[3] && ly <= box[2] && lz >= box[5] && lz <= box[4];
}

// Submarine::hitFace (vtable +0x44 = FUN_00520650): face of the box (1 front, 2 back, 3 top, 4 bottom, 5 left,
// 6 right, 0 none) that the segment centre -> (other - otherDir * 2 * radius) crosses (FUN_004b15a0)
inline int hitFace(const int box[6], const Vec3& centre, const double r[3], const double u[3], const double f[3],
                   const Vec3& other, const Vec3& otherDir, int radius) {
  const double q[3] = {other.x - otherDir.x * 2 * radius - centre.x, other.y - otherDir.y * 2 * radius - centre.y,
                       other.z - otherDir.z * 2 * radius - centre.z};
  const double l[3] = {q[0] * r[0] + q[1] * r[1] + q[2] * r[2], q[0] * u[0] + q[1] * u[1] + q[2] * u[2],
                       q[0] * f[0] + q[1] * f[1] + q[2] * f[2]};
  // exit face of the segment from the centre (inside: 0); faces +0xC8 1, +0xCC 2, +0xC0 3, +0xC4 4, +0xBC 5, +0xB8 6
  const int lo[3] = {box[1], box[3], box[5]}, hi[3] = {box[0], box[2], box[4]};
  const int fLo[3] = {5, 4, 2}, fHi[3] = {6, 3, 1};
  double best = 2;
  int face = 0;
  for (int k = 0; k < 3; ++k) {
    if (l[k] > hi[k] && l[k] > 0) { const double t = hi[k] / l[k]; if (t < best) { best = t; face = fHi[k]; } }
    else if (l[k] < lo[k] && l[k] < 0) { const double t = lo[k] / l[k]; if (t < best) { best = t; face = fLo[k]; } }
  }
  return face;
}

}  // namespace sarac::torpedo_sim
