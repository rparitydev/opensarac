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
  WeaponLimits limits;
  if (tower) {
    limits.maxSpeed = weapons::kProjectileSpeedUpgraded;
    limits.range = 40000;
    limits.guided = true;
    return limits;
  }
  const int ammo = type == WeaponType::LightTorpedo ? 0 : inv::launcherAmmoFor(type);
  if (ammo < 0) return limits;
  const bool u2 = inv::launcherInstalled(items, cat, ammo, 2);
  const weapons::Shot base = weapons::baseShot(ammo, false, u2);
  limits.maxSpeed = base.maxSpeed;
  limits.range = base.range;
  limits.net = ammo == 14;
  limits.harpoon = ammo == 6;
  limits.guided = !limits.net && inv::launcherInstalled(items, cat, ammo, 4);
  return limits;
}

void entryDir(const net::WeaponEntry& entry, float out[3]) {
  const float yaw = net::unpackAngle(entry.yaw), pitch = net::unpackAngle(entry.pitch);
  out[0] = std::sin(yaw) * std::cos(pitch);
  out[1] = std::sin(pitch);
  out[2] = std::cos(yaw) * std::cos(pitch);
}

namespace {
double distance(const std::array<int32_t, 3>& from, const int32_t to[3]) {
  return std::sqrt(double(wrapDelta(from[0], to[0])) * wrapDelta(from[0], to[0]) +
                   double(to[1] - from[1]) * (to[1] - from[1]) +
                   double(wrapDelta(from[2], to[2])) * wrapDelta(from[2], to[2]));
}
double toSub(const net::WeaponEntry& entry, const int32_t sub[3]) {
  const std::array<int32_t, 3> pos{entry.pos[0], entry.pos[1], entry.pos[2]};
  return distance(pos, sub);
}
void take(WeaponTrack& tr, const net::WeaponEntry& entry, int64_t timeMs) {
  tr.type = entry.type;
  tr.pos = {entry.pos[0], entry.pos[1], entry.pos[2]};
  entryDir(entry, tr.dir);
  tr.speed = entry.speed;
  tr.t = timeMs;
}
}  // namespace

WeaponVerdict weaponLaunch(const net::WeaponEntry& entry, const int32_t sub[3], int subRadius, int subSpeed,
                           int64_t timeMs, const WeaponLimits& lim, const WeaponTolerance& tol, bool fromTower,
                           WeaponTrack& out) {
  if (entry.speed > std::max(lim.maxSpeed, subSpeed) + tol.speedSlack) return WeaponVerdict::Speed;
  if (!fromTower) {
    const double reach = subRadius + wr::kLaunchAhead + wr::kLaunchDown + tol.launchSlackCm +
                         double(lim.maxSpeed) * tol.launchMs / 1000.0;
    if (toSub(entry, sub) > reach) return WeaponVerdict::Launch;
  }
  out = WeaponTrack{};
  out.lim = lim;
  out.firstT = timeMs;
  out.held = lim.guided;
  take(out, entry, timeMs);
  return WeaponVerdict::Ok;
}

WeaponVerdict weaponStep(WeaponTrack& tr, const net::WeaponEntry& entry, const int32_t sub[3], int subRadius,
                         int subSpeed, int64_t timeMs, const WeaponTolerance& tol) {
  const int64_t dt = std::max<int64_t>(timeMs - tr.t, 0);
  const int ticks = int((dt + kTickMs - 1) / kTickMs);
  const WeaponLimits& limits = tr.lim;
  if (limits.net) {  // the package / net hang at the SARAC: speed, within its range of it
    if (entry.speed > std::max({limits.maxSpeed, subSpeed, tr.speed}) + tol.speedSlack) return WeaponVerdict::Speed;
    if (toSub(entry, sub) > subRadius + wr::kLaunchAhead + wr::kLaunchDown + limits.range + tol.rangeSlackCm)
      return WeaponVerdict::Range;
    take(tr, entry, timeMs);
    return WeaponVerdict::Ok;
  }
  // guided: held at the launching ship (FUN_00525340) - only near the SARAC, the speed stays
  if (limits.guided && timeMs - tr.firstT < wr::kHoldMs + tol.holdSlackMs &&
      toSub(entry, sub) <= subRadius + wr::kLaunchAhead + wr::kLaunchDown + tol.launchSlackCm) {
    if (entry.speed > limits.maxSpeed + tol.speedSlack) return WeaponVerdict::Speed;
    take(tr, entry, timeMs);
    tr.held = true;
    return WeaponVerdict::Ok;
  }
  const int accel = wr::accelPerTick(limits.guided, limits.harpoon);
  // after the hold the time since the hold's end counts (the speed was held)
  const int vEnd = wr::reachableSpeed(tr.speed, ticks, accel, limits.maxSpeed);
  if (entry.speed > vEnd + tol.speedSlack) return WeaponVerdict::Speed;
  const double way = distance(tr.pos, entry.pos);
  if (way > wr::longestWay(tr.speed, ticks, accel, limits.maxSpeed) + tol.posSlackCm) return WeaponVerdict::Way;
  float dir[3];
  entryDir(entry, dir);
  const double cosTurn =
      std::clamp(double(dir[0]) * tr.dir[0] + double(dir[1]) * tr.dir[1] + double(dir[2]) * tr.dir[2], -1.0, 1.0);
  const double turn = std::acos(cosTurn);
  const double allowed = (limits.guided ? ticks * wr::guidedTurnPerTick() : 0.0) + tol.turnSlackMrad / 1000.0;
  if (!tr.held && turn > allowed) return WeaponVerdict::Turn;
  tr.travelled += way;
  if (tr.travelled > limits.range + tol.rangeSlackCm) return WeaponVerdict::Range;
  take(tr, entry, timeMs);
  tr.held = false;
  return WeaponVerdict::Ok;
}

}  // namespace sarac::server
