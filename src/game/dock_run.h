#pragma once
// Docking runs: the glide through a city / outpost gate (FUN_00420630 plan, FUN_004b66a0 DAT_006439c0 == 1 steps) and
// the state of docking to another player (Player +0x290 / +0x294 / +0x298, FUN_004c0330 .. FUN_004c06e0). The world
// chooses the gate, moves the gate animation, sends the messages and puts the SARAC on the glide.

#include <array>
#include <cstdint>
#include <vector>
#include "game/ram_sim.h"
#include "game/world_objects.h"

namespace sarac {

// FUN_00420630 / FUN_004b66a0 (DAT_006439c0 = 1): per 20 ms tick pos += dpos, dir += ddir, then side = n(up x dir),
// up = n(dir x side), dir = n(side x up) (FUN_00553370, 1024-normalised integers)
struct DockRun {
  int inst = -1, gate = -1; double start = 0; Vec3 from, to; float yaw0 = 0, yaw1 = 0; bool done = false;
  int ticks = 0;
  std::array<int, 3> pos{}, dpos{}, dir{}, up{}, ddir{};

  // FUN_00420630 (param_4 = player position): the integer frame of the pose and the steps towards `to` (set before):
  // dpos = (to - pos) * 20 / 2500, ddir = -(dir + n) * 20 / 2500 (tick / glide duration; integers, towards zero);
  // n = the gate normal (* 1024) or, without a gate, minus the forward row
  void plan(const Vec3& subPos, float yaw, float pitch, float roll, const Vec3* gateNormal);
  void advance(double elapsedMs);  // the steps up to elapsed / 20 ticks since the start
  // angles of the integer frame (forward dir, up): yaw = atan2(f.x, f.z), pitch = asin(f.y), roll from up
  void angles(float& yaw, float& pitch, float& roll) const;
};

// docking to another player: 0 request 0x1C with the receiver's pose, 1 accept 0x1D, 2 release 0xB8
struct DockMessage { int kind = 0; uint16_t station = 0; DockPose pose; };

// Player +0x290: 0 none, 1 asked and waiting up to 3000 ms (+0x298), 2 docked with the station +0x294
struct PlayerDock {
  int state = 0;
  uint16_t partner = 0;
  float waitMs = 0;
  std::vector<DockMessage> out;
  // state 1: +0x298 -= ms; true when it ran out (back to state 0)
  bool waitOver(float ms) {
    waitMs -= ms;
    if (waitMs > 0) return false;
    state = 0;
    waitMs = 0;
    return true;
  }
};

}  // namespace sarac
