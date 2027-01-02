// Outposts on the server (12 records): owner city, home city, the two missions and per platform the control box with its damage, income and the
// player who set it. Stored in the database (tables Outposts / OutpostPlatforms, schema v12) so a restarted server
// continues. Rules: config/server/outpost.cfg (the original box damage limit plus own keys, A262).
// docs/server.md
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "game/outposts.h"
#include "server/db/database.h"

namespace sarac::server {

struct OutpostRules {
  int maxBoxDamage = 0;          // MaxBoxDamage (250): the box goes at this damage
  int maxHitDamage = 0;          // the original server: at most 0x82 per hit
  int alarmSeconds = 0;          // 0x8F at most every 110000 ms per outpost
  std::array<int, 12> homes{};   // the original server ctor: home = owner = (i % 4) + 1, all boxes of the home
  int boxReach = 0;              // own: |dx| + |dz| between the launcher and the platform (0x42)
  int boxFlightSeconds = 0;      // own: a launched box has to arrive (0x44) within this time
  int hitAfterShotSeconds = 0;   // own: a hit report (0x46) needs an own shot this long ago
  int hitReach = 0;              // own: |dx| + |dz| between the shooter and the platform
  int hitsPerShot = 0;           // own: hit reports per shot
  int tradeReach = 0;            // own: a trade at an outpost (0x20 bits 4..7) within this of its area
  bool load(const std::string& dir, std::string* err = nullptr);
};

// the original server + 0x38 i: +0 box city, +1 damage, +4 income, +8 player index, station, player city,
// rank, name
struct OutpostSlot {
  int box = 0, damage = 0;
  int64_t income = 0;
  uint32_t player = 0;
  uint16_t station = 0;  // not stored (the original server clears it)
  int playerCity = 0, rank = 0;
  std::string name;
  bool operator==(const OutpostSlot&) const = default;
};

// the original server: owner, home, recapture mission (city), conquest mission (city), last alarm
struct OutpostState {
  int owner = 0, home = 0, recapture = 0, conquest = 0;
  int64_t alarmMs = -1000000000;  // not stored
  std::vector<OutpostSlot> slots;
  bool operator==(const OutpostState& other) const {
    return owner == other.owner && home == other.home && recapture == other.recapture && conquest == other.conquest &&
           slots == other.slots;
  }
};

class OutpostBoard {
 public:
  // the start state (the original server ctor): owner = home, every platform with the home's box
  void init(const std::vector<Outpost>& layout, const OutpostRules& rules);
  int count() const { return int(states_.size()); }
  const OutpostState& state(int outpost) const { return states_[size_t(outpost)]; }
  OutpostState& state(int outpost) { return states_[size_t(outpost)]; }
  const Outpost& layout(int outpost) const { return layout_[size_t(outpost)]; }
  // the original server: the slot taken; owner = the city when all boxes are its (never cleared here)
  void addBox(int outpost, int slotIndex, int city, int damage, uint32_t player, uint16_t station, int playerCity,
              int rank, const std::string& name);
  // the original server: below the maximum the damage grows (false), else the box is gone (true; the
  // slot cleared, owner 0; *lost = the slot before)
  bool addDamage(int outpost, int slotIndex, int damage, int maxDamage, OutpostSlot* lost = nullptr);
  std::vector<int> boxes(int outpost) const;
  // the original server: the station on his slots
  void playerEnter(uint32_t player, uint16_t station);
  void playerExit(uint16_t station);
  int64_t takeIncome(uint32_t player);  // the original server: his income of all slots, set to 0
  uint64_t changes() const { return changes_; }
  void changed() { ++changes_; }
  void restore(std::vector<OutpostState> states);

 private:
  std::vector<Outpost> layout_;
  std::vector<OutpostState> states_;
  uint64_t changes_ = 0;
};

// tables Outposts (OutpostIndex, Owner, Home, Recapture, Conquest) and OutpostPlatforms (OutpostIndex, Platform, Box,
// Damage, Income, PlayerIndex, PlayerCity, Rank, Name); false = nothing stored yet
bool loadOutposts(db::Connection& conn, OutpostBoard& board);
void saveOutposts(db::Connection& conn, const OutpostBoard& board, int only = -1);

}  // namespace sarac::server
