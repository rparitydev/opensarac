// Transport ships (game/transports.h): route, flight phases, hit and mine tests.
#include "game/transports.h"

#include <algorithm>
#include <cmath>
#include "core/catalog.h"
#include "core/city.h"
#include "core/fixmath.h"
#include "core/math_constants.h"
#include "core/terrain.h"
#include "game/refineries.h"
#include "game/sub.h"

namespace sarac {

namespace {
// Route constants of the transport ship (Transpor.cpp, the table at 0x5DDAFC; cm, cm/s, ms)
constexpr int kCruiseCmPerS = 1805;         // phases 6 and 9 over the ground (DAT_005ddafc)
constexpr int kDescentCmPerS = 1500;        // phase 1 onto the refinery (DAT_005ddb00)
constexpr int kClimbCmPerS = 1500;          // phase 5 climb out, phases 7 and 10 (DAT_005ddb04 / DAT_005ddb3c)
constexpr int kDockSlideCmPerS = 1000;      // phases 2 and 4 between hold point and dock (DAT_005ddb08)
constexpr int kDescentCm = 10000;           // phase 1 starts this high above the hold point (DAT_005ddb0c)
constexpr int kDockSlideCm = 2000;          // hold point in front of the dock point (DAT_005ddb10)
constexpr int kCityMarginCm = 40000;        // city rectangle widened for the city waypoint (DAT_005ddb14)
constexpr int kPauseMs = 5000;              // phase 3 at the dock (DAT_005ddb18)
constexpr int kTurnRate = 100;              // turns: units of 1024 per turn and second (DAT_005ddb1c)
constexpr int kLowFlightCm = 2000;          // lowest flight height over the ground (DAT_005ddb20)
constexpr int kRefineryFlightCm = 4500;     // flight height near the refinery (DAT_005ddb24)
constexpr int kRefineryNearCm = 15000;      // up to here the refinery height holds (DAT_005ddb28)
constexpr int kRefineryFarCm = 20000;       // from here the lowest height (DAT_005ddb2c)
constexpr int kGateFlightCm = 22000;        // phase 9 height over the ground before the gate (DAT_005ddb30)
constexpr int kObstacleTopCm = 30000;       // flight height over another city (DAT_005ddb34)
constexpr int kObstacleCoreCm = 50000;      // around another city the full obstacle height (DAT_005ddb38)
constexpr int kObstacleClimbCmPerS = 1500;  // slope of the obstacle ramp (DAT_005ddb40)
constexpr int kGateEntryMs = 4000;          // phase 12 into the gate (DAT_005ddb44)
constexpr int kGateOpenLeadMs = 1000;       // the gate opens this long before the end of phase 12 (FUN_005349b0)
// derived as in the original's start: phase 1 and phases 2 / 4 (DAT_0064eac8, DAT_0064eac4), the reach of the obstacle
// ramp beyond a city's rectangle (DAT_0064eac0), the climb of phase 7
constexpr int kDescentMs = kDescentCm * 1000 / kDescentCmPerS;
constexpr int kDockSlideMs = kDockSlideCm * 1000 / kDockSlideCmPerS;
constexpr int kObstacleReachCm =
    (kGateFlightCm - kLowFlightCm) * kCruiseCmPerS / kObstacleClimbCmPerS + kObstacleCoreCm;
constexpr int kCityClimbCm = kGateFlightCm - kLowFlightCm;
// refinery and ship geometry (FUN_00513050, FUN_00550740): the refinery stands this high over its highest ground
// point (DAT_005d98d8), the dock sits up / back from its centre, the ship's hook point up / forward from its
// origin; the gate entry ends in front of the gate centre
constexpr int kRefineryLiftCm = 2000;
constexpr int kDockDownCm = 197, kDockBackCm = 732;
constexpr int kHookDownCm = 413, kHookForwardCm = 1109;
constexpr int kGateFrontCm = 1100;
// FUN_005536d0(10): an (x, z) pair scaled to length 1024
std::array<int, 2> norm1024(double x, double z) {
  const double length = std::sqrt(x * x + z * z);
  if (length <= 0) return {0, 0};
  return {int(x * 1024.0 / length), int(z * 1024.0 / length)};
}
// FUN_0047b1a0: arc cosine of cosine1024 / 1024 in 1024 units per turn (0x100 = 90 degrees)
int acos1024(int cosine1024) { return int(std::acos(std::clamp(cosine1024 / 1024.0, -1.0, 1.0)) * 512.0 / kPiShort); }
// FUN_00552280 -> FUN_00552240: turn time (ms) between two directions, both (x, z) normalised, at `rate` units per
// second
int turnMs(int rate, const std::array<int, 3>& from, const std::array<int, 3>& to) {
  const auto fromFlat = norm1024(from[0], from[2]), toFlat = norm1024(to[0], to[2]);
  return acos1024((fromFlat[0] * toFlat[0] + fromFlat[1] * toFlat[1]) >> 10) * 1000 / rate;
}
// FUN_005522f0: `from` turned towards `toward` by rate * elapsedMs / 1000 units (perpendicular on the side of
// `toward`), normalised to 1024
std::array<int, 3> turnTowards(const std::array<int, 3>& from, const std::array<int, 3>& toward, int rate,
                               int elapsedMs) {
  if (elapsedMs == 0) return from;
  const int p1 = from[0], p2 = from[2], p3 = toward[0], p4 = toward[2];
  const int px = p2 * p3 - p4 * p1 >= 0 ? p2 : -p2, pz = p2 * p3 - p4 * p1 >= 0 ? -p1 : p1;
  const double th = double(unsigned(rate * elapsedMs) / 1000u) * kPiShort / 512.0;
  const auto turned = norm1024(std::cos(th) * p1 + std::sin(th) * px, std::cos(th) * p2 + std::sin(th) * pz);
  return {turned[0], 0, turned[1]};
}
}  // namespace

int Transports::clearance(const TransportShip& ship) const {
  // vtable +0x38 FUN_0051f090: the lowest model points (box bottom corners, minY) against the ground: max(ground - y + 1)
  // over the points at or below the ground, else 0
  if (!model) return 0;
  const auto& ob = model->ob;
  const float cosYaw = std::cos(ship.yaw), sinYaw = std::sin(ship.yaw);
  int best = 0;
  for (const int lx : {ob.minX, ob.maxX})
    for (const int lz : {ob.minZ, ob.maxZ}) {
      const float x = ship.pos.x + cosYaw * float(lx) + sinYaw * float(lz),
                  z = ship.pos.z - sinYaw * float(lx) + cosYaw * float(lz);
      const int groundY = int(ctx_.ground(x, z)), y = int(ship.pos.y) + ob.minY;
      if (best <= groundY - y) best = groundY - y + 1;
    }
  return best;
}

bool Transports::cityObstacle(const TransportShip& ship, int sel, int& height) const {
  // FUN_005523b0: cities 1..6 except the destination; within kObstacleReachCm of the rectangle the ship must fly
  // kLowFlightCm .. kObstacleTopCm high, kObstacleTopCm within kObstacleCoreCm; the lower of the x and z ramps
  if (sel == ship.citySel) return false;
  int x = 0, z = 0, width = 0, depth = 0;
  if (!ctx_.cityRect(sel, x, z, width, depth)) return false;
  const int reach = kObstacleReachCm, px = int(ship.pos.x), pz = int(ship.pos.z);
  if (px <= x - reach || px >= x + width + reach || pz <= z - reach || pz >= z + depth + reach) return false;
  auto ramp = [&](int pos, int lo, int len) {
    if (pos < lo - kObstacleCoreCm)
      return (pos - lo + reach) * (kObstacleTopCm - kLowFlightCm) / (reach - kObstacleCoreCm) + kLowFlightCm;
    if (pos > lo + len + kObstacleCoreCm)
      return kObstacleTopCm -
             (pos - len - lo - kObstacleCoreCm) * (kObstacleTopCm - kLowFlightCm) / (reach - kObstacleCoreCm);
    return kObstacleTopCm;
  };
  height = std::min(ramp(px, x, width), ramp(pz, z, depth));
  return true;
}

bool Transports::planRoute(TransportShip& ship, const Refinery& refinery) const {
  // FUN_00552960 -> FUN_00550740(refinery, city, start time, owner 1 = own ship, name, .., 0)
  for (int sel = 1; sel <= 6; ++sel)
    if (ctx_.cityName(sel) == ship.city) ship.citySel = sel;
  // FUN_004222b0(2, +0x2C0, +0x2C4): the third gate of the city, counted over its dock objects in order
  int seen = 0;
  for (size_t ii = 0; ii < ctx_.objects.size() && ship.gateIndex < 0; ++ii) {
    const SceneObject& in = ctx_.objects[ii];
    if (!in.hasDock || in.city < 0 || in.city >= int(ctx_.cities.size()) ||
        ctx_.cities[size_t(in.city)].name != ship.city)
      continue;
    if (2 < seen + int(in.gates.size())) {
      ship.gateObject = int(ii);
      ship.gateIndex = 2 - seen;
    }
    seen += int(in.gates.size());
  }
  if (ship.gateIndex < 0) return false;
  // main refinery object (FUN_00513050): +0x8C = (dirX, 0, dirZ); logical height +0x40 = highest ground of the centre
  // and the four corners (local (-514,517) (-514,-516) (515,-516) (512,517)) + DAT_005d98d8 (2000); docking point +0x80
  // = (+0x28, +0x40, +0x30) + rows * (0, -197, -732)
  const auto dn = norm1024(refinery.dirX, refinery.dirZ);
  ship.dockDir = {dn[0], 0, dn[1]};
  const float fx = ship.dockDir[0] / 1024.0f, fz = ship.dockDir[2] / 1024.0f;
  auto local = [&](float lx, float lz) {
    return Vec3{float(refinery.x) + fz * lx + fx * lz, 0, float(refinery.z) - fx * lx + fz * lz};
  };
  float top = ctx_.ground(float(refinery.x), float(refinery.z));
  for (const auto& corner : {std::array<float, 2>{-514, 517}, {-514, -516}, {515, -516}, {512, 517}}) {
    const Vec3 cornerPos = local(corner[0], corner[1]);
    top = std::max(top, ctx_.ground(cornerPos.x, cornerPos.z));
  }
  const int refY = int(top) + kRefineryLiftCm;
  const int dockX = refinery.x - kDockBackCm * ship.dockDir[0] / 1024, dockY = refY - kDockDownCm;
  const int dockZ = refinery.z - kDockBackCm * ship.dockDir[2] / 1024;
  // FUN_00550740: the ship's hook point C = (0, -413, 1109) (mean of six model points + 10 forward) on the dock:
  // dockPoint = dock - (up * -413 + dockDir * 1109) / 1024;
  // holdPoint = dockPoint - dockDir * kDockSlideCm / 1024
  ship.dockPoint = {dockX - kHookForwardCm * ship.dockDir[0] / 1024, dockY + kHookDownCm,
                    dockZ - kHookForwardCm * ship.dockDir[2] / 1024};
  ship.holdPoint = {ship.dockPoint[0] - kDockSlideCm * ship.dockDir[0] / 1024, ship.dockPoint[1],
                    ship.dockPoint[2] - kDockSlideCm * ship.dockDir[2] / 1024};
  // FUN_00552100: cityWaypoint = dockPoint (+0x20C) clamped into the city rectangle widened by kCityMarginCm,
  // y = ground + kLowFlightCm; cityWaypointWrapped = cityWaypoint in the torus copy next to the refinery (+0x10/+0x14, world
  // size DAT_00644f7c / DAT_006494c0)
  int cx = 0, cz = 0, cw = 0, cd = 0;
  ctx_.cityRect(ship.citySel, cx, cz, cw, cd);
  ship.cityWaypoint = {std::clamp(ship.dockPoint[0], cx - kCityMarginCm, cx + cw + kCityMarginCm), 0,
                       std::clamp(ship.dockPoint[2], cz - kCityMarginCm, cz + cd + kCityMarginCm)};
  ship.cityWaypoint[1] = int(ctx_.ground(float(ship.cityWaypoint[0]), float(ship.cityWaypoint[2]))) + kLowFlightCm;
  ship.cityWaypointWrapped = ship.cityWaypoint;
  const int ww = int(ctx_.terrain->width * ctx_.terrain->cellSize), wd = int(ctx_.terrain->depth * ctx_.terrain->cellSize);
  if (ship.cityWaypointWrapped[0] - refinery.x < -(ww >> 1)) ship.cityWaypointWrapped[0] += ww;
  else if (ship.cityWaypointWrapped[0] - refinery.x > (ww >> 1)) ship.cityWaypointWrapped[0] -= ww;
  if (ship.cityWaypointWrapped[2] - refinery.z < -(wd >> 1)) ship.cityWaypointWrapped[2] += wd;
  else if (ship.cityWaypointWrapped[2] - refinery.z > (wd >> 1)) ship.cityWaypointWrapped[2] -= wd;
  const auto d1 =
      norm1024(ship.cityWaypointWrapped[0] - ship.holdPoint[0], ship.cityWaypointWrapped[2] - ship.holdPoint[2]);
  ship.departDir = {d1[0], 0, d1[1]};
  // phase 5: the turn at kTurnRate or the climb to ground + kRefineryFlightCm at kClimbCmPerS, whichever is longer
  ship.turnOutMs = turnMs(kTurnRate, ship.dockDir, ship.departDir);
  const int g0 = int(ctx_.ground(float(ship.holdPoint[0]), float(ship.holdPoint[2])));
  const int climb = std::abs(ship.holdPoint[1] - kRefineryFlightCm - g0) * 1000 / kClimbCmPerS;
  if (ship.turnOutMs < climb) ship.turnOutMs = climb;
  ship.turnOutMs = std::max(ship.turnOutMs, 1);
  ship.turnOutRate = acos1024((ship.departDir[0] * ship.dockDir[0] + ship.departDir[2] * ship.dockDir[2]) >> 10) *
                     1000 / ship.turnOutMs;
  ship.climbOutCmPerMs = double(ship.holdPoint[1] - kRefineryFlightCm - g0) / double(ship.turnOutMs);
  ship.cruiseMs = int(std::hypot(double(ship.holdPoint[0] - ship.cityWaypointWrapped[0]),
                                 double(ship.holdPoint[2] - ship.cityWaypointWrapped[2])) /
                      double(kCruiseCmPerS) * 1000.0);
  ship.climbMs = kCityClimbCm * 1000 / kClimbCmPerS;
  // gate: centre of the facet points, +0x278 = -(normal_x, 0, normal_z) normalised (into the gate, gateDir), gateEnd =
  // centre - gateDir * 1100 / 1024 (in front), gateStart = gateEnd - gateDir * 2
  const SceneObject::Gate& gt = ctx_.objects[size_t(ship.gateObject)].gates[size_t(ship.gateIndex)];
  const auto gn = norm1024(-gt.normal.x, -gt.normal.z);
  ship.gateDir = {gn[0], 0, gn[1]};
  ship.gateEnd = {int(gt.centre.x) - ship.gateDir[0] * kGateFrontCm / 1024, int(gt.centre.y),
                  int(gt.centre.z) - ship.gateDir[2] * kGateFrontCm / 1024};
  ship.gateStart = {ship.gateEnd[0] - 2 * ship.gateDir[0], ship.gateEnd[1], ship.gateEnd[2] - 2 * ship.gateDir[2]};
  const auto d2 = norm1024(ship.gateStart[0] - ship.cityWaypoint[0], ship.gateStart[2] - ship.cityWaypoint[2]);
  ship.approachDir = {d2[0], 0, d2[1]};
  ship.turnToGateMs = turnMs(kTurnRate, ship.departDir, ship.approachDir);
  ship.approachMs = int(std::hypot(double(ship.gateStart[0] - ship.cityWaypoint[0]),
                                   double(ship.gateStart[2] - ship.cityWaypoint[2]))) *
                    1000 / kCruiseCmPerS;
  const int gateGround = int(ctx_.ground(float(ship.gateStart[0]), float(ship.gateStart[2])));
  ship.descendMs = (gateGround + kGateFlightCm - ship.gateStart[1]) * 1000 / kClimbCmPerS;
  ship.turnIntoGateMs = turnMs(kTurnRate, ship.approachDir, ship.gateDir);
  ship.pos = {float(ship.holdPoint[0]), float(ship.holdPoint[1] + kDescentCm), float(ship.holdPoint[2])};
  ship.yaw = std::atan2(float(ship.dockDir[0]), float(ship.dockDir[2]));
  return true;
}

int Transports::wayMs(uint16_t id) const {
  // FUN_00552530: the sum of the phase times, phases 12 .. 1
  for (const TransportShip& ship : ships)
    if (ship.id == id)
      return kGateEntryMs + ship.turnIntoGateMs + ship.descendMs + ship.approachMs + ship.turnToGateMs + ship.climbMs +
             ship.cruiseMs + ship.turnOutMs + 2 * kDockSlideMs + kPauseMs + kDescentMs;
  return 0;
}

void Transports::update(float dt, const std::vector<Refinery>& refineries,
                        const std::function<void(size_t)>& mineContacts) {
  // FUN_005516d0 with the phase of FUN_005514f0 from the elapsed time
  for (size_t i = 0; i < ships.size();) {
    TransportShip& ship = ships[i];
    ship.elapsedMs += dt * 1000.0f;
    int phaseElapsedMs = int(ship.elapsedMs);
    const int dur[12] = {kDescentMs,          kDockSlideMs, kPauseMs,          kDockSlideMs,    ship.turnOutMs,
                         ship.cruiseMs,       ship.climbMs, ship.turnToGateMs, ship.approachMs, ship.descendMs,
                         ship.turnIntoGateMs, kGateEntryMs};
    int ph = 0;
    for (int k = 0; k < 12; ++k) {
      if (phaseElapsedMs <= dur[k]) {
        ph = k + 1;
        break;
      }
      phaseElapsedMs -= dur[k];
    }
    ship.phase = ph;
    auto toVec = [](const std::array<int, 3>& point) {
      return Vec3{float(point[0]), float(point[1]), float(point[2])};
    };
    auto ground = [&](float x, float z) { return int(ctx_.ground(x, z)); };
    std::array<int, 3> fwd = ship.dockDir;
    bool clear = false;  // vtable +0x38 (FUN_0051f090) lifts the ship over the ground
    switch (ph) {
      case 1:  // above the hold point, down from +10000 (DAT_005ddb0c)
        ship.pos = toVec(ship.holdPoint);
        ship.pos.y += float(int64_t(kDescentMs - phaseElapsedMs) * kDescentCm / kDescentMs);
        break;
      case 2:  // hold point -> dock point at DAT_005ddb08 = 1000 cm/s
        ship.pos = toVec(ship.dockPoint) - toVec(ship.dockDir) * (float(kDockSlideMs - phaseElapsedMs) / 1024.0f);
        break;
      case 3:
        ship.pos = toVec(ship.dockPoint);
        break;
      case 4:  // dock point -> hold point
        ship.pos = toVec(ship.dockPoint) - toVec(ship.dockDir) * (float(phaseElapsedMs) / 1024.0f);
        break;
      case 5:  // turn dockDir -> departDir (+0x294), height to ground + 4500 (+0x298)
        ship.pos = toVec(ship.holdPoint);
        ship.pos.y = float(int(double(ship.holdPoint[1]) - ship.climbOutCmPerMs * phaseElapsedMs));
        fwd = turnTowards(ship.dockDir, ship.departDir, ship.turnOutRate, phaseElapsedMs);
        break;
      case 6: {  // hold point -> city waypoint (torus copy) at 1805 cm/s, FUN_0051e840 keeps it in the world
        const double progress = ship.cruiseMs > 0 ? double(phaseElapsedMs) / ship.cruiseMs : 1.0;
        ship.pos.x = float(ship.holdPoint[0] + int((ship.cityWaypointWrapped[0] - ship.holdPoint[0]) * progress));
        ship.pos.z = float(ship.holdPoint[2] + int((ship.cityWaypointWrapped[2] - ship.holdPoint[2]) * progress));
        const float ww = ctx_.terrain->width * ctx_.terrain->cellSize, wd = ctx_.terrain->depth * ctx_.terrain->cellSize;
        if (ship.pos.x < -ww / 2) ship.pos.x += ww;
        else if (ship.pos.x >= ww / 2) ship.pos.x -= ww;
        if (ship.pos.z < -wd / 2) ship.pos.z += wd;
        else if (ship.pos.z >= wd / 2) ship.pos.z -= wd;
        // over the ground: kRefineryFlightCm within kRefineryNearCm of the refinery, falling to kLowFlightCm at
        // kRefineryFarCm (also when both axes are beyond it); at least the obstacle height of every other city
        // (FUN_005523b0)
        const Refinery& refinery = refineries[size_t(ship.refinery)];
        const int dx = int(ship.pos.x) - refinery.x, dz = int(ship.pos.z) - refinery.z;
        int heightCm = kLowFlightCm;
        if (std::abs(dx) <= kRefineryFarCm && std::abs(dz) <= kRefineryFarCm) {
          const int distance = fx::length3(dx, 0, dz);
          if (distance <= kRefineryNearCm)
            heightCm = kRefineryFlightCm;
          else if (distance >= kRefineryFarCm)
            heightCm = kLowFlightCm;
          else
            heightCm = (kLowFlightCm - kRefineryFlightCm) * (distance - kRefineryNearCm) /
                           (kRefineryFarCm - kRefineryNearCm) +
                       kRefineryFlightCm;
        }
        for (int sel = 1; sel < 7; ++sel) {
          int obstacle = 0;
          if (cityObstacle(ship, sel, obstacle) && heightCm < obstacle) heightCm = obstacle;
        }
        ship.pos.y = float(ground(ship.pos.x, ship.pos.z) + heightCm);
        fwd = ship.departDir;
        clear = true;
        break;
      }
      case 7:  // climb at the city waypoint by 20000
        ship.pos = toVec(ship.cityWaypoint);
        ship.pos.y += float(unsigned(kCityClimbCm * phaseElapsedMs) / unsigned(std::max(ship.climbMs, 1)));
        fwd = ship.departDir;
        clear = true;
        break;
      case 8:  // turn departDir -> approachDir (100 units/s)
        ship.pos = toVec(ship.cityWaypoint) + Vec3{0, float(kCityClimbCm), 0};
        fwd = turnTowards(ship.departDir, ship.approachDir, kTurnRate, phaseElapsedMs);
        break;
      case 9: {  // city waypoint -> gate start at ground + 22000
        const double progress = ship.approachMs > 0 ? double(phaseElapsedMs) / ship.approachMs : 1.0;
        ship.pos.x = float(ship.cityWaypoint[0] + int((ship.gateStart[0] - ship.cityWaypoint[0]) * progress));
        ship.pos.z = float(ship.cityWaypoint[2] + int((ship.gateStart[2] - ship.cityWaypoint[2]) * progress));
        ship.pos.y = float(ground(ship.pos.x, ship.pos.z) + kGateFlightCm);
        fwd = ship.approachDir;
        break;
      }
      case 10: {  // down to the gate height
        const int gateGround = ground(float(ship.gateStart[0]), float(ship.gateStart[2]));
        ship.pos = toVec(ship.gateStart);
        ship.pos.y =
            float((ship.gateStart[1] - (kGateFlightCm + gateGround)) * phaseElapsedMs / std::max(ship.descendMs, 1) +
                  kGateFlightCm + gateGround);
        fwd = ship.approachDir;
        clear = true;
        break;
      }
      case 11:  // turn approachDir -> into the gate
        ship.pos = toVec(ship.gateStart);
        fwd = turnTowards(ship.approachDir, ship.gateDir, kTurnRate, phaseElapsedMs);
        clear = true;
        break;
      case 12: {  // into the gate in 4000 ms; 1000 ms before the end the gate opens (FUN_005349b0)
        const double progress = double(phaseElapsedMs) / kGateEntryMs;
        ship.pos = toVec(ship.gateStart) + Vec3{float(int((ship.gateEnd[0] - ship.gateStart[0]) * progress)),
                                                float(int((ship.gateEnd[1] - ship.gateStart[1]) * progress)),
                                                float(int((ship.gateEnd[2] - ship.gateStart[2]) * progress))};
        fwd = ship.gateDir;
        clear = true;
        if (!ship.gateOpened && phaseElapsedMs + kGateOpenLeadMs > kGateEntryMs) {
          SceneObject::Gate& gate = ctx_.objects[size_t(ship.gateObject)].gates[size_t(ship.gateIndex)];
          ship.gateOpened = true;
          gate.mode = 1;
          if (ctx_.mixer) ctx_.playAt(Sfx::Shluse, gate.centre, 0.8f);  // FUN_005349f0 Gate_StartAnim
          gate.start = ctx_.clockMs;
        }
        break;
      }
      default:
        break;
    }
    ship.yaw = std::atan2(float(fwd[0]), float(fwd[2]));
    if (clear) {
      if (const int lift = clearance(ship)) ship.pos.y += float(lift);
    }
    if (ph == 0) {  // after phase 12: deleted (FUN_00552ac0 -> FUN_00552a50: the cargo copy is gone; the gate closes
      // by itself once open, FUN_00534aa0). VNet and the own ship (+0x304 == 1): 0x7A FUN_004ad2e0 and text 559
      if (ship.net && ship.own) {
        out.push_back({TransportReportKind::Arrived, uint16_t(ship.id), 0, 0});
        std::string text = ctx_.catalog.text(559);
        if (const auto marker = text.find("%s"); marker != std::string::npos) text.replace(marker, 2, ship.city);
        ctx_.messages.text = text;
      }
      ships.erase(ships.begin() + long(i));
    } else {
      if (ship.net && mineContacts && ph >= 4 && !away) mineContacts(i);
      ++i;
    }
  }
}

int Transports::hitBy(const Vec3& point, int radius) const {
  // FUN_004b10c0: |d|x + |d|y + |d|z <= (r + r') * 2 (+0x18), then FUN_004b0fd0: the point in the frame of the ship
  // (rows +0x98 / +0x8C / +0x80, here the yaw only - A97) inside the model box (+0xB8..+0xCC, FUN_004b1550)
  if (!model) return -1;
  const auto& ob = model->ob;
  for (size_t i = 0; i < ships.size(); ++i) {
    const TransportShip& ship = ships[i];
    const Vec3 delta = point - ship.pos;
    if (std::abs(delta.x) + std::abs(delta.y) + std::abs(delta.z) > float(radius + ob.radius) * 2) continue;
    const float sx = std::cos(ship.yaw), sz = -std::sin(ship.yaw), fx = std::sin(ship.yaw), fz = std::cos(ship.yaw);
    const float lx = delta.x * sx + delta.z * sz, ly = delta.y, lz = delta.x * fx + delta.z * fz;
    if (lx >= ob.minX && lx <= ob.maxX && ly >= ob.minY && ly <= ob.maxY && lz >= ob.minZ && lz <= ob.maxZ &&
        ob.inBoxList(int(std::floor(lx)), int(std::floor(ly)), int(std::floor(lz))))  // +0xD0 (A195)
      return int(i);
  }
  return -1;
}

int Transports::mineGap(const TransportShip& ship, const Vec3& mine) const {
  if (!model) return -1;
  const auto& ob = model->ob;
  const Vec3 delta = mine - ship.pos;
  const float sx = std::cos(ship.yaw), sz = -std::sin(ship.yaw), fx = std::sin(ship.yaw), fz = std::cos(ship.yaw);
  const int local[3] = {int(delta.x * sx + delta.z * sz), int(delta.y), int(delta.x * fx + delta.z * fz)};
  const int box[6] = {ob.maxX, ob.minX, ob.maxY, ob.minY, ob.maxZ, ob.minZ};
  return Submarine::boxGap(box, local);
}

}  // namespace sarac
