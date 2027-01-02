#include "game/animals.h"

#include <algorithm>
#include <cmath>
#include <random>
#include <sstream>

#include "core/fixmath.h"
#include "game/debris.h"
#include "core/textfile.h"

namespace sarac {
namespace {
constexpr double kPiRough = 3.1415926;   // DAT_005a55d0 (the original's rounded pi)
constexpr double kFreqScale = 16384.0;   // DAT_005a55c8
constexpr int kSquareShift = 17;         // 2^17 cm per square, 32 x 32 squares
constexpr float kCityExclusion = 110000; // 0x1ADB0 (FUN_0047ffe0)

std::string lower(std::string s) {
  for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
  return s;
}
}  // namespace

bool Animals::load(const Vfs& vfs, bool mode4) {
  types_.clear();
  moves_.clear();
  auto lines = loadTextLines(vfs, mode4 ? "OBJECT\\ANIMALS\\ANIMALSD.TXT" : "OBJECT\\ANIMALS\\ANIMALS.TXT");
  if (!lines) return false;
  AnimalType* cur = nullptr;
  AnimalMovement* mv = nullptr;
  for (const std::string& raw : *lines) {
    std::istringstream ss(raw);
    std::string key;
    if (!(ss >> key)) continue;
    const std::string k = lower(key);
    if (k == "animal" || k == "groupanimals") {
      types_.push_back({});
      cur = &types_.back();
      cur->group = k == "groupanimals";
      mv = nullptr;
      continue;
    }
    if (k == "movement") {
      moves_.push_back({});
      mv = &moves_.back();
      cur = nullptr;
      continue;
    }
    if (mv) {  // FUN_00481a50
      if (k == "angle") ss >> mv->angle;
      else if (k == "movementx") { ss >> mv->xBase >> mv->x[0] >> mv->x[1]; mv->x[2] = mv->x[3] = 0; }
      else if (k == "movementxfull") ss >> mv->xBase >> mv->x[0] >> mv->x[1] >> mv->x[2] >> mv->x[3];
      else if (k == "movementyfull") ss >> mv->yBase >> mv->y[0] >> mv->y[1] >> mv->y[2] >> mv->y[3];
      else if (k == "movementz") { ss >> mv->zBase >> mv->z[0] >> mv->z[1]; mv->z[2] = mv->z[3] = 0; }
      else if (k == "movementzfull") ss >> mv->zBase >> mv->z[0] >> mv->z[1] >> mv->z[2] >> mv->z[3];
      else if (k == "endmovement") mv = nullptr;
      continue;
    }
    if (!cur) continue;
    AnimalType& a = *cur;  // FUN_00482270 / FUN_00482a30
    if (k == "nameobject") ss >> a.model;
    else if (k == "attack") a.attack = true;
    else if (k == "attackonlyonce") a.attackOnce = true;
    else if (k == "attacksecondary") a.attackSecondary = true;
    else if (k == "timeforsecondaryattack") { int v = 0; ss >> v; a.timeSecondary = v * 1000; }
    else if (k == "probability") ss >> a.probability;
    else if (k == "damagepts") ss >> a.damagePts;
    else if (k == "trupindex") ss >> a.trupIndex;
    else if (k == "attackdistance") { int v = 0; ss >> v; a.attackDistance = v * 100; }
    else if (k == "maxdamagelevel") ss >> a.maxDamageLevel;
    else if (k == "dividespeed") ss >> a.divideSpeed;
    else if (k == "multiplyspeed") ss >> a.multiplySpeed;
    else if (k == "minmaxdepth") { int lo = 0, hi = 0; ss >> lo >> hi; a.minDepth = lo * 100; a.maxDepth = hi * 100; }
    else if (k == "minmaxdisttocity") { int lo = 0, hi = 0; ss >> lo >> hi; a.minDistCity = lo * 100; a.maxDistCity = hi * 100; }
    else if (k == "zigzag") ss >> a.zigzag[0] >> a.zigzag[1];
    else if (k == "fluctuation") ss >> a.fluct[0] >> a.fluct[1];
    else if (k == "yfluctuation") ss >> a.yfluct[0] >> a.yfluct[1];
    else if (k == "deltaheightoverterrain") { ss >> a.deltaHeight; if (!(ss >> a.deltaHeight2)) a.deltaHeight2 = 0; }
    else if (k == "maxattackdamageperc") ss >> a.maxAttackDamagePerc;
    else if (k == "count") {  // "7-11"
      std::string c;
      ss >> c;
      const auto d = c.find('-');
      a.countMin = std::atoi(c.c_str());
      a.countMax = d != std::string::npos ? std::atoi(c.c_str() + d + 1) : a.countMin;
    } else if (k == "distdir") ss >> a.distDir;
    else if (k == "distright") ss >> a.distRight;
    else if (k == "distup") ss >> a.distUp;
    else if (k == "faceorientation") a.faceOrientation = true;
    if (a.divideSpeed == 0) a.divideSpeed = 1;
  }
  return !types_.empty() && !moves_.empty();
}

void Animals::distribute(const Ground& ground, float worldSize, const std::vector<std::pair<float, float>>& cities,
                         const SquareDepth& squareDepth, unsigned seed, const KeepOut& keepOut, double clockBase) {
  animals_.clear();
  if (types_.empty() || moves_.empty()) return;
  // FUN_0047ffe0 starts with srand(1) (asm 0x47fff6): the distribution is the same in every game; FUN_0047b1f0 =
  // MSVC rand % (span + 1) + lo (rand * span >> 15 from span 10000)
  MsRand rng;
  rng.state = seed;
  auto rnd = [&](int a, int b) { return rng.range(a, b); };
  // the school member offsets are drawn later in the original (FUN_00404fa0 at the first full view, from the stream
  // that FUN_0047b230 re-seeds with the timer): an own stream here
  MsRand later;
  later.state = seed * 0x9E3779B9u + 7u;
  const float half = worldSize / 2;
  const float sq = float(1 << kSquareShift);
  const int nMoves = int(moves_.size());
  // squares in the original order (asm 0x4806d6..): outer x from +x (centre 0x1F0000 - i * 0x20000), inner z from +z
  for (int sx = 31; sx >= 0; --sx)
    for (int sz = 31; sz >= 0; --sz) {
      // square depth table (Terrain +0x2DD4 = min / +0x2DD8 = max of sea - height + 30000 over its 32 x 32 cells,
      // FUN_00543f70)
      const float x0 = -half + sx * sq, z0 = -half + sz * sq;
      const std::array<int, 2> sd = squareDepth(sx, sz);
      const int tMin = sd[0], tMax = sd[1];
      // all animals of a square share its centre (+8/+0xC; asm 0x4806de/0x480700: 0x1F0000 - i * 0x20000)
      const float cx = x0 + sq / 2, cz = z0 + sq / 2;
      // MinMaxDistToCity (asm 0x48075c..): FUN_00482e10 = min over the city rectangles DAT_00639700 of the (x, z) length
      // of the per-axis gap between the square [c - 0x10000, c + 0x10000] and the rectangle (0 when they overlap);
      // FUN_00482ed0 = min over the cities of the length of the larger of the two edge gaps per axis
      auto gap = [](int a0, int a1, int r0, int r1) { return a0 > r1 ? a0 - r1 : a1 < r0 ? r0 - a1 : 0; };
      int dMin = 0, dFar = 0;
      {
        const int qx0 = int(cx) - 0x10000, qx1 = int(cx) + 0x10000, qz0 = int(cz) - 0x10000, qz1 = int(cz) + 0x10000;
        bool first = true, zero = false, farZero = false;  // a length 0 returns 0 at once (both functions)
        for (const auto& r : keepOut.cityRects) {
          const int rx0 = int(r[0]), rx1 = int(r[0] + r[2]), rz0 = int(r[1]), rz1 = int(r[1] + r[3]);
          const int d = fx::length2(gap(qx0, qx1, rx0, rx1), gap(qz0, qz1, rz0, rz1));
          if (d == 0) zero = true;
          if (first || d < dMin) dMin = d;
          const int fx0 = std::max(gap(qx0, qx0, rx0, rx1), gap(qx1, qx1, rx0, rx1));
          const int fz0 = std::max(gap(qz0, qz0, rz0, rz1), gap(qz1, qz1, rz0, rz1));
          const int f = fx::length2(fx0, fz0);
          if (f == 0) farZero = true;
          if (first || f < dFar) dFar = f;
          first = false;
        }
        if (zero) dMin = 0;
        if (farZero) dFar = 0;
      }
      (void)cities;
      // candidate types (asm 0x48072e..0x4807b9): +0x20 (MinDepth a * 100) <= +0x2DD4 and +0x1C (b * 100) >= +0x2DD8
      std::vector<int> cand;
      std::vector<int> cum;
      int sum = 0;
      for (int ti = 0; ti < int(types_.size()); ++ti) {
        const AnimalType& a = types_[size_t(ti)];
        if (a.minDepth != -1 && !(a.minDepth <= tMin && a.maxDepth >= tMax)) continue;
        if (a.minDistCity != -1 && (a.minDistCity > dMin || a.maxDistCity < dFar)) continue;
        cand.push_back(ti);
        sum += a.probability;
        cum.push_back(sum);
      }
      if (cand.empty() || sum <= 0) continue;
      std::vector<char> used(size_t(nMoves), 0);
      for (int tryN = 0; tryN < 25; ++tryN) {
        // movement: random, each one once per square - a used one is replaced by the nearest free one below, else
        // above; none left ends the square (asm 0x480825..0x480881, marked before the checks)
        int mi = rnd(0, nMoves - 1);
        if (used[size_t(mi)]) {
          int k = mi - 1;
          while (k >= 0 && used[size_t(k)]) --k;
          if (k < 0) {
            k = mi + 1;
            while (k < nMoves && used[size_t(k)]) ++k;
            if (k >= nMoves) break;
          }
          mi = k;
        }
        used[size_t(mi)] = 1;
        const AnimalMovement& m = moves_[size_t(mi)];
        const float bx = cx + float(m.xBase), bz = cz + float(m.zBase);
        // path base inside a city rectangle grown by 110000 cm (0x1ADB0, asm 0x4808c8..0x480911) -> no animal
        bool blocked = false;
        for (const auto& r : keepOut.cityRects)
          if (bx > r[0] - kCityExclusion && bx < r[0] + r[2] + kCityExclusion && bz > r[1] - kCityExclusion &&
              bz < r[1] + r[3] + kCityExclusion)
            blocked = true;
        // refineries (10000) / outposts (20000): per axis |d| - D against both path amplitudes (asm 0x480934..0x480afa)
        auto near = [&](float px, float pz, int d) {
          const int ex = int(std::fabs(px - bx)) - d, ez = int(std::fabs(pz - bz)) - d;
          const bool nx = std::abs(int(m.x[0])) > ex || std::abs(int(m.x[2])) > ex;
          const bool nz = std::abs(int(m.z[0])) > ez || std::abs(int(m.z[2])) > ez;
          return nx && nz;
        };
        for (const auto& [px, pz] : keepOut.refineries) blocked = blocked || near(px, pz, 10000);
        for (const auto& [px, pz] : keepOut.outposts) blocked = blocked || near(px, pz, 20000);
        if (blocked) continue;
        // type by Probability: FUN_0047b1f0(1, sum), first cumulative sum >= r
        const int r = rnd(1, sum);
        int k = 0;
        while (cum[size_t(k)] < r) ++k;
        const AnimalType& a = types_[size_t(cand[size_t(k)])];
        Animal an;
        an.type = cand[size_t(k)];
        an.movement = mi;
        an.cx = cx;
        an.cz = cz;
        an.phase = clockBase;
        an.hp = a.maxDamageLevel * 10000;
        // height over the ground (asm 0x480b43..0x480ba6): FUN_0047b1f0(b, min(a, +0x2DD4 / 100 - 100)) in metres;
        // the original reports an error for a negative limit and keeps it
        {
          const int limit = tMin / 100 - 100;
          const int hi = a.deltaHeight > limit ? limit : a.deltaHeight;
          an.height = rnd(a.deltaHeight2, hi);
        }
        if (a.group) {  // FUN_00404e80: +0x3E = min, or FUN_0047b1f0(min, max) with a maximum
          an.count = a.countMax > a.countMin ? rnd(a.countMin, a.countMax) : a.countMin;
          auto half = [](int d) { return d / 2; };  // (d - (d >> 31)) >> 1
          for (int mm = 0; mm < an.count; ++mm)   // FUN_00404da0 (the original makes them at the first full view)
            an.offsets.push_back({later.range(-half(a.distDir), half(a.distDir)), later.range(-half(a.distUp), half(a.distUp)),
                                  later.range(-half(a.distRight), half(a.distRight))});
        }
        animals_.push_back(an);
      }
    }
}

void Animals::localPath(const Animal& an, double t, double& x, double& y, double& z) const {
  const AnimalType& a = types_[size_t(an.type)];
  const AnimalMovement& m = moves_[size_t(an.movement)];
  const double sp = double(a.multiplySpeed) * kPiRough * 0.001953125 / double(a.divideSpeed);
  auto w = [&](double f) { return f / kFreqScale * sp; };
  // FUN_00401680 / 004016a0 / 004016f0 / 00401730 (X), 004018f0 / 00401930 / 00401990 / 004019b0 (Z)
  const double ax2 = a.zigzag[0] != 0 ? a.zigzag[0] : m.x[2], wx2 = w(a.zigzag[1] != 0 ? a.zigzag[1] : m.x[3]);
  const double az1 = a.zigzag[0] != 0 ? a.zigzag[0] : m.z[0], wz1 = w(a.zigzag[1] != 0 ? a.zigzag[1] : m.z[1]);
  const double ay1 = a.yfluct[0] != 0 ? a.yfluct[0] : m.y[0], wy1 = w(a.yfluct[1] != 0 ? a.yfluct[1] : m.y[1]);
  const double lx = m.x[0] * std::cos(w(m.x[1]) * t) + ax2 * std::sin(wx2 * t);
  const double lz = az1 * std::cos(wz1 * t) + m.z[2] * std::sin(w(m.z[3]) * t);
  y = ay1 * std::cos(wy1 * t) + m.y[2] * std::sin(w(m.y[3]) * t);
  // rotation by Angle (FUN_00401630: Angle * pi / 512)
  const double r = kPiRough * m.angle * 0.001953125;
  x = m.xBase + lx * std::cos(r) - lz * std::sin(r);
  z = m.zBase + lz * std::cos(r) + lx * std::sin(r);
  // Fluctuation: circle of radius +0x54 with frequency +0x5C (FUN_00401a00 / FUN_00401a20)
  if (a.fluct[0] != 0) {
    const double wf = a.fluct[1] / kFreqScale * kPiRough * 0.001953125;
    x -= a.fluct[0] * std::sin(wf * t);
    z += a.fluct[0] * std::cos(wf * t);
  }
}

void Animals::localPathDeriv(const Animal& an, double t, double& x, double& y, double& z) const {
  // first block of FUN_00401f50: the same terms as localPath, differentiated (sin / cos pairs times the frequency)
  const AnimalType& a = types_[size_t(an.type)];
  const AnimalMovement& m = moves_[size_t(an.movement)];
  const double sp = double(a.multiplySpeed) * kPiRough * 0.001953125 / double(a.divideSpeed);
  auto w = [&](double f) { return f / kFreqScale * sp; };
  const double ax2 = a.zigzag[0] != 0 ? a.zigzag[0] : m.x[2], wx2 = w(a.zigzag[1] != 0 ? a.zigzag[1] : m.x[3]);
  const double az1 = a.zigzag[0] != 0 ? a.zigzag[0] : m.z[0], wz1 = w(a.zigzag[1] != 0 ? a.zigzag[1] : m.z[1]);
  const double ay1 = a.yfluct[0] != 0 ? a.yfluct[0] : m.y[0], wy1 = w(a.yfluct[1] != 0 ? a.yfluct[1] : m.y[1]);
  const double w1 = w(m.x[1]), wz3 = w(m.z[3]), wy3 = w(m.y[3]);
  const double lx = -m.x[0] * w1 * std::sin(w1 * t) + ax2 * wx2 * std::cos(wx2 * t);
  const double lz = -az1 * wz1 * std::sin(wz1 * t) + m.z[2] * wz3 * std::cos(wz3 * t);
  y = -ay1 * wy1 * std::sin(wy1 * t) + m.y[2] * wy3 * std::cos(wy3 * t);
  const double r = kPiRough * m.angle * 0.001953125;
  x = lx * std::cos(r) - lz * std::sin(r);
  z = lz * std::cos(r) + lx * std::sin(r);
  if (a.fluct[0] != 0) {
    const double wf = a.fluct[1] / kFreqScale * kPiRough * 0.001953125;
    x -= a.fluct[0] * wf * std::cos(wf * t);
    z -= a.fluct[0] * wf * std::sin(wf * t);
  }
}

double Animals::pathTime(const Animal& an, uint32_t t) const {
  uint32_t pt = t;
  if (an.state == 4) pt = an.t52 + 2u * (t - an.t56);
  else if (an.state == 8) {
    const uint32_t e = t - an.t46;
    if (e <= 20000) pt = an.t46 + 3u * e;
    else if (e <= 100000) pt = an.t46 + uint32_t(int(double(e - 20000) * 0.5 + 60000.0));
  }
  return double(pt) + an.phase;
}

void Animals::pathPose(const Animal& an, double pathMs, const Ground& ground, int pos[3], int dir[3]) const {
  double lx, ly, lz, dx, dy, dz;
  localPath(an, pathMs, lx, ly, lz);
  localPathDeriv(an, pathMs, dx, dy, dz);
  // FUN_00401ba0 (asm 0x401ed5..0x401f0e): y = movement base Y (+0x2C) + Y path + ground(x, z) + 100 * height (+0x10)
  const float x = an.cx + float(lx), z = an.cz + float(lz);
  const AnimalMovement& m = moves_[size_t(an.movement)];
  pos[0] = int(x);
  pos[2] = int(z);
  pos[1] = int(float(m.yBase) + float(int(ly)) + ground(x, z) + 100.0f * float(an.height));
  // FUN_00401f50 end (asm 0x402637..): d * 1024 / |d| as doubles, ftol per component, then FUN_00553290(10)
  const double l = std::sqrt(dx * dx + dy * dy + dz * dz) * 0.0009765625;
  if (l > 0) {
    dir[0] = int(dx / l);
    dir[1] = int(dy / l);
    dir[2] = int(dz / l);
    const int il = fx::length3(dir[0], dir[1], dir[2]);
    if (il != 0) for (int k = 0; k < 3; ++k) dir[k] = fx::shiftDiv(dir[k], 10, il);
  }
}

void Animals::position(const Animal& an, double ms, const Ground& ground, float& x, float& y, float& z, float& yaw,
                       float* dirOut) const {
  int p[3], d[3] = {an.dir[0], an.dir[1], an.dir[2]};
  if (an.state == 1 || an.state == 2 || an.state == 3 || an.state == 5) {  // off the path: +0x26 / +0x32
    p[0] = an.pos[0]; p[1] = an.pos[1]; p[2] = an.pos[2];
  } else {
    pathPose(an, pathTime(an, uint32_t(ms < 0 ? 0 : ms)), ground, p, d);
  }
  x = float(p[0]);
  y = float(p[1]);
  z = float(p[2]);
  yaw = float(std::atan2(double(d[0]), double(d[2])));
  if (dirOut) {
    const float l = std::sqrt(float(d[0]) * d[0] + float(d[1]) * d[1] + float(d[2]) * d[2]);
    for (int k = 0; k < 3; ++k) dirOut[k] = l > 0 ? float(d[k]) / l : (k == 2 ? 1.0f : 0.0f);
  }
}

void Animals::members(const Animal& an, double ms, const Ground& ground, std::vector<Member>& out, float& yaw) const {
  out.clear();
  float x, y, z, d[3];
  position(an, ms, ground, x, y, z, yaw, d);
  const AnimalType& a = types_[size_t(an.type)];
  if (!a.group || an.offsets.empty()) {
    out.push_back({x, y, z});
    return;
  }
  // FUN_004053c0: direction +0x32 (3D), up (0, 1024, 0): side = n(up x dir), up' = n(dir x side)
  const double sl = std::sqrt(double(d[2]) * d[2] + double(d[0]) * d[0]);
  const double sx = sl > 0 ? d[2] / sl : 1, sy = 0, sz = sl > 0 ? -d[0] / sl : 0;
  const double ux = d[1] * sz - d[2] * sy, uy = d[2] * sx - d[0] * sz, uz = d[0] * sy - d[1] * sx;
  const uint32_t t = uint32_t(ms < 0 ? 0 : ms);
  for (size_t k = 0; k < an.offsets.size(); ++k) {
    const auto& o = an.offsets[k];
    Member m{x + float(d[0] * o[0] + ux * o[1] + sx * o[2]), y + float(d[1] * o[0] + uy * o[1] + sy * o[2]),
             z + float(d[2] * o[0] + uz * o[1] + sz * o[2])};
    if (a.distUp > 0) {  // FUN_00405630
      const int ang = int(((t / uint32_t(a.distUp)) - uint32_t(k) * 28u) * 8u) & 0x3FF;
      m.y += float((a.distUp * fx::cos1024(ang)) / 2048);
    }
    out.push_back(m);
  }
}

bool Animals::damage(Animal& an, int amount, DamageKind kind) const {
  if (an.dead || isNetDamage(kind) || kind == DamageKind::Collision) return false;
  const int max = an.hp / 10000;
  if (max == 0) return false;
  an.damage += amount * 10000;
  const int d = an.damage / 10000;
  if (d < max) return false;  // (the reaction +0x40 / +0x44 -> state 8: World::hitAnimal)
  an.shredded = d >= max + 30;
  an.dead = true;  // vtable +0x30 (FUN_00402c50)
  return true;
}

}  // namespace sarac
