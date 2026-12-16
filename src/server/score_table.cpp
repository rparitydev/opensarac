#include "server/score_table.h"

#include <filesystem>
#include <fstream>
#include <sstream>

namespace sarac::server {

bool ScoreTable::load(const std::string& dir, std::string* err) {
  std::filesystem::path p = std::filesystem::path(dir) / "scoretbl.cfg";
  std::ifstream in(p);
  if (!in) {
    if (err) *err = "score table missing: " + (std::filesystem::path(dir) / "scoretbl.cfg").string();
    return false;
  }
  std::vector<ScoreRank> ranks;
  std::map<std::string, std::vector<int>> rows;
  std::string line;
  while (std::getline(in, line)) {
    if (const size_t c = line.find(';'); c != std::string::npos) line.resize(c);
    std::istringstream ss(line);
    std::string key;
    if (!(ss >> key)) continue;
    if (key == "Rank") {
      ScoreRank r;
      if (!(ss >> r.name >> r.points)) continue;
      bool ok = true;
      for (int& v : r.values) ok = ok && static_cast<bool>(ss >> v);
      if (!ok) {
        if (err) *err = "score table: incomplete rank " + r.name;
        return false;
      }
      ranks.push_back(std::move(r));
    } else {
      std::vector<int> v;
      int x = 0;
      while (ss >> x) v.push_back(x);
      rows[key] = std::move(v);
    }
  }
  if (ranks.size() != size_t(kRanks)) {
    if (err) *err = "score table: " + std::to_string(ranks.size()) + " ranks instead of 13";
    return false;
  }
  ranks_ = std::move(ranks);
  rows_ = std::move(rows);
  return true;
}

int ScoreTable::rankOf(uint32_t score) const {
  for (int r = int(ranks_.size()) - 1; r >= 0; --r)
    if (ranks_[size_t(r)].points <= score) return r;
  return 0;
}

int ScoreTable::scoreByAction(int event, int index) const {
  auto at = [&](const char* key, size_t i) {
    const auto* r = row(key);
    return r && i < r->size() ? (*r)[i] : 0;
  };
  auto level = [&](int col) {
    if (index < 0 || index > 4) return 0;
    return at(("Level" + std::to_string(index + 1)).c_str(), size_t(col));
  };
  const ScoreRank& rk = rank(index);
  switch (event) {
    case 0: return rk.values[0];
    case 1: return rk.values[1];
    case 2: return rk.values[3];
    case 3: return rk.values[4];
    case 4: return at("BeaconPrize", 0);
    case 5: return at("Maat", 0);
    case 6: return at("Maat", 1);
    case 7: return -at("Maat", 0);
    case 8: return -rk.values[2];
    case 9: return -rk.values[0];
    case 10: return -rk.values[1];
    case 0xB: return level(0);
    case 0xC: return level(1);
    case 0xD: return level(2);
    case 0xE: return -level(3);
    case 0xF: case 0x10: case 0x11: case 0x12: return at("RemoteStructure", size_t(event - 0xF));
    case 0x13: return -at("RemoteStructure", 4);
    case 0x14: return -at("RemoteStructure", 5);
    case 0x15: return -at("Transport", 0);
    case 0x16: return at("Transport", 1);
    case 0x17: return at("Transport", 2);
    case 0x18: return at("RemoteStructure", 6);
    case 0x19: return at("RemoteStructure", 7);
    case 0x1A: return index;
    case 0x1B: return rk.values[7];
    case 0x1C: return rk.values[8];
    case 0x1D: return -rk.values[7];
    case 0x1E: return -rk.values[8];
    default: return 0;
  }
}

const std::vector<int>* ScoreTable::row(const std::string& key) const {
  const auto it = rows_.find(key);
  return it == rows_.end() ? nullptr : &it->second;
}

}  // namespace sarac::server
