// The shared damage rules of weapon hits and blasts (client and server): the bands of a blast by the target's gap
// (FUN_00533320), the near / far blast of lying mines (a third beyond the near radius), the sonic emitter's bands
// (FUN_00558fb0) and the damage type a torpedo hits with.
#pragma once
#include "game/damage_kind.h"

namespace sarac::blast_rules {

// FUN_00533320 (blast of a torpedo or a moving mine): the band of a mover by its gap = distance - its radius (+0x18,
// integer, towards zero): 0 full (gap < 1), 1 a quarter (<= 500), 2 an eighth (<= 1000), 3 outside
enum Band { kFull = 0, kQuarter = 1, kEighth = 2, kOutside = 3 };
inline int band(int gap) { return gap < 1 ? kFull : gap <= 500 ? kQuarter : gap <= 1000 ? kEighth : kOutside; }
// the same with the gap as a float (police boats, animals): full only up to 0
inline int bandOf(float gap) { return gap <= 0 ? kFull : gap <= 500 ? kQuarter : gap <= 1000 ? kEighth : kOutside; }
// the damage of a band (integer division; outside 0)
inline int share(int damage, int b) {
  return b == kFull ? damage : b == kQuarter ? damage / 4 : b == kEighth ? damage / 8 : 0;
}

// a lying mine's blast (and a moving mine's at the SARAC): full below `nearCm`, a third below `farCm`, else 0
// (mines 4000 / 8000, outpost boxes 1500 / 2500, refinery towers 1500 / 2500, refinery units 1000 / 2000)
inline int thirdShare(int damage, float dist, float nearCm, float farCm) {
  return dist < nearCm ? damage : dist < farCm ? damage / 3 : 0;
}

// FUN_00558fb0 (sonic emitter, reach R, damage D): gap <= R/3 -> 3 D, <= 2R/3 -> 2 D, <= R -> D, else 0
inline int emitterShare(int reach, int damage, int gap) {
  return gap <= reach / 3 ? 3 * damage : gap <= 2 * reach / 3 ? 2 * damage : gap <= reach ? damage : 0;
}

// damage type of a torpedo hit (EDX of +0x48 / FUN_00533320, asm 0x5245ee / 0x524d86): 0x11 for a refinery tower's
// torpedo (+0x21C, A214), else its type +0x20C: heavy 2, shock 0x13, guided harpoon 3, all others (light) 1
inline DamageKind torpedoDamageType(bool tower, WeaponType netType) {
  if (tower) return DamageKind::Tower;
  const bool ownKind =
      netType == WeaponType::HeavyTorpedo || netType == WeaponType::ShockTorpedo || netType == WeaponType::Harpoon;
  return ownKind ? damageKindOf(netType) : DamageKind::LightTorpedo;
}

}  // namespace sarac::blast_rules
