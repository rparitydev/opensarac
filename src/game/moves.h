// Move groups at run time (Move.cpp): per object instance the moving parts of its model. Spec:
// docs/formats/ob_objects.md "Bewegungsgruppen".
#pragma once
#include <array>
#include <cstdint>
#include <vector>

#include "core/object.h"

namespace sarac {

// One object instance (object +0x100 list of PERMANENT_MOVE, vtable 0x592E40): the current vertex and move point
// positions (the original moves the model's vertices in place) and the state of every move.
struct MoveState {
  struct Move {
    int delta = 0;               // +0x14 speed / distance to go
    int cur = 0;                 // +0x18 current value
    int startValue = 0;          // +0x1C
    int target = 0;              // +0x20
    uint32_t start = 0, end = 0; // +0x24 / +0x28 (ms, render clock DAT_00640e74)
    int duration = 0;            // +0x38
    bool dirty = false;          // +0x30
    bool alive = true;           // removed when a timed PermanentMove has ended
    int group = -1, point = -1;  // +0x10 group (index into ObModel::moveGroups), +0x3C point (ObModel::movePoints)
  };
  std::vector<Move> moves;
  std::vector<std::array<int, 3>> verts;   // current vertex positions
  std::vector<std::array<int, 3>> points;  // current move point positions (+0x1C..+0x24)
  // base positions: the model's at first, a timed PermanentMove that has ended copies the current positions of its
  // group into them (end of FUN_0049fe90)
  std::vector<std::array<int, 3>> baseVerts, basePoints;
  // drawn positions: the current vertices plus the deformations 0x8E of this draw (FUN_004a0540, object +0x118)
  std::vector<std::array<int, 3>> shown;
  bool ready = false;

  // object creation (FUN_00466fa0 -> FUN_0049fca0 / FUN_0049fd40): PermanentMoves start now
  void init(const ObModel& m, uint32_t now);
  // FUN_004a0270(thing, target, speed, duration) -> FUN_0049fdd0 for every MovedThing with that id; false if none
  bool set(const ObModel& m, int thing, int target, int speed, int duration, uint32_t now);
  // per draw (FUN_004af300): combinations, then FUN_0049fe90 for every move; `frameMs` = DAT_00640e70
  void apply(const ObModel& m, uint32_t now, uint32_t frameMs);
  // FUN_004a06d0 for every deformation on `shown` (time = render clock & 0xFFFF)
  void deform(const ObModel& m, uint32_t now);
};

}  // namespace sarac
