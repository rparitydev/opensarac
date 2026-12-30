#pragma once
// Devices in flight from the SARAC to their place: the torpedo tower to its refinery platform, the control box to its
// outpost platform and the refinery unit to its place. Own state (positions, headings, models) and the common flight
// step; the world gives the targets and handles the arrival (it changes the refinery or outpost).

#include <array>
#include <vector>
#include "game/world_objects.h"

namespace sarac {

struct TowerFlight { Vec3 pos; int refinery = 0, place = 0, damage = 0; std::array<int, 3> dir{0, 0, 1024}; };  // tower weapon object (vtable 0x59a31c)
// OWN_CONTROL_BOX_WEAPON (FUN_005120e0 -> FUN_0051d3d0, object\remote\contbox\box.ob, +0x154 = 500 cm/s) flies from
// the SARAC to the outpost platform (FUN_0051d6f0); on arrival FUN_0051d8c0 places it (FUN_0051bc50)
struct BoxFlight { Vec3 pos; int outpost = 0, place = 0, city = 0, damage = 0;  // +0x210 = device +0x28 / 10000
                   bool copy = false;  // online: another player's box (FUN_004a5c00), it only flies
                   std::array<int, 3> dir{0, 0, 1024}; };
// OWN_REFIN_BOX_WEAPON (vtable 0x593704, FUN_005118a0 / FUN_00519980): the refinery unit flies from 5 m before the
// SARAC (FUN_00511c60) to its platform at +0x154 = 500 cm/s; arrived within 300 cm (FUN_00519ca0) -> FUN_0051a110
struct UnitFlight { Vec3 pos; int refinery = 0, place = 0, level = 1, damage = 0;  // +0x210
                    std::array<int, 3> dir{0, 0, 1024}; };  // +0x80 = the player's heading at the start
// FUN_00519ca0 / FUN_0051a670 / FUN_0051d6f0 (20 ms): n = FUN_00553290(10)(target - pos), v = n * +0x154 / 1000,
// pos += (v * 20) >> 10 (towards zero); true while |target - pos| > arrive
bool flightStep(Vec3& pos, const Vec3& target, int speed, int arrive);

struct Flights {
  std::vector<TowerFlight> towers;
  std::vector<BoxFlight> boxes;
  std::vector<UnitFlight> units;
  // models, loaded with the first flight of each kind
  const SceneModel* towerModel = nullptr;  // object\refinery\tower\weapon.ob
  const SceneModel* boxModel = nullptr;    // object\remote\contbox\box.ob
  const SceneModel* unitModel = nullptr;   // object\refinery\refinbox\commbox.ob
};

}  // namespace sarac
