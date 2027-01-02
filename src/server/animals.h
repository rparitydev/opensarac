// Animals on the server (A264; the original server /
// -AnimalKilled / -AnimalSecondaryAttack / -GiveMeAnimalSquareInfo, table FULL_GAME: 12 bytes per animal =
// time, attacking station, killed). The server does not move the animals (every client does, docs/gameplay/08_animals.md); it
// is the referee: one attacker at a time, none within ForgetSeconds after the last attack / kill, the kills for the
// squares' info. Kills survive a restart (table Animals, schema v14). Rules: config/server/animals.cfg.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "server/db/database.h"

namespace sarac::server {

struct AnimalRules {
  int forgetSeconds = 0;        // 0x3E418 ms: an entry is reset this long after its time
  int reach = 0;                // own: |dx| + |dz| between a reporter and the animal's centre (path amplitudes)
  int killAfterShotSeconds = 0; // own: a kill report needs an own shot this long ago
  int secondaryWindowSeconds = 0;  // own: a secondary attack only this long after the attack start (120 s)
  int netHoldSeconds = 0;       // own: a school reported in the net (0x2C) can be caught (0x13) this long
  // own (A283): referee of the collisions - the chase start reported within the attack distance + this,
  // a certain contact = the SARAC's centre this deep in the followed animal's box, the attacked client's collision
  // awaited this long after it; the original's limits of an attack (FUN_00403cd0 case 1: 150000 ms, 20000 cm from
  // the return point)
  int chaseStartSlackCm = 0, contactMarginCm = 0, contactGraceMs = 0, attackMaxMs = 0, attackReturnCm = 0;
  bool load(const std::string& dir, std::string* err = nullptr);
};

struct AnimalRecord {
  static constexpr int64_t kNone = INT64_MIN / 2;
  int64_t time = kNone;  // +0: last attack start / kill (server time)
  uint16_t station = 0;  // +4: the attacked station (0 = none)
  bool killed = false;   // +8
};

class AnimalBoard {
 public:
  void resize(size_t count) { a_.assign(count, {}); }
  size_t size() const { return a_.size(); }
  bool valid(int id) const { return id >= 0 && size_t(id) < a_.size(); }
  const AnimalRecord& at(int id) const { return a_[size_t(id)]; }
  // the original server: older than forgetMs -> reset (OpenSARAC: the station too, A264); busy (an attacker, or the
  // last time younger than forgetMs) -> false (0x22); else time = now, station -> true
  bool request(int id, uint16_t station, int64_t nowMs, int64_t forgetMs);
  bool done(int id, uint16_t station);  // the original server (OpenSARAC: only the attacked station)
  bool kill(int id, int64_t nowMs, int64_t forgetMs);  // the original server; false = dead already
  bool secondary(int id, uint16_t station, int64_t nowMs);  // the original server (not killed, his animal)
  int freeStation(uint16_t station);  // OpenSARAC: the station left / was destroyed -> its attacks end
  // the original server: seconds since the kill of first..first+n-1 (0 = alive; a kill this second -> 1)
  std::vector<uint16_t> ages(int first, int count, int64_t nowMs, int64_t forgetMs);
  bool dead(int id, int64_t nowMs, int64_t forgetMs) const;
  uint64_t changes() const { return changes_; }

 private:
  void expire(AnimalRecord& record, int64_t nowMs, int64_t forgetMs);
  std::vector<AnimalRecord> a_;
  uint64_t changes_ = 0;
};

// table Animals (Id, AgeMs): the kills younger than forgetMs, as their age at the save; loaded relative to nowMs
bool loadAnimals(db::Connection& conn, AnimalBoard& board, int64_t nowMs);
void saveAnimals(db::Connection& conn, const AnimalBoard& board, int64_t nowMs, int64_t forgetMs);

}  // namespace sarac::server
