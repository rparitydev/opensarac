// Score table of the multiplayer server (config/server/scoretbl.cfg): 13 ranks (the points from which the rank holds
// and the values below) and further prize lines. The server computes ranks and the salary with it, not with the client's RANKS.GX$ (A204).
#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace sarac::server {

struct ScoreRank {
  std::string name;
  uint32_t points = 0;  //
  // kill hostile (war), kill neutral (peace), kill ally, return ally (war), return ally (peace), salary per
  // hour, remote structure bonus %, towing ally (peace), towing ally (war)
  std::array<int, 9> values{};
  int salary() const { return values[5]; }
};

class ScoreTable {
 public:
  static constexpr int kRanks = 13;
  // reads scoretbl.cfg from `dir`; false + message without 13 complete rank lines
  bool load(const std::string& dir, std::string* err = nullptr);
  bool loaded() const { return ranks_.size() == size_t(kRanks); }
  // the original server: the highest rank whose points are <= score, else 0
  int rankOf(uint32_t score) const;
  const ScoreRank& rank(int rankIndex) const {
    return ranks_[size_t(rankIndex < 0 ? 0 : rankIndex >= kRanks ? kRanks - 1 : rankIndex)];
  }
  // further lines (Level1..5, Maat, BeaconPrize, Transport, RemoteStructure, MissionMaterial): key -> values
  const std::vector<int>* row(const std::string& key) const;
  // the original server: points of event 0..0x1E with index (rank of the other / level - 1 /
  // amount); 0 for others. 0/1 kill hostile/neutral, 2/3 return ally war/peace, 4 beacon, 5/6 Maat, 7 -Maat[0],
  // 8 -kill ally, 9/10 -kill hostile/neutral, 0xB..0xD Level[i][0..2], 0xE -Level[i][3], 0xF..0x12 Remote[0..3],
  // 0x13/0x14 -Remote[4]/[5], 0x15 -Transport[0], 0x16/0x17 Transport[1]/[2], 0x18/0x19 Remote[6]/[7], 0x1A index,
  // 0x1B/0x1C towing peace/war, 0x1D/0x1E their negatives
  int scoreByAction(int event, int index) const;

 private:
  std::vector<ScoreRank> ranks_;
  std::map<std::string, std::vector<int>> rows_;
};

}  // namespace sarac::server
