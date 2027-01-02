// Mines shared by the single-player world and the multiplayer server: movement of a moving mine, the
// trigger gap to a ship box, the friend test and the blast. The server owns the mines in multiplayer (A216);
// offline World runs the same rules. Original: mine ticks FUN_005223e0 (combat), FUN_005226e0 (floating),
// FUN_00522a90 (depth charge), TerrainMines_CheckContact FUN_005494d0, Mine_AreaDamage FUN_00533420.
#pragma once
#include <algorithm>

#include "game/sub.h"
#include "game/blast_rules.h"
#include "game/tick.h"
#include "render/raster.h"

namespace sarac {

struct MineSim {
  int kind = 0;                 // 0 combat, 1 floating, 2 depth charge
  Vec3 pos, dir;                // dir: horizontal launch direction
  int hspeed = 0, vspeed = 0;   // +0x154, +0x238 (cm/s)
  bool settled = false;         // +0x23C
  int timer = 10000;            // +0x248 (depth charge: 8000 = arming)
  int damage = 30;              // +0x220
  bool fixed = false;           // converted to a terrain object (FUN_0054cc10)
  bool fuse = false;            // +0x190 (FUN_0051f080, from a blast): goes off in the next tick
  bool manual = false;          // +0x14C / terrain +0x130 (upgrade 1 "Manuelle Zuendung")
  bool smart = false;           // upgrade 0 "Smart": the friend tag counts
  bool stealth = false;         // depth charge +0x148 (upgrade 2): not on the sonar (FUN_00522f50)
  int tag = -1;                 // +0x128 & 7, minus 1: friend tag written when laid (the home city then)
};

// lying mines and armed depth charges react to ships (FUN_005494d0 / FUN_00522a90)
inline bool mineArmed(const MineSim& m) { return m.fixed || (m.kind == 2 && m.timer <= 0); }
// damage type (EDX): lying mine 4, moving ones their object number +0x214 (combat 127, floating 0x84, depth charge 0x80)
inline DamageKind mineDamageType(const MineSim& m) {
  if (m.fixed) return DamageKind::LyingMine;
  return m.kind == 0 ? DamageKind::CombatMine : m.kind == 1 ? DamageKind::FloatingMine : DamageKind::DepthCharge;
}
// the reach before the box test (the ship's vtable +0x84 = 2000): a lying mine |d| <= ship radius +0x18 + 2000
// (FUN_005494d0), an armed depth charge |d| < its own radius +0x18 + 2000 (FUN_00522a90)
inline int lyingMineReach(int shipRadius) { return shipRadius + 2000; }
inline int mineReach(const MineSim& m, int shipRadius, int mineRadius) {
  return m.fixed ? lyingMineReach(shipRadius) : mineRadius + 1999;
}
// then the gap to the ship's box (Submarine::mineGap: inside, or |p - E| < 2000; -1 = out of reach) sets it off
inline bool mineTouches(int gap) { return gap >= 0 && gap < 2000; }
// a blast sets off the lying mines closer than 5000 cm (FUN_00549210; the server 400 ms later)
constexpr int kMineChainCm = 5000;
// FUN_00533420 / FUN_005494d0: radius +0x88 (4000) full, +0x8C (8000) a third
inline int mineBlast(int damage, float dist) { return blast_rules::thirdShare(damage, dist, 4000, 8000); }
// friend test (asm 0x54968f..0x549737) for a ship of city c: no tag -> everybody; t = 0 pirates only; 1..4 not the own
// city, else at war or pirates; t >= 5 everybody (the own SARAC's ban / beacon checks are not part of it)
template <class AtWar> bool mineHostile(int tag, int city, AtWar atWar) {
  if (tag < 0 || tag >= 5) return true;
  if (tag == 0) return city > 4;
  if (city == tag) return false;
  return atWar(city, tag) || city > 4;
}
// trigger gap of point p to the box of a ship at pos with the given orientation (Submarine::boxGap); -1 = missed
inline int mineShipGap(const int box[6], const Vec3& pos, float yaw, float pitch, float roll, const Vec3& p) {
  int sd[3], up[3], fw[3];
  subAxesRad(yaw, pitch, roll, sd, up, fw);
  const int d[3] = {int(p.x) - int(pos.x), int(p.y) - int(pos.y), int(p.z) - int(pos.z)};
  auto dot = [&](const int* row) { return (row[0] * d[0] + row[1] * d[1] + row[2] * d[2]) >> 10; };
  const int q[3] = {dot(sd), dot(up), dot(fw)};
  return Submarine::boxGap(box, q);
}

// One 20 ms tick of a mine that is not a terrain object: timer, drift, sinking / floating, ground contact, and after the
// timer the conversion to a terrain mine (combat / floating). ground(x, z) = terrain height. Returns false when nothing
// moved (settled).
template <class Ground> bool mineMoveTick(MineSim& m, Ground ground) {
  if (m.fixed) return false;
  m.timer -= kTickMs;
  if (m.manual && m.kind != 2) m.timer = 10000;  // FUN_005223e0: manual detonation keeps the timer at 10000
  if (!m.settled) {
    if (m.hspeed > 0) m.hspeed = std::max(0, m.hspeed - 10);
    m.pos = m.pos + m.dir * float(perTick(m.hspeed));  // FUN_004b07d0
    const float g = ground(m.pos.x, m.pos.z);
    if (m.kind == 1) {  // FUN_005226e0: floats to ~10 m above the ground
      const int h = int(m.pos.y - g);
      if (h > 980 && h < 1020) m.settled = true;
      else if (h < 1000) m.vspeed = std::min(110, m.vspeed + 5);
      else m.vspeed = std::max(-500, m.vspeed - 5);
    } else if (m.vspeed > -500) {
      m.vspeed -= 5;  // sinks (FUN_005223e0)
    }
    m.pos.y += float(perTick(m.vspeed));
    if (m.pos.y <= g) {  // on the ground (+0x23C = 1)
      m.pos.y = g + 1;
      m.settled = true;
    }
    return true;
  }
  if (m.kind != 2 && m.timer <= 0) m.fixed = true;  // FUN_0054cc10: becomes terrain object 127 / 132
  return false;
}

}  // namespace sarac
