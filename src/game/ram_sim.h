// Collisions between two SARACs, shared by the client (World) and the multiplayer server: the impact
// damage, the relative speed, the face of the rammed submarine, its box with the docking nose and the position of a
// submarine docked nose to nose. Original: FUN_004b66a0 0x4b74ec..0x4b7a46 (collision branch of the player tick),
// FUN_004bf6b0, proxy vtable 0x595244 +0x1C NetSub_BoxTest FUN_00526e60 and +0x44 NetSub_HitFace FUN_005288e0,
// Player_DockToPlayer FUN_004c0330 (docking to another player). docs/protocol.md
#pragma once
#include <array>
#include <cstdint>

#include "core/fixmath.h"
#include "game/sub.h"

namespace sarac {

// FUN_004bf6b0: (impact - 750) / 200 in mode 1, else / 50; nothing below 750
inline int impactDamage(int impact, int mode) {
  const int a = impact - 0x2ee;
  if (a < 0) return 0;
  return mode == 1 ? a / 200 : a / 0x32;
}

// Net_PlayerObjectUpdate FUN_004a2580: a foreign SARAC's speed +0x154 = |reported velocity| (FUN_00575e72)
inline int netSpeed(const int vel[3]) { return fx::length3(vel[0], vel[1], vel[2]); }

// FUN_004b66a0 0x4b7561..0x4b764b (the hit object is a mover, FUN_00533290): |speedA * fwdA - speedB * fwdB| >> 10
// with the rows +0x80 (1024 long) and the speeds +0x154
inline int ramImpact(int speedA, const int fwdA[3], int speedB, const int fwdB[3]) {
  const int d[3] = {speedA * fwdA[0] - speedB * fwdB[0], speedA * fwdA[1] - speedB * fwdB[1],
                    speedA * fwdA[2] - speedB * fwdB[2]};
  return fx::length3(d[0], d[1], d[2]) >> 10;
}

// a foreign SARAC as a collision object: its model box (maxX minX maxY minY maxZ minZ), radius +0x18, rows +0x98 /
// +0x8C / +0x80, docking device out (+0x274, status bit +0x28C) and DockingCoord.z of its class (+0xE0)
struct RamBody {
  int pos[3]{};
  int side[3] = {1024, 0, 0}, up[3] = {0, 1024, 0}, fwd[3] = {0, 0, 1024};
  std::array<int, 6> box{};
  int radius = 0;
  bool dockOut = false;
  int dockZ = 0;
  // point -> object space (rows . (p - pos)) >> 10
  void local(const int p[3], int out[3]) const {
    const int d[3] = {p[0] - pos[0], p[1] - pos[1], p[2] - pos[2]};
    out[0] = (side[0] * d[0] + side[1] * d[1] + side[2] * d[2]) >> 10;
    out[1] = (up[0] * d[0] + up[1] * d[1] + up[2] * d[2]) >> 10;
    out[2] = (fwd[0] * d[0] + fwd[1] * d[1] + fwd[2] * d[2]) >> 10;
  }
};

inline bool insideBox6(const int b[6], const int l[3]) {  // FUN_004b1550
  return l[0] <= b[0] && b[1] <= l[0] && l[1] <= b[2] && b[3] <= l[1] && l[2] <= b[4] && b[5] <= l[2];
}

// NetSub_BoxTest FUN_00526e60 without the box list +0xD0 (the caller adds it): the model box, with the docking device
// out reaching to DockingCoord.z; a model with a box list gets the nose box (half width and height, maxZ .. DockingCoord.z)
inline bool ramBoxTest(const RamBody& b, const int l[3], bool hasBoxList, bool inBoxList) {
  std::array<int, 6> box = b.box;
  if (b.dockOut) box[4] = b.dockZ;
  if (!insideBox6(box.data(), l)) return false;
  if (!hasBoxList || inBoxList) return true;
  if (!b.dockOut) return false;
  const int nose[6] = {b.box[0] / 2, b.box[1] / 2, b.box[2] / 2, b.box[3] / 2, b.dockZ, b.box[4]};
  return insideBox6(nose, l);
}

// NetSub_HitFace FUN_005288e0 (proxy vtable +0x44, argument the own player): p = player - (fwd * 2 * radius >> 10)
// into object space, the segment centre -> p through the box (maxZ = DockingCoord.z with the device out); the exit
// point on maxZ 1 (front), minZ 2, maxY 3, minY 4, minX 5, maxX 6, else 0
inline int ramFace(const RamBody& b, const int playerPos[3], const int playerFwd[3]) {
  int p[3];
  for (int k = 0; k < 3; ++k) p[k] = playerPos[k] - ((playerFwd[k] * 2 * b.radius) >> 10);
  int l[3];
  b.local(p, l);
  std::array<int, 6> box = b.box;
  if (b.dockOut) box[4] = b.dockZ;
  const int o[3] = {0, 0, 0};
  int e[3];
  if (!Submarine::clipSegment(box.data(), o, l, e)) return 0;
  if (e[2] == box[4]) return 1;
  if (e[2] == box[5]) return 2;
  if (e[1] == box[2]) return 3;
  if (e[1] == box[3]) return 4;
  if (e[0] == box[1]) return 5;
  if (e[0] == box[0]) return 6;
  return 0;
}

// Player_DockToPlayer FUN_004c0330: the other one turns round and lies nose to nose. Its centre = own position + (up *
// (own dc.y - its dc.y) + side * (its dc.x + own dc.x) + fwd * (its dc.z + own dc.z)) >> 10, forward = -own forward,
// up = own up (message 0x1C, FUN_004ac420)
struct DockPose { int pos[3]{}, fwd[3]{}, up[3]{}; };
inline DockPose dockPose(const int pos[3], const int side[3], const int up[3], const int fwd[3],
                         const std::array<int, 3>& ownDc, const std::array<int, 3>& otherDc) {
  DockPose r;
  const int dy = ownDc[1] - otherDc[1], dx = otherDc[0] + ownDc[0], dz = otherDc[2] + ownDc[2];
  for (int k = 0; k < 3; ++k) {
    r.pos[k] = pos[k] + ((up[k] * dy + side[k] * dx + fwd[k] * dz) >> 10);
    r.fwd[k] = -fwd[k];
    r.up[k] = up[k];
  }
  return r;
}

}  // namespace sarac
