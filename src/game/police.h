// City police (MAAT, Maat.cpp; docs/gameplay/12_police.md). FUN_00532f40 creates the manager FUN_00491880 at game start (not
// in the combat modes): 4 cities x 8 boats "object\maat\police\maat.ob" (FUN_0046cbd0(city, n), 0x3D0 bytes, vtable
// 0x592834). Boat n patrols side n % 4 of the city (0 +z, 1 +x, 2 -z, 3 -x) on a line at 25000 (n < 4) or 75000 cm
// (n >= 4) beyond the city edge, across the whole city width, at 500 cm/s (DAT_005b753c) with 180-degree turns of
// 10240 ms (DAT_006396f4 = 0x7D000 / 50) at the ends; height ground + 500 (DAT_005b7520) + the box lift (vtable +0x38).
// Manager FUN_00491a20 (each frame): a boat is active only while the player is within 100000 cm (DAT_005b7594) of its
// zone (FUN_0046f4b0); a city's attacker flag (Player +0x350) is cleared when the player is near none of its boats.
// States +0x39C (FUN_0046e320): 0 patrol, 1 wait, 2 attack (FUN_0046f6b0), 3 return (FUN_004701a0), 4 new boat after
// a destruction (FUN_004705a0). Attack when FUN_0046f530: the player is an enemy of the city (FUN_00470c00), inside
// the boat's sector (FUN_0046f3b0) and at most 15000 cm above the ground (DAT_005b7554).
// Shooting (FUN_0046fe20 / FUN_0046ff50 / FUN_00470040): 4000 ms after the last shot, player closer than 30000 cm and
// within cos(86/1024 circle) of the bow, no own torpedo in flight; after 2000 ms of aiming a guided heavy torpedo
// (heavy.ob, range 35000, vmax 6000, damage 100, start speed 1000) at the player.
// Damage (vtable +0x48 FUN_0046d790, not types 0xE / 0xF): +0x20C > 1000 (DAT_005b7598) -> wreck + FUN_004c3a80
// (points) + a new boat (state 4); hits of the player (type != 4) set the attacker flag of the city.
#pragma once
#include <array>
#include <functional>
#include <vector>

#include "game/city_standing.h"
#include "game/damage_kind.h"
#include "game/torpedo_sim.h"
#include "render/raster.h"

namespace sarac {

// the attack movement (FUN_0046f6b0, attackTick): at most this fast along the heading and towards the target's height,
// plus the box lift above the ground - the server bounds the reported escort path with them (A289)
constexpr float kPoliceChaseFast = 500;  // DAT_005b7588 (cm/s)
constexpr float kPoliceClimb = 1000;     // DAT_005b7590 (cm/s)
constexpr float kPoliceMaxAbove = 15000;  // DAT_005b7554: no attack on a SARAC higher above the ground

// FUN_00470040: the boat's guided heavy torpedo (heavy.ob, damage 100, type 2) - 500 cm before the bow, start speed
// 1000, vmax 6000, range 35000; held at the bow for weapon_rules::kHoldMs (shared with the server)
constexpr int kPoliceTorpedoDamage = 100;
constexpr DamageKind kPoliceTorpedoType = DamageKind::HeavyTorpedo;
inline void policeLaunch(const Vec3& pos, const Vec3& dir, torpedo_sim::Flight& t) {
  t = torpedo_sim::Flight{};
  t.dir = dir;
  t.pos = pos + dir * 500.0f;
  t.yaw = std::atan2(dir.x, dir.z);
  t.range = 35000;
  t.maxSpeed = 6000;
  t.speed = 1000;  // +0x154 = max(DAT_005b7590, DAT_005b753c)
}

struct PoliceBoat {
  int city = 0;            // +0x3B0: original city index 0..3 (= SEL_CITY id - 1)
  int n = 0;               // +0x3B4: 0..7
  // geometry (FUN_0046cbd0, integers): city rectangle +0x31C..+0x328, patrol length +0x214, line distance +0x210,
  // half depth/width +0x32C, line offset +0x330 (= +0x210 + +0x32C)
  int x0 = 0, z0 = 0, W = 0, D = 0, lenI = 0, dist = 0, half = 0, off = 0;
  // sector: +0x334/+0x338 v range, +0x33C/+0x340 u range, +0x344/+0x348 inner u range (shrunk by city objects);
  // +0x34C..+0x358 = copies before the shrinking (attack test FUN_0046f3b0)
  int vMinI = 0, vMaxI = 0, uLo = 0, uHi = 0, inLo = 0, inHi = 0, svMin = 0, svMax = 0, suLo = 0, suHi = 0;
  float cx = 0, cz = 0, len = 0, offset = 0;   // float views of the centre / length / line offset
  int plus[2] = {0, 0}, minus[2] = {0, 0};     // +0x2F4 / +0x300: patrol direction +u / -u (x, z, 1024)
  int legMs = 0;                               // +0x30C = length * 1000 / 500
  int home[3] = {0, 0, 0}, outDir[3] = {0, 0, 0};  // +0x2D4 first docking point, +0x2E0 direction to the corner
  int state = 0;           // +0x39C
  bool active = false;     // +0x3A0
  Vec3 pos, dir{0, 0, 1};  // +0x74 / +0x80
  int bubbleT = 0, bubbleD = 0;  // +0x194 / +0x198: engine bubbles (FUN_00520a20)
  int up[3] = {0, 1024, 0}, side[3] = {1024, 0, 0};  // +0x8C / +0x98 (1024)
  float pitch = 0;         // attack: pitch angle (rad)
  int damage = 0;          // +0x20C
  double lastShotMs = -1e12, aimStartMs = 0;  // +0x3A8 / +0x3AC
  // multiplayer: +0x3A4 asked the server, +0x3CC the foreign SARAC attacked (station, 0 = the own player:
  // only then the boat is steered here), +0x398 time of the last net change
  bool requested = false;
  uint16_t remote = 0;
  double netMs = -1e12;
  bool aiming = false;     // +0x3C8
  // patrol (FUN_0046e1e0 / FUN_0046e2b0): start time +0x314, start position +0x3B8 (0..length), "at an end, turn
  // first" +0x2EC, direction flag +0x2F0, current direction +0x3BC
  double stateStartMs = 0;
  int s0 = 0, flag = 1, cur[2] = {0, 0};
  bool atEnd = true;
  // return (FUN_004701a0, +0x220..+0x27C) / new boat (FUN_004705a0, +0x280..+0x2E8): timed phases
  struct Path {
    int p0[3] = {}, d0[3] = {}, t[3] = {}, top[3] = {}, h[2] = {}, fin[2] = {};
    int s = 0, flag = 0, pitch0 = 0;
    int turn = 0, pitchT = 0, ph1 = 0, horiz = 0, vert = 0, travel = 0, finT = 0;  // state 3
    int outT = 0, climbT = 0, flightT = 0, descT = 0;                             // state 4
  } path;
  void toLocal(float x, float z, float& u, float& v) const;   // FUN_0046f010
  Vec3 toWorld(float u, float v) const;                       // FUN_0046f150 (y = 0)
  void toLocalI(int x, int z, int& u, int& v) const;
  void toWorldI(int u, int v, int& x, int& z) const;
  int clampS(int x, int z) const;          // FUN_00470130: position on the line 0..length
  bool nearZone(const Vec3& p) const;      // FUN_0046f4b0 (activation)
  bool inSector(const Vec3& p) const;      // FUN_0046f3b0 (attack)
  bool inMoveZone(const Vec3& p) const;    // FUN_0046f290 (movement while attacking)
};

// FUN_004c3a80(city): points for a destroyed boat of SEL_CITY `boatCity` - the player's home city -> 7 (Maat own,
// expelled), at war with it or banned there -> 5, otherwise 6 (shared by the client and the server)
inline int policeKillPoints(int playerCity, int boatCity, const CityStanding& standing, bool* expel) {
  if (expel) *expel = playerCity != 0 && playerCity == boatCity;
  if (playerCity != 0 && playerCity == boatCity) return 7;
  return standing.banned || standing.atWar ? 5 : 6;
}

struct PoliceInput {
  Vec3 player;
  float playerGround = 0;
  bool playerValid = true;                 // not destroyed / capsule / cloaked / docked (+0x190, +0x388, +0x404, +0x1BC)
  std::array<bool, 4> enemy{};             // FUN_00470c00 per city (attacker flag, banned, war) without the zone test
  bool torpedoInFlight[4][8] = {};         // own heavy torpedo (type 0x2717, +0x224 = boat) still alive
  bool online = false;                     // DAT_005c6010: the boats come from the server
};

// FUN_00491a20 / FUN_0046e320 online: what the client tells the server (city 0..3)
struct PoliceEvent {
  enum Kind { Request, Leave, Attack, Stop } kind = Request;  // 0x27 / 0x9A, 0x2B, 0x29, 0x2A
  int city = 0, n = 0;
  bool operator==(const PoliceEvent&) const = default;
};

// one city object for the sector shrinking of FUN_0046cbd0: position (+0x28/+0x30) and box diagonal / 2
struct PoliceObstacle { int x = 0, z = 0, r = 0; };

class Police {
 public:
  // city rectangles (corner x / z, width, depth in cm) in the original order 0 Passage, 1 Gabriel, 2 Janus, 3 Demeter;
  // home = first docking point of the first city object; objects = all city objects; box = maat.ob (+0xB8..+0xCC:
  // maxX, minX, maxY, minY, maxZ, minZ)
  void build(const std::array<std::array<int, 4>, 4>& rects, const std::array<std::array<int, 3>, 4>& home,
             const std::array<std::vector<PoliceObstacle>, 4>& objects, const std::array<int, 6>& box,
             const std::function<float(float, float)>& ground);
  struct Fire { int city, n; Vec3 pos, dir; };
  // one 20 ms tick; returns the cities whose attacker flag is to be cleared (player near none of their boats)
  std::array<bool, 4> update(double nowMs, const PoliceInput& in, std::vector<Fire>& fires,
                             std::vector<PoliceEvent>* events = nullptr);
  // the server's messages: 0x28 / 0x9B (FUN_004a4c90 / FUN_004a8aa0: state 0 patrol, 2 attack - `remote`
  // 0 = the own player -, 3 return from pos, 4 new boat; the boat becomes active), 0x29 / stepInfo 0x40 (FUN_00470b50:
  // attack the foreign SARAC from pos), 0x2A (FUN_004701a0: return from pos), 0x3A (FUN_00470e30: wreck + new boat)
  void netState(PoliceBoat& b, int state, uint16_t remote, const Vec3& pos, const Vec3& dir, double timeMs);
  void netAttack(PoliceBoat& b, uint16_t remote, const Vec3& pos, const Vec3& dir, double timeMs);
  void netReturn(PoliceBoat& b, const Vec3& pos, const Vec3& dir, double timeMs);
  void netDestroyed(PoliceBoat& b, double timeMs, Vec3* wreck = nullptr);
  // the boat `boat` (0..7) of the city `city` (1..4) as the messages number them; nullptr when out of range or
  // the boats are not built
  PoliceBoat* boatAt(int city, int boat);
  // a server message about a boat (World::applyPoliceState) received at timeMs: kind 0 0x28 / 0x9B (FUN_004a4c90:
  // only near its zone; target = the own station -> the own player), 1 0x29 / 2 0x2A (the own reports come back and are
  // ignored, FUN_004a4e60 / FUN_004a4fc0; 1 only near its zone)
  void netMessage(PoliceBoat& b, int kind, int state, uint16_t target, const Vec3& pos, const Vec3& dir, double timeMs,
                  uint16_t ownStation, const Vec3& player);
  // FUN_004a28a0: another SARAC's report that a boat attacks it - not a new boat, and the last net change more than
  // 5000 ms ago or it attacks him already
  void netEscort(PoliceBoat& b, uint16_t station, const Vec3& pos, const Vec3& dir, double timeMs);
  // FUN_00470c00 (no towing, not docked; no wars in the single player): the cities whose boats attack the player -
  // attacked them, or a foreign city (not homeSel 1..4) whose beacon the player does not carry and that banned him
  static std::array<bool, 4> enemyCities(const std::array<bool, 4>& attacker, int homeSel, int beaconMask, int banned);
  // A293: the attack movement (FUN_0046f6b0) and the shot rule (FUN_0046fe20 / FUN_0046ff50: cone,
  // range, pause, aiming) of one boat, shared with the server, which runs the attacking boats itself
  void chase(PoliceBoat& b, const Vec3& player) {
    PoliceInput in;
    in.player = player;
    attackTick(b, in);
  }
  static bool shotDue(PoliceBoat& b, const Vec3& player, double nowMs, bool torpedoInFlight);
  // FUN_0046d790: damage of a boat; returns true when it was destroyed (wreck at the old place, a new boat follows)
  bool damage(PoliceBoat& b, int amount, DamageKind kind, double nowMs, Vec3* wreck = nullptr);
  std::vector<PoliceBoat>& boats() { return boats_; }
  const std::vector<PoliceBoat>& boats() const { return boats_; }
  // FUN_0046db80: position on the line (0..length) and direction (x, z, 1024) at a time
  static int patrolAt(const PoliceBoat& b, double nowMs, int dir[2]);

 private:
  int groundI(int x, int z) const;
  int lift(const PoliceBoat& b, const int p[3], const int fwd[3]) const;  // vtable +0x38 = FUN_0051f090
  void finishTick(PoliceBoat& b, int p[3], int d[3]);                    // + lift, up/side (FUN_00553370)
  void patrolTick(PoliceBoat& b, double nowMs);                          // FUN_0046e180
  void startReturn(PoliceBoat& b, double nowMs);                         // FUN_004701a0
  void returnTick(PoliceBoat& b, double nowMs);                          // FUN_0046e740 case 3
  void startNew(PoliceBoat& b, double nowMs);                            // FUN_004705a0
  void newTick(PoliceBoat& b, double nowMs);                             // FUN_0046e740 case 4
  void startAttack(PoliceBoat& b);                                       // FUN_0046fd70
  void attackTick(PoliceBoat& b, const PoliceInput& in);
  std::vector<PoliceBoat> boats_;
  std::array<int, 6> box_{};
  std::function<float(float, float)> ground_;
};

}  // namespace sarac
