#include "server/terrain_changes.h"

#include <filesystem>
#include <fstream>
#include <sstream>

namespace sarac::server {

bool TerrainRules::load(const std::string& dir, std::string* err) {
  const std::filesystem::path p = std::filesystem::path(dir) / "terrain.cfg";
  std::ifstream in(p);
  if (!in) {
    if (err) *err = "terrain rules missing: " + p.string();
    return false;
  }
  TerrainRules r;
  std::string line;
  while (std::getline(in, line)) {
    if (const size_t c = line.find(';'); c != std::string::npos) line.resize(c);
    std::istringstream ss(line);
    std::string key;
    int v = 0;
    if (!(ss >> key >> v)) continue;
    if (key == "CellRadius") r.cellRadius = v;
    else if (key == "RequestReach") r.requestReach = v;
    else if (key == "RequestMinMs") r.requestMinMs = v;
    else if (key == "RestoreUnitSeconds") r.restoreUnitSeconds = v;
    else if (key == "EffectMinMs") r.effectMinMs = v;
    else if (key == "DockReach") r.dockReach = v;
    else if (key == "DockMinMs") r.dockMinMs = v;
    else if (key == "CitySaracsMinMs") r.citySaracsMinMs = v;
    else if (key == "LauncherReloadMs") r.launcherReloadMs = v;
    else if (key == "LauncherShotReach") r.launcherShotReach = v;
    else if (key == "LauncherLockReach") r.launcherLockReach = v;
  }
  if (r.cellRadius <= 0 || r.cellRadius > 32 || r.requestReach <= 0 || r.requestMinMs < 0 || r.restoreUnitSeconds <= 0 ||
      r.effectMinMs < 0 || r.dockReach <= 0 || r.dockMinMs < 0 || r.citySaracsMinMs <= 0 ||
      r.launcherReloadMs <= 0 || r.launcherShotReach <= 0 || r.launcherLockReach <= 0) {
    if (err) *err = "terrain rules incomplete: " + p.string();
    return false;
  }
  *this = r;
  return true;
}

bool TakenObjects::taken(long long key, int64_t nowS, int64_t restoreS) {
  auto it = m_.find(key);
  if (it == m_.end()) return false;
  if (restoreS > 0 && nowS - it->second > restoreS) {  // the original server: grown again
    m_.erase(it);
    ++changes_;
    return false;
  }
  return true;
}

void TakenObjects::take(long long key, int64_t nowS) {
  m_[key] = nowS;
  ++changes_;
}

std::vector<long long> TakenObjects::keys(const std::function<bool(long long)>& keep) const {
  std::vector<long long> v;
  for (const auto& [k, s] : m_)
    if (keep(k)) v.push_back(k);
  return v;
}

bool loadTaken(db::Connection& c, TakenObjects& t) {
  bool any = false;
  auto st = c.prepare("SELECT SpawnKey, TakenAt FROM TakenObjects");
  while (st->step()) {
    if (st->integer(0) < 0) continue;
    t.put(st->integer(0), st->integer(1));
    any = true;
  }
  return any;
}

void saveTaken(db::Connection& c, const TakenObjects& t) {
  db::Transaction tr(c);
  c.exec("DELETE FROM TakenObjects");
  auto ins = c.prepare("INSERT INTO TakenObjects (SpawnKey, TakenAt) VALUES (?, ?)");
  for (const auto& [k, s] : t.all()) {
    ins->bind(1, int64_t{k});
    ins->bind(2, s);
    ins->step();
    ins->reset();
  }
  tr.commit();
}

}  // namespace sarac::server
