// The lasers of the outposts' energy guns (FUN_0051bff0 -> FUN_00523360: object\weapon\laser\laser.ob, 5000 cm/s,
// 50000 cm, 10 damage on the SARAC): a bolt's step, the aim of a gun at a target (lead, not across the building),
// the switching of the guns by distance and the round robin over the foreign SARACs with the city's gun flag (A272).
#pragma once
#include <cstdint>
#include <vector>

#include "game/remote.h"
#include "render/raster.h"

namespace sarac {

struct Laser {
  Vec3 pos, dir;
  float travelled = 0;
  uint32_t lightId = 0;  // entry of the point-light list (FUN_00523570)
  bool visual = false;   // at a proxy: only to be seen (A272)
};

constexpr float kLaserSpeed = 5000.0f, kLaserRange = 50000.0f;
constexpr int kLaserDamage = 10;
constexpr double kGunIntervalMs = 2000;  // energy gun +0x40: between two shots

// one step of `tick` seconds; true once its way reaches the range
bool laserStep(Laser& l, float tick);

// the shot of a gun at `muzzle` at a target (FUN_0051bff0): none beyond 50000 cm, aim = target + velocity * distance /
// 5000 (lead), none when gun and aim lie on opposite sides of the building (bx, bz) in x and z; dir = unit vector
bool laserAim(const Vec3& muzzle, float bx, float bz, const Vec3& target, const Vec3& vel, Vec3& dir);

// FUN_0051ca00: the guns of an outpost switch on closer than 90001 cm (FUN_0054d600 distance) and off beyond 90000
inline bool gunsActiveAfter(bool active, float dist) { return active ? !(dist > 90000) : dist < 90001; }

// a proxy has the gun flag of `city` (1..4 from status +0x13 bits 4..7; 5 = no box: +0x18C, always)
inline bool laserProxyFlag(const RemoteSubs::View& v, int city) {
  return city == 5 || (city >= 1 && city <= 4 && (v.guns & (1u << (city - 1))) != 0);
}
// the next fresh proxy with the flag after station `last` (+0x44), else the one with the lowest station; nullptr: none
const RemoteSubs::View* nextLaserTarget(const std::vector<RemoteSubs::View>& proxies, int city, int last);

}  // namespace sarac
