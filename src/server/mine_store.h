// Persistence of the server's mines (own: the original server stores no mines, **assumption** A217).
// Table Mines (schema v2, server/db/schema.cpp). docs/database.md
#pragma once
#include <vector>

#include "server/db/database.h"
#include "server/mines.h"

namespace sarac::server {

std::vector<MineField::Entry> loadMines(db::Connection& conn);
// replaces the stored mines with the given list (one transaction)
void saveMines(db::Connection& conn, const std::vector<MineField::Entry>& mines);

}  // namespace sarac::server
