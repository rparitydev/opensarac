// Movement limits of a SARAC, shared by the client's tests and the multiplayer server (A282): the server
// checks every position report with the client's own speed model (FUN_004bc190 Player_MaxSpeeds via
// Submarine::maxSpeedsOf) instead of one fixed limit. docs/server.md
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

#include "core/catalog.h"
#include "game/cargo.h"
#include "game/shop.h"
#include "game/sub.h"
#include "game/tick.h"

namespace sarac::move {

// The highest speed (cm/s, forward or reverse) the client's model allows this player: FUN_004bc190 with the relax
// factor of plates and ducts (FUN_00411620) and the main engines' efficiency (FUN_00415ca0). Given the server's copy,
// whose damage is at most the client's, the efficiency is at least the client's - an upper bound.
inline int maxSpeed(const ShipClass& c, const Player& p, const Catalog& cat, bool afterburner) {
  int vmax = 0, vrev = 0;
  Submarine::maxSpeedsOf(c, cargo::relaxSpeed(p, cat), 0.5 * (p.ship.efficiency(1) + p.ship.efficiency(2)), -1,
                         afterburner, vmax, vrev);
  return std::max(vmax, vrev);
}

// both maximum speeds (forward, reverse) as above
inline void maxSpeeds(const ShipClass& c, const Player& p, const Catalog& cat, bool afterburner, int& vmax, int& vrev) {
  Submarine::maxSpeedsOf(c, cargo::relaxSpeed(p, cat), 0.5 * (p.ship.efficiency(1) + p.ship.efficiency(2)), -1,
                         afterburner, vmax, vrev);
}

// A286: an upper bound of the forward speed under the reported throttles - the client's speed integration
// (FUN_004bc490, Submarine::speedStepOf) per 20-ms tick with the higher throttle of two reports (reverse: at most the
// reverse speed). Starts at the highest speed (unknown). reach = the distance it allows in total (cm).
struct SpeedBound {
  double v = -1;      // cm/s * 1000
  double reach = 0;   // cm
  void reset() { v = -1; }
  void step(int64_t dtMs, int tPrev, int tNow, int vmax, int vrev) {
    if (v < 0) v = double(std::max(vmax, vrev)) * 1000.0;
    const int t = std::max({tPrev, tNow, 0});
    const int tr = std::min(tPrev, tNow);
    const double rev = tr < 0 ? std::fabs(Submarine::throttleSpeedOf(tr, vmax, vrev)) * 1000.0 : 0.0;
    for (int64_t k = 0; k < (std::clamp<int64_t>(dtMs, 0, 60000) + kTickMs - 1) / kTickMs; ++k) {
      const double nv = std::max(Submarine::speedStepOf(v, t, vmax, vrev), rev);
      reach += std::max(v, nv) * kTickSecondsDouble / 1000.0;
      v = nv;
    }
  }
};

// The vertical engines (FUN_004bca30): |+0x21C| <= MaxVertSpeed; the forward speed adds its pitch share
inline int maxVertSpeed(const ShipClass& c) { return c.maxVertSpeedI; }

// own (A282): tolerances of the server's check (config: MoveTolerancePercent, MoveSlackCm)
struct Tolerance {
  int percent = 10;  // on top of the model's speeds (pushes out of objects, rounding of the 20-ms steps)
  int slackCm = 300; // per checked distance (positions are reported in whole cm, interpolation)
};

// A move between two reports (dt ms): horizontally at most the forward speed; downwards at most forward + vertical
// speed (the nose pitched down, the vertical engines sinking); upwards free (the terrain lifts the SARAC, FUN_004b92c0;
// the surface clamp FUN_004bc140 limits it). dx / dz already wrapped.
inline bool plausible(double dx, double dy, double dz, int64_t dtMs, int vmax, int vvert, const Tolerance& t) {
  const double s = double(std::max<int64_t>(dtMs, 0)) / 1000.0 * (100.0 + t.percent) / 100.0;
  const double h = std::sqrt(dx * dx + dz * dz);
  if (h > vmax * s + t.slackCm) return false;
  if (-dy > (vmax + vvert) * s + t.slackCm) return false;
  return true;
}

}  // namespace sarac::move
