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
  int32_t d = (to - from) % net::kWorldSize;
  if (d > net::kWorldSize / 2) d -= net::kWorldSize;
  if (d < -net::kWorldSize / 2) d += net::kWorldSize;
  return d;
}

}  // namespace

// the victim's place at net time t (between two reports), unwrapped near `near`; false = not known well enough
bool victimAt(const std::vector<VictimPoint>& tr, int64_t t, const Vec3& near, int maxGapMs, Vec3& out) {
  if (tr.empty() || t > tr.back().t) return false;
  size_t i = 0;
  while (i + 1 < tr.size() && tr[i + 1].t <= t) ++i;
  const VictimPoint& a = tr[i];
  const VictimPoint& b = i + 1 < tr.size() ? tr[i + 1] : tr[i];
  if (t < a.t && a.t - t > maxGapMs / 4) return false;  // before the first report
  if (b.t - a.t > maxGapMs) return false;
  const double f = b.t > a.t ? double(std::max<int64_t>(t - a.t, 0)) / double(b.t - a.t) : 0.0;
  const double x = a.pos[0] + wrapD(a.pos[0], b.pos[0]) * f, y = a.pos[1] + (b.pos[1] - a.pos[1]) * f,
               z = a.pos[2] + wrapD(a.pos[2], b.pos[2]) * f;
  const int32_t nx = int32_t(std::lround(near.x)), nz = int32_t(std::lround(near.z));
  out = Vec3{float(nx + wrapD(nx, int32_t(std::lround(x)))), float(y), float(nz + wrapD(nz, int32_t(std::lround(z))))};
  return true;
}

void towerAdvance(TowerShotSim& s, const std::vector<VictimPoint>& trace, float yaw, float pitch, float roll,
                  uint32_t flags, const ShipInfo& si, const TowerEnv& env, const TowerTolerance& tol) {
  if (s.result != TowerResult::Flying || trace.empty()) return;
  if (!s.launched && s.police >= 0) {  // from the boat's pose (FUN_00470040, World::policeFire)
    if (trace.back().t < s.launchAt) return;
    s.boat.state = 2;
    s.boat.pitch = std::asin(std::clamp(s.boat.dir.y, -1.0f, 1.0f));
    policeLaunch(s.boat.pos, s.boat.dir, s.f);
    s.damage = kPoliceTorpedoDamage;
    s.launched = true;
    s.t = s.launchAt;
    s.guided = true;
  }
  if (!s.launched) {
    if (trace.back().t < s.launchAt) return;
    // the reports are wrapped net positions, the world's objects lie around 0: the target is taken near the platform
    // (a first launch gives its place)
    Vec3 target;
    const VictimPoint& v = trace.back();
    bool ok = env.launch && victimAt(trace, s.launchAt, Vec3{float(v.pos[0]), 0, float(v.pos[2])}, tol.maxGapMs, target) &&
              env.launch(s.refinery, s.place, s.upgrades, target, s.f, s.damage);
    ok = ok && victimAt(trace, s.launchAt, s.f.pos, tol.maxGapMs, target) &&
         env.launch(s.refinery, s.place, s.upgrades, target, s.f, s.damage);
    if (!ok) {
      s.result = TowerResult::Unsure;
      return;
    }
    s.launched = true;
    s.t = s.launchAt;
    s.guided = (s.upgrades & 0x10) != 0;
    // upgrade 4: the victim may set it off at will (Alt+Space) - never sure
    if (s.upgrades & 4) { s.result = TowerResult::Unsure; return; }
  }
  // a guided torpedo at a SARAC with chaff / docking device: a random aim mode (FUN_00524960) - never sure
  if (s.guided && (flags & (net::SubState::Chaff | net::SubState::DockDevice))) { s.result = TowerResult::Unsure; return; }
  int side[3], up[3], fwd[3];
  subAxesRad(yaw, pitch, roll, side, up, fwd);
  const double r[3] = {side[0] / 1024.0, side[1] / 1024.0, side[2] / 1024.0};
  const double u[3] = {up[0] / 1024.0, up[1] / 1024.0, up[2] / 1024.0};
  const double fw[3] = {fwd[0] / 1024.0, fwd[1] / 1024.0, fwd[2] / 1024.0};
  const int m = tol.hitMarginCm;
  const int sure[6] = {si.box[0] - m, si.box[1] + m, si.box[2] - m, si.box[3] + m, si.box[4] - m, si.box[5] + m};
  const int maybe[6] = {si.box[0] + m, si.box[1] - m, si.box[2] + m, si.box[3] - m, si.box[4] + m, si.box[5] - m};
  while (s.result == TowerResult::Flying && s.t + 20 <= trace.back().t) {
    s.t += 20;
    if (s.guided && s.f.ageMs < weapon_rules::kHoldMs) {  // FUN_00525340: held at the platform
      s.f.ageMs += 20;
      if (s.police >= 0) {  // ... or at the bow of the boat, which attacks on (World::updateTorpedoes)
        Vec3 victim;
        if (!env.chase || !victimAt(trace, s.t, s.boat.pos, tol.maxGapMs, victim)) { s.result = TowerResult::Unsure; return; }
        env.chase(s.boat, victim);
        s.f.pos = s.boat.pos + s.boat.dir * 500.0f;
        s.f.dir = s.boat.dir;
        s.f.yaw = std::atan2(s.f.dir.x, s.f.dir.z);
      }
      continue;
    }
    Vec3 victim;
    if (!victimAt(trace, s.t, s.f.pos, tol.maxGapMs, victim)) { s.result = TowerResult::Unsure; return; }
    torpedo_sim::step(s.f, s.guided, false, s.guided ? &victim : nullptr);
    if (!victimAt(trace, s.t, s.f.pos, tol.maxGapMs, victim)) { s.result = TowerResult::Unsure; return; }
    if (env.othersNear && env.othersNear(s.f.pos)) { s.result = TowerResult::Unsure; return; }
    Vec3 pts[10];
    bool obj[10] = {};
    bool ground = false;
    const int n = env.probe ? env.probe(s.f, pts, obj, ground) : 0;
    bool touched = false;
    for (int k = 0; k < n && !touched; ++k) {
      if (torpedo_sim::insideBox(sure, victim, r, u, fw, pts[k])) {
        s.result = TowerResult::Hit;
        s.face = torpedo_sim::hitFace(si.box.data(), victim, r, u, fw, s.f.pos, s.f.dir, si.radius);
        return;
      }
      // only near the box: the client may have been hit here - a later sure point still means it was (positions
      // within the margin), an end without one is no miss but unsure
      if (torpedo_sim::insideBox(maybe, victim, r, u, fw, pts[k])) s.possible = true;
      touched = obj[k];
    }
    if (touched || ground || s.f.travelled >= s.f.range) s.result = s.possible ? TowerResult::Unsure : TowerResult::Miss;
  }
}

TowerShot towerShot(int refinery, int place, int upgrades, int64_t fireNet, const TowerTolerance& tol) {
  TowerShot s;
  s.refinery = refinery;
  s.place = place;
  s.upgrades = upgrades;
  s.guided = (upgrades & 0x10) != 0;
  s.fireMs = fireNet;
  const int step = std::max(1, tol.launchStepMs);
  for (int lag = 0;; lag += step) {
    TowerShotSim f;
    f.refinery = refinery;
    f.place = place;
    f.upgrades = upgrades;
    f.fireMs = fireNet;
    f.launchAt = fireNet + tol.launchLagMs + std::min(lag, tol.launchWindowMs);
    s.flights.push_back(f);
    if (lag >= tol.launchWindowMs) break;
  }
  return s;
}

TowerShot policeShot(int boatIndex, const PoliceBoat& boat, int64_t fireNet, const TowerTolerance& tol) {
  TowerShot s = towerShot(-1, 0, 0, fireNet, tol);
  s.police = boatIndex;
  s.guided = true;
  s.damage = kPoliceTorpedoDamage;
  for (TowerShotSim& f : s.flights) {
    f.police = boatIndex;
    f.boat = boat;
    f.guided = true;
  }
  return s;
}

void towerAdvance(TowerShot& s, const std::vector<VictimPoint>& trace, float yaw, float pitch, float roll,
                  uint32_t flags, const ShipInfo& si, const TowerEnv& env, const TowerTolerance& tol) {
  if (s.result != TowerResult::Flying || s.flights.empty()) return;
  int hits = 0, misses = 0, unsure = 0;
  for (TowerShotSim& f : s.flights) {
    towerAdvance(f, trace, yaw, pitch, roll, flags, si, env, tol);
    hits += f.result == TowerResult::Hit;
    misses += f.result == TowerResult::Miss;
    unsure += f.result == TowerResult::Unsure;
  }
  const int n = int(s.flights.size());
  if (unsure || (hits && misses)) s.result = TowerResult::Unsure;  // no need to wait for the rest
  else if (hits == n) {
    const TowerShotSim& mid = s.flights[size_t(n / 2)];
    s.result = TowerResult::Hit;
    s.face = mid.face;
    s.damage = mid.damage;
  } else if (misses == n) {
    s.result = TowerResult::Miss;
  }
}

bool policeChaseAdvance(PoliceChase& c, const std::vector<VictimPoint>& trace, bool inFlight,
                        const std::function<void(PoliceBoat&, const Vec3&)>& chase, int maxGapMs, Vec3& firePos,
                        Vec3& fireDir, int64_t& fireT) {
  if (trace.empty() || !chase) return false;
  if (c.t < trace.front().t) c.t = trace.front().t;
  while (c.t + 20 <= trace.back().t) {
    c.t += 20;
    Vec3 victim;
    if (!victimAt(trace, c.t, c.b.pos, maxGapMs, victim)) continue;  // a gap: the boat waits
    chase(c.b, victim);
    if (Police::shotDue(c.b, victim, double(c.t), inFlight)) {
      firePos = c.b.pos;
      fireDir = c.b.dir;
      fireT = c.t;
      return true;
    }
  }
  return false;
}

}  // namespace sarac::server
