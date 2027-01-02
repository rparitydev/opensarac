// Devices in flight (game/flights.h): the common flight step.
#include "game/flights.h"

#include <cmath>
#include "core/fixmath.h"

namespace sarac {

bool flightStep(Vec3& pos, const Vec3& target, int speed, int arrive) {
  int n[3] = {int(std::lround(target.x - pos.x)), int(std::lround(target.y - pos.y)), int(std::lround(target.z - pos.z))};
  fx::norm1024(n);
  for (int k = 0; k < 3; ++k) {
    const int scaledStep = n[k] * speed / 1000 * 20;
    const int stepCm = fx::div1024(scaledStep);
    (k == 0 ? pos.x : k == 1 ? pos.y : pos.z) += float(stepCm);
  }
  const Vec3 r = target - pos;
  return std::sqrt(r.x * r.x + r.y * r.y + r.z * r.z) > float(arrive);
}

}  // namespace sarac
