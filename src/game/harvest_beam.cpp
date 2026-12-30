// The harvest beam's movement steps (game/harvest_beam.h).
#include "game/harvest_beam.h"

#include <cmath>

namespace sarac {

bool beamPullStep(Vec3& point, const Vec3& object) {
  // pull: d = object - point (FUN_00576028 before the step); < 300 -> reached; else point += d * 40000 / 1000 >> 10
  const Vec3 d = object - point;
  if (std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z) < 300.0f) return true;
  point.x += float((int(d.x) * 40000 / 1000) >> 10);
  point.z += float((int(d.z) * 40000 / 1000) >> 10);
  return false;
}

bool flyerStep(Vec3& p, const Vec3& subPos, const int* f, const int* u) {
  // target T = SARAC + 200 forward (+0x80) - 200 up (+0x8C)
  const float tx = subPos.x + float((f[0] * 200 - u[0] * 200) >> 10);
  const float ty = subPos.y + float((f[1] * 200 - u[1] * 200) >> 10);
  const float tz = subPos.z + float((f[2] * 200 - u[2] * 200) >> 10);
  p.x += float((int(tx - p.x) * 20) >> 9);
  p.y += float((int(ty - p.y) * 20) >> 9);
  p.z += float((int(tz - p.z) * 20) >> 9);
  const float dx = p.x - tx, dy = p.y - ty, dz = p.z - tz;
  return std::sqrt(dx * dx + dy * dy + dz * dz) < 200.0f;
}

}  // namespace sarac
