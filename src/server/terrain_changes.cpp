#include "server/terrain_changes.h"

#include <filesystem>
#include <fstream>
#include <sstream>

namespace sarac::server {

bool TerrainRules::load(const std::string& dir, std::string* err) {
  const std::filesystem::path path = std::filesystem::path(dir) / "terrain.cfg";
  std::ifstream in(path);
  if (!in) {
    if (err) *err = "terrain rules missing: " + path.string();
    return false;
  }
  TerrainRules rules;
  std::string line;
  while (std::getline(in, line)) {
    if (const size_t comment = line.find(';'); comment != std::string::npos) line.resize(comment);
    std::istringstream ss(line);
    std::string key;
    int value = 0;
    if (!(ss >> key >> value)) continue;
    if (key == "CellRadius") rules.cellRadius = value;
    else if (key == "RequestReach") rules.requestReach = value;
    else if (key == "RequestMinMs") rules.requestMinMs = value;
    else if (key == "RestoreUnitSeconds") rules.restoreUnitSeconds = value;
    else if (key == "EffectMinMs") rules.effectMinMs = value;
    else if (key == "DockReach") rules.dockReach = value;
    else if (key == "DockMinMs") rules.dockMinMs = value;
    else if (key == "CitySaracsMinMs") rules.citySaracsMinMs = value;
    else if (key == "LauncherReloadMs") rules.launcherReloadMs = value;
    else if (key == "LauncherShotReach") rules.launcherShotReach = value;
    else if (key == "LauncherLockReach") rules.launcherLockReach = value;
  }
  if (rules.cellRadius <= 0 || rules.cellRadius > 32 || rules.requestReach <= 0 || rules.requestMinMs < 0 ||
      rules.restoreUnitSeconds <= 0 || rules.effectMinMs < 0 || rules.dockReach <= 0 || rules.dockMinMs < 0 ||
      rules.citySaracsMinMs <= 0 || rules.launcherReloadMs <= 0 || rules.launcherShotReach <= 0 ||
      rules.launcherLockReach <= 0) {
    if (err) *err = "terrain rules incomplete: " + path.string();
    return false;
  }
  *this = rules;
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
  std::vector<long long> keys;
  for (const auto& [key, takenAt] : m_)
    if (keep(key)) keys.push_back(key);
  return keys;
}

bool loadTaken(db::Connection& conn, TakenObjects& taken) {
  bool any = false;
  auto st = conn.prepare("SELECT SpawnKey, TakenAt FROM TakenObjects");
  while (st->step()) {
    if (st->integer(0) < 0) continue;
    taken.put(st->integer(0), st->integer(1));
    any = true;
  }
  return any;
}

void saveTaken(db::Connection& conn, const TakenObjects& taken) {
  db::Transaction tr(conn);
  conn.exec("DELETE FROM TakenObjects");
  auto ins = conn.prepare("INSERT INTO TakenObjects (SpawnKey, TakenAt) VALUES (?, ?)");
  for (const auto& [key, takenAt] : taken.all()) {
    ins->bind(1, int64_t{key});
    ins->bind(2, takenAt);
    ins->step();
    ins->reset();
  }
  tr.commit();
}

}  // namespace sarac::server
