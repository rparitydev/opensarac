// A torpedo in flight on the world side (own ones, police and refinery tower torpedoes; FUN_00524470 object, ticks
// FUN_005244d0 / FUN_00524960, harpoon FUN_005231f0) and the steps around the shared flight (game/torpedo_sim.h):
// the hold at the launching ship, the random aim mode against chaff and the bubble trail.
#pragma once
#include <cstdint>

#include "game/police.h"
#include "game/torpedo_sim.h"
#include "game/weapon_type.h"
#include "game/world_objects.h"

namespace sarac {

// the flight (pos, dir, yaw, speed, maxSpeed, travelled, range, ageMs, rows, aim) is the shared torpedo_sim::Flight
struct Torpedo : torpedo_sim::Flight {
  const SceneModel* model = nullptr;
  int damage = 0;       // +0x210
  bool manual = false;  // +0x14C (upgrade 1)
  int target = -1;      // guided (upgrade 4, FUN_005251f0): animal index of the locked target (+0x224)
  int burst = -1;       // police torpedo: target redirected to a BURST_OBJECT (FUN_00533800); -2 = target cleared
  int bubbleMs = 0;     // +0x220: bubble trail clock (FUN_005244d0 / FUN_00524960)
  int police = -1;      // owner +0x224: police boat (city * 8 + n), guided at the player (FUN_00470040)
  WeaponType netType = WeaponType::LightTorpedo;  // stepInfo: the type number (vtable +0x60)
  uint8_t netId = 0;  // stepInfo: the running number (+0x146; 0: not reported)
  int tower = -1;       // torpedo of the towers of this refinery (FUN_00515a70, owner = the platform)
  bool towerGuided = false;  // tower level mask bit 4 (FUN_005251f0 at the own SARAC)
};

// guided: locked on a target, a police boat's or a guided tower torpedo
inline bool torpedoGuided(const Torpedo& t) { return t.target >= 0 || t.police >= 0 || t.towerGuided; }
// A215: the unguided harpoon is a plain projectile (FUN_00522ff0, vtable 0x594BF4) with its own tick FUN_005231f0
inline bool torpedoHarpoon(const Torpedo& t) {
  return !torpedoGuided(t) && t.netType == WeaponType::Harpoon && t.tower < 0;
}

// FUN_00525340: a guided torpedo stays at the launching ship for DAT_005dadd0 = 1000 ms (+20 per tick); the tower's
// stays at its start (the platform stands still), a police boat's 500 cm ahead of the boat (`boat`, nullptr when
// the index is not valid), the own one at the SARAC's front point. False once the hold is over (no step).
bool torpedoHold(Torpedo& t, const PoliceBoat* boat, const Vec3& front);

// GuidedTorpedo_Move FUN_00524960 jump table 0x525124: the aim mode +0x230 of a roll FUN_0047b1f0(0, 100): < 20 -> 1
// (exact), < 40 -> 2 (+ up), < 60 -> 3 (- up), < 80 -> 4 (+ side), else 5 (- side)
inline int chaffAimMode(int roll) { return roll < 20 ? 1 : roll < 40 ? 2 : roll < 60 ? 3 : roll < 80 ? 4 : 5; }

// bubble trail (FUN_005244d0 asm 0x5245d9 / FUN_00524960 asm 0x524d71): +0x220 += 20; true from 100 ms (clock back to
// 0), then a cloud at torpedoBubblePoint
bool torpedoBubbleDue(Torpedo& t);
// pos + dir * (box minZ +0xCC - 100) >> 10 (integer)
Vec3 torpedoBubblePoint(const Torpedo& t);

}  // namespace sarac
