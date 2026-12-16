// The flight rules of the own moving weapons as one tick model (A289): shared by the client (World's
// torpedo tick, updateTorpedoes) and the server (server/weapon_check.h), which follows the stepInfo copies of every
// station with them. Original: unguided torpedo FUN_005244d0 (+10 cm/s per 20 ms tick, step = mean speed * 20 / 1000),
// harpoon FUN_005231f0 and guided torpedo FUN_00524960 (+40 per tick, step = speed * 20 / 1000; the guided one turns
// its direction by at most sin1024(2) towards the target per tick and is held at the launching ship for
// DAT_005dadd0 = 1000 ms), start 500 cm ahead of the SARAC less 100 up (FUN_00555790, World::frontPoint) at
// max(max speed / 2, own speed); launch values weapons::baseShot.
#pragma once
#include <algorithm>
#include <cmath>

#include "core/fixmath.h"

namespace sarac::weapon_rules {

constexpr int kTickMs = 20;
constexpr int kUnguidedAccel = 10;  // FUN_005244d0
constexpr int kGuidedAccel = 40;    // FUN_00524960 / harpoon FUN_005231f0
constexpr int kHoldMs = 1000;       // DAT_005dadd0: the guided one stays at the launching ship
constexpr int kLaunchAhead = 500, kLaunchDown = 100;  // FUN_00555790: start dir * 500 - up * 100

// the largest turn of a guided weapon's direction per tick (rad): dir += (w - dir) * sin1024(2) / |w - dir|
inline double guidedTurnPerTick() { return double(fx::sin1024(2)) / 1024.0; }
// the acceleration per tick of a weapon (guided ones and the harpoon +40, the unguided torpedo +10)
inline int accelPerTick(bool guided, bool harpoon) { return guided || harpoon ? kGuidedAccel : kUnguidedAccel; }
// the highest speed reachable from v0 within ticks
inline int reachableSpeed(int v0, int ticks, int accel, int vmax) {
  return std::min(vmax, std::max(v0, 0) + std::max(ticks, 0) * accel);
}
// the longest way within ticks from speed v0 (each tick at most the reached speed * 20 / 1000)
inline double longestWay(int v0, int ticks, int accel, int vmax) {
  double way = 0;
  int v = std::max(v0, 0);
  for (int k = 0; k < ticks; ++k) {
    v = std::min(vmax, v + accel);
    way += double(v) * kTickMs / 1000.0;
    if (v >= vmax) return way + double(vmax) * (ticks - k - 1) * kTickMs / 1000.0;
  }
  return way;
}

}  // namespace sarac::weapon_rules
