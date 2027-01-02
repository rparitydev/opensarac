// A289: the server follows every moving weapon of a station (stepInfo copy, net::WeaponEntry) with the
// client's flight rules (game/weapon_rules.h): a new entry starts near the launching SARAC (or, type 1, from a tower
// the server fired), then speed, way, turn and range per report stay within what the tick model allows (+ tolerances
// from the config). An impossible entry is dropped (and stays dropped: the next report shows it as new).
#pragma once
#include <array>
#include <cstdint>

#include "core/catalog.h"
#include "game/inventory.h"
#include "net/protocol.h"

namespace sarac::server {

struct WeaponTolerance {
  int launchSlackCm = 300;   // WeaponLaunchSlackCm: start beyond SARAC radius + front point
  int launchMs = 400;         // WeaponLaunchMs: the longest flight before the first report
  int posSlackCm = 100;       // WeaponPosSlackCm: per report beyond the longest way
  int speedSlack = 60;       // WeaponSpeedSlack (cm/s)
  int turnSlackMrad = 10;     // WeaponTurnSlackMrad: per report beyond the turn rule (packing, start rows)
  int rangeSlackCm = 500;    // WeaponRangeSlackCm
  int holdSlackMs = 600;      // WeaponHoldSlackMs: a guided one may stay at the SARAC this much longer
};

// the launch values the server allows for an entry (weapons::baseShot of the installed launcher)
struct WeaponLimits { int maxSpeed = 0, range = 0; bool guided = false, harpoon = false, net = false; };

struct WeaponTrack {
  WeaponType type = WeaponType::None;
  std::array<int32_t, 3> pos{};
  float dir[3] = {0, 0, 1};
  int speed = 0;
  int64_t t = 0, firstT = 0;
  double travelled = 0;
  bool held = false;  // the last report lay within the hold time
  WeaponLimits lim;
};

// the launch values of an entry from the inventory of the station (weapons::baseShot of the cartridge type, upgrade 2
// of any installed launcher of it = range / max speed, upgrade 4 = guided); a type 1 started by a tower the server
// fired (TowerFire): the tower's best values (FUN_00515a70: bit 4 -> 9000 / 40000, bit 0x10 guided)
WeaponLimits weaponLimitsOf(const inv::Items& items, const Catalog& cat, WeaponType type, bool tower);
// the unit direction of an entry (packed yaw / pitch)
void entryDir(const net::WeaponEntry& entry, float out[3]);
// a new entry: near the SARAC (sub = its reported place, radius of its class); nullopt-like false = impossible
enum class WeaponVerdict { Ok, Launch, Speed, Way, Turn, Range };
// subSpeed: the SARAC's reported speed (a projectile starts at max(max speed / 2, own speed), the net package at the
// own speed)
WeaponVerdict weaponLaunch(const net::WeaponEntry& entry, const int32_t sub[3], int subRadius, int subSpeed,
                           int64_t timeMs, const WeaponLimits& lim, const WeaponTolerance& tol, bool fromTower,
                           WeaponTrack& out);
// a later report of the same entry at t (the SARAC's place for the hold time and the net, which hangs at the SARAC:
// FUN_00523630 / FUN_00523b00 - within its range of the SARAC, +40 per tick up to 2000 from the own speed)
WeaponVerdict weaponStep(WeaponTrack& tr, const net::WeaponEntry& entry, const int32_t sub[3], int subRadius,
                         int subSpeed, int64_t timeMs, const WeaponTolerance& tol);

}  // namespace sarac::server
