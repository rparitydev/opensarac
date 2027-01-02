// A torpedo in flight on the world side (game/torpedoes.h).
#include "game/torpedoes.h"

#include <cmath>

#include "game/tick.h"
#include "game/weapon_rules.h"

namespace sarac {

bool torpedoHold(Torpedo& t, const PoliceBoat* boat, const Vec3& front) {
  if (!torpedoGuided(t) || t.ageMs >= weapon_rules::kHoldMs) return false;
  t.ageMs += kTickMs;
  if (t.towerGuided) {  // the platform stands still: the start point stays
  } else if (boat) {
    t.pos = boat->pos + boat->dir * 500.0f;
    t.dir = boat->dir;
    t.yaw = std::atan2(t.dir.x, t.dir.z);
  } else {
    t.pos = front;
  }
  return true;
}

bool torpedoBubbleDue(Torpedo& t) {
  if ((t.bubbleMs += kTickMs) <= 99) return false;
  t.bubbleMs = 0;
  return true;
}

Vec3 torpedoBubblePoint(const Torpedo& t) {
  const int back = (t.model ? t.model->ob.minZ : 0) - 100;
  return {float(int(t.pos.x) + ((t.dI[0] * back) >> 10)), float(int(t.pos.y) + ((t.dI[1] * back) >> 10)),
          float(int(t.pos.z) + ((t.dI[2] * back) >> 10))};
}

}  // namespace sarac
