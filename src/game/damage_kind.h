// The kind of a damage: the second argument of the game's damage function (Player_TakeDamage FUN_004bf7b0, vtable
// +0x48 of every moving object). It picks the sound, the energy drain, whether the cargo shares the damage and the exit
// code when it destroys the SARAC; the hits between players and from the server carry it on the wire (HitEntry), with
// the same numbers. A torpedo hits with its weapon type; a moving mine with its object number.
// docs/gameplay/04_damage_devices.md
#pragma once
#include <cstdint>

#include "game/weapon_type.h"

namespace sarac {

enum class DamageKind : uint8_t {
  Silent = 0,           // no sound: the empty energy storages (0x4bb303), the pressure (FUN_004bf650), the cheat hits
  LightTorpedo = 1,     // the player's light torpedo (+0x20C)
  HeavyTorpedo = 2,     // the heavy torpedo, also the police boat's (FUN_00470040)
  Harpoon = 3,          // the guided harpoon (FUN_00524860)
  LyingMine = 4,        // a mine on the ground (TerrainMines_CheckContact)
  SonicBlast = 5,       // the blast wave emitter (smoke 1000 ms)
  Collision = 10,       // objects, the ground, ramming another SARAC
  Oxygen = 0x0B,        // suffocation (Player_Tick 0x4b681d)
  Animal = 0x0C,        // an attacking animal
  City = 0x0D,          // the exit code counts it as downed by a city (Net_SendDestroyed); no caller found
  NetPackage = 0x0E,    // the net launcher's package: the cargo shares nothing
  Net = 0x0F,           // the opened net: the cargo shares nothing
  EnergyDrain = 0x10,   // a projectile of FUN_005233f0: drains 5 energy (FUN_004168b0(5))
  Tower = 0x11,         // a torpedo with an owner object (+0x21C): the refinery towers
  ShockTorpedo = 0x13,  // drains the damage as energy (FUN_004168b0(amount))
  CombatMine = 0x7F,    // moving mines: their object number +0x214 (FUN_005223e0)
  DepthCharge = 0x80,   // FUN_00522a90
  FloatingMine = 0x84,  // FUN_005226e0
};

// the byte on the wire and in the counters
constexpr uint8_t toByte(DamageKind kind) { return static_cast<uint8_t>(kind); }
// a torpedo, harpoon or net hits with its weapon type as the damage kind (the same number, +0x20C)
constexpr DamageKind damageKindOf(WeaponType type) { return static_cast<DamageKind>(toByte(type)); }
// the net hits nothing on board: no cargo share, no police or animal reaction
constexpr bool isNetDamage(DamageKind kind) { return kind == DamageKind::NetPackage || kind == DamageKind::Net; }

}  // namespace sarac
