// Docking runs (game/dock_run.h).
#include "game/dock_run.h"

#include <cmath>
#include "core/fixmath.h"
#include "game/tick.h"

namespace sarac {

namespace {
// the glide lasts 2500 ms: the steps are the whole way * tick / duration (FUN_00420630: * 0x14 / 0x9C4)
constexpr int kGlideMs = 2500;
}  // namespace

void DockRun::plan(const Vec3& subPos, float yaw, float pitch, float roll, const Vec3* gateNormal) {
  const double cy = std::cos(yaw), sy = std::sin(yaw), cp = std::cos(pitch), sp = std::sin(pitch);
  const double cr = std::cos(roll), sr = std::sin(roll);
  const double f[3] = {sy * cp, sp, cy * cp}, r0[3] = {cy, 0, -sy}, u0[3] = {-sy * sp, cp, -cy * sp};
  std::array<int, 3> n{};
  if (gateNormal) {
    const Vec3 gn = *gateNormal;
    n = {int(std::lround(gn.x * 1024)), int(std::lround(gn.y * 1024)), int(std::lround(gn.z * 1024))};
  } else {
    n = {-int(std::lround(f[0] * 1024)), -int(std::lround(f[1] * 1024)), -int(std::lround(f[2] * 1024))};
  }
  const float p0[3] = {subPos.x, subPos.y, subPos.z}, t0[3] = {to.x, to.y, to.z};
  for (int k = 0; k < 3; ++k) {
    pos[size_t(k)] = int(std::lround(p0[k]));
    dpos[size_t(k)] = (int(std::lround(t0[k])) - pos[size_t(k)]) * kTickMs / kGlideMs;
    dir[size_t(k)] = int(std::lround(f[k] * 1024));
    up[size_t(k)] = int(std::lround((u0[k] * cr + r0[k] * sr) * 1024));
    ddir[size_t(k)] = -(dir[size_t(k)] + n[size_t(k)]) * kTickMs / kGlideMs;
  }
}

void DockRun::advance(double elapsedMs) {
  // no collision during the glide - the branch of FUN_004b66a0 returns before it
  const int want = int(elapsedMs / kTickMs);
  for (; ticks < want; ++ticks) {
    for (int k = 0; k < 3; ++k) {
      pos[size_t(k)] += dpos[size_t(k)];
      dir[size_t(k)] += ddir[size_t(k)];
    }
    const std::array<int, 3> side = fx::cross1024(up, dir);
    up = fx::cross1024(dir, side);
    dir = fx::cross1024(side, up);
  }
}

void DockRun::angles(float& yaw, float& pitch, float& roll) const {
  const double fxv = dir[0], fyv = dir[1], fzv = dir[2];
  const double y = std::atan2(fxv, fzv), p = std::atan2(fyv, std::hypot(fxv, fzv));
  const double cy = std::cos(y), sy = std::sin(y), cp = std::cos(p), sp = std::sin(p);
  const double r0[3] = {cy, 0, -sy}, u0[3] = {-sy * sp, cp, -cy * sp};
  const double ur = up[0] * r0[0] + up[1] * r0[1] + up[2] * r0[2];
  const double uu = up[0] * u0[0] + up[1] * u0[1] + up[2] * u0[2];
  yaw = float(y);
  pitch = float(p);
  roll = float(std::atan2(ur, uu));
}

}  // namespace sarac
