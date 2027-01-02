// Seabed objects taken, for every player (A265; original TERRAIN facet change array: per cell of 4096 cm
// the changes of the cell objects, the original server, saved every 60 s by
// the original server). Here per spawn key the Unix time it was taken; it is back after the restore
// time of its goods (the original server in units of 1024 s, 0 = never). Table TakenObjects (schema v15). Rules:
// config/server/terrain.cfg.
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include "server/db/database.h"

namespace sarac::server {

struct TerrainRules {
  int cellRadius = 0;          // FacetInfoMask: the 61 cells |dx| + |dz| <= 5 around a position
  int requestReach = 0;        // own: |dx| + |dz| between the asked position and the asker's report
  int requestMinMs = 0;        // the original server: at most every 0x9C4 ms (the periodic one)
  int restoreUnitSeconds = 0;  // the original server: _2AI_CurrentTimeSeconds >> 10
  int effectMinMs = 0;         // own: one weapon effect of a kind per this time (default 2000 ms)
  int dockReach = 0;           // own: |dx| + |dz| between the gate and the reporter of a docking flight
  int dockMinMs = 0;           // own: one docking flight report per this time
  int citySaracsMinMs = 0;     // own: one answer to 0x3D per this time
  int launcherReloadMs = 0;    // 0xAE per guided launcher at most once per this time (Launcher_Fire 2000)
  int launcherShotReach = 0;   // own: |dx| + |dy| + |dz| between the torpedo's start and the shooter's report
  int launcherLockReach = 0;   // own: |dx| + |dy| + |dz| between the shooter and the locked SARAC
  bool load(const std::string& dir, std::string* err = nullptr);
};

class TakenObjects {
 public:
  // taken and not back yet (restoreS <= 0: never back); an expired entry is dropped
  bool taken(long long key, int64_t nowS, int64_t restoreS);
  void take(long long key, int64_t nowS);
  // the keys for which keep(key) holds (taken ones of an area; the caller checks the restore times)
  std::vector<long long> keys(const std::function<bool(long long)>& keep) const;
  size_t size() const { return m_.size(); }
  uint64_t changes() const { return changes_; }
  const std::unordered_map<long long, int64_t>& all() const { return m_; }
  void put(long long key, int64_t takenAt) { m_[key] = takenAt; }

 private:
  std::unordered_map<long long, int64_t> m_;
  uint64_t changes_ = 0;
};

bool loadTaken(db::Connection& conn, TakenObjects& taken);
void saveTaken(db::Connection& conn, const TakenObjects& taken);

}  // namespace sarac::server
