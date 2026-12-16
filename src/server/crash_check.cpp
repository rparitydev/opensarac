// A292: collision damage as a lower bound - see crash_check.h
#include "server/crash_check.h"

#include <algorithm>
#include <cmath>

#include "game/sub.h"
#include "net/protocol.h"

namespace sarac::server {

namespace {
// net position -> world (around 0), b unwrapped near a
Vec3 worldOf(const std::array<int32_t, 3>& p) {
  const int32_t h = net::kWorldSize / 2;
  return Vec3{float(p[0] >= h ? p[0] - net::kWorldSize : p[0]), float(p[1]), float(p[2] >= h ? p[2] - net::kWorldSize : p[2])};
}
Vec3 near(const Vec3& a, Vec3 b) {
  const float w = float(net::kWorldSize);
  if (b.x - a.x > w / 2) b.x -= w;
  if (a.x - b.x > w / 2) b.x += w;
  if (b.z - a.z > w / 2) b.z -= w;
  if (a.z - b.z > w / 2) b.z += w;
  return b;
}
// Submarine::testPoints: the eight box corners, the nose, the centre
void testPoints(const std::array<int, 6>& box, const Vec3& pos, const CrashReport& r, Vec3 out[10]) {
  int sd[3], up[3], fw[3];
  subAxesRad(r.yaw, r.pitch, r.roll, sd, up, fw);
  auto at = [&](int sx, int uy, int fz) {
    return Vec3{pos.x + (sd[0] * sx + up[0] * uy + fw[0] * fz) / 1024.0f, pos.y + (sd[1] * sx + up[1] * uy + fw[1] * fz) / 1024.0f,
                pos.z + (sd[2] * sx + up[2] * uy + fw[2] * fz) / 1024.0f};
  };
  int n = 0;
  for (int sx : {box[1], box[0]})
    for (int uy : {box[3], box[2]})
      for (int fz : {box[5], box[4]}) out[n++] = at(sx, uy, fz);
  out[8] = at(0, 0, box[4]);
  out[9] = pos;
}
float clearance(const std::array<int, 6>& box, const Vec3& pos, const CrashReport& r, const CrashEnv& env) {
  Vec3 pt[10];
  testPoints(box, pos, r, pt);
  float g = 1e9f;
  for (const Vec3& q : pt) g = std::min(g, q.y - env.ground(q.x, q.z));
  return g;
}
}  // namespace

int objectCrashLower(const CrashReport& a, const CrashReport& b, const std::array<int, 6>& box, int vmax, int vrev,
                     const CrashEnv& env, const CrashTolerance& tol) {
  const int64_t dt = b.t - a.t;
  if (dt <= 0 || dt > tol.maxGapMs || !env.solid) return 0;
  if ((a.flags | b.flags) & (net::SubState::Autopilot | net::SubState::Teleported | net::SubState::Capsule)) return 0;
  // A's forward speed is at least its horizontal speed; full reverse brakes it at most to vmin by B
  const double vh = std::hypot(double(a.vel[0]), double(a.vel[2]));
  double v = vh * 1000.0;
  for (int64_t k = 0; k < dt / 20 && v > 0; ++k) v = Submarine::speedStepOf(v, -10, vmax, vrev);
  const double vmin = std::max(0.0, v) / 1000.0;
  if (vmin < 950.0) return 0;  // FUN_004bf6b0 mode 1: no damage below 750 + 200
  const double vb = std::sqrt(double(b.vel[0]) * b.vel[0] + double(b.vel[1]) * b.vel[1] + double(b.vel[2]) * b.vel[2]);
  if (vb > vmin - tol.stopSlack) return 0;
  // a static object at the box of B along A's travel
  const Vec3 pa = worldOf(a.pos), pb = near(pa, worldOf(b.pos));
  const double vl = std::sqrt(double(a.vel[0]) * a.vel[0] + double(a.vel[1]) * a.vel[1] + double(a.vel[2]) * a.vel[2]);
  if (vl <= 0) return 0;
  const Vec3 d{float(a.vel[0] / vl), float(a.vel[1] / vl), float(a.vel[2] / vl)};
  Vec3 pt[10];
  testPoints(box, pb, b, pt);
  bool contact = false;
  for (int k = 0; k < 10 && !contact; ++k)
    for (int c = 0; c <= tol.contactCm && !contact; c += 50) contact = env.solid(pt[k] + d * float(c));
  if (!contact) return 0;
  return int((vmin - 750.0) / 200.0);
}

int groundCrashLower(const CrashReport& a, const CrashReport& b, const std::array<int, 6>& box, const CrashEnv& env,
                     const CrashTolerance& tol, int64_t lastGroundMs) {
  const int64_t dt = b.t - a.t;
  if (dt <= 0 || dt > tol.maxGapMs || !env.ground || !env.normal) return 0;
  if (a.t - lastGroundMs < kGroundCooldownMs) return 0;
  if ((a.flags | b.flags) & (net::SubState::Autopilot | net::SubState::Teleported | net::SubState::Capsule)) return 0;
  const Vec3 pa = worldOf(a.pos), pb = near(pa, worldOf(b.pos));
  if (clearance(box, pa, a, env) <= float(tol.groundCm) || clearance(box, pb, b, env) > float(tol.groundCm)) return 0;
  // the impact |vel . n| (FUN_004bf700, the normal under the centre) at the contact between A and B: A's velocity
  // against the normals along the way, less the most it can change in dt
  double vn = 1e9;
  for (int k = 0; k <= 4; ++k) {
    const float f = k / 4.0f;
    const Vec3 p = pa + (pb - pa) * f;
    Vec3 n = env.normal(p.x, p.z);
    const float nl = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
    if (nl <= 0) return 0;
    n = n * (1.0f / nl);
    vn = std::min(vn, -(a.vel[0] * double(n.x) + a.vel[1] * double(n.y) + a.vel[2] * double(n.z)));
    vn = std::min(vn, -(b.vel[0] * double(n.x) + b.vel[1] * double(n.y) + b.vel[2] * double(n.z)));
  }
  vn -= double(tol.velChange) * double(dt) / 2000.0;
  if (vn < 950.0) return 0;
  return int((vn - 750.0) / 200.0);
}

}  // namespace sarac::server
