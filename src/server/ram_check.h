// The server's checks of submarine contacts: the same rules
// as the client (game/ram_sim.h, FUN_004b66a0 collision branch) applied to the last accepted reports. A ram hit (type
// 10) is limited to the damage the reported speeds allow, docking needs both docking devices and the contact, the noise
// stays within what the ship class can make. Tolerances for the age of the reports: **assumption** A220.
// docs/server.md
#pragma once
#include <array>
#include <cstdint>
#include <utility>
#include <vector>

#include "core/object.h"
#include "game/ram_sim.h"
#include "net/protocol.h"
#include "server/mines.h"

namespace sarac::server {

// a reported state as a collision body, positions relative to ref (wrapping world, x / z)
RamBody bodyOf(const net::SubState& state, const ShipInfo& si, const int32_t ref[3]);

// FUN_004b66a0 for the rammer's report against the victim's: impact from both reported speeds (|vel|) and forward rows,
// the victim's face (NetSub_HitFace) and the damage FUN_004bf6b0(impact + slack, face). contact = the centres are near
// enough for a touch (radii, docking nose, movement since the reports).
struct RamVerdict { bool contact = false; int face = 0, impact = 0, limit = 0; int64_t dist = 0, reach = 0; };
// A288: tolerances (config RamContactSlackCm, RamContactSpeedPercent, RamImpactSlackCm,
// RamImpactSpeedPercent, RamExtrapolateMs) - both reports are moved on with their speed to atNet (at most extrapolateMs
// each; 0 = as reported), contact within reach + (both speeds) * contactSpeedPercent / 100 + contactSlackCm, impact +
// (both speeds) * impactSpeedPercent / 100 + impactSlackCm
struct RamTolerance {
  int contactSlackCm = 300, contactSpeedPercent = 0, impactSlackCm = 200, impactSpeedPercent = 0;
  int extrapolateMs = 1000;
  int speedWindowMs = 1000;  // the speeds: the highest of the reports this long before the hit (the collision stops it)
};
// a report's place and velocity (the server keeps them per station, Session::moveHist)
struct RamTrace { std::array<int32_t, 3> pos{}; std::array<int16_t, 3> vel{}; int64_t t = 0; };
// ha / hb: the earlier reports of each (optional) - within speedWindowMs before atNet their highest speed counts
// (the collision stops the SARAC before its next report) and the closest the two came (each pair of reports as
// reported and both moved on to atNet) is the contact distance
RamVerdict ramVerdict(const net::SubState& rammer, const ShipInfo& ri, const net::SubState& victim, const ShipInfo& vi,
                      int64_t atNet = 0, const RamTolerance& tol = {}, const std::vector<RamTrace>* ha = nullptr,
                      const std::vector<RamTrace>* hb = nullptr);
// a report moved on with its reported velocity to atNet (at most capMs, never backwards)
net::SubState advanced(const net::SubState& state, int64_t atNet, int capMs);

// World::sensorValues: silent running gives the least noise (NoisePercent * 25 / 100), full speed with the relief sonar
// and accelerating ducts the most ((thrust 100 + 25) * 1.2 = 150 -> NoisePercent * 150 / 100)
std::pair<int, int> noiseBounds(const ShipInfo& si);

// Player_DockToPlayer FUN_004c0330 seen from the server: the asking one (a) and the asked one (b) have their docking
// device out and touch, and the pose for b is the nose-to-nose pose from a's report (ram_sim.h dockPose) within the tolerance
// (A288: config DockContactSlackCm / DockPosSlackCm)
bool dockPlausible(const net::SubState& subA, const ShipInfo& ai, const net::SubState& subB, const ShipInfo& bi,
                   const net::DockRequest& request, int contactSlackCm = 500, int posSlackCm = 1000);

// Winch tow seen from the server, the client's rules on the last accepted reports:
// FUN_004c3190 for the tower (before 0xA7): standing still (speed = |vel| 0, throttle 0), not in the
// capsule, a kingpin out (state entry 0xFF)
bool towerReady(const net::SubState& state);
// the asked one (proxy vtable FUN_00528cb0 = player FUN_004c30f0 on its side): standing still, throttle 0, not
// in the capsule, docking device in
bool towable(const net::SubState& state);
// the kingpin reaches 3000 from the tower and sits on the target: |b - a| <= 3000 + b's radius + slack (A223)
bool towReach(const net::SubState& tower, const net::SubState& towed, const ShipInfo& bi);
// a towed SARAC stays within the cable's reach of its tower (pulled up from there, then 400 below it)
bool towHolds(const net::SubState& tower, const net::SubState& towed, const ShipInfo& bi);

// A283: the referee of animal collisions. The attacked station at time t (its report extrapolated with its
// speed, at most kChaseExtrapolateMs) relative to ref (x / z around ref, y absolute)
constexpr int64_t kChaseExtrapolateMs = 500;
void chaseTarget(const net::SubState& st, const int32_t ref[3], int64_t atNet, int out[3]);
// a certain contact: the client collides when one of its test points (FUN_0054a240, chase::subPoints) is in the animal
// (World::insideAnimal); the chase aims at the centre, so the referee waits for the extrapolated centre (test point 9)
// this deep (margin) inside the animal's box (relative to ref) - the corners of long animals (60 m) swing too much with
// the small difference of both chases. face (optional) = chase::hitFace
bool chaseInAnimal(const net::SubState& st, const ShipInfo& si, const int32_t ref[3], int64_t atNet, const int apos[3],
                   const int adir[3], const ObModel& ob, int margin, int* face = nullptr);

}  // namespace sarac::server
