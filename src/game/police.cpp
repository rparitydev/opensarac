#include "game/police.h"

#include "core/fixmath.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cmath>

namespace sarac {
namespace {
constexpr float kPatrolSpeed = 500;        // DAT_005b753c (cm/s)
constexpr float kHover = 500;              // DAT_005b7520: height over the ground
constexpr float kNear = 100000;            // DAT_005b7594
constexpr float kMaxAbove = kPoliceMaxAbove;  // DAT_005b7554
constexpr float kTurnRate = 0.62831852f;   // DAT_005b7568 (rad/s, heading while attacking)
constexpr float kPitchRate = 0.31415926f;  // DAT_005b7570
constexpr float kPitchMax = 1.1344640f;    // DAT_005b7558 (65 deg)
constexpr float kSlowAngle = 1.2217305f;   // DAT_005b7580 (70 deg)
constexpr float kChaseFast = kPoliceChaseFast, kChaseSlow = 100;  // DAT_005b7588 / DAT_005b758c
constexpr float kClimb = kPoliceClimb;     // DAT_005b7590 (cm/s, height towards the target)
constexpr float kKeepAway = 2000;          // DAT_005b75b4
constexpr double kShotPause = 4000, kAimMs = 2000;   // DAT_005b7548 / DAT_005b754c
constexpr float kShotRange = 30000;
constexpr int kMaxDamage = 1000;           // DAT_005b7598
constexpr float kPi = 3.14159265f;

float len2(float x, float z) { return std::sqrt(x * x + z * z); }
}  // namespace


namespace {
using I3 = std::array<int, 3>;
constexpr int kTurnFull = 0x7D000 / 50;   // DAT_006396f4: 180-degree turn (512 / 50 per second) = 10240 ms
constexpr int kRate = 50;                 // DAT_005b7540 / DAT_005b7578 (1024ths of a turn per second)
constexpr int kWait = 2000;               // DAT_005b75a0: new boat waits at the first docking point
constexpr int kOut = 2000, kOutSpeed = 500;            // DAT_005b759c / DAT_005b75a4
constexpr int kTopAbove = 20000, kClimbSpeed = 1500;   // DAT_005b75a8 / DAT_005b75ac
constexpr int kFlightSpeed = 1500;                     // DAT_005b75b0
constexpr int kObjGap = 2000;                          // DAT_005b7550
int mul4(int a, int b) { return int(int32_t(uint64_t(int64_t(a) * b) >> 4)); }  // FUN_00575f34(4)
int div1024(int v) { return (v + ((v >> 31) & 0x3FF)) >> 10; }                    // signed >> 10 towards zero
void norm2(int& x, int& z) {  // FUN_005536d0(10)
  const int l = fx::length2(x, z);
  if (l != 0) { x = fx::shiftDiv(x, 10, l); z = fx::shiftDiv(z, 10, l); }
}
void norm3(int v[3]) {  // FUN_00553290(10)
  const int l = fx::length3(v[0], v[1], v[2]);
  if (l != 0) for (int k = 0; k < 3; ++k) v[k] = fx::shiftDiv(v[k], 10, l);
}
void cross(const int a[3], const int b[3], int out[3]) {  // FUN_00553370: n(a x b), 1024
  int c[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - b[0] * a[1]};
  const int l = fx::length3(c[0], c[1], c[2]);
  if (l == 0) { out[0] = 0x400; out[1] = 0; out[2] = 0; return; }
  for (int k = 0; k < 3; ++k) out[k] = fx::shiftDiv(c[k], 10, l);
}
// FUN_0046d910: time of a turn a -> b (x, z, 1024) at 50 / 1024 turns per second
int turnTime(const int a[2], const int b[2]) {
  return fx::acos1024(div1024(a[0] * b[0] + a[1] * b[1])) * 1000 / kRate;
}
// FUN_0046d9f0 (ECX = elapsed ms, EDX = 50): a turned by elapsed * 50 / 1000 towards b; the perpendicular is
// (-a.z, a.x) when a.z * b.x - a.x * b.z < 0, else (a.z, -a.x) (so a 180-degree turn always goes that way)
void rotate(int elapsed, const int a[2], const int b[2], int out[2]) {
  if (elapsed == 0) { out[0] = a[0]; out[1] = a[1]; return; }
  int px, pz;
  if (a[1] * b[0] - b[1] * a[0] < 0) { px = -a[1]; pz = a[0]; }
  else { px = a[1]; pz = -a[0]; }
  const int ang = int(uint32_t(elapsed) * uint32_t(kRate) / 1000u);
  const int sn = fx::sin1024(ang), cs = fx::cos1024(ang);
  out[0] = a[0] * cs + px * sn;
  out[1] = a[1] * cs + pz * sn;
  norm2(out[0], out[1]);
}
int iround(float v) { return int(std::lround(v)); }
}  // namespace

void PoliceBoat::toLocalI(int x, int z, int& u, int& v) const {  // FUN_0046f010
  switch (n % 4) {
    case 0: u = x - W / 2 - x0; v = z - D / 2 - z0; break;
    case 1: u = D / 2 + z0 - z; v = x - W / 2 - x0; break;
    case 2: u = W / 2 + x0 - x; v = D / 2 + z0 - z; break;
    default: u = z - D / 2 - z0; v = W / 2 + x0 - x; break;
  }
}

void PoliceBoat::toWorldI(int u, int v, int& x, int& z) const {  // FUN_0046f150
  switch (n % 4) {
    case 0: x = W / 2 + x0 + u; z = D / 2 + z0 + v; break;
    case 1: z = D / 2 + z0 - u; x = W / 2 + x0 + v; break;
    case 2: x = W / 2 + x0 - u; z = D / 2 + z0 - v; break;
    default: z = D / 2 + z0 + u; x = W / 2 + x0 - v; break;
  }
}

void PoliceBoat::toLocal(float x, float z, float& u, float& v) const {
  int iu, iv;
  toLocalI(iround(x), iround(z), iu, iv);
  u = float(iu);
  v = float(iv);
}

Vec3 PoliceBoat::toWorld(float u, float v) const {
  int x, z;
  toWorldI(iround(u), iround(v), x, z);
  return {float(x), 0, float(z)};
}

int PoliceBoat::clampS(int x, int z) const {
  int u, v;
  toLocalI(x, z, u, v);
  if (u < -(lenI / 2)) return 0;
  if (lenI / 2 < u) return lenI;
  return lenI / 2 + u;
}

bool PoliceBoat::nearZone(const Vec3& p) const {  // FUN_0046f4b0 (shrunk sector +- DAT_005b7594)
  int u, v;
  toLocalI(iround(p.x), iround(p.z), u, v);
  const int k = int(kNear);
  return !(v < vMinI - k || vMaxI + k < v || u < uLo - k || uHi + k < u);
}

bool PoliceBoat::inSector(const Vec3& p) const {  // FUN_0046f3b0 (sector before the shrinking)
  int u, v;
  toLocalI(iround(p.x), iround(p.z), u, v);
  if (!(suLo <= u && u <= suHi && v <= svMax && 0 < v)) return false;
  if (!(n < 4 || svMin <= v)) return false;  // FUN_00471050: inner boats from the city edge on
  // diagonal through the city corners with width / depth of the rectangle on every side
  if (u < 0) return mul4(-u, D) < mul4(v, W);
  return mul4(u, D) < mul4(v, W);
}

bool PoliceBoat::inMoveZone(const Vec3& p) const {  // FUN_0046f290 (shrunk sector, trapezoid sides)
  int u, v;
  toLocalI(iround(p.x), iround(p.z), u, v);
  if (v < vMinI || v > vMaxI || u < uLo || u > uHi) return false;
  if (inLo <= u && u <= inHi) return true;
  if (u < inLo) return mul4(u - inLo, vMaxI - vMinI) >= mul4(uLo - inLo, v - vMinI);
  return mul4(u - inHi, vMaxI - vMinI) <= mul4(uHi - inHi, v - vMinI);
}

void Police::build(const std::array<std::array<int, 4>, 4>& rects, const std::array<std::array<int, 3>, 4>& home,
                   const std::array<std::vector<PoliceObstacle>, 4>& objects, const std::array<int, 6>& box,
                   const std::function<float(float, float)>& ground) {
  ground_ = ground;
  box_ = box;
  boats_.clear();
  static const int kPlus[4][2] = {{0x400, 0}, {0, -0x400}, {-0x400, 0}, {0, 0x400}};
  for (int c = 0; c < 4; ++c) {
    const auto& r = rects[size_t(c)];
    for (int n = 0; n < 8; ++n) {
      PoliceBoat b;
      b.city = c;
      b.n = n;
      b.x0 = r[0]; b.z0 = r[1]; b.W = r[2]; b.D = r[3];
      const bool odd = n % 2 == 1, outer = n >= 4;
      b.lenI = odd ? b.D : b.W;                          // +0x214
      const int across = (odd ? b.W : b.D) / 2;
      b.dist = outer ? 75000 : 25000;                    // DAT_005b7538 / DAT_005b7534 (+0x210)
      b.off = across + b.dist;                           // +0x330
      b.vMinI = across + (outer ? 50500 : 3000);         // DAT_005b752c / DAT_005b7524
      b.vMaxI = across + (outer ? 100000 : 49500);       // DAT_005b7530 / DAT_005b7528
      // +0x340 / +0x348 = ftol(v * len / across-extent): even sides W / D, odd sides D / W
      const double ratio = odd ? double(b.D) / double(b.W) : double(b.W) / double(b.D);
      b.uHi = int(double(b.vMaxI) * ratio); b.uLo = -b.uHi;
      b.inHi = int(double(b.vMinI) * ratio); b.inLo = -b.inHi;
      b.half = b.lenI / 2;                               // +0x32C
      b.svMin = b.vMinI; b.svMax = b.vMaxI; b.suLo = b.uLo; b.suHi = b.uHi;
      b.plus[0] = kPlus[n % 4][0]; b.plus[1] = kPlus[n % 4][1];
      b.minus[0] = -b.plus[0]; b.minus[1] = -b.plus[1];
      for (int k = 0; k < 3; ++k) b.home[k] = home[size_t(c)][size_t(k)];
      b.outDir[0] = b.x0 - b.home[0]; b.outDir[1] = 0; b.outDir[2] = b.z0 - b.home[2];
      norm3(b.outDir);
      // city objects inside the sector box shrink it (2000 cm gap + half the box diagonal)
      for (const PoliceObstacle& o : objects[size_t(c)]) {
        int u, v;
        b.toLocalI(o.x, o.z, u, v);
        const int vHi = kObjGap + v + o.r, vLo = v - kObjGap - o.r, uHiO = kObjGap + o.r + u, uLoO = u - kObjGap - o.r;
        if (vHi < b.vMinI || vLo > b.vMaxI || uHiO < b.uLo || uLoO > b.uHi) continue;
        if (uHiO < b.inLo) {
          const int t = b.inLo - kObjGap - o.r - u;
          const int nl = b.inLo - int(double(t) * double(b.vMaxI - b.vMinI) / double(v - b.vMinI + o.r));
          if (nl > b.uLo) b.uLo = nl;
        } else if (b.inHi < uLoO) {
          const int t = u - b.inHi - kObjGap - o.r;
          const int nh = int(double(t) * double(b.vMaxI - b.vMinI) / double(v - b.vMinI + o.r)) + b.inHi;
          if (nh < b.uHi) b.uHi = nh;
        } else if (vHi < b.dist + b.half) {
          if (b.vMinI < vHi) b.vMinI = vHi;
        } else if (b.dist + b.half < vLo) {
          if (vLo < b.vMaxI) b.vMaxI = vLo;
        }  // else "City %d: conflict between MAAT and object" (assert only)
      }
      b.legMs = b.lenI * 1000 / int(kPatrolSpeed);      // +0x30C
      b.cx = float(b.x0 + b.W / 2); b.cz = float(b.z0 + b.D / 2);
      b.len = float(b.lenI); b.offset = float(b.off);
      // FUN_0046e1e0(0, 0, 0): start of the line, facing +u, at game start
      b.stateStartMs = 0; b.s0 = 0; b.atEnd = true; b.flag = 1; b.cur[0] = b.plus[0]; b.cur[1] = b.plus[1];
      const int f[3] = {b.plus[0], 0, b.plus[1]};
      cross(b.up, f, b.side);
      patrolTick(b, 0);
      boats_.push_back(b);
    }
  }
}

int Police::groundI(int x, int z) const { return ground_ ? iround(ground_(float(x), float(z))) : 0; }

// FUN_0051f090 (vtable +0x38): the 8 box corners (up * +0xC0/+0xC4, side * +0xB8/+0xBC, forward * +0xC8/+0xCC) and
// the centre; lift = max(ground + 1 - y) over the points below the ground (0 otherwise)
int Police::lift(const PoliceBoat& b, const int p[3], const int fwd[3]) const {
  int pts[9][3];
  int k = 0;
  for (int uy : {box_[2], box_[3]})
    for (int sx : {box_[0], box_[1]})
      for (int fz : {box_[4], box_[5]}) {
        for (int i = 0; i < 3; ++i)
          pts[k][i] = p[i] + ((b.up[i] * uy) >> 10) + ((b.side[i] * sx) >> 10) + ((fwd[i] * fz) >> 10);
        ++k;
      }
  for (int i = 0; i < 3; ++i) pts[8][i] = p[i];
  int l = 0;
  for (const auto& q : pts) {
    const int g = groundI(q[0], q[2]);
    if (l <= g - q[1]) l = g + 1 - q[1];
  }
  return l;
}

void Police::finishTick(PoliceBoat& b, int p[3], int d[3]) {
  p[1] += lift(b, p, d);
  b.pos = {float(p[0]), float(p[1]), float(p[2])};
  b.up[0] = 0; b.up[1] = 0x400; b.up[2] = 0;
  cross(b.up, d, b.side);
  cross(d, b.side, b.up);
  const float l = std::sqrt(float(d[0]) * d[0] + float(d[1]) * d[1] + float(d[2]) * d[2]);
  if (l > 0) b.dir = {d[0] / l, d[1] / l, d[2] / l};
}

int Police::patrolAt(const PoliceBoat& b, double nowMs, int dir[2]) {
  const int len = b.lenI, v = int(kPatrolSpeed);
  uint32_t el = uint32_t(std::max(0.0, nowMs - b.stateStartMs));
  const bool curPlus = b.cur[0] == b.plus[0] && b.cur[1] == b.plus[1];
  const uint32_t tEnd = b.atEnd ? 0u : uint32_t(curPlus ? (len - b.s0) * 1000 / v : b.s0 * 1000 / v);  // FUN_0046d890
  auto set = [&](const int d[2]) { dir[0] = d[0]; dir[1] = d[1]; };
  if (el <= tEnd) {
    if (curPlus) { set(b.plus); return int(v * el) / 1000 + b.s0; }
    set(b.minus);
    return b.s0 - int(v * el) / 1000;
  }
  el -= tEnd;
  uint32_t first;
  if (tEnd == 0) {  // FUN_0046d950: turn on the spot towards the line direction
    first = b.atEnd ? uint32_t(turnTime(b.cur, b.flag == 1 ? b.plus : b.minus)) : 0u;
    if (el < first) {
      rotate(int(el), b.cur, b.s0 == 0 ? b.plus : b.minus, dir);
      return b.s0;
    }
  } else {  // end of the first leg: 180-degree turn
    first = uint32_t(kTurnFull);
    if (el < first) {
      rotate(int(el), b.flag == 1 ? b.minus : b.plus, b.flag == 1 ? b.plus : b.minus, dir);
      return b.flag == 1 ? 0 : len;
    }
  }
  uint32_t r = (el - first) % uint32_t((b.legMs + kTurnFull) * 2);
  const uint32_t leg = uint32_t(b.legMs);
  if (r < leg) {
    if (b.flag == 0) { set(b.minus); return len - int(v * r) / 1000; }
    set(b.plus);
    return int(v * r) / 1000;
  }
  r -= leg;
  if (r < uint32_t(kTurnFull)) {
    rotate(int(r), b.flag != 0 ? b.plus : b.minus, b.flag != 0 ? b.minus : b.plus, dir);
    return b.flag == 0 ? 0 : len;
  }
  r -= uint32_t(kTurnFull);
  if (r < leg) {
    if (b.flag == 1) { set(b.minus); return len - int(v * r) / 1000; }
    set(b.plus);
    return int(v * r) / 1000;
  }
  r -= leg;
  rotate(int(r), b.flag == 1 ? b.minus : b.plus, b.flag == 1 ? b.plus : b.minus, dir);
  return b.flag == 1 ? 0 : len;
}

void Police::patrolTick(PoliceBoat& b, double nowMs) {  // FUN_0046e180 -> FUN_0046e0e0
  int d2[2];
  const int s = patrolAt(b, nowMs, d2);
  int p[3], d[3] = {d2[0], 0, d2[1]};
  b.toWorldI(s - b.lenI / 2, b.off, p[0], p[2]);
  p[1] = groundI(p[0], p[2]) + int(kHover);
  finishTick(b, p, d);
}

namespace {
// FUN_0046e1e0 / FUN_0046e2b0: patrol from position s (or from an end, turning first) at time t
void patrolFrom(PoliceBoat& b, int s, int flag, const int fin[2], double t) {
  b.state = 0;
  b.stateStartMs = t;
  if (s == 0 || s == b.lenI) {  // FUN_0046e2b0(flag, final direction)
    b.flag = flag;
    b.s0 = flag == 1 ? 0 : b.lenI;
    b.atEnd = true;
    int d[3] = {fin[0], 0, fin[1]};
    norm3(d);
    b.cur[0] = d[0]; b.cur[1] = d[2];
    return;
  }
  b.s0 = s;
  b.atEnd = false;
  b.flag = flag;
  const int* d = flag != 0 ? b.minus : b.plus;
  b.cur[0] = d[0]; b.cur[1] = d[1];
}
// final direction along the line (FUN_004701a0 / FUN_004705a0 end)
void finalDir(PoliceBoat& b, PoliceBoat::Path& q) {
  if (q.s == 0 || q.s == b.lenI) {
    q.flag = q.s == 0 ? 1 : 0;
    q.finT = 0;
    q.fin[0] = q.h[0]; q.fin[1] = q.h[1];
    return;
  }
  const bool back = q.h[1] * b.plus[1] + q.h[0] * b.plus[0] < 0;
  q.flag = back ? 1 : 0;
  const int* f = back ? b.minus : b.plus;
  q.fin[0] = f[0]; q.fin[1] = f[1];
  q.finT = turnTime(q.h, q.fin);
}
}  // namespace

void Police::startReturn(PoliceBoat& b, double nowMs) {  // FUN_004701a0
  PoliceBoat::Path& q = b.path;
  q = {};
  b.state = 3;
  b.stateStartMs = nowMs;
  q.p0[0] = iround(b.pos.x); q.p0[1] = iround(b.pos.y); q.p0[2] = iround(b.pos.z);
  q.d0[0] = iround(b.dir.x * 1024); q.d0[1] = iround(b.dir.y * 1024); q.d0[2] = iround(b.dir.z * 1024);
  q.s = b.clampS(q.p0[0], q.p0[2]);
  int h0[2] = {q.d0[0], q.d0[2]};
  norm2(h0[0], h0[1]);
  b.toWorldI(q.s - b.lenI / 2, b.off, q.t[0], q.t[2]);
  q.t[1] = groundI(q.t[0], q.t[2]) + int(kHover);
  const int dx = q.t[0] - q.p0[0], dz = q.t[2] - q.p0[2];
  if (dx == 0 && dz == 0) {
    q.turn = 0;
    q.h[0] = q.d0[0]; q.h[1] = q.d0[2];
  } else {
    q.h[0] = dx; q.h[1] = dz;
    norm2(q.h[0], q.h[1]);
    q.turn = turnTime(h0, q.h);
  }
  q.pitch0 = fx::asin1024(q.d0[1]);                                 // +0x238
  q.pitchT = std::abs(q.pitch0) * 1000 / kRate;                     // +0x25C
  q.ph1 = std::max(q.pitchT, q.turn);                               // +0x254
  q.horiz = fx::length2(dx, dz) * 1000 / int(kPatrolSpeed);         // +0x264
  q.vert = std::abs(q.t[1] - q.p0[1]) * 1000 / int(kClimb);         // +0x268
  q.travel = std::max(q.horiz, q.vert);                             // +0x260
  finalDir(b, q);                                                   // +0x26C / +0x278 / +0x27C
}

void Police::returnTick(PoliceBoat& b, double nowMs) {  // FUN_0046e740 case 3
  const PoliceBoat::Path& q = b.path;
  const double el = nowMs - b.stateStartMs;
  if (el < 0) return;
  const int t = int(el);
  int p[3], d[3];
  if (t < q.ph1 + q.travel) {
    if (t < q.ph1) {
      int hh[2] = {q.h[0], q.h[1]};
      if (t < q.turn) {
        int a[2] = {q.d0[0], q.d0[2]};
        norm2(a[0], a[1]);
        rotate(t, a, q.h, hh);
      }
      if (t < q.pitchT) {  // pitch back to level at 50 / 1024 turns per second
        const int k = t * kRate / 1000;
        const int ang = q.pitch0 > 0 ? q.pitch0 - k : q.pitch0 + k;
        const int cs = fx::cos1024(ang);
        d[0] = cs * hh[0]; d[1] = fx::sin1024(ang) << 10; d[2] = hh[1] * cs;
      } else {
        d[0] = hh[0]; d[1] = 0; d[2] = hh[1];
      }
      norm3(d);
      for (int k = 0; k < 3; ++k) p[k] = q.p0[k];
    } else {
      const int t2 = t - q.ph1;
      d[0] = q.h[0]; d[1] = 0; d[2] = q.h[1];
      if (t2 < q.horiz) {
        p[0] = q.p0[0] + int(double(q.t[0] - q.p0[0]) * t2 / q.horiz);
        p[2] = q.p0[2] + int(double(q.t[2] - q.p0[2]) * t2 / q.horiz);
      } else {
        p[0] = q.t[0]; p[2] = q.t[2];
      }
      p[1] = t2 < q.vert ? (q.t[1] - q.p0[1]) * t2 / q.vert + q.p0[1] : q.t[1];
    }
  } else {
    int r[2];
    rotate(t - q.ph1 - q.travel, q.h, q.fin, r);
    d[0] = r[0]; d[1] = 0; d[2] = r[1];
    for (int k = 0; k < 3; ++k) p[k] = q.t[k];
  }
  finishTick(b, p, d);
}

void Police::startNew(PoliceBoat& b, double nowMs) {  // FUN_004705a0
  PoliceBoat::Path& q = b.path;
  q = {};
  b.state = 4;
  b.stateStartMs = nowMs;
  b.aiming = false;
  q.outT = kOut * 1000 / kOutSpeed;                                 // +0x280
  for (int k = 0; k < 3; ++k) q.top[k] = b.home[k] + div1024(b.outDir[k] * kOutSpeed * q.outT) / 1000;
  q.top[1] = groundI(b.home[0], b.home[2]) + kTopAbove;             // +0x2C8
  q.climbT = (q.top[1] - b.home[1]) * 1000 / kClimbSpeed;           // +0x284
  q.s = b.clampS(q.top[0], q.top[2]);                               // +0x2A0
  b.toWorldI(q.s - b.lenI / 2, b.off, q.t[0], q.t[2]);              // +0x288
  q.t[1] = groundI(q.t[0], q.t[2]) + int(kHover);
  int h[3] = {q.t[0] - q.top[0], 0, q.t[2] - q.top[2]};
  norm3(h);
  q.h[0] = h[0]; q.h[1] = h[2];                                     // +0x294
  const int od[2] = {b.outDir[0], b.outDir[2]};
  q.turn = turnTime(od, q.h);                                       // +0x2A4
  q.flightT = fx::length2(q.t[0] - q.top[0], q.t[2] - q.top[2]) * 1000 / kFlightSpeed;  // +0x2A8
  finalDir(b, q);                                                   // +0x2B0 / +0x2BC / +0x2AC
  b.damage = 0;
  q.descT = (q.top[1] - q.t[1]) * 1000 / kClimbSpeed;               // +0x2C0
}

void Police::newTick(PoliceBoat& b, double nowMs) {  // FUN_0046e740 case 4
  const PoliceBoat::Path& q = b.path;
  const double el = nowMs - b.stateStartMs;
  if (el < 0) return;
  const int t = int(el);
  int p[3], d[3] = {b.outDir[0], b.outDir[1], b.outDir[2]};
  const int e1 = kWait + q.outT, e2 = e1 + q.climbT, e3 = e2 + q.turn, e4 = e3 + q.flightT, e5 = e4 + q.finT;
  if (t < kWait) {
    for (int k = 0; k < 3; ++k) p[k] = b.home[k];
  } else if (t < e1) {  // 2000 cm out at 500 cm/s
    for (int k = 0; k < 3; ++k) p[k] = b.home[k] + div1024(b.outDir[k] * kOutSpeed * (t - kWait)) / 1000;
  } else if (t < e2) {  // climb to ground + 20000 at 1500 cm/s
    p[0] = q.top[0]; p[2] = q.top[2];
    p[1] = int(uint32_t(uint64_t(uint32_t(t - e1)) * kClimbSpeed) / 1000u) + b.home[1];
  } else if (t < e3) {  // turn towards the patrol line
    for (int k = 0; k < 3; ++k) p[k] = q.top[k];
    int r[2];
    const int od[2] = {b.outDir[0], b.outDir[2]};
    rotate(t - e2, od, q.h, r);
    d[0] = r[0]; d[1] = 0; d[2] = r[1];
  } else if (t < e4) {  // flight at the top height
    p[0] = q.top[0] + int(double(q.t[0] - q.top[0]) * (t - e3) / q.flightT);
    p[1] = q.top[1];
    p[2] = q.top[2] + int(double(q.t[2] - q.top[2]) * (t - e3) / q.flightT);
    d[0] = q.h[0]; d[1] = 0; d[2] = q.h[1];
  } else if (t < e5) {  // turn along the line
    p[0] = q.t[0]; p[1] = q.top[1]; p[2] = q.t[2];
    int r[2];
    rotate(t - e4, q.h, q.fin, r);
    d[0] = r[0]; d[1] = 0; d[2] = r[1];
  } else {  // sink to the line height
    p[0] = q.t[0]; p[2] = q.t[2];
    p[1] = q.top[1] - int(uint32_t(uint64_t(uint32_t(t - e5)) * kClimbSpeed) / 1000u);
    d[0] = q.fin[0]; d[1] = 0; d[2] = q.fin[1];
  }
  finishTick(b, p, d);
}

void Police::startAttack(PoliceBoat& b) {  // FUN_0046fd70 -> FUN_00470cc0 (double copies of position / direction)
  b.state = 2;
  b.pitch = std::asin(std::clamp(b.dir.y, -1.0f, 1.0f));
}

void Police::netState(PoliceBoat& b, int state, uint16_t remote, const Vec3& pos, const Vec3& dir, double timeMs) {
  switch (state) {
    case 2:
      netAttack(b, remote, pos, dir, timeMs);
      break;
    case 3:
      netReturn(b, pos, dir, timeMs);
      break;
    case 4:
      startNew(b, timeMs);
      b.netMs = timeMs;
      break;
    default:
      b.state = 0;  // FUN_0046e740: the patrol at the current time
      b.remote = 0;
      break;
  }
  b.active = true;  // +0x3A0 (FUN_005330c0)
}

void Police::netAttack(PoliceBoat& b, uint16_t remote, const Vec3& pos, const Vec3& dir, double timeMs) {
  b.pos = pos;  // FUN_00470b50: +0x74 / +0x80 from the message, then FUN_0046fd70
  b.dir = dir;
  startAttack(b);
  b.remote = remote;
  b.netMs = timeMs;
}

void Police::netReturn(PoliceBoat& b, const Vec3& pos, const Vec3& dir, double timeMs) {
  b.pos = pos;
  b.dir = dir;
  b.remote = 0;
  startReturn(b, timeMs);
  b.netMs = timeMs;
}

void Police::netDestroyed(PoliceBoat& b, double timeMs, Vec3* wreck) {
  if (wreck) *wreck = b.pos;
  b.remote = 0;
  startNew(b, timeMs);
  b.netMs = timeMs;
}

std::array<bool, 4> Police::update(double nowMs, const PoliceInput& in, std::vector<Fire>& fires,
                                   std::vector<PoliceEvent>* events) {
  std::array<bool, 4> clear{true, true, true, true};
  auto event = [&](PoliceEvent::Kind k, const PoliceBoat& b) {
    if (events) events->push_back({k, b.city, b.n});
  };
  for (PoliceBoat& b : boats_) {
    if (!b.nearZone(in.player)) {  // FUN_00491a20: outside -> inactive (not ticked, state kept), aiming cleared
      if (in.online && b.active) {  // online: an own attack ends (0x2A), out of range (0x2B)
        if (b.state == 2 && b.remote == 0) event(PoliceEvent::Stop, b);
        event(PoliceEvent::Leave, b);
      }
      b.requested = false;  // +0x3A4
      b.active = false;
      b.aiming = false;
      continue;
    }
    clear[size_t(b.city)] = false;
    if (in.online && !b.active) {  // asks the server once (0x27 / 0x9A); active with its answer
      if (!b.requested) {
        b.requested = true;
        event(PoliceEvent::Request, b);
      }
      continue;
    }
    b.active = true;
    if (in.online && b.state == 2 && b.remote != 0) {  // attacks another player: placed by his reports, not ticked
      b.aiming = false;
      continue;
    }
    const bool aggro = in.playerValid && in.enemy[size_t(b.city)] && b.inSector(in.player) &&
                       in.player.y - in.playerGround <= kMaxAbove;  // FUN_0046f530(0)
    switch (b.state) {  // FUN_0046e320 (state changes), then FUN_0046e740 (movement)
      case 0:
        if (aggro) {
          startAttack(b);
          if (in.online) event(PoliceEvent::Attack, b);  // 0x29 FUN_004ac770
        }
        break;
      case 2:
        if (!aggro) {
          startReturn(b, nowMs);
          if (in.online) event(PoliceEvent::Stop, b);  // 0x2A FUN_004ac7d0
        }
        break;
      case 3: {
        const PoliceBoat::Path& q = b.path;
        const double total = double(q.ph1 + q.travel + q.finT);
        if (nowMs - b.stateStartMs >= total) patrolFrom(b, q.s, q.flag, q.fin, b.stateStartMs + total);
        if (aggro) {
          startAttack(b);
          if (in.online) event(PoliceEvent::Attack, b);
        }
        break;
      }
      case 4: {
        const PoliceBoat::Path& q = b.path;
        const double total = double(q.outT + q.climbT + q.turn + q.flightT + q.finT + q.descT + kWait);
        if (nowMs - b.stateStartMs >= total) patrolFrom(b, q.s, q.flag, q.fin, b.stateStartMs + total);
        break;
      }
      default: b.state = 0; break;
    }
    switch (b.state) {
      case 0: patrolTick(b, nowMs); break;
      case 2: attackTick(b, in); break;
      case 3: returnTick(b, nowMs); break;
      case 4: newTick(b, nowMs); break;
      default: break;
    }
    if (shotDue(b, in.player, nowMs, in.torpedoInFlight[b.city][b.n])) fires.push_back({b.city, b.n, b.pos, b.dir});
  }
  return clear;
}

// FUN_0046fe20 / FUN_0046ff50 / FUN_00470040: attacking, the target within kShotRange and the bow cone, kShotPause
// after the last shot, no own torpedo in flight - then kAimMs of aiming
bool Police::shotDue(PoliceBoat& b, const Vec3& player, double nowMs, bool torpedoInFlight) {
  bool cone = false;
  if (b.state == 2) {
    const Vec3 d = player - b.pos;
    const float dist = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    if (dist < kShotRange && dist > 1) {
      const float c = (d.x * b.dir.x + d.y * b.dir.y + d.z * b.dir.z) / dist;
      cone = c >= std::cos(86.0f / 1024.0f * 2 * kPi);
    }
  }
  const bool ready = cone && nowMs - b.lastShotMs >= kShotPause && !torpedoInFlight;
  if (!ready) {
    b.aiming = false;
    return false;
  }
  if (!b.aiming) {
    b.aiming = true;
    b.aimStartMs = nowMs;
  }
  if (nowMs - b.aimStartMs < kAimMs) return false;
  b.aiming = false;
  b.lastShotMs = nowMs;
  return true;
}

// FUN_0046f6b0 (20 ms tick)
void Police::attackTick(PoliceBoat& b, const PoliceInput& in) {
  const Vec3 d = in.player - b.pos;
  const float hd = len2(d.x, d.z), dist = std::sqrt(hd * hd + d.y * d.y);
  if (dist < 1) return;
  float hx = b.dir.x, hz = b.dir.z;
  const float hl = len2(hx, hz);
  if (hl > 1e-4f) { hx /= hl; hz /= hl; } else { hx = 0; hz = 1; }
  float angle = 0;
  if (hd >= 1) {  // heading towards the target by at most DAT_005b7568 * 0.02
    const float tx = d.x / hd, tz = d.z / hd;
    angle = std::acos(std::clamp(hx * tx + hz * tz, -1.0f, 1.0f));
    const float maxA = kTurnRate * 0.02f;
    if (angle <= maxA) { hx = tx; hz = tz; }
    else {
      const float s = (hx * tz - hz * tx) >= 0 ? 1.0f : -1.0f;  // turn side
      const float ca = std::cos(maxA), sa = std::sin(maxA) * s;
      const float nx = hx * ca - hz * sa, nz = hx * sa + hz * ca;
      hx = nx; hz = nz;
    }
  }
  // pitch: towards the target (limited to 65 deg), 0 while the target is more than 70 deg off the heading
  float want = std::atan2(d.y, std::max(1.0f, hd));
  if (std::abs(want) > kPitchMax) want = want > 0 ? kPitchMax : -kPitchMax;
  if (angle > kSlowAngle) want = 0;
  const float step = kPitchRate * 0.02f;
  b.pitch = b.pitch < want ? std::min(want, b.pitch + step) : std::max(want, b.pitch - step);
  b.dir = {hx * std::cos(b.pitch), std::sin(b.pitch), hz * std::cos(b.pitch)};
  if (dist >= kKeepAway) {
    if (b.inMoveZone(in.player)) {
      const float v = (angle > kSlowAngle ? kChaseSlow : kChaseFast) * 0.02f;
      b.pos = b.pos + b.dir * v;
    }
    const float dy = kClimb * 0.02f;  // height towards the target's (+0xDC)
    if (b.pos.y >= in.player.y) b.pos.y = std::max(in.player.y, b.pos.y - dy);
    else b.pos.y = std::min(in.player.y, b.pos.y + dy);
  }
  // FUN_00470d00 (ftol to the integer position), vtable +0x38 lift, then up / side from the direction
  int p[3] = {int(b.pos.x), int(b.pos.y), int(b.pos.z)};
  int fw[3] = {int(b.dir.x * 1024), int(b.dir.y * 1024), int(b.dir.z * 1024)};
  const int l = lift(b, p, fw);
  if (l != 0) b.pos.y += float(l);
  b.up[0] = 0; b.up[1] = 0x400; b.up[2] = 0;
  cross(b.up, fw, b.side);
  cross(fw, b.side, b.up);
}

bool Police::damage(PoliceBoat& b, int amount, int type, double nowMs, Vec3* wreck) {
  if (type == 0xE || type == 0xF) return false;
  b.damage += amount;
  if (b.damage <= kMaxDamage) return false;
  if (wreck) *wreck = b.pos;  // FUN_00470e30: wreck object (vtable 0x5928f4) with the boat model
  startNew(b, nowMs);         // FUN_004705a0: the boat starts again from the first docking point (damage 0, state 4)
  return true;
}

PoliceBoat* Police::boatAt(int city, int boat) {
  if (city < 1 || city > 4 || boat < 0 || boat > 7 || boats_.size() < 32) return nullptr;
  return &boats_[size_t((city - 1) * 8 + boat)];
}

void Police::netMessage(PoliceBoat& b, int kind, int state, uint16_t target, const Vec3& pos, const Vec3& dir,
                        double timeMs, uint16_t ownStation, const Vec3& player) {
  if (kind == 0) {  // FUN_004a4c90: only near its zone; target = the own station -> the own player (+0x3CC = 0)
    if (!b.nearZone(player)) return;
    netState(b, state, target == ownStation ? 0 : target, pos, dir, timeMs);
    return;
  }
  if (target == ownStation) return;  // the own reports come back (FUN_004a4e60 / FUN_004a4fc0 ignore them)
  if (kind == 1) {
    if (b.nearZone(player)) netAttack(b, target, pos, dir, timeMs);
  } else {
    netReturn(b, pos, dir, timeMs);
  }
}

void Police::netEscort(PoliceBoat& b, uint16_t station, const Vec3& pos, const Vec3& dir, double timeMs) {
  if (b.state == 4 || !(timeMs - b.netMs > 5000 || (b.state == 2 && b.remote == station))) return;
  netAttack(b, station, pos, dir, timeMs);
}

std::array<bool, 4> Police::enemyCities(const std::array<bool, 4>& attacker, int homeSel, int beaconMask, int banned) {
  std::array<bool, 4> e{};
  for (int c = 0; c < 4; ++c) {
    const bool ban = (banned >> c) & 1;
    e[size_t(c)] = attacker[size_t(c)] || (homeSel != c + 1 && !((beaconMask >> c) & 1) && ban);
  }
  return e;
}

}  // namespace sarac

