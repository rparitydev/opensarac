// Outposts ("Außenposten", the original server, Remote.cpp; docs/gameplay/14_outposts.md). CITY\REMOTE.TX$ (loader FUN_0051cd20,
// one block FUN_0051c2a0, max. 12 = DAT_00643964): "Remote" <kind> (SupplyShop 1 / Repair 2 / Upgrade 3),
// X / Z grid (x = (X - 512) * 4096, z = (512 - Z) * 4096 cm), DX / DZ (<< 12), Object <ob> a b (dx,dz) Docking
// (x,y,z).. (FUN_0051aec0), Platform <empty ob> <with box ob> a b (dx,dz) (FUN_0051baa0, max. 8), EnergyGun <ob> a b
// (dx,dz) (FUN_0051beb0, belongs to the previous platform, max. 8). Parts stand at (x + a * 100, z + b * 100)
// (FUN_0051c810 / FUN_0051b0b0), rotated by (dx, dz) like the city objects.
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "game/blast_rules.h"

namespace sarac {
class Vfs;

struct OutpostPart {
  std::string model, modelBox;  // platforms: slot.ob / slot&box.ob (+0x30 != 0: control box present)
  int x = 0, z = 0;             // world position (cm)
  int dirX = 0, dirZ = 1024;
  int platform = -1;            // energy guns: index of their control box platform
  int box = 0;                  // platform +0x30: SEL_CITY id 1..4 of the control box (0 = none)
  int boxDamage = 0;            // platform +0x44 (box destroyed on the hit after reaching 250, DAT_005da974)
  double lastShotMs = -1e12;    // energy gun +0x40 (2000 ms between shots)
  // A272: the lasers at foreign SARACs (proxies with the city's gun flag, round robin as +0x44) on an own
  // clock, only to be seen - the own SARAC keeps lastShotMs
  double remoteShotMs = -1e12;
  int remoteLast = 0;           // station of the last proxy target (0 = none)
  // online (FUN_0051be60 from 0x41 / 0x44 / 0x7B): the player who set the box - city +0x48, rank +0x4C, name +0x50
  int ownerCity = 0, ownerRank = 0;
  std::string ownerName;
};

struct Outpost {
  enum Kind { SupplyShop = 1, Repair = 2, Upgrade = 3 };
  int kind = SupplyShop;        // +4
  int x = 0, z = 0;             // +0x10 / +0x14 (cm, corner of the area)
  int sizeX = 0, sizeZ = 0;     // +0x18 / +0x1C (DX / DZ << 12)
  OutpostPart building;         // +0x20 (FUN_0051aec0)
  std::vector<std::array<int, 3>> docking;  // local docking points of the building (cm)
  std::vector<OutpostPart> platforms, guns; // +0x24.. / +0x44..
  bool gunsActive = false;      // +0x6C: player closer than 90000 cm (off again beyond 90000, FUN_0051ca00)
  // online: +0x0C home city of the outpost (0x41 byte 5), +0x64 recapture mission of the home city, +0x68
  // conquest mission of another city (0x73 / 0x75), +0x70 time of the last attack alarm (0x8F)
  int home = 0, recapture = 0, conquest = 0;
  int64_t attackedMs = 0;
};

bool loadOutposts(const Vfs& vfs, std::vector<Outpost>& out);
// FUN_0051cbb0: owner (+8) = the city whose control boxes stand on ALL platforms, else 0
int outpostOwner(const Outpost& o);
// CITY_n_CONTROL_BOX fired with the beam on platform `place` (FUN_00511f30): 0 placed (FUN_005120e0 / FUN_0051d8c0
// -> FUN_0051bc50), 236 none selected (236/217), 237 occupied (237/219), 140 moving (140/238).
// (Blocked 599/600 not modelled.)
int placeControlBox(Outpost& o, int place, int city, bool stopped);
// FUN_0051bce0 (direct hit) / FUN_0051bd60 (explosion): box damage; returns true if the box was destroyed
// (FUN_0051cbf0 -> FUN_0051be40: box removed, owner 0)
constexpr int kControlBoxMaxDamage = 250;  // DAT_005da974
bool damageControlBox(Outpost& o, int place, int damage);

// FUN_0051b830 after reach and facing: 0 docks, 1 out of order (no owner: texts 224 / 213), 2 refused - a city owns it
// (owner 1..4), the SARAC is not in the capsule, carries no beacon of it and is banned from it (texts 111 / 115 / 110
// with the city). Masks: bit c - 1 = city c.
inline int outpostRefusal(int owner, bool inCapsule, int beaconMask, int bannedMask) {
  if (owner == 0) return 1;
  if (owner <= 4 && !inCapsule && !((beaconMask >> (owner - 1)) & 1) && ((bannedMask >> (owner - 1)) & 1)) return 2;
  return 0;
}
// FUN_0051cca0: the text of the kind (47 SupplyShop, 282 Repair, 283 Upgrade)
inline int outpostKindText(int kind) { return kind == Outpost::SupplyShop ? 47 : kind == Outpost::Repair ? 282 : 283; }

// ---- outpost guns (A272), shared by client and server ----
// FUN_0051d0d0 (Outpost_InAnyZone, per outpost): x and z strictly within kOutpostGunZone around the area
// +0x10..+0x1C: o.x - 75000 < x < o.x + 75000 + sizeX, the same in z (immediates in the code)
constexpr int kOutpostGunZone = 75000;
bool inOutpostGunZone(const Outpost& o, double x, double z);
// FUN_004c39f0 (Player_OutpostGunFlags) per city c = 1..4: at war with the player's city (FUN_004c3760) or banned
// from it (FUN_004bfcb0, +0x3CF bit c - 1) and no beacon of c carried (FUN_004bfc60) -> flag +0x178 + 4 c. Masks and
// the result: bit c - 1 = city c.
inline int outpostGunCities(int warMask, int bannedMask, int beaconMask) {
  return (warMask | bannedMask) & ~beaconMask & 0xF;
}

// ---- multiplayer rules, shared by client and server ----
// the original server: per city c = 1..4 with n_c of the boxes: n_c = 8 ends the running
// recapture mission (+0x0E); n_c > 0: n_c = 8 or < 5 ends the conquest mission (+0x0F); 0 < n_c < 8 makes the home
// city (+0x0D) give a recapture mission when none runs; n_c > 4 and c != home makes c give a conquest mission when none
// runs. Every change is an event (city, start = 0x73 / end = 0x75) in this order.
struct OutpostMissionEvent { int city = 0; bool start = false; bool operator==(const OutpostMissionEvent&) const = default; };
std::vector<OutpostMissionEvent> checkOutpostMissions(const std::vector<int>& boxes, int home, int& recapture,
                                                      int& conquest);
// FUN_004a5ea0 (own box set, its city = the player's city): 0x12 at the home city / 0x19 with its recapture mission,
// 0x10 elsewhere / 0x18 with a conquest mission running; -1 = no points (box of another city)
int outpostPlacePoints(int playerCity, int boxCity, int home, bool recapture, bool conquest);
// FUN_004c3e40 (0x70 byte 5 = 0xFF at the destroyer): own city's box -> 0x14 at its home, else 0x13, both expel
// (FUN_004bfd10); without a city or not at the home -> 0x0F; a foreign box at the own home -> 0x11
int outpostDestroyPoints(int playerCity, int boxCity, int home, bool* expel);
// FUN_0051bd60: a lying mine's blast at a box within 2500 cm - full below 1500, else a third (integer division)
inline int outpostBoxBlast(int damage, float dist) { return blast_rules::thirdShare(damage, dist, 1500, 2500); }

}  // namespace sarac
