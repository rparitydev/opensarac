// Item conservation on the server (A259): rules for the objects a client catches that only exist in its
// own world (salvage / carcasses: goods thrown overboard, objects dropped for lack of room, meat of killed animals).
// config/server/salvage.cfg (own). docs/server.md
#pragma once
#include <string>

namespace sarac::server {

struct SalvageRules {
  int salvageReach = 0;     // cm, |dx| + |dy| + |dz| between the lost object's place and the catching SARAC
  int lostKept = 0;         // lost objects remembered per player (oldest dropped first)
  int lostSeconds = 0;      // how long a lost object can be caught again
  int carcassFirst = 0, carcassLast = -1;  // catalog ids of animal carcasses (meat)
  int carcassPerMinute = 0;                // carcasses granted per minute without a known loss
  // A275: combat games - after the arena respawn (jump report of a destroyed SARAC) the start equipment
  // renewed by FUN_00532b90 -> FUN_004169f0 may be reported for this long
  int combatRenewMs = 0;
  bool load(const std::string& dir, std::string* err = nullptr);
  bool carcass(int id) const { return id >= carcassFirst && id <= carcassLast; }
};

}  // namespace sarac::server
