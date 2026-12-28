// The lasers of the outposts' energy guns (game/outpost_lasers.h).
#include "game/outpost_lasers.h"

#include <cmath>

namespace sarac {

bool laserStep(Laser& l, float tick) {
  const float step = kLaserSpeed * tick;
  l.pos = l.pos + l.dir * step;
  l.travelled += step;
  return l.travelled >= kLaserRange;
}

bool laserAim(const Vec3& muzzle, float bx, float bz, const Vec3& target, const Vec3& vel, Vec3& dir) {
  const Vec3 dv = target - muzzle;
  const float dist = std::sqrt(dv.x * dv.x + dv.y * dv.y + dv.z * dv.z);
  if (dist > kLaserRange) return false;
  const Vec3 aim = target + vel * (dist / kLaserSpeed);
  if ((muzzle.x - bx) * (aim.x - bx) < 0 && (muzzle.z - bz) * (aim.z - bz) < 0) return false;
  const Vec3 d = aim - muzzle;
  const float l = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
  if (l <= 0) return false;
  dir = d * (1.0f / l);
  return true;
}

const RemoteSubs::View* nextLaserTarget(const std::vector<RemoteSubs::View>& proxies, int city, int last) {
  const RemoteSubs::View* next = nullptr;
  const RemoteSubs::View* first = nullptr;
  for (const RemoteSubs::View& v : proxies) {
    if (!v.fresh || !laserProxyFlag(v, city)) continue;
    if (!first || v.station < first->station) first = &v;
    if (v.station > last && (!next || v.station < next->station)) next = &v;
  }
  return next ? next : first;
}

}  // namespace sarac
