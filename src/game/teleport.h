// Teleporter line of the navigation screen (FUN_004d9390) and the height checks of TELEPORT.DLG (FUN_004db770), shared
// by the client and the server's price check (A258). docs/gameplay/15_navigation.md
#pragma once
#include "core/fixmath.h"

namespace sarac {

struct TeleportLine { int course = -1, distance = 0, cost = 0; };  // course -1: none

// p = the SARAC, t = the target (x, z), ground = ground height at the target, h = height above the ground in m,
// world = width / depth (wrap); integer like the original. cost = distance / 10 credits.
inline TeleportLine teleportLine(int px, int py, int pz, int tx, int tz, int ground, int h, int worldW, int worldD) {
  TeleportLine r;
  if (tx - px > worldW / 2) tx -= worldW;
  else if (tx - px < -(worldW / 2)) tx += worldW;
  if (tz - pz > worldD / 2) tz -= worldD;
  else if (tz - pz < -(worldD / 2)) tz += worldD;
  int dx = tx - px, dz = tz - pz;
  if (const int len = fx::length2(dx, dz); len != 0) {
    if (len < 0x32) { dx *= 0x32; dz *= 0x32; }
    const int l2 = fx::length2(dx, dz);
    const int nx = fx::shiftDiv(dx, 10, l2), nz = fx::shiftDiv(dz, 10, l2);
    int a = fx::acos1024(nz);
    if (nx < 0) a = 0x400 - a;
    int deg = a * 0x168 / 1024;  // a >= 0
    if (deg == 0x168) deg = 0;
    r.course = deg;
  }
  r.distance = fx::length3(tx - px, h * 100 + ground - py, tz - pz) / 100;
  r.cost = r.distance / 10;
  return r;
}

// FUN_004db770: 0 ok, 0x17 below 4 m, 0x1d above the maximum ((sea - ground + 0x733C) / 100), 0x29 dangerous depth
// (water depth outside 5000..390000)
inline int teleportHeightCheck(float sea, float ground, int h) {
  if (h < 4) return 0x17;
  if (int(((sea - ground) + 0x733c) / 100) < h) return 0x1d;
  const float d = sea + float(300 - h) * 100.0f - ground;
  if (d > 390000.0f || d < 5000.0f) return 0x29;
  return 0;
}

}  // namespace sarac
