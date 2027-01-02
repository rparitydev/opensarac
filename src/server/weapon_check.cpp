#include "server/weapon_check.h"

#include <algorithm>
#include <cmath>

#include "game/tick.h"
#include "game/weapon_rules.h"
#include "game/weapons.h"
#include "server/visibility.h"

namespace sarac::server {

namespace wr = weapon_rules;

WeaponLimits weaponLimitsOf(const inv::Items& items, const Catalog& cat, WeaponType type, bool tower) {
  WeaponLimits l;
  if (tower) {
    l.maxSpeed = weapons::kProjectileSpeedUpgraded;
    l.range = 40000;
    l.guided = true;
    return l;
  }
  const int ammo = type == WeaponType::LightTorpedo ? 0 : inv::launcherAmmoFor(type);
  if (ammo < 0) return l;
  const bool u2 = inv::launcherInstalled(items, cat, ammo, 2);
  const weapons::Shot b = weapons::baseShot(ammo, false, u2);
  l.maxSpeed = b.maxSpeed;
  l.range = b.range;
  l.net = ammo == 14;
  l.harpoon = ammo == 6;
  l.guided = !l.net && inv::launcherInstalled(items, cat, ammo, 4);
  return l;
}

void entryDir(const net::WeaponEntry& e, float out[3]) {
  const float y = net::unpackAngle(e.yaw), p = net::unpackAngle(e.pitch);
  out[0] = std::sin(y) * std::cos(p);
  out[1] = std::sin(p);
  out[2] = std::cos(y) * std::cos(p);
}

namespace {
double distance(const std::array<int32_t, 3>& a, const int32_t b[3]) {
  return std::sqrt(double(wrapDelta(a[0], b[0])) * wrapDelta(a[0], b[0]) + double(b[1] - a[1]) * (b[1] - a[1]) +
                   double(wrapDelta(a[2], b[2])) * wrapDelta(a[2], b[2]));
}
double toSub(const net::WeaponEntry& e, const int32_t sub[3]) {
  const std::array<int32_t, 3> p{e.pos[0], e.pos[1], e.pos[2]};
  return distance(p, sub);
}
void take(WeaponTrack& tr, const net::WeaponEntry& e, int64_t t) {
  tr.type = e.type;
  tr.pos = {e.pos[0], e.pos[1], e.pos[2]};
  entryDir(e, tr.dir);
  tr.speed = e.speed;
  tr.t = t;
}
}  // namespace

WeaponVerdict weaponLaunch(const net::WeaponEntry& e, const int32_t sub[3], int subRadius, int subSpeed, int64_t t,
                           const WeaponLimits& lim, const WeaponTolerance& tol, bool fromTower, WeaponTrack& out) {
  if (e.speed > std::max(lim.maxSpeed, subSpeed) + tol.speedSlack) return WeaponVerdict::Speed;
  if (!fromTower) {
    const double reach = subRadius + wr::kLaunchAhead + wr::kLaunchDown + tol.launchSlackCm +
                         double(lim.maxSpeed) * tol.launchMs / 1000.0;
    if (toSub(e, sub) > reach) return WeaponVerdict::Launch;
  }
  out = WeaponTrack{};
  out.lim = lim;
  out.firstT = t;
  out.held = lim.guided;
  take(out, e, t);
  return WeaponVerdict::Ok;
}

WeaponVerdict weaponStep(WeaponTrack& tr, const net::WeaponEntry& e, const int32_t sub[3], int subRadius, int subSpeed,
                         int64_t t, const WeaponTolerance& tol) {
  const int64_t dt = std::max<int64_t>(t - tr.t, 0);
  const int ticks = int((dt + kTickMs - 1) / kTickMs);
  const WeaponLimits& L = tr.lim;
  if (L.net) {  // the package / net hang at the SARAC: speed, within its range of it
    if (e.speed > std::max({L.maxSpeed, subSpeed, tr.speed}) + tol.speedSlack) return WeaponVerdict::Speed;
    if (toSub(e, sub) > subRadius + wr::kLaunchAhead + wr::kLaunchDown + L.range + tol.rangeSlackCm)
      return WeaponVerdict::Range;
    take(tr, e, t);
    return WeaponVerdict::Ok;
  }
  // guided: held at the launching ship (FUN_00525340) - only near the SARAC, the speed stays
  if (L.guided && t - tr.firstT < wr::kHoldMs + tol.holdSlackMs &&
      toSub(e, sub) <= subRadius + wr::kLaunchAhead + wr::kLaunchDown + tol.launchSlackCm) {
    if (e.speed > L.maxSpeed + tol.speedSlack) return WeaponVerdict::Speed;
    take(tr, e, t);
    tr.held = true;
    return WeaponVerdict::Ok;
  }
  const int accel = wr::accelPerTick(L.guided, L.harpoon);
  // after the hold the time since the hold's end counts (the speed was held)
  const int vEnd = wr::reachableSpeed(tr.speed, ticks, accel, L.maxSpeed);
  if (e.speed > vEnd + tol.speedSlack) return WeaponVerdict::Speed;
  const double way = distance(tr.pos, e.pos);
  if (way > wr::longestWay(tr.speed, ticks, accel, L.maxSpeed) + tol.posSlackCm) return WeaponVerdict::Way;
  float d[3];
  entryDir(e, d);
  const double c = std::clamp(double(d[0]) * tr.dir[0] + double(d[1]) * tr.dir[1] + double(d[2]) * tr.dir[2], -1.0, 1.0);
  const double turn = std::acos(c);
  const double allowed = (L.guided ? ticks * wr::guidedTurnPerTick() : 0.0) + tol.turnSlackMrad / 1000.0;
  if (!tr.held && turn > allowed) return WeaponVerdict::Turn;
  tr.travelled += way;
  if (tr.travelled > L.range + tol.rangeSlackCm) return WeaponVerdict::Range;
  take(tr, e, t);
  tr.held = false;
  return WeaponVerdict::Ok;
}

}  // namespace sarac::server
