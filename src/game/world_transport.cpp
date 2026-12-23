// World (game/world.h), transports, gates, tower flights and salvage.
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

int World::transportClearance(const Transport& t) const {
  // vtable +0x38 FUN_0051f090: the lowest model points (box bottom corners, minY) against the ground: max(ground - y + 1)
  // over the points at or below the ground, else 0
  if (!transportModel_) return 0;
  const auto& ob = transportModel_->ob;
  const float c = std::cos(t.yaw), sn = std::sin(t.yaw);
  int best = 0;
  for (const int lx : {ob.minX, ob.maxX})
    for (const int lz : {ob.minZ, ob.maxZ}) {
      const float x = t.pos.x + c * float(lx) + sn * float(lz), z = t.pos.z - sn * float(lx) + c * float(lz);
      const int g = int(groundHeight(x, z)), y = int(t.pos.y) + ob.minY;
      if (best <= g - y) best = g - y + 1;
    }
  return best;
}

bool World::cityRectBySel(int sel, int& x, int& z, int& w, int& d) const {
  static const int kWorld[] = {-1, 3, 0, 1, 2, 4, 5};  // SEL_CITY -> world order (cityNameBySel)
  if (sel < 1 || sel > 6 || kWorld[sel] >= int(cities_.size()) || !terrain_) return false;
  const City& c = cities_[size_t(kWorld[sel])];
  const float cs = cellToWorldX(1.0f) - cellToWorldX(0.0f);
  x = int(cellToWorldX(float(c.cellX)));
  z = int(cellToWorldZ(float(c.cellZ)));
  w = int(float(c.cellDX) * cs);
  d = int(float(c.cellDZ) * cs);
  return true;
}

bool World::startTransport(int refinery, const std::string& cityName, std::vector<std::pair<int, int>> goods) {
  // FUN_00552960 -> FUN_00550740(refinery, city, start time, owner 1 = own ship, name, .., 0)
  if (refinery < 0 || refinery >= int(refineries_.refineries.size()) || !terrain_) return false;
  const Refinery& r = refineries_.refineries[size_t(refinery)];
  Transport t;
  t.refinery = refinery;
  t.goods = std::move(goods);  // FUN_00517ac0 -> FUN_00552650: +0x2DC = copy of the contents +0x114
  t.city = cityName;  // +0x2B8 (vtable +0x80 FUN_00552f20; info line text 258)
  for (int sel = 1; sel <= 6; ++sel)
    if (cityNameBySel(sel) == cityName) t.citySel = sel;
  // FUN_004222b0(2, +0x2C0, +0x2C4): the third gate of the city, counted over its dock objects in order
  int seen = 0;
  for (size_t ii = 0; ii < instances_.size() && t.gate < 0; ++ii) {
    const Instance& in = instances_[ii];
    if (!in.hasDock || in.city < 0 || in.city >= int(cities_.size()) || cities_[size_t(in.city)].name != cityName) continue;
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
  float top = groundHeight(float(r.x), float(r.z));
  for (const auto& c : {std::array<float, 2>{-514, 517}, {-514, -516}, {515, -516}, {512, 517}}) {
    const Vec3 q = local(c[0], c[1]);
    top = std::max(top, groundHeight(q.x, q.z));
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
  cityRectBySel(t.citySel, cx, cz, cw, cd);
  t.W1 = {std::clamp(t.L[0], cx - 40000, cx + cw + 40000), 0, std::clamp(t.L[2], cz - 40000, cz + cd + 40000)};
  t.W1[1] = int(groundHeight(float(t.W1[0]), float(t.W1[2]))) + 2000;
  t.W1w = t.W1;
  const int ww = int(terrain_->width * terrain_->cellSize), wd = int(terrain_->depth * terrain_->cellSize);
  if (t.W1w[0] - r.x < -(ww >> 1)) t.W1w[0] += ww;
  else if (t.W1w[0] - r.x > (ww >> 1)) t.W1w[0] -= ww;
  if (t.W1w[2] - r.z < -(wd >> 1)) t.W1w[2] += wd;
  else if (t.W1w[2] - r.z > (wd >> 1)) t.W1w[2] -= wd;
  const auto d1 = norm1024(t.W1w[0] - t.H0[0], t.W1w[2] - t.H0[2]);
  t.D1 = {d1[0], 0, d1[1]};
  // phase 5: turn (DAT_005ddb1c = 100 units/s) or the climb to ground + 4500 at 1500 cm/s (DAT_005ddb04), the longer
  t.T5 = turnMs(100, t.dir, t.D1);
  const int g0 = int(groundHeight(float(t.H0[0]), float(t.H0[2])));
  const int climb = std::abs(t.H0[1] - 4500 - g0) * 1000 / 1500;
  if (t.T5 < climb) t.T5 = climb;
  t.T5 = std::max(t.T5, 1);
  t.rate5 = acos1024((t.D1[0] * t.dir[0] + t.D1[2] * t.dir[2]) >> 10) * 1000 / t.T5;
  t.climb5 = double(t.H0[1] - 4500 - g0) / double(t.T5);
  t.T6 = int(std::hypot(double(t.H0[0] - t.W1w[0]), double(t.H0[2] - t.W1w[2])) / 1805.0 * 1000.0);
  t.T7 = (22000 - 2000) * 1000 / 1500;  // DAT_005ddb30 - DAT_005ddb20 at DAT_005ddb3c
  // gate: centre of the facet points, +0x278 = -(normal_x, 0, normal_z) normalised (into the gate), G = centre -
  // gd * 1100 / 1024 (in front), P2 = G - gd * 2
  const Instance::Gate& gt = instances_[size_t(t.inst)].gates[size_t(t.gate)];
  const auto gn = norm1024(-gt.normal.x, -gt.normal.z);
  t.gd = {gn[0], 0, gn[1]};
  t.G = {int(gt.centre.x) - t.gd[0] * 1100 / 1024, int(gt.centre.y), int(gt.centre.z) - t.gd[2] * 1100 / 1024};
  t.P2 = {t.G[0] - 2 * t.gd[0], t.G[1], t.G[2] - 2 * t.gd[2]};
  const auto d2 = norm1024(t.P2[0] - t.W1[0], t.P2[2] - t.W1[2]);
  t.D2 = {d2[0], 0, d2[1]};
  t.T8 = turnMs(100, t.D1, t.D2);
  t.T9 = int(std::hypot(double(t.P2[0] - t.W1[0]), double(t.P2[2] - t.W1[2]))) * 1000 / 1805;
  t.T10 = (int(groundHeight(float(t.P2[0]), float(t.P2[2]))) + 22000 - t.P2[1]) * 1000 / 1500;
  t.T11 = turnMs(100, t.D2, t.gd);
  t.pos = {float(t.H0[0]), float(t.H0[1] + 10000), float(t.H0[2])};
  t.yaw = std::atan2(float(t.dir[0]), float(t.dir[2]));
  if (!transportModel_) {
    transportModel_ = model("object\\refinery\\transpor\\transp.ob");
    // FUN_00550470: FUN_00521890(0x1F, "object\\lights\\coneo.ob", (0, 0xDD, 0x37B), (0, 0, 0x400)), +0x150 = 0x1F
    transportCones_ = makeCones(0x1F, "object\\lights\\coneo.ob", {0, 221, 891}, {0, 0, 1024});
  }
  t.id = nextTransportId_++;
  transports_.push_back(t);
  return true;
}

bool World::startTransportNet(uint16_t id, int refinery, int citySel, uint32_t ageMs, bool own) {
  // FUN_004a76e0 / FUN_004a7660 -> FUN_00552960(refinery, city, start, owner kind, name, .., ident, 0)
  if (transportKnown(id) || citySel < 1 || citySel > 6) return false;
  if (!startTransport(refinery, cityNameBySel(citySel))) return false;
  Transport& t = transports_.back();
  t.id = id;
  t.net = true;
  t.own = own;
  t.t = float(ageMs);  // the phases follow the elapsed time
  return true;
}

int World::transportWayMs(uint16_t id) const {
  // FUN_00552530: 4000 + T11 + T10 + T9 + T8 + T7 + T6 + T5 + 2 * 2000 + 5000 + 6666
  for (const Transport& t : transports_)
    if (t.id == id) return 4000 + t.T11 + t.T10 + t.T9 + t.T8 + t.T7 + t.T6 + t.T5 + 2 * 2000 + 5000 + 6666;
  return 0;
}

void World::transportAttacked(uint16_t id) {
  // FUN_004a8d60: +0x2D0 = now, Radio_RefreshNews; the own ship: text 556 "Transportschiff bei (%c%i%i) wird
  // angegriffen" for 3000 ms (FUN_0043a880)
  bool known = false;
  for (Transport& t : transports_)
    if (t.id == id) {
      t.attackedMs = std::max<int64_t>(int64_t(clockMs_), 1);  // +0x2D0 = DAT_00640e74 (0 means never)
      known = true;
    }
  if (known) radio_.refreshNews();  // FUN_0041f9f0: the city news 990..993 (text 556 for 120 s)
  for (const Transport& t : transports_)
    if (t.id == id && t.own) {
      const std::string sq = mapSquare(t.pos.x, t.pos.z);
      char buf[256];
      std::snprintf(buf, sizeof buf, catalog_.text(556).c_str(), sq.size() > 0 ? sq[0] : ' ',
                    sq.size() > 1 ? sq[1] - '0' : 0, sq.size() > 2 ? sq[2] - '0' : 0);
      message_ = buf;
      nextMessageMs_ = 3000;
    }
}

bool World::transportDestroyedNet(uint16_t id, std::vector<std::pair<int, int>> cargo) {
  const int i = transportIndexOf(id);
  if (i < 0) return false;
  transports_[size_t(i)].goods = std::move(cargo);  // 0x78: the list into a contents copy (FUN_00510490)
  destroyTransport(size_t(i));
  return true;
}

void World::netTransportMines(size_t i) {
  // FUN_00533d40 for a ship from phase 4 and the lying mines (server mines with the terrain flag): prefilter
  // radius + 2000, box gap < 2000 (FUN_005494d0) -> 0x99 FUN_004adbe0 (once per mine; the server sets it off)
  Transport& t = transports_[i];
  const int tpre = (transportModel_ ? transportModel_->ob.radius : 0) + 2000;
  for (const auto& [mid, m] : serverMines_) {
    if (!m.fixed || std::find(t.minesReported.begin(), t.minesReported.end(), mid) != t.minesReported.end()) continue;
    const Vec3 e = t.pos - m.pos;
    if (fx::length3(int(e.x), int(e.y), int(e.z)) > tpre) continue;
    const int g = transportMineGap(t, m.pos);
    if (g < 0 || g >= 2000) continue;
    t.minesReported.push_back(mid);
    transportOut_.push_back({3, uint16_t(t.id), 0, mid});
  }
}

void World::updateGates() {
  // FUN_00534aa0 (every tick) for the gates in DAT_00643bc0: once the flick reached its last frame (FUN_004495e0,
  // 200 ms per frame): the player's docking gate DAT_00603bfc stays open (handled by the docking run); a closing gate
  // (+0x74 = 0) stops at frame 0 and leaves the list; an opening one turns at once: +0x74 = 0, from the last frame
  // back, sound FUN_00459590 at the gate centre (mean of its facet points)
  for (int ii = 0; ii < int(instances_.size()); ++ii) {
    Instance& in = instances_[size_t(ii)];
    for (int gi = 0; gi < int(in.gates.size()); ++gi) {
      Instance::Gate& g = in.gates[size_t(gi)];
      if (g.mode != 1 && g.mode != 3) continue;
      if (g.mode == 1 && dock_.inst == ii && dock_.gate == gi) continue;
      const int frames = g.facet >= 0 && size_t(g.facet) < in.model->facetFlick.size()
                             ? std::max<int>(1, int(in.model->facetFlick[size_t(g.facet)].frames.size()))
                             : 1;
      const double run = double(frames - 1) * 200.0;
      if (clockMs_ - g.start < run) continue;
      if (g.mode == 3) {
        g.mode = 0;
        continue;
      }
      g.mode = 3;
      g.start += run;
      if (mixer_) playAt(Sfx::Shluse, g.centre, 0.8f);
    }
  }
}

void World::updateTransports(float dt) {
  // FUN_005516d0 with the phase of FUN_005514f0 (elapsed time; DAT_0064eac8 = 10000 * 1000 / 1500 = 6666 ms,
  // DAT_0064eac4 = 2000 * 1000 / 1000 = 2000 ms, DAT_005ddb18 = 5000 ms, phase 12 DAT_005ddb44 = 4000 ms)
  constexpr int kDown = 6666, kSlide = 2000, kPause = 5000, kGate = 4000;
  for (size_t i = 0; i < transports_.size();) {
    Transport& t = transports_[i];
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
    auto ground = [&](float x, float z) { return int(groundHeight(x, z)); };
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
        const float ww = terrain_->width * terrain_->cellSize, wd = terrain_->depth * terrain_->cellSize;
        if (t.pos.x < -ww / 2) t.pos.x += ww; else if (t.pos.x >= ww / 2) t.pos.x -= ww;
        if (t.pos.z < -wd / 2) t.pos.z += wd; else if (t.pos.z >= wd / 2) t.pos.z -= wd;
        // over the ground: 4500 (DAT_005ddb24) within 15000 cm of the refinery, falling to 2000 (DAT_005ddb20) at
        // 20000 (both axes beyond 20000: 2000); at least the obstacle height of every other city (FUN_005523b0)
        const Refinery& r = refineries_.refineries[size_t(t.refinery)];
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
          Instance::Gate& g = instances_[size_t(t.inst)].gates[size_t(t.gate)];
          t.opened = true;
          g.mode = 1;
          if (mixer_) playAt(Sfx::Shluse, g.centre, 0.8f);  // FUN_005349f0 Gate_StartAnim
          g.start = clockMs_;
        }
        break;
      }
      default:
        break;
    }
    t.yaw = std::atan2(float(fwd[0]), float(fwd[2]));
    if (clear) {
      if (const int c = transportClearance(t)) t.pos.y += float(c);
    }
    if (ph == 0) {  // after phase 12: deleted (FUN_00552ac0 -> FUN_00552a50: the cargo copy is gone; the gate closes
      // by itself once open, FUN_00534aa0). VNet and the own ship (+0x304 == 1): 0x7A FUN_004ad2e0 and text 559
      if (t.net && t.own) {
        transportOut_.push_back({4, uint16_t(t.id), 0, 0});
        std::string m = catalog_.text(559);
        if (const auto p = m.find("%s"); p != std::string::npos) m.replace(p, 2, t.city);
        message_ = m;
      }
      transports_.erase(transports_.begin() + long(i));
    } else {
      if (t.net && netMines_ && ph >= 4 && !transportsAway_) netTransportMines(i);
      ++i;
    }
  }
}

void World::advanceTransports(int ms) {
  if (ms <= 0 || transports_.empty()) return;
  transportsAway_ = true;
  updateTransports(float(ms) / 1000.0f);
  transportsAway_ = false;
  if (player_) syncTransports();
}

bool World::cityObstacle(const Transport& t, int sel, int& out) const {
  // FUN_005523b0: cities 1..6 except the destination; within DAT_0064eac0 = (22000 - 2000) * 1805 / 1500 + 50000 of
  // the rectangle the ship must fly 2000 .. 30000 (DAT_005ddb34) high, 30000 within 50000 (DAT_005ddb38), the lower of
  // the x and z ramps
  if (sel == t.citySel) return false;
  int x = 0, z = 0, w = 0, d = 0;
  if (!cityRectBySel(sel, x, z, w, d)) return false;
  const int R = (22000 - 2000) * 1805 / 1500 + 50000, px = int(t.pos.x), pz = int(t.pos.z);
  if (px <= x - R || px >= x + w + R || pz <= z - R || pz >= z + d + R) return false;
  auto ramp = [&](int p, int lo, int len) {
    if (p < lo - 50000) return (p - lo + R) * (30000 - 2000) / (R - 50000) + 2000;
    if (p > lo + len + 50000) return 30000 - (p - len - lo - 50000) * (30000 - 2000) / (R - 50000);
    return 30000;
  };
  out = std::min(ramp(px, x, w), ramp(pz, z, d));
  return true;
}

void World::updateTowerFlights(float dt) {
  // FUN_0051a670: straight towards the platform (+0x20C) at +0x154 cm/s, arrived within 800 cm; FUN_0051a8b0:
  // FUN_005154a0 + message 301 239 ("Torpedoturm ist aktiviert"), else FUN_0051aa20 (device back into the sea)
  for (size_t i = 0; i < towerFlights_.size();) {
    TowerFlight& f = towerFlights_[i];
    Refinery& r = refineries_.refineries[size_t(f.refinery)];
    const RefineryPlace& p = r.places[size_t(f.place)];
    const Model* pm = refineryPlaceInst_.empty() ? nullptr
                                                 : instances_[size_t(refineryPlaceInst_[size_t(f.refinery)][size_t(f.place)])].model;
    // FUN_0051a670: place point (+0x28, ground) + platform object +0xC0 (top) - tower +0xC4 (bottom): the tower's
    // bottom on the platform top (+0xC0/+0xC4 = upper/lower y bound relative to the origin, FUN_0054a240/FUN_00540190);
    // our platform origin is ground - minY, so its top is ground + maxY - minY
    const float towerMinY = towerModel_ ? float(towerModel_->ob.minY) : 0.0f;
    const Vec3 target{float(p.x),
                      groundHeight(float(p.x), float(p.z)) + (pm ? float(pm->ob.maxY - pm->ob.minY) : 0.0f) - towerMinY,
                      float(p.z)};
    if (flightStep(f.pos, target, 500, 799)) { ++i; continue; }  // FUN_0051a670: 799 < distance -> flying
    const Vec3 d{float(f.dir[0]), float(f.dir[1]), float(f.dir[2])};  // +0x80 (FUN_0051aa20)
    if (netRefineries_) {  // 0x57 FUN_004acfa0: the server sets it (echo to all, FUN_004a70b0) or refuses (0x58)
      refineryNet_.push_back({1, f.refinery, f.place, 1, f.damage});
      towerAwait_.push_back({f.refinery, f.place});
      towerFlights_.erase(towerFlights_.begin() + long(i));
      continue;
    }
    if (towerArrived(r, f.place, f.damage)) {
      message_ = catalog_.text(301) + "\n" + catalog_.text(239);
      refreshRefinery(f.refinery);
      rememberRefinery(f.refinery);
    } else {
      message_ = catalog_.text(301);
      // FUN_0051aa20: 1 m back, +0x28 = (vtable +0x1B0(10000) * +0x210 / 150) * 10000
      dropDevice("WEAPON_TORPEDO_TOWER", f.pos, d, 100.0f, 0.0f, 200, (150 * f.damage / 150) * 10000);
    }
    towerFlights_.erase(towerFlights_.begin() + long(i));
  }
}

Vec3 World::launchPoint() const {
  const float cp = std::cos(sub_.pitch);
  return sub_.pos + Vec3{std::sin(sub_.yaw) * cp, std::sin(sub_.pitch), std::cos(sub_.yaw) * cp} * 500.0f;
}

Vec3 World::placePoint(int ri, int place) const {
  // FUN_005127f0: place object +0x28..+0x30 = (refinery + offset, terrain height there (vtable +0x6C), ..)
  const RefineryPlace& p = refineries_.refineries[size_t(ri)].places[size_t(place)];
  return {float(p.x), groundHeight(float(p.x), float(p.z)), float(p.z)};
}

bool World::wayBlocked(int ri, int place) const {
  return size_t(ri) < refineryMainInst_.size() &&
         segmentHitsBuilding(refineryMainInst_[size_t(ri)], launchPoint(), placePoint(ri, place));
}

void World::dropDevice(const std::string& keyword, const Vec3& at, const Vec3& dir, float back, float up, int speed,
                       int damage) {
  const CatalogItem* it = nullptr;
  for (const CatalogItem& c : catalog_.items)
    if (c.keyword == keyword) it = &c;
  if (!it) return;
  const float h = std::hypot(dir.x, dir.z), len = std::sqrt(h * h + dir.y * dir.y);
  // +0x84 < 0x3FC (not nearly vertical): -(dir.x, 0, dir.z) normalised, else (0, 0, 1)
  Vec3 b{0, 0, 1};
  if (len > 0 && dir.y / len < 1020.0f / 1024.0f && h > 0) b = Vec3{-dir.x / h, 0, -dir.z / h};
  const Vec3 p{at.x + b.x * back, at.y + up, at.z + b.z * back};
  const Model* m = model(it->model);
  Carcass c{it, m, p, std::atan2(b.x, b.z), nextCarcassKey_--};
  c.damage = damage;
  // FUN_00521e90 with the direction b and +0x154 = speed (box / unit 100, tower 200), no drift, +0x238 = 0
  dropSalvage(c, p, {int(std::lround(b.x * 1024)), 0, int(std::lround(b.z * 1024))}, speed);
}

bool World::cellVisible(const Vec3& p) const {
  if (!terrain_) return true;
  const int ccx = int(worldToCellX(cam_.pos.x)), ccz = int(worldToCellZ(cam_.pos.z));
  return std::abs(int(worldToCellX(p.x)) - ccx) <= viewRadius_ && std::abs(int(worldToCellZ(p.z)) - ccz) <= viewRadius_;
}

void World::dropSalvage(Carcass c, const Vec3& p, const std::array<int, 3>& d, int speed) {
  c.pos = p;
  c.falling = true;
  c.fdir = d;
  c.hs = speed;
  carcasses_.push_back(c);
  syncCarcasses();
}

// FUN_005221c0 (every 20 ms): speeds +0x154 / +0x234 -5 while > 0; forward FUN_004b07d0(+0x154 * 20 / 1000) along
// +0x80, drift (+0x228.. * (+0x234 * 20 / 1000)) >> 10; +0x238 -5 down to -500, y += +0x238 * 20 / 1000; an object
// with +0x10 hit (FUN_0054a240) -> removed; y + lowest model y (+0xC4) <= ground -> y = ground + 1 - lowest y and
// +0x23C = 1 (next tick: terrain object FUN_0054cc10)
void World::updateSalvage() {
  bool changed = false;
  for (Carcass& c : carcasses_) {
    if (!c.falling || collected_.count(c.key)) continue;
    if (c.hs > 0) c.hs -= 5;
    if (c.ds > 0) c.ds -= 5;
    const int f = c.hs * 20 / 1000, g = c.ds * 20 / 1000;
    c.pos.x += float((c.fdir[0] * f) >> 10) + float((c.ddir[0] * g) >> 10);
    c.pos.y += float((c.fdir[1] * f) >> 10) + float((c.ddir[1] * g) >> 10);
    c.pos.z += float((c.fdir[2] * f) >> 10) + float((c.ddir[2] * g) >> 10);
    if (c.vs > -500) c.vs -= 5;
    c.pos.y += float(c.vs * 20 / 1000);
    if (int hit = -1; insideObject(c.pos, c.model ? c.model->ob.radius : 0, -1, &hit) && hit >= 0 &&
                      instances_[size_t(hit)].building) {
      collected_.insert(c.key);  // return 0: unlinked and deleted (asm 0x533f73)
      changed = true;
      continue;
    }
    const float minY = c.model ? float(c.model->ob.minY) : 0.0f;
    const float gr = groundHeight(c.pos.x, c.pos.z);
    if (c.pos.y + minY <= gr) {
      c.pos.y = gr + 1 - minY;
      c.falling = false;
      changed = true;
    }
  }
  if (changed) syncCarcasses();
}

// FUN_004223b0: own city (+0x3C1) blue, expelled (+0x3CF bit, FUN_004bfcb0) or war (FUN_004c3760, none in the single
// player) red, otherwise green
uint16_t World::cityColour565(int sel) const {
  if (sel != 0) {
    if (homeSelId_ == sel) return 0x001F;
    if (player_ && sel >= 1 && sel <= 4 && ((player_->banned >> (sel - 1)) & 1)) return 0xF800;
    if (atWar(homeSelId_, sel)) return 0xF800;  // FUN_004c3760
  }
  return 0x07E0;
}

Vec3 World::outpostPartPoint(int oi, int k) const {
  const OutpostPart& p = outposts_[size_t(oi)].platforms[size_t(k)];
  const Model* m = const_cast<World*>(this)->model(p.model);
  return {float(p.x), groundHeight(float(p.x), float(p.z)) - (m ? float(m->ob.minY) : 0.0f), float(p.z)};
}

std::string World::mapSquare(float x, float z) const {  // FUN_0054f3a0: "%c%d%d", letters without 'I'
  const Terrain& t = *terrain_;
  const int S = 12, offX = t.width / 2, offZ = t.depth / 2;
  const int px = int(std::lround(x)), pz = int(std::lround(z));
  const int mxp = ((px >> S) + offX) * 45 >> 10, myp = (offZ - (pz >> S) - 1) * 45 >> 10;
  char letter = char('A' + (myp / 9) * 5 + mxp / 9);
  if (letter > 'H') ++letter;  // no 'I'
  char buf[16];
  std::snprintf(buf, sizeof buf, "%c%d%d", letter, myp % 9 + 1, mxp % 9 + 1);
  return buf;
}

}  // namespace sarac
