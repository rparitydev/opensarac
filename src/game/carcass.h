#pragma once
// A carcass or salvage object lying (or falling) in the sea: animal remains, beacons, dropped devices and caught
// objects that found no room. Harvestable like the ground objects.

#include <array>
#include <cstdint>
#include "core/catalog.h"
#include "game/world_objects.h"

namespace sarac {

// carcasses (TrupIndex) left by killed animals (FUN_004810a0 -> FUN_005491d0), harvestable like spawns
struct Carcass { const CatalogItem* item; const SceneModel* model; Vec3 pos; float yaw; long long key;
                 int beaconPoints = -1, beaconHome = 0, beaconBanned = 0;
                 bool full = false; Vec3 side{1, 0, 0}, up{0, 1, 0}, dir{0, 0, 1};  // fallen piece: its frame
                 int variant = 0;
                 int damage = 0;  // device dropped by a flight (FUN_0051da00: +0x28 = flight +0x210 * 10000)
                 // salvage object (FUN_00521e90, tick FUN_005221c0) until it lies on the ground (+0x23C): direction
                 // +0x80 (1024), speed +0x154, drift +0x228.. / +0x234, vertical +0x238
                 bool falling = false; std::array<int, 3> fdir{0, 0, 1024}, ddir{0, 0, 0};
                 int hs = 0, ds = 0, vs = 0;
                 bool unseen = false;   // CARGO_UNVISIBLE_OBJECT (vtable 0x592e98, +0x4 = 0): not drawn while falling
                 uint32_t deposit = 0; };  // copy of the server's deposit with this id (0 = own)

}  // namespace sarac
