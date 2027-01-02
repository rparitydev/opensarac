// Server database schema and migrations (portable over db::Connection). Tables follow the original server database
// (Players, Cameras, MoneyTransactions, CommonData; docs/database.md), extended by own tables in later versions.
#pragma once
#include "server/db/database.h"

namespace sarac::db {

// Current schema version of this build.
int schemaVersion();
// Version stored in the database (0 = empty database).
int storedSchemaVersion(Connection& conn);
// Creates or upgrades the schema to schemaVersion in one transaction per step. Throws Error if the database is
// newer than this build.
void migrate(Connection& conn);

}  // namespace sarac::db
