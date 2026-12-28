// Transport ships (game/transports.h): route, flight phases, hit and mine tests.
#include "game/transports.h"

#include <algorithm>
#include <cmath>
#include "core/catalog.h"
#include "core/city.h"
#include "core/fixmath.h"
#include "core/terrain.h"
#include "game/refineries.h"
#include "game/sub.h"

namespace sarac {

namespace {
// FUN_005536d0(10): an (x, z) pair scaled to length 1024
std::array<int, 2> norm1024(double x, double z) {
  const double l = std::sqrt(x * x + z * z);
  if (l <= 0) return {0, 0};
  return {int(x * 1024.0 / l), int(z * 1024.0 / l)};
}
// FUN_0047b1a0: arc cosine of c / 1024 in 1024 units per turn (0x100 = 90 degrees)
int acos1024(int c) { return int(std::acos(std::clamp(c / 1024.0, -1.0, 1.0)) * 512.0 / 3.14159265358979); }
// FUN_00552280 -> FUN_00552240: turn time (ms) from direction a to b, both (x, z) normalised, at `rate` units per second
int turnMs(int rate, const std::array<int, 3>& a, const std::array<int, 3>& b) {
  const auto u = norm1024(a[0], a[2]), v = norm1024(b[0], b[2]);
  return acos1024((u[0] * v[0] + u[1] * v[1]) >> 10) * 1000 / rate;
}
// FUN_005522f0: a turned towards b by rate * t / 1000 units (perpendicular on the side of b), normalised to 1024
std::array<int, 3> turnTowards(const std::array<int, 3>& a, const std::array<int, 3>& b, int rate, int t) {
  if (t == 0) return a;
  const int p1 = a[0], p2 = a[2], p3 = b[0], p4 = b[2];
  const int px = p2 * p3 - p4 * p1 >= 0 ? p2 : -p2, pz = p2 * p3 - p4 * p1 >= 0 ? -p1 : p1;
  const double th = double(unsigned(rate * t) / 1000u) * 3.14159265358979 / 512.0;
  const auto o = norm1024(std::cos(th) * p1 + std::sin(th) * px, std::cos(th) * p2 + std::sin(th) * pz);
  return {o[0], 0, o[1]};
}
}  // namespace

int Transports::clearance(const TransportShip& t) const {
  // vtable +0x38 FUN_0051f090: the lowest model points (box bottom corners, minY) against the ground: max(ground - y + 1)
  // over the points at or below the ground, else 0
  if (!model) return 0;
  const auto& ob = model->ob;
  const float c = std::cos(t.yaw), sn = std::sin(t.yaw);
  int best = 0;
  for (const int lx : {ob.minX, ob.maxX})
    for (const int lz : {ob.minZ, ob.maxZ}) {
      const float x = t.pos.x + c * float(lx) + sn * float(lz), z = t.pos.z - sn * float(lx) + c * float(lz);
      const int g = int(ctx_.ground(x, z)), y = int(t.pos.y) + ob.minY;
      if (best <= g - y) best = g - y + 1;
    }
  return best;
}

bool Transports::cityObstacle(const TransportShip& t, int sel, int& height) const {
  // FUN_005523b0: cities 1..6 except the destination; within DAT_0064eac0 = (22000 - 2000) * 1805 / 1500 + 50000 of
  // the rectangle the ship must fly 2000 .. 30000 (DAT_005ddb34) high, 30000 within 50000 (DAT_005ddb38), the lower of
  // the x and z ramps
  if (sel == t.citySel) return false;
  int x = 0, z = 0, w = 0, d = 0;
  if (!ctx_.cityRect(sel, x, z, w, d)) return false;
  const int R = (22000 - 2000) * 1805 / 1500 + 50000, px = int(t.pos.x), pz = int(t.pos.z);
  if (px <= x - R || px >= x + w + R || pz <= z - R || pz >= z + d + R) return false;
  auto ramp = [&](int p, int lo, int len) {
    if (p < lo - 50000) return (p - lo + R) * (30000 - 2000) / (R - 50000) + 2000;
    if (p > lo + len + 50000) return 30000 - (p - len - lo - 50000) * (30000 - 2000) / (R - 50000);
    return 30000;
  };
  height = std::min(ramp(px, x, w), ramp(pz, z, d));
  return true;
}

bool Transports::planRoute(TransportShip& t, const Refinery& r) const {
  // FUN_00552960 -> FUN_00550740(refinery, city, start time, owner 1 = own ship, name, .., 0)
  for (int sel = 1; sel <= 6; ++sel)
    if (ctx_.cityName(sel) == t.city) t.citySel = sel;
  // FUN_004222b0(2, +0x2C0, +0x2C4): the third gate of the city, counted over its dock objects in order
  int seen = 0;
  for (size_t ii = 0; ii < ctx_.objects.size() && t.gate < 0; ++ii) {
    const SceneObject& in = ctx_.objects[ii];
    if (!in.hasDock || in.city < 0 || in.city >= int(ctx_.cities.size()) || ctx_.cities[size_t(in.city)].name != t.city) continue;
    if (2 < seen + int(in.gates.size())) { t.inst = int(ii); t.gate = 2 - seen; }
    seen += int(in.gates.size());
  }
  if (t.gate < 0) return false;
  // main refinery object (FUN_00513050): +0x8C = (dirX, 0, dirZ); logical height +0x40 = highest ground of the centre
  // and the four corners (local (-514,517) (-514,-516) (515,-516) (512,517)) + DAT_005d98d8 (2000); docking point +0x80
  // = (+0x28, +0x40, +0x30) + rows * (0, -197, -732)
  const auto dn = norm1024(r.dirX, r.dirZ);
  t.dir = {dn[0], 0, dn[1]};
  const float fx = t.dir[0] / 1024.0f, fz = t.dir[2] / 1024.0f;
  auto local = [&](float lx, float lz) { return Vec3{float(r.x) + fz * lx + fx * lz, 0, float(r.z) - fx * lx + fz * lz}; };
  float top = ctx_.ground(float(r.x), float(r.z));
  for (const auto& c : {std::array<float, 2>{-514, 517}, {-514, -516}, {515, -516}, {512, 517}}) {
    const Vec3 q = local(c[0], c[1]);
    top = std::max(top, ctx_.ground(q.x, q.z));
  }
  const int refY = int(top) + 2000;
  const int dockX = r.x - 732 * t.dir[0] / 1024, dockY = refY - 197, dockZ = r.z - 732 * t.dir[2] / 1024;
  // FUN_00550740: the ship's hook point C = (0, -413, 1109) (mean of six model points + 10 forward) on the dock:
  // L = dock - (up * -413 + dir * 1109) / 1024; H0 = L - dir * DAT_005ddb10 (2000) / 1024
  t.L = {dockX - 1109 * t.dir[0] / 1024, dockY + 413, dockZ - 1109 * t.dir[2] / 1024};
  t.H0 = {t.L[0] - 2000 * t.dir[0] / 1024, t.L[1], t.L[2] - 2000 * t.dir[2] / 1024};
  // FUN_00552100: W1 = H0 clamped into the city rectangle widened by DAT_005ddb14 (40000), y = ground + 2000;
  // W1w = W1 in the torus copy next to the refinery (+0x10/+0x14, world size DAT_00644f7c / DAT_006494c0)
  int cx = 0, cz = 0, cw = 0, cd = 0;
  ctx_.cityRect(t.citySel, cx, cz, cw, cd);
  t.W1 = {std::clamp(t.L[0], cx - 40000, cx + cw + 40000), 0, std::clamp(t.L[2], cz - 40000, cz + cd + 40000)};
  t.W1[1] = int(ctx_.ground(float(t.W1[0]), float(t.W1[2]))) + 2000;
  t.W1w = t.W1;
  const int ww = int(ctx_.terrain->width * ctx_.terrain->cellSize), wd = int(ctx_.terrain->depth * ctx_.terrain->cellSize);
  if (t.W1w[0] - r.x < -(ww >> 1)) t.W1w[0] += ww;
  else if (t.W1w[0] - r.x > (ww >> 1)) t.W1w[0] -= ww;
  if (t.W1w[2] - r.z < -(wd >> 1)) t.W1w[2] += wd;
  else if (t.W1w[2] - r.z > (wd >> 1)) t.W1w[2] -= wd;
  const auto d1 = norm1024(t.W1w[0] - t.H0[0], t.W1w[2] - t.H0[2]);
  t.D1 = {d1[0], 0, d1[1]};
  // phase 5: turn (DAT_005ddb1c = 100 units/s) or the climb to ground + 4500 at 1500 cm/s (DAT_005ddb04), the longer
  t.T5 = turnMs(100, t.dir, t.D1);
  const int g0 = int(ctx_.ground(float(t.H0[0]), float(t.H0[2])));
  const int climb = std::abs(t.H0[1] - 4500 - g0) * 1000 / 1500;
  if (t.T5 < climb) t.T5 = climb;
  t.T5 = std::max(t.T5, 1);
  t.rate5 = acos1024((t.D1[0] * t.dir[0] + t.D1[2] * t.dir[2]) >> 10) * 1000 / t.T5;
  t.climb5 = double(t.H0[1] - 4500 - g0) / double(t.T5);
  t.T6 = int(std::hypot(double(t.H0[0] - t.W1w[0]), double(t.H0[2] - t.W1w[2])) / 1805.0 * 1000.0);
  t.T7 = (22000 - 2000) * 1000 / 1500;  // DAT_005ddb30 - DAT_005ddb20 at DAT_005ddb3c
  // gate: centre of the facet points, +0x278 = -(normal_x, 0, normal_z) normalised (into the gate), G = centre -
  // gd * 1100 / 1024 (in front), P2 = G - gd * 2
  const SceneObject::Gate& gt = ctx_.objects[size_t(t.inst)].gates[size_t(t.gate)];
  const auto gn = norm1024(-gt.normal.x, -gt.normal.z);
  t.gd = {gn[0], 0, gn[1]};
  t.G = {int(gt.centre.x) - t.gd[0] * 1100 / 1024, int(gt.centre.y), int(gt.centre.z) - t.gd[2] * 1100 / 1024};
  t.P2 = {t.G[0] - 2 * t.gd[0], t.G[1], t.G[2] - 2 * t.gd[2]};
  const auto d2 = norm1024(t.P2[0] - t.W1[0], t.P2[2] - t.W1[2]);
  t.D2 = {d2[0], 0, d2[1]};
  t.T8 = turnMs(100, t.D1, t.D2);
  t.T9 = int(std::hypot(double(t.P2[0] - t.W1[0]), double(t.P2[2] - t.W1[2]))) * 1000 / 1805;
  t.T10 = (int(ctx_.ground(float(t.P2[0]), float(t.P2[2]))) + 22000 - t.P2[1]) * 1000 / 1500;
  t.T11 = turnMs(100, t.D2, t.gd);
  t.pos = {float(t.H0[0]), float(t.H0[1] + 10000), float(t.H0[2])};
  t.yaw = std::atan2(float(t.dir[0]), float(t.dir[2]));
  return true;
}

int Transports::wayMs(uint16_t id) const {
  // FUN_00552530: 4000 + T11 + T10 + T9 + T8 + T7 + T6 + T5 + 2 * 2000 + 5000 + 6666
  for (const TransportShip& t : ships)
    if (t.id == id) return 4000 + t.T11 + t.T10 + t.T9 + t.T8 + t.T7 + t.T6 + t.T5 + 2 * 2000 + 5000 + 6666;
  return 0;
}

void Transports::update(float dt, const std::vector<Refinery>& refineries,
                        const std::function<void(size_t)>& mineContacts) {
  // FUN_005516d0 with the phase of FUN_005514f0 (elapsed time; DAT_0064eac8 = 10000 * 1000 / 1500 = 6666 ms,
  // DAT_0064eac4 = 2000 * 1000 / 1000 = 2000 ms, DAT_005ddb18 = 5000 ms, phase 12 DAT_005ddb44 = 4000 ms)
  constexpr int kDown = 6666, kSlide = 2000, kPause = 5000, kGate = 4000;
  for (size_t i = 0; i < ships.size();) {
    TransportShip& t = ships[i];
    t.t += dt * 1000.0f;
    int e = int(t.t);
    const int dur[12] = {kDown, kSlide, kPause, kSlide, t.T5, t.T6, t.T7, t.T8, t.T9, t.T10, t.T11, kGate};
    int ph = 0;
    for (int k = 0; k < 12; ++k) {
      if (e <= dur[k]) { ph = k + 1; break; }
      e -= dur[k];
    }
    t.phase = ph;
    auto V = [](const std::array<int, 3>& a) { return Vec3{float(a[0]), float(a[1]), float(a[2])}; };
    auto ground = [&](float x, float z) { return int(ctx_.ground(x, z)); };
    std::array<int, 3> fwd = t.dir;
    bool clear = false;  // vtable +0x38 (FUN_0051f090) lifts the ship over the ground
    switch (ph) {
      case 1:  // above H0, down from +10000 (DAT_005ddb0c)
        t.pos = V(t.H0);
        t.pos.y += float(int64_t(kDown - e) * 10000 / kDown);
        break;
      case 2:  // H0 -> L at DAT_005ddb08 = 1000 cm/s
        t.pos = V(t.L) - V(t.dir) * (float(kSlide - e) / 1024.0f);
        break;
      case 3:
        t.pos = V(t.L);
        break;
      case 4:  // L -> H0
        t.pos = V(t.L) - V(t.dir) * (float(e) / 1024.0f);
        break;
      case 5:  // turn dir -> D1 (+0x294), height to ground + 4500 (+0x298)
        t.pos = V(t.H0);
        t.pos.y = float(int(double(t.H0[1]) - t.climb5 * e));
        fwd = turnTowards(t.dir, t.D1, t.rate5, e);
        break;
      case 6: {  // H0 -> W1w at 1805 cm/s, FUN_0051e840 keeps it in the world
        const double k = t.T6 > 0 ? double(e) / t.T6 : 1.0;
        t.pos.x = float(t.H0[0] + int((t.W1w[0] - t.H0[0]) * k));
        t.pos.z = float(t.H0[2] + int((t.W1w[2] - t.H0[2]) * k));
        const float ww = ctx_.terrain->width * ctx_.terrain->cellSize, wd = ctx_.terrain->depth * ctx_.terrain->cellSize;
        if (t.pos.x < -ww / 2) t.pos.x += ww; else if (t.pos.x >= ww / 2) t.pos.x -= ww;
        if (t.pos.z < -wd / 2) t.pos.z += wd; else if (t.pos.z >= wd / 2) t.pos.z -= wd;
        // over the ground: 4500 (DAT_005ddb24) within 15000 cm of the refinery, falling to 2000 (DAT_005ddb20) at
        // 20000 (both axes beyond 20000: 2000); at least the obstacle height of every other city (FUN_005523b0)
        const Refinery& r = refineries[size_t(t.refinery)];
        const int dx = int(t.pos.x) - r.x, dz = int(t.pos.z) - r.z;
        int h = 2000;
        if (std::abs(dx) <= 20000 && std::abs(dz) <= 20000) {
          const int d = fx::length3(dx, 0, dz);
          h = d <= 15000 ? 4500 : d >= 20000 ? 2000 : (2000 - 4500) * (d - 15000) / 5000 + 4500;
        }
        for (int sel = 1; sel < 7; ++sel) {
          int o = 0;
          if (cityObstacle(t, sel, o) && h < o) h = o;
        }
        t.pos.y = float(ground(t.pos.x, t.pos.z) + h);
        fwd = t.D1;
        clear = true;
        break;
      }
      case 7:  // climb at W1 by 20000 (DAT_005ddb30 - DAT_005ddb20)
        t.pos = V(t.W1);
        t.pos.y += float(unsigned((22000 - 2000) * e) / unsigned(std::max(t.T7, 1)));
        fwd = t.D1;
        clear = true;
        break;
      case 8:  // turn D1 -> D2 (100 units/s)
        t.pos = V(t.W1) + Vec3{0, 20000, 0};
        fwd = turnTowards(t.D1, t.D2, 100, e);
        break;
      case 9: {  // W1 -> P2 at ground + 22000
        const double k = t.T9 > 0 ? double(e) / t.T9 : 1.0;
        t.pos.x = float(t.W1[0] + int((t.P2[0] - t.W1[0]) * k));
        t.pos.z = float(t.W1[2] + int((t.P2[2] - t.W1[2]) * k));
        t.pos.y = float(ground(t.pos.x, t.pos.z) + 22000);
        fwd = t.D2;
        break;
      }
      case 10: {  // down to the gate height
        const int g = ground(float(t.P2[0]), float(t.P2[2]));
        t.pos = V(t.P2);
        t.pos.y = float((t.P2[1] - (22000 + g)) * e / std::max(t.T10, 1) + 22000 + g);
        fwd = t.D2;
        clear = true;
        break;
      }
      case 11:  // turn D2 -> into the gate
        t.pos = V(t.P2);
        fwd = turnTowards(t.D2, t.gd, 100, e);
        clear = true;
        break;
      case 12: {  // into the gate in 4000 ms; 1000 ms before the end the gate opens (FUN_005349b0)
        const double k = double(e) / kGate;
        t.pos = V(t.P2) + Vec3{float(int((t.G[0] - t.P2[0]) * k)), float(int((t.G[1] - t.P2[1]) * k)),
                               float(int((t.G[2] - t.P2[2]) * k))};
        fwd = t.gd;
        clear = true;
        if (!t.opened && e + 1000 > kGate) {
          SceneObject::Gate& g = ctx_.objects[size_t(t.inst)].gates[size_t(t.gate)];
          t.opened = true;
          g.mode = 1;
          if (ctx_.mixer) ctx_.playAt(Sfx::Shluse, g.centre, 0.8f);  // FUN_005349f0 Gate_StartAnim
          g.start = ctx_.clockMs;
        }
        break;
      }
      default:
        break;
    }
    t.yaw = std::atan2(float(fwd[0]), float(fwd[2]));
    if (clear) {
      if (const int c = clearance(t)) t.pos.y += float(c);
    }
    if (ph == 0) {  // after phase 12: deleted (FUN_00552ac0 -> FUN_00552a50: the cargo copy is gone; the gate closes
      // by itself once open, FUN_00534aa0). VNet and the own ship (+0x304 == 1): 0x7A FUN_004ad2e0 and text 559
      if (t.net && t.own) {
        out.push_back({4, uint16_t(t.id), 0, 0});
        std::string m = ctx_.catalog.text(559);
        if (const auto p = m.find("%s"); p != std::string::npos) m.replace(p, 2, t.city);
        ctx_.messages.text = m;
      }
      ships.erase(ships.begin() + long(i));
    } else {
      if (t.net && mineContacts && ph >= 4 && !away) mineContacts(i);
      ++i;
    }
  }
}

int Transports::hitBy(const Vec3& p, int radius) const {
  // FUN_004b10c0: |d|x + |d|y + |d|z <= (r + r') * 2 (+0x18), then FUN_004b0fd0: p in the frame of the ship (rows
  // +0x98 / +0x8C / +0x80, here the yaw only - A97) inside the model box (+0xB8..+0xCC, FUN_004b1550)
  if (!model) return -1;
  const auto& ob = model->ob;
  for (size_t i = 0; i < ships.size(); ++i) {
    const TransportShip& t = ships[i];
    const Vec3 d = p - t.pos;
    if (std::abs(d.x) + std::abs(d.y) + std::abs(d.z) > float(radius + ob.radius) * 2) continue;
    const float sx = std::cos(t.yaw), sz = -std::sin(t.yaw), fx = std::sin(t.yaw), fz = std::cos(t.yaw);
    const float lx = d.x * sx + d.z * sz, ly = d.y, lz = d.x * fx + d.z * fz;
    if (lx >= ob.minX && lx <= ob.maxX && ly >= ob.minY && ly <= ob.maxY && lz >= ob.minZ && lz <= ob.maxZ &&
        ob.inBoxList(int(std::floor(lx)), int(std::floor(ly)), int(std::floor(lz))))  // +0xD0 (A195)
      return int(i);
  }
  return -1;
}

int Transports::mineGap(const TransportShip& t, const Vec3& m) const {
  if (!model) return -1;
  const auto& ob = model->ob;
  const Vec3 d = m - t.pos;
  const float sx = std::cos(t.yaw), sz = -std::sin(t.yaw), fx = std::sin(t.yaw), fz = std::cos(t.yaw);
  const int p[3] = {int(d.x * sx + d.z * sz), int(d.y), int(d.x * fx + d.z * fz)};
  const int box[6] = {ob.maxX, ob.minX, ob.maxY, ob.minY, ob.maxZ, ob.minZ};
  return Submarine::boxGap(box, p);
}

}  // namespace sarac
