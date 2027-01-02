// Police boats on the server (original MAAT_RECORD at CITY, 4 cities x 8 boats of 0x20 bytes;
// the original server /
// -MaatDamage / -MaatMineDamage / -the original server). The server does not steer the boats (the
// clients do, docs/gameplay/12_police.md); it keeps their last state, the observers and the damage, decides the destruction and
// stores the damage (table PoliceBoats, schema v13). Rules: config/server/police.cfg (A263). docs/server.md
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "server/db/database.h"

namespace sarac::server {

struct PoliceRules {
  int maxDamage = 0;          // MaxMaatDamage (500): the boat goes at this damage
  int maxHitDamage = 0;       // the original server: at most 0x82 per hit
  int maxMineDamage = 0;      // the original server: GetHitPoints <= 0x2D
  int immuneMs = 0;           // the original server: no damage counts within 15000 ms after a destruction
  int hitAfterShotSeconds = 0;  // own: a hit report needs an own shot this long ago
  int hitsPerShot = 0;        // own: hit reports per shot
  int reach = 0;              // own: |dx| + |dz| between a boat (report / position) and its city's area
  int blastSeconds = 0;       // own: a mine report within this time after the server's blast
  int blastReach = 0;         // own: |dx| + |dz| between the reporter and the blast
  bool load(const std::string& dir, std::string* err = nullptr);
};

struct PoliceRecord {
  uint16_t target = 0;  // station attacked
  int32_t pos[3]{};     //
  int16_t dir[3]{0, 0, 1024};  // (packed in the original)
  int64_t time = 0;     // network time of the last change
  int state = 0;        //
  int damage = 0;       //
  int64_t destroyedMs = -1000000000;  // at a destruction (immunity)
  std::vector<uint32_t> mines;        // the original server: blasts already counted
};

class PoliceBoard {
 public:
  PoliceRecord& at(int city, int boat) { return boats_[size_t(city - 1)][size_t(boat)]; }  // city 1..4, boat 0..7
  const PoliceRecord& at(int city, int boat) const { return boats_[size_t(city - 1)][size_t(boat)]; }
  // the original server: adds the damage unless immune; true = destroyed (state 4, time, target 0,
  // damage 0)
  bool addDamage(int city, int boat, int damage, int maxDamage, int immuneMs, int64_t nowMs);
  // the original server: the boats attacking the station return (state 3, target 0, time); count of boats
  int freeTarget(uint16_t station, int64_t nowMs);
  uint64_t changes() const { return changes_; }
  void changed() { ++changes_; }

 private:
  std::array<std::array<PoliceRecord, 8>, 4> boats_{};
  uint64_t changes_ = 0;
};

// A289: the escort path (stepInfo 0x40 of the attacked station) within the attack movement of the client
// (game/police.h kPoliceChaseFast along the heading, kPoliceClimb towards the target's height, plus the box lift over
// the ground): from the last place `from` dtMs ago the reported place `to` is moved back onto the bound (x / z by the
// horizontal way, y by the vertical one); true = it was corrected
struct EscortTolerance { int percent = 10, slackCm = 300, liftCm = 200; };
bool escortBound(const int32_t from[3], int64_t dtMs, int32_t to[3], const EscortTolerance& tol);

// table PoliceBoats (City, Boat, Damage): only the damage survives a restart (the times are the old server's)
bool loadPolice(db::Connection& conn, PoliceBoard& board);
void savePolice(db::Connection& conn, const PoliceBoard& board);

}  // namespace sarac::server
