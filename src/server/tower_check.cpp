// A291: the server's flight of a tower torpedo - see tower_check.h
#include "server/tower_check.h"

#include <algorithm>
#include <cmath>

#include "game/sub.h"
#include "game/weapon_rules.h"
#include "net/protocol.h"

namespace sarac::server {

namespace {
int32_t wrapD(int32_t from, int32_t to) {
  int32_t delta = (to - from) % net::kWorldSize;
  if (delta > net::kWorldSize / 2) delta -= net::kWorldSize;
  if (delta < -net::kWorldSize / 2) delta += net::kWorldSize;
  return delta;
}

}  // namespace

// the victim's place at net time t (between two reports), unwrapped near `near`; false = not known well enough
bool victimAt(const std::vector<VictimPoint>& tr, int64_t atNet, const Vec3& near, int maxGapMs, Vec3& out) {
  if (tr.empty() || atNet > tr.back().t) return false;
  size_t index = 0;
  while (index + 1 < tr.size() && tr[index + 1].t <= atNet) ++index;
  const VictimPoint& before = tr[index];
  const VictimPoint& after = index + 1 < tr.size() ? tr[index + 1] : tr[index];
  if (atNet < before.t && before.t - atNet > maxGapMs / 4) return false;  // before the first report
  if (after.t - before.t > maxGapMs) return false;
  const double fraction =
      after.t > before.t ? double(std::max<int64_t>(atNet - before.t, 0)) / double(after.t - before.t) : 0.0;
  const double x = before.pos[0] + wrapD(before.pos[0], after.pos[0]) * fraction,
               y = before.pos[1] + (after.pos[1] - before.pos[1]) * fraction,
               z = before.pos[2] + wrapD(before.pos[2], after.pos[2]) * fraction;
  const int32_t nx = int32_t(std::lround(near.x)), nz = int32_t(std::lround(near.z));
  out = Vec3{float(nx + wrapD(nx, int32_t(std::lround(x)))), float(y), float(nz + wrapD(nz, int32_t(std::lround(z))))};
  return true;
}

void towerAdvance(TowerShotSim& shot, const std::vector<VictimPoint>& trace, float yaw, float pitch, float roll,
                  uint32_t flags, const ShipInfo& si, const TowerEnv& env, const TowerTolerance& tol) {
  if (shot.result != TowerResult::Flying || trace.empty()) return;
  if (!shot.launched && shot.police >= 0) {  // from the boat's pose (FUN_00470040, World::policeFire)
    if (trace.back().t < shot.launchAt) return;
    shot.boat.state = 2;
    shot.boat.pitch = std::asin(std::clamp(shot.boat.dir.y, -1.0f, 1.0f));
    policeLaunch(shot.boat.pos, shot.boat.dir, shot.f);
    shot.damage = kPoliceTorpedoDamage;
    shot.launched = true;
    shot.t = shot.launchAt;
    shot.guided = true;
  }
  if (!shot.launched) {
    if (trace.back().t < shot.launchAt) return;
    // the reports are wrapped net positions, the world's objects lie around 0: the target is taken near the platform
    // (a first launch gives its place)
    Vec3 target;
    const VictimPoint& last = trace.back();
    bool ok = env.launch &&
              victimAt(trace, shot.launchAt, Vec3{float(last.pos[0]), 0, float(last.pos[2])}, tol.maxGapMs, target) &&
              env.launch(shot.refinery, shot.place, shot.upgrades, target, shot.f, shot.damage);
    ok = ok && victimAt(trace, shot.launchAt, shot.f.pos, tol.maxGapMs, target) &&
         env.launch(shot.refinery, shot.place, shot.upgrades, target, shot.f, shot.damage);
    if (!ok) {
      shot.result = TowerResult::Unsure;
      return;
    }
    shot.launched = true;
    shot.t = shot.launchAt;
    shot.guided = (shot.upgrades & 0x10) != 0;
    // upgrade 4: the victim may set it off at will (Alt+Space) - never sure
    if (shot.upgrades & 4) {
      shot.result = TowerResult::Unsure;
      return;
    }
  }
  // a guided torpedo at a SARAC with chaff / docking device: a random aim mode (FUN_00524960) - never sure
  if (shot.guided && (flags & (net::SubState::Chaff | net::SubState::DockDevice))) {
    shot.result = TowerResult::Unsure;
    return;
  }
  int side[3], up[3], fwd[3];
  subAxesRad(yaw, pitch, roll, side, up, fwd);
  const double sideAxis[3] = {side[0] / 1024.0, side[1] / 1024.0, side[2] / 1024.0};
  const double upAxis[3] = {up[0] / 1024.0, up[1] / 1024.0, up[2] / 1024.0};
  const double fw[3] = {fwd[0] / 1024.0, fwd[1] / 1024.0, fwd[2] / 1024.0};
  const int margin = tol.hitMarginCm;
  const int sure[6] = {si.box[0] - margin, si.box[1] + margin, si.box[2] - margin,
                       si.box[3] + margin, si.box[4] - margin, si.box[5] + margin};
  const int maybe[6] = {si.box[0] + margin, si.box[1] - margin, si.box[2] + margin,
                        si.box[3] - margin, si.box[4] + margin, si.box[5] - margin};
  while (shot.result == TowerResult::Flying && shot.t + 20 <= trace.back().t) {
    shot.t += 20;
    if (shot.guided && shot.f.ageMs < weapon_rules::kHoldMs) {  // FUN_00525340: held at the platform
      shot.f.ageMs += 20;
      if (shot.police >= 0) {  // ... or at the bow of the boat, which attacks on (World::updateTorpedoes)
        Vec3 victim;
        if (!env.chase || !victimAt(trace, shot.t, shot.boat.pos, tol.maxGapMs, victim)) {
          shot.result = TowerResult::Unsure;
          return;
        }
        env.chase(shot.boat, victim);
        shot.f.pos = shot.boat.pos + shot.boat.dir * 500.0f;
        shot.f.dir = shot.boat.dir;
        shot.f.yaw = std::atan2(shot.f.dir.x, shot.f.dir.z);
      }
      continue;
    }
    Vec3 victim;
    if (!victimAt(trace, shot.t, shot.f.pos, tol.maxGapMs, victim)) {
      shot.result = TowerResult::Unsure;
      return;
    }
    torpedo_sim::step(shot.f, shot.guided, false, shot.guided ? &victim : nullptr);
    if (!victimAt(trace, shot.t, shot.f.pos, tol.maxGapMs, victim)) {
      shot.result = TowerResult::Unsure;
      return;
    }
    if (env.othersNear && env.othersNear(shot.f.pos)) {
      shot.result = TowerResult::Unsure;
      return;
    }
    Vec3 pts[10];
    bool obj[10] = {};
    bool ground = false;
    const int probed = env.probe ? env.probe(shot.f, pts, obj, ground) : 0;
    bool touched = false;
    for (int k = 0; k < probed && !touched; ++k) {
      if (torpedo_sim::insideBox(sure, victim, sideAxis, upAxis, fw, pts[k])) {
        shot.result = TowerResult::Hit;
        shot.face =
            torpedo_sim::hitFace(si.box.data(), victim, sideAxis, upAxis, fw, shot.f.pos, shot.f.dir, si.radius);
        return;
      }
      // only near the box: the client may have been hit here - a later sure point still means it was (positions
      // within the margin), an end without one is no miss but unsure
      if (torpedo_sim::insideBox(maybe, victim, sideAxis, upAxis, fw, pts[k])) shot.possible = true;
      touched = obj[k];
    }
    if (touched || ground || shot.f.travelled >= shot.f.range)
      shot.result = shot.possible ? TowerResult::Unsure : TowerResult::Miss;
  }
}

TowerShot towerShot(int refinery, int place, int upgrades, int64_t fireNet, const TowerTolerance& tol) {
  TowerShot shot;
  shot.refinery = refinery;
  shot.place = place;
  shot.upgrades = upgrades;
  shot.guided = (upgrades & 0x10) != 0;
  shot.fireMs = fireNet;
  const int step = std::max(1, tol.launchStepMs);
  for (int lag = 0;; lag += step) {
    TowerShotSim flight;
    flight.refinery = refinery;
    flight.place = place;
    flight.upgrades = upgrades;
    flight.fireMs = fireNet;
    flight.launchAt = fireNet + tol.launchLagMs + std::min(lag, tol.launchWindowMs);
    shot.flights.push_back(flight);
    if (lag >= tol.launchWindowMs) break;
  }
  return shot;
}

TowerShot policeShot(int boatIndex, const PoliceBoat& boat, int64_t fireNet, const TowerTolerance& tol) {
  TowerShot shot = towerShot(-1, 0, 0, fireNet, tol);
  shot.police = boatIndex;
  shot.guided = true;
  shot.damage = kPoliceTorpedoDamage;
  for (TowerShotSim& flight : shot.flights) {
    flight.police = boatIndex;
    flight.boat = boat;
    flight.guided = true;
  }
  return shot;
}

void towerAdvance(TowerShot& shot, const std::vector<VictimPoint>& trace, float yaw, float pitch, float roll,
                  uint32_t flags, const ShipInfo& si, const TowerEnv& env, const TowerTolerance& tol) {
  if (shot.result != TowerResult::Flying || shot.flights.empty()) return;
  int hits = 0, misses = 0, unsure = 0;
  for (TowerShotSim& flight : shot.flights) {
    towerAdvance(flight, trace, yaw, pitch, roll, flags, si, env, tol);
    hits += flight.result == TowerResult::Hit;
    misses += flight.result == TowerResult::Miss;
    unsure += flight.result == TowerResult::Unsure;
  }
  const int flightCount = int(shot.flights.size());
  if (unsure || (hits && misses)) shot.result = TowerResult::Unsure;  // no need to wait for the rest
  else if (hits == flightCount) {
    const TowerShotSim& mid = shot.flights[size_t(flightCount / 2)];
    shot.result = TowerResult::Hit;
    shot.face = mid.face;
    shot.damage = mid.damage;
  } else if (misses == flightCount) {
    shot.result = TowerResult::Miss;
  }
}

bool policeChaseAdvance(PoliceChase& chaseState, const std::vector<VictimPoint>& trace, bool inFlight,
                        const std::function<void(PoliceBoat&, const Vec3&)>& chase, int maxGapMs, Vec3& firePos,
                        Vec3& fireDir, int64_t& fireT) {
  if (trace.empty() || !chase) return false;
  if (chaseState.t < trace.front().t) chaseState.t = trace.front().t;
  while (chaseState.t + 20 <= trace.back().t) {
    chaseState.t += 20;
    Vec3 victim;
    if (!victimAt(trace, chaseState.t, chaseState.b.pos, maxGapMs, victim)) continue;  // a gap: the boat waits
    chase(chaseState.b, victim);
    if (Police::shotDue(chaseState.b, victim, double(chaseState.t), inFlight)) {
      firePos = chaseState.b.pos;
      fireDir = chaseState.b.dir;
      fireT = chaseState.t;
      return true;
    }
  }
  return false;
}

}  // namespace sarac::server
