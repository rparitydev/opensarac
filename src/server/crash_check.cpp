// A292: collision damage as a lower bound - see crash_check.h
#include "server/crash_check.h"

#include <algorithm>
#include <cmath>

#include "game/sub.h"
#include "net/protocol.h"

namespace sarac::server {

namespace {
// net position -> world (around 0), b unwrapped near a
Vec3 worldOf(const std::array<int32_t, 3>& pos) {
  const int32_t half = net::kWorldSize / 2;
  return Vec3{float(pos[0] >= half ? pos[0] - net::kWorldSize : pos[0]), float(pos[1]),
              float(pos[2] >= half ? pos[2] - net::kWorldSize : pos[2])};
}
Vec3 near(const Vec3& anchor, Vec3 point) {
  const float worldSize = float(net::kWorldSize);
  if (point.x - anchor.x > worldSize / 2) point.x -= worldSize;
  if (anchor.x - point.x > worldSize / 2) point.x += worldSize;
  if (point.z - anchor.z > worldSize / 2) point.z -= worldSize;
  if (anchor.z - point.z > worldSize / 2) point.z += worldSize;
  return point;
}
// Submarine::testPoints: the eight box corners, the nose, the centre
void testPoints(const std::array<int, 6>& box, const Vec3& pos, const CrashReport& report, Vec3 out[10]) {
  int sd[3], up[3], fw[3];
  subAxesRad(report.yaw, report.pitch, report.roll, sd, up, fw);
  auto at = [&](int sx, int uy, int fz) {
    return Vec3{pos.x + (sd[0] * sx + up[0] * uy + fw[0] * fz) / 1024.0f, pos.y + (sd[1] * sx + up[1] * uy + fw[1] * fz) / 1024.0f,
                pos.z + (sd[2] * sx + up[2] * uy + fw[2] * fz) / 1024.0f};
  };
  int count = 0;
  for (int sx : {box[1], box[0]})
    for (int uy : {box[3], box[2]})
      for (int fz : {box[5], box[4]}) out[count++] = at(sx, uy, fz);
  out[8] = at(0, 0, box[4]);
  out[9] = pos;
}
float clearance(const std::array<int, 6>& box, const Vec3& pos, const CrashReport& report, const CrashEnv& env) {
  Vec3 pt[10];
  testPoints(box, pos, report, pt);
  float lowest = 1e9f;
  for (const Vec3& point : pt) lowest = std::min(lowest, point.y - env.ground(point.x, point.z));
  return lowest;
}
}  // namespace

int objectCrashLower(const CrashReport& before, const CrashReport& after, const std::array<int, 6>& box, int vmax,
                     int vrev, const CrashEnv& env, const CrashTolerance& tol) {
  const int64_t dt = after.t - before.t;
  if (dt <= 0 || dt > tol.maxGapMs || !env.solid) return 0;
  if ((before.flags | after.flags) & (net::SubState::Autopilot | net::SubState::Teleported | net::SubState::Capsule))
    return 0;
  // A's forward speed is at least its horizontal speed; full reverse brakes it at most to vmin by B
  const double vh = std::hypot(double(before.vel[0]), double(before.vel[2]));
  double speed = vh * 1000.0;
  for (int64_t k = 0; k < dt / 20 && speed > 0; ++k) speed = Submarine::speedStepOf(speed, -10, vmax, vrev);
  const double vmin = std::max(0.0, speed) / 1000.0;
  if (vmin < 950.0) return 0;  // FUN_004bf6b0 mode 1: no damage below 750 + 200
  const double vb = std::sqrt(double(after.vel[0]) * after.vel[0] + double(after.vel[1]) * after.vel[1] +
                              double(after.vel[2]) * after.vel[2]);
  if (vb > vmin - tol.stopSlack) return 0;
  // a static object at the box of B along A's travel
  const Vec3 pa = worldOf(before.pos), pb = near(pa, worldOf(after.pos));
  const double vl = std::sqrt(double(before.vel[0]) * before.vel[0] + double(before.vel[1]) * before.vel[1] +
                              double(before.vel[2]) * before.vel[2]);
  if (vl <= 0) return 0;
  const Vec3 dir{float(before.vel[0] / vl), float(before.vel[1] / vl), float(before.vel[2] / vl)};
  Vec3 pt[10];
  testPoints(box, pb, after, pt);
  bool contact = false;
  for (int k = 0; k < 10 && !contact; ++k)
    for (int c = 0; c <= tol.contactCm && !contact; c += 50) contact = env.solid(pt[k] + dir * float(c));
  if (!contact) return 0;
  return int((vmin - 750.0) / 200.0);
}

int groundCrashLower(const CrashReport& before, const CrashReport& after, const std::array<int, 6>& box,
                     const CrashEnv& env, const CrashTolerance& tol, int64_t lastGroundMs) {
  const int64_t dt = after.t - before.t;
  if (dt <= 0 || dt > tol.maxGapMs || !env.ground || !env.normal) return 0;
  if (before.t - lastGroundMs < kGroundCooldownMs) return 0;
  if ((before.flags | after.flags) & (net::SubState::Autopilot | net::SubState::Teleported | net::SubState::Capsule))
    return 0;
  const Vec3 pa = worldOf(before.pos), pb = near(pa, worldOf(after.pos));
  if (clearance(box, pa, before, env) <= float(tol.groundCm) || clearance(box, pb, after, env) > float(tol.groundCm))
    return 0;
  // the impact |vel . n| (FUN_004bf700, the normal under the centre) at the contact between A and B: A's velocity
  // against the normals along the way, less the most it can change in dt
  double vn = 1e9;
  for (int k = 0; k <= 4; ++k) {
    const float fraction = k / 4.0f;
    const Vec3 point = pa + (pb - pa) * fraction;
    Vec3 normal = env.normal(point.x, point.z);
    const float nl = std::sqrt(normal.x * normal.x + normal.y * normal.y + normal.z * normal.z);
    if (nl <= 0) return 0;
    normal = normal * (1.0f / nl);
    vn = std::min(
        vn, -(before.vel[0] * double(normal.x) + before.vel[1] * double(normal.y) + before.vel[2] * double(normal.z)));
    vn = std::min(
        vn, -(after.vel[0] * double(normal.x) + after.vel[1] * double(normal.y) + after.vel[2] * double(normal.z)));
  }
  vn -= double(tol.velChange) * double(dt) / 2000.0;
  if (vn < 950.0) return 0;
  return int((vn - 750.0) / 200.0);
}

}  // namespace sarac::server
