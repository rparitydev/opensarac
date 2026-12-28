#pragma once
// The winch and the winch tow (docs/gameplay/09_harvesting.md): the winch mode with its aim and rows (FUN_00538410),
// the tow state of both sides (tower Player +0x394 / +0x398 / +0x39C, towed +0x1BC / +0x1C0, the kingpin's target
// DAT_00643994 and its wait +0x220 / +0x224) and the following of a towed SARAC (FUN_0051eb30). The kingpin itself,
// the messages' checks and the city entry stay in the world.

#include <cstdint>
#include <map>
#include <vector>
#include "game/world_objects.h"

namespace sarac {

// Messages: 0 request 0xA7, 1 accept 0xA8, 2 refuse 0xA9, 3 release 0x2D (station = the towed one)
struct TowMessage { int kind = 0; uint16_t station = 0; };

// FUN_0051eb30 state of a towed SARAC: a1 / a2 / a3 = its angle fields +0x16C / +0x170 / +0x174 (4096 per turn for a
// proxy, FUN_0051e890; the player's +0x16C / +0x170 count 32768 per turn and are taken as they are, as the original
// does); yaw / pitch / roll = the pose shown (radians as Submarine)
struct TowFollow {
  Vec3 pos;
  int a1 = 0, a2 = 0, a3 = 0;
  float yaw = 0, pitch = 0, roll = 0;
  bool attached = false;
};
TowFollow towFollowOfRows(const Vec3& pos, float yaw, float pitch, float roll);  // proxy: FUN_0051e890
// FUN_0051eb30: one step of ms towards the tower's pose (t*): closer than 500 or attached -> 400 below the tower,
// attached (returns true when it just attached); else pulled in along the line and turned in steps
bool towFollowStep(TowFollow& f, const Vec3& tpos, float tyaw, float tpitch, float troll, int ms);

struct TowState {
  uint16_t target = 0;      // DAT_00643994: station the kingpin sits on
  bool pending = false;     // kingpin +0x220: 0xA7 sent, no answer yet
  double pendingMs = 0;     // +0x224
  uint16_t towing = 0;      // +0x394
  int lastPoints = 0;       // last towing points event (tests)
  bool hooked = false;      // +0x398
  int cooldownMs = 0;       // +0x39C (4000 after a release, -20 per tick)
  uint16_t towedBy = 0;     // +0x1BC
  int intoCity = 0;         // SEL_CITY id the tower took us into (FUN_00534950), 0 = none
  bool attached = false;    // +0x1C0
  std::vector<TowMessage> out;
  TowFollow own;                       // the own SARAC while towed
  std::map<uint16_t, TowFollow> follow;  // foreign proxies towed by someone (their +0x1BC / +0x1C0)
};

// winch state (DAT_00643cd0) and the winch object DAT_00643c08: aim +0x18 / +0x1C (-0x200..0x200 = +-45 degrees,
// from the mouse FUN_005385e0 / Alt + arrows FUN_005388a0 .. FUN_005386f0), rows +0x20 forward / +0x2C down / +0x38
// side (FUN_00538410)
struct WinchAim { int ax = 0, ay = 0; int f[3] = {0, 0, 1024}, d[3] = {0, -1024, 0}, r[3] = {1024, 0, 0}; };
struct WinchState {
  bool on = false;
  WinchAim aim;
  int clicks = 0;  // left clicks queued for the next frame (each fires the kingpin)
};
// FUN_00538410: the winch object's rows from the player (+0x80 forward, +0x8C up, +0x98 side) and the aim angles
// (4096ths of a turn, FUN_004c5900 / FUN_004c58b0): down d = -up cos(ay) + forward sin(ay) (normalised), forward =
// n(d x side); side' = side cos(ax) - d sin(ax) (normalised), d = n(side' x forward)
void winchRows(WinchAim& w, const int* up, const int* side, const int* fwd);

}  // namespace sarac
