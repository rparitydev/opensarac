// A292: collision damage of the client's world as a lower bound for the server's damage book. From two
// accepted reports A, B of a station the server proves a crash only where the client's own rules leave no other way:
//  - object (FUN_004b66a0 0x4b74f2, FUN_004bf6b0 mode 1): the reported speed at B lies below what full reverse
//    (throttle -10, FUN_004bc490) can brake to from A's horizontal speed (a lower bound of the forward speed) and a
//    test point of the box at B lies at a static object along the travel - the impact was at least that braking speed;
//  - ground (FUN_004bf700): at B the lowest test point touches the ground, at A it was clear; the lift does not change
//    the velocity, so the impact is at least the smaller of A's and B's velocity against the terrain normals of A, the
//    way and B, less the most the velocity can change in half the interval.
// Anything else that stops a SARAC (autopilot, docking, another SARAC, animals, police boats, teleport, energy) is
// left out by the caller or the flags; damage = (impact - 750) / 200.
#pragma once
#include <array>
#include <cstdint>
#include <functional>

#include "render/raster.h"

namespace sarac::server {

struct CrashTolerance {
  int stopSlack = 100;      // CrashStopSlack (cm/s): reported speed at B this much below the braking bound = stopped
  int contactCm = 300;      // CrashContactCm: an object this far along the travel from a test point at B
  int maxGapMs = 600;       // CrashGapMs: reports farther apart -> no verdict
  int velChange = 6000;     // CrashVelChange (cm/s per second): the most the velocity changes without a contact
  int groundCm = 30;        // CrashGroundCm: lowest test point this near the ground at B = contact, at A clear
};

struct CrashReport {
  std::array<int32_t, 3> pos{};  // net position
  std::array<int16_t, 3> vel{};
  float yaw = 0, pitch = 0, roll = 0;
  int64_t t = 0;
  uint32_t flags = 0;
};

struct CrashEnv {
  std::function<bool(const Vec3&)> solid;            // world coordinates
  std::function<float(float, float)> ground;          // world coordinates
  std::function<Vec3(float, float)> normal;           // world coordinates
};

// the lower bound of the damage (0: none proven); vmax / vrev: the highest speeds the server allows the class
int objectCrashLower(const CrashReport& before, const CrashReport& after, const std::array<int, 6>& box, int vmax,
                     int vrev, const CrashEnv& env, const CrashTolerance& tol);
// lastGroundMs: the last ground damage known (reported or proven) - the client takes one at most every 1000 ms
// (FUN_004bf700 cooldown), so none is proven within kGroundCooldownMs of it
constexpr int kGroundCooldownMs = 1300;
int groundCrashLower(const CrashReport& before, const CrashReport& after, const std::array<int, 6>& box,
                     const CrashEnv& env, const CrashTolerance& tol, int64_t lastGroundMs);

}  // namespace sarac::server
