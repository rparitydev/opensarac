// Persistence of the server's refineries: tables Refineries / RefineryPlaces (schema v5,
// server/db/schema.cpp): the owners of owned refineries, every place of every refinery. docs/database.md
#pragma once
#include <cstdint>
#include <vector>

#include "server/db/database.h"
#include "server/refinery_board.h"

namespace sarac::server {

// the stored state into the board (initialised from the game data); false = nothing stored yet
bool loadRefineries(db::Connection& conn, RefineryBoard& board);
// replaces the stored state of one refinery (one transaction); refinery < 0 = all
void saveRefineries(db::Connection& conn, const RefineryBoard& board, int refinery = -1);

// the original server: one row per calculation and city (CITIES ring); rows older than dropBefore
// (Unix seconds) are removed when new ones are added
struct RefineryBonusRow {
  int64_t time = 0;
  int city = 0;
  int64_t amount = 0;
  bool operator==(const RefineryBonusRow&) const = default;
};
std::vector<RefineryBonusRow> loadRefineryBonus(db::Connection& conn);
void addRefineryBonus(db::Connection& conn, const std::vector<RefineryBonusRow>& rows, int64_t dropBefore);

}  // namespace sarac::server
