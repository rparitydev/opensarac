// A291: the server flies the torpedo of every tower shot (TowerFire) itself with the client's code -
// launch World::towerLaunch, tick game/torpedo_sim.h, probe (box points, static objects, ground) World::torpedoProbe -
// against the victim's accepted reports (interpolated, never extrapolated: the flight runs up to the newest report).
// A hit it is sure of (a box point inside the victim's box shrunk by HitMarginCm) is the lower bound of the damage
// book: the victim's own report (EnvHit) confirms it, else the server delivers it. Anything it cannot know for sure
// ends the flight as "unsure": an end after a point only near the box, a gap in the reports, another SARAC near the torpedo, a
// guided torpedo at a SARAC with chaff / docking device (random aim), a decoy, a tower with upgrade 4 (the victim may
// set it off with Alt+Space, FUN_005332e0 /).
#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <vector>

#include "game/police.h"
#include "game/torpedo_sim.h"
#include "server/mines.h"

namespace sarac::server {

struct TowerTolerance {
  int hitMarginCm = 100;  // TowerHitMarginCm: the victim's box shrunk (sure) / grown (possible) by this
  int launchLagMs = 0;    // TowerLaunchLagMs: the client launches at least this long after the server's TowerFire
  int launchWindowMs = 300;  // TowerLaunchWindowMs: ... and at most this much later (transport, frame)
  int launchStepMs = 50;     // TowerLaunchStepMs: one flight per this step of the window
  int othersCm = 2000;    // TowerOthersCm: another SARAC this near the torpedo -> unsure
  int maxGapMs = 1000;    // TowerTraceGapMs: reports farther apart -> unsure
};

struct VictimPoint { std::array<int32_t, 3> pos{}; int64_t t = 0; };

struct TowerEnv {
  std::function<bool(int refinery, int place, int upgrades, const Vec3& target, torpedo_sim::Flight&, int& damage)> launch;
  std::function<int(const torpedo_sim::Flight&, Vec3 pts[10], bool objectAt[10], bool& ground)> probe;
  std::function<bool(const Vec3& pos)> othersNear;  // optional
  // A293: police shots - the boat's attack movement while the torpedo is held at its bow
  std::function<void(PoliceBoat& boat, const Vec3& victim)> chase;
};

enum class TowerResult { Flying, Hit, Miss, Unsure };

// the victim's place at net time t between two reports (world coordinates near `near`); false = not known well enough
bool victimAt(const std::vector<VictimPoint>& tr, int64_t atNet, const Vec3& near, int maxGapMs, Vec3& out);

struct TowerShotSim {
  int refinery = 0, place = 0, upgrades = 0, damage = 0;
  int64_t fireMs = 0;    // server time of the TowerFire
  int64_t launchAt = 0;  // net time of the client's launch
  bool launched = false, guided = false;
  torpedo_sim::Flight f;
  int64_t t = 0;  // net time of the flight's state
  TowerResult result = TowerResult::Flying;
  int face = 0;
  int64_t sureMs = -1;
  bool possible = false;  // a point came near the box (inside it grown by the margin)
  // A293: a police shot (boat index 0..31, -1 = tower) from the server's pose; its boat moves on
  int police = -1;
  PoliceBoat boat;
};

// the victim's reports in time order (moveHist), its latest angles (radians) and flags (net::SubState::Flag)
void towerAdvance(TowerShotSim& shot, const std::vector<VictimPoint>& trace, float yaw, float pitch, float roll,
                  uint32_t flags, const ShipInfo& si, const TowerEnv& env, const TowerTolerance& tol);

// one tower shot: the client's launch time is not known (the TowerFire's way to it), so the shot is flown once per
// launch time of the window - sure when every flight hits (face / damage of the middle one), a miss when every one
// misses, else unsure
struct TowerShot {
  int refinery = 0, place = 0, upgrades = 0, damage = 0, face = 0;
  int police = -1;  // boat index of a police shot
  bool guided = false;
  int64_t fireMs = 0, sureMs = -1;
  TowerResult result = TowerResult::Flying;
  std::vector<TowerShotSim> flights;
};
TowerShot towerShot(int refinery, int place, int upgrades, int64_t fireNet, const TowerTolerance& tol);
// A293: a police shot of boat (index 0..31) from its pose in world coordinates (the boat copy carries
// its geometry; it attacks from there)
TowerShot policeShot(int boatIndex, const PoliceBoat& boat, int64_t fireNet, const TowerTolerance& tol);
void towerAdvance(TowerShot& shot, const std::vector<VictimPoint>& trace, float yaw, float pitch, float roll,
                  uint32_t flags, const ShipInfo& si, const TowerEnv& env, const TowerTolerance& tol);

// A293: the server's copy of a boat attacking a station - from the attack start (0x29 or the server's
// own start) it follows the victim's reports with the client's attack movement (Police::chase) in 20-ms steps up to
// the newest report and decides the shots with the client's rule (Police::shotDue: cone, range, pause, aiming).
// Returns true with the pose of a shot (at most one per call); inFlight = its last torpedo still flies
struct PoliceChase {
  int boat = -1;         // index (city - 1) * 8 + n
  PoliceBoat b;          // world coordinates
  int64_t t = 0;         // net time of the boat's state
  bool lost = false;     // a gap in the reports: it waits at its place until they go on
};
bool policeChaseAdvance(PoliceChase& chaseState, const std::vector<VictimPoint>& trace, bool inFlight,
                        const std::function<void(PoliceBoat&, const Vec3&)>& chase, int maxGapMs, Vec3& firePos,
                        Vec3& fireDir, int64_t& fireT);

}  // namespace sarac::server
