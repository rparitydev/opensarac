// Persistence of the cities' economy (the original server into its own file): table
// Cities (schema v3) and CityMissions (v4, server/db/schema.cpp). docs/database.md
#pragma once

#include "server/city_economy.h"
#include "server/db/database.h"

namespace sarac::server {

// restores stocks, consumption, war flags, prices and the last calculation time; false = no (complete) stored state
bool loadEconomy(db::Connection& conn, CityEconomy& economy);
// replaces the stored rows (one transaction)
void saveEconomy(db::Connection& conn, const CityEconomy& economy);

}  // namespace sarac::server
