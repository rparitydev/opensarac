#include "server/db/schema.h"

#include <functional>
#include <string>
#include <vector>

namespace sarac::db {
namespace {

// Version 1: the four tables of the original server database (column names kept for traceability). Differences:
//  - times (LastExitTime, SalaryTime, lTime) as BigInt Unix seconds instead of FLOAT (**own change**, A205);
//  - cargo columns unbounded text (the original VARCHAR(202) held its own packed cargo format);
//  - the lookup tables scities/sranks/syesno and their foreign keys are not created (values are constants in code);
//  - own SchemaVersion table (the original CommonData.DBVersion numbered the original's formats).
void v1(Connection& conn) {
  const auto integer = conn.typeName(ColumnType::Integer), bigInt = conn.typeName(ColumnType::BigInt),
             text32 = conn.typeName(ColumnType::Text, 32), text30 = conn.typeName(ColumnType::Text, 30),
             text = conn.typeName(ColumnType::Text);
  auto nn = [](const std::string& name, const std::string& type) { return name + " " + type + " NOT NULL"; };
  std::string players =
      "CREATE TABLE Players (" + nn("UniqueIndex", integer) + "," + nn("Name", text32) + "," + nn("RealName", text32);
  for (const char* col : {"GameMode", "GameArena", "InGame", "City", "Rank", "Score", "Account", "Kills", "Downed",
                          "Crashes"})
    players += "," + nn(col, integer);
  players += "," + nn("LastExitTime", bigInt);
  for (const char* col : {"OrgX", "OrgY", "OrgZ", "VDir", "VRight", "LightMask", "CurrentCity", "LastCity", "CityFlags",
                          "ChatChannels1", "ChatChannels2", "ChatChannels3", "ChatChannels4", "CurrentChatChannel",
                          "ScramblerStatus"})
    players += "," + nn(col, integer);
  players += "," + nn("SalaryTime", bigInt);
  for (const char* col : {"BeaconFlags", "RefineryCount", "CargoSpaceType", "UpgradeLicense", "SaracType"})
    players += "," + nn(col, integer);
  for (const char* col : {"CargoSpace1", "CargoSpace2", "CargoSpace3", "CargoSpace4"}) players += "," + nn(col, text);
  players += ", PRIMARY KEY (UniqueIndex))";
  conn.exec(players);
  conn.exec("CREATE INDEX PlayersNameIndex ON Players(Name)");
  conn.exec("CREATE TABLE Cameras (" + nn("UniqueIndex", integer) + "," + nn("VOrgX", integer) + "," +
            nn("VOrgY", integer) + "," + nn("VOrgZ", integer) + "," + nn("VDir", integer) + "," +
            nn("VRight", integer) + "," + nn("lTime", bigInt) + "," + nn("Title", text30) +
            ", PRIMARY KEY (UniqueIndex, Title), FOREIGN KEY (UniqueIndex) REFERENCES Players(UniqueIndex))");
  conn.exec("CREATE TABLE MoneyTransactions (" + nn("UniqueIndex", integer) + "," + nn("Type", integer) + "," +
            nn("Account", integer) + "," + nn("lTime", bigInt) + "," + nn("Name", text32) +
            ", FOREIGN KEY (UniqueIndex) REFERENCES Players(UniqueIndex))");
  conn.exec("CREATE INDEX MoneyTransactionsIndex ON MoneyTransactions(UniqueIndex)");
  conn.exec("CREATE TABLE CommonData (" + nn("MaxPlayerIndex", integer) + ")");
  conn.run("INSERT INTO CommonData (MaxPlayerIndex) VALUES (?)", {int64_t{0}});
}

// Version 2 (own, **assumption** A217): the server's mines survive a restart. One row per mine with the
// complete simulation state; the owner is the player's UniqueIndex (stations change with every login). Positions in cm
// as Real; no foreign key (mines of a removed player stay until they go off).
void v2(Connection& conn) {
  const auto integer = conn.typeName(ColumnType::Integer), bigInt = conn.typeName(ColumnType::BigInt),
             real = conn.typeName(ColumnType::Real);
  auto nn = [](const std::string& name, const std::string& type) { return name + " " + type + " NOT NULL"; };
  std::string sql =
      "CREATE TABLE Mines (" + nn("Id", bigInt) + "," + nn("OwnerIndex", integer) + "," + nn("OwnerCity", integer);
  for (const char* col : {"PosX", "PosY", "PosZ", "DirX", "DirY", "DirZ"}) sql += "," + nn(col, real);
  for (const char* col : {"Kind", "HSpeed", "VSpeed", "Settled", "Timer", "Damage", "Fixed", "Manual", "Smart", "Stealth",
                          "Tag"})
    sql += "," + nn(col, integer);
  sql += ", PRIMARY KEY (Id))";
  conn.exec(sql);
}

// Version 3: the cities' economy: one row per city (SEL_CITY 1..6) with the stocks, the consumption factor, the war flags (bit i = + i), the
// current prices and the time of the last price calculation (Unix seconds).
void v3(Connection& conn) {
  const auto integer = conn.typeName(ColumnType::Integer), bigInt = conn.typeName(ColumnType::BigInt),
             text32 = conn.typeName(ColumnType::Text, 32);
  auto nn = [](const std::string& name, const std::string& type) { return name + " " + type + " NOT NULL"; };
  std::string sql = "CREATE TABLE Cities (" + nn("CityIndex", integer) + "," + nn("Name", text32);
  for (const char* col : {"Stock1", "Stock2", "Stock3", "Stock4"}) sql += "," + nn(col, bigInt);
  for (const char* col : {"Usage", "WarFlags", "Buy1", "Buy2", "Buy3", "Buy4", "Sell1", "Sell2", "Sell3", "Sell4"})
    sql += "," + nn(col, integer);
  sql += "," + nn("LastCalc", bigInt) + ", PRIMARY KEY (CityIndex))";
  conn.exec(sql);
}

// Version 4: the city missions (CITY + k * 0x1C: goods, amount still wanted, price per 100 units),
// one row per running mission (CityIndex 1..4, Slot = component 0..3).
void v4(Connection& conn) {
  const auto integer = conn.typeName(ColumnType::Integer), bigInt = conn.typeName(ColumnType::BigInt);
  auto nn = [](const std::string& name, const std::string& type) { return name + " " + type + " NOT NULL"; };
  conn.exec("CREATE TABLE CityMissions (" + nn("CityIndex", integer) + "," + nn("Slot", integer) + "," +
            nn("Ware", integer) + "," + nn("Rest", bigInt) + "," + nn("Price", bigInt) +
            ", PRIMARY KEY (CityIndex, Slot))");
}

// Version 5: the refineries: owner per refinery (player index, name, city, city-owned bit 7) and the places of the
// REFINERY.TX$ layout with unit level, damage (RefineryPlace::damage) and the time the unit was set (Unix seconds).
void v5(Connection& conn) {
  const auto integer = conn.typeName(ColumnType::Integer), bigInt = conn.typeName(ColumnType::BigInt),
             text32 = conn.typeName(ColumnType::Text, 32);
  auto nn = [](const std::string& name, const std::string& type) { return name + " " + type + " NOT NULL"; };
  conn.exec("CREATE TABLE Refineries (" + nn("RefineryIndex", integer) + "," + nn("OwnerIndex", bigInt) + "," +
            nn("OwnerName", text32) + "," + nn("OwnerCity", integer) + "," + nn("CityOwned", integer) +
            ", PRIMARY KEY (RefineryIndex))");
  conn.exec("CREATE TABLE RefineryPlaces (" + nn("RefineryIndex", integer) + "," + nn("Place", integer) + "," +
            nn("Level", integer) + "," + nn("Damage", bigInt) + "," + nn("PlacedTime", bigInt) +
            ", PRIMARY KEY (RefineryIndex, Place))");
}

// Version 6: the refinery account (REFINERY) of an owned refinery.
void v6(Connection& conn) {
  conn.exec("ALTER TABLE Refineries ADD COLUMN Account " + conn.typeName(ColumnType::BigInt) + " NOT NULL DEFAULT 0");
}

// Version 7: automatic transport and the refinery mailbox.
void v7(Connection& conn) {
  conn.exec("ALTER TABLE Refineries ADD COLUMN AutoTransport " + conn.typeName(ColumnType::Integer) +
            " NOT NULL DEFAULT 0");
  conn.exec("CREATE TABLE RefineryMessages (RefineryIndex " + conn.typeName(ColumnType::Integer) + " NOT NULL, Seq " +
            conn.typeName(ColumnType::Integer) + " NOT NULL, Time " + conn.typeName(ColumnType::BigInt) +
            " NOT NULL, Name " + conn.typeName(ColumnType::Text) + " NOT NULL, Body " +
            conn.typeName(ColumnType::Text) + " NOT NULL, PRIMARY KEY (RefineryIndex, Seq))");
}

// Version 8: price regulators (REFINERY) and the raw goods stock (the original server).
void v8(Connection& conn) {
  conn.exec("ALTER TABLE Refineries ADD COLUMN Regulators " + conn.typeName(ColumnType::Text) + " NOT NULL DEFAULT ''");
  conn.exec("CREATE TABLE RefineryGoods (RefineryIndex " + conn.typeName(ColumnType::Integer) + " NOT NULL, Seq " +
            conn.typeName(ColumnType::Integer) + " NOT NULL, ItemId " + conn.typeName(ColumnType::Integer) +
            " NOT NULL, Units " + conn.typeName(ColumnType::Integer) + " NOT NULL, PRIMARY KEY (RefineryIndex, Seq))");
}

// Version 9: the factory - automatic production (REFINERY), leftover points (..) and the
// queue / store (the original server; List 0 = queue, 1 = store).
void v9(Connection& conn) {
  conn.exec("ALTER TABLE Refineries ADD COLUMN AutoProduction " + conn.typeName(ColumnType::Integer) +
            " NOT NULL DEFAULT 0");
  conn.exec("ALTER TABLE Refineries ADD COLUMN Points " + conn.typeName(ColumnType::Text) + " NOT NULL DEFAULT ''");
  conn.exec("CREATE TABLE RefineryOrders (RefineryIndex " + conn.typeName(ColumnType::Integer) + " NOT NULL, List " +
            conn.typeName(ColumnType::Integer) + " NOT NULL, Seq " + conn.typeName(ColumnType::Integer) +
            " NOT NULL, ItemId " + conn.typeName(ColumnType::Integer) + " NOT NULL, Count " +
            conn.typeName(ColumnType::Integer) + " NOT NULL, Mask " + conn.typeName(ColumnType::Integer) +
            " NOT NULL, PRIMARY KEY (RefineryIndex, List, Seq))");
  // the remote cameras (original table Cameras: player, VOrg, two rows, lTime, Title)
  conn.exec("CREATE TABLE PlayerCameras (PlayerIndex " + conn.typeName(ColumnType::Integer) + " NOT NULL, Seq " +
            conn.typeName(ColumnType::Integer) + " NOT NULL, Name " + conn.typeName(ColumnType::Text) +
            " NOT NULL, X " + conn.typeName(ColumnType::Integer) + " NOT NULL, Y " +
            conn.typeName(ColumnType::Integer) + " NOT NULL, Z " + conn.typeName(ColumnType::Integer) +
            " NOT NULL, Yaw " + conn.typeName(ColumnType::Integer) + " NOT NULL, Pitch " +
            conn.typeName(ColumnType::Integer) + " NOT NULL, Rows " + conn.typeName(ColumnType::Text) +
            " NOT NULL, Time " + conn.typeName(ColumnType::BigInt) + " NOT NULL, PRIMARY KEY (PlayerIndex, Seq))");
}

// Version 10: the transport ships in flight (TRANSPORT / ONE_TRANSPORT; the original keeps them in a file,
// the original server). Flags: 1 automatic, 2 a city's refinery, 4 way time reported.
void v10(Connection& conn) {
  const std::string integer = conn.typeName(ColumnType::Integer), bigInt = conn.typeName(ColumnType::BigInt),
                    text = conn.typeName(ColumnType::Text);
  conn.exec("CREATE TABLE Transports (Ident " + integer + " NOT NULL PRIMARY KEY, RefineryIndex " + integer +
            " NOT NULL, City " + integer + " NOT NULL, Flags " + integer + " NOT NULL, OwnerIndex " + integer +
            " NOT NULL, OwnerName " + text + " NOT NULL, StartTime " + bigInt + " NOT NULL, WayTime " + integer +
            " NOT NULL, Damage " + integer + " NOT NULL, Notice " + bigInt + " NOT NULL, Goods " + text + " NOT NULL)");
}

// Version 11: the refinery's own name (REFINERY, the original server) and upgrade prices,
// the torpedo towers' shots left and level mask (in the refinery place records; -1 = stored before: a full tower) and
// the refinery bonus of the cities per calculation (CITIES ring of 180 days, the original server).
void v11(Connection& conn) {
  const std::string integer = conn.typeName(ColumnType::Integer), bigInt = conn.typeName(ColumnType::BigInt),
                    text = conn.typeName(ColumnType::Text);
  conn.exec("ALTER TABLE Refineries ADD COLUMN Name " + text + " NOT NULL DEFAULT ''");
  conn.exec("ALTER TABLE Refineries ADD COLUMN UpgradePrices " + text + " NOT NULL DEFAULT ''");
  conn.exec("ALTER TABLE RefineryPlaces ADD COLUMN Ammo " + integer + " NOT NULL DEFAULT -1");
  conn.exec("ALTER TABLE RefineryPlaces ADD COLUMN Upgrades " + integer + " NOT NULL DEFAULT 0");
  conn.exec("CREATE TABLE RefineryBonus (Time " + bigInt + " NOT NULL, City " + integer + " NOT NULL, Amount " +
            bigInt + " NOT NULL, PRIMARY KEY (Time, City))");
}

// A262: outposts (the original server, the original's own file)
void v12(Connection& conn) {
  const std::string integer = conn.typeName(ColumnType::Integer), bigInt = conn.typeName(ColumnType::BigInt),
                    text = conn.typeName(ColumnType::Text);
  conn.exec("CREATE TABLE Outposts (OutpostIndex " + integer + " PRIMARY KEY, Owner " + integer + " NOT NULL, Home " +
            integer + " NOT NULL, Recapture " + integer + " NOT NULL, Conquest " + integer + " NOT NULL)");
  conn.exec("CREATE TABLE OutpostPlatforms (OutpostIndex " + integer + " NOT NULL, Platform " + integer +
            " NOT NULL, Box " + integer + " NOT NULL, Damage " + integer + " NOT NULL, Income " + bigInt +
            " NOT NULL, PlayerIndex " + bigInt + " NOT NULL, PlayerCity " + integer + " NOT NULL, Rank " + integer +
            " NOT NULL, Name " + text + " NOT NULL, PRIMARY KEY (OutpostIndex, Platform))");
}

// A263: damage of the police boats (MAAT_RECORD, the original keeps it in the city data)
void v13(Connection& conn) {
  const std::string integer = conn.typeName(ColumnType::Integer);
  conn.exec("CREATE TABLE PoliceBoats (City " + integer + " NOT NULL, Boat " + integer + " NOT NULL, Damage " +
            integer + " NOT NULL, PRIMARY KEY (City, Boat))");
}

// A264: killed animals (FULL_GAME), their age at the save
void v14(Connection& conn) {
  const std::string integer = conn.typeName(ColumnType::Integer);
  conn.exec("CREATE TABLE Animals (Id " + integer + " NOT NULL PRIMARY KEY, AgeMs " + integer + " NOT NULL)");
}

// A265: seabed objects taken (TERRAIN facet change array), the Unix time of the taking
void v15(Connection& conn) {
  const std::string integer = conn.typeName(ColumnType::Integer);
  conn.exec("CREATE TABLE TakenObjects (SpawnKey " + integer + " NOT NULL PRIMARY KEY, TakenAt " + integer +
            " NOT NULL)");
}

// A267: objects lost by players, for everybody (original 0x18 +1 cell objects)
void v16(Connection& conn) {
  const std::string integer = conn.typeName(ColumnType::Integer), text = conn.typeName(ColumnType::Text);
  conn.exec("CREATE TABLE Deposits (Id " + integer + " NOT NULL PRIMARY KEY, Owner " + text + " NOT NULL, Item " +
            text + " NOT NULL, X " + integer + " NOT NULL, Y " + integer + " NOT NULL, Z " + integer +
            " NOT NULL, LostAt " + integer + " NOT NULL)");
}

// A271: containers of destroyed transport ships and meat of killed animals the server knows
void v17(Connection& conn) {
  const std::string integer = conn.typeName(ColumnType::Integer);
  conn.exec("CREATE TABLE SalvagePools (Kind " + integer + " NOT NULL, Item " + integer + " NOT NULL, Count " +
            integer + " NOT NULL, X " + integer + " NOT NULL, Y " + integer + " NOT NULL, Z " + integer +
            " NOT NULL, CreatedAt " + integer + " NOT NULL)");
}

// A303: password accounts, one per player name (binary values as hex text); agents of older databases have none
void v18(Connection& conn) {
  const std::string integer = conn.typeName(ColumnType::Integer), bigInt = conn.typeName(ColumnType::BigInt),
                    text = conn.typeName(ColumnType::Text), text32 = conn.typeName(ColumnType::Text, 32);
  conn.exec("CREATE TABLE Accounts (Name " + text32 + " NOT NULL PRIMARY KEY, Salt " + text + " NOT NULL, Iterations " +
            integer + " NOT NULL, StoredKey " + text + " NOT NULL, ServerKey " + text + " NOT NULL, CreatedAt " +
            bigInt + " NOT NULL)");
}

// A313: device keys of the accounts (Ed25519 public keys as hex text), several per name
void v19(Connection& conn) {
  const std::string bigInt = conn.typeName(ColumnType::BigInt), text = conn.typeName(ColumnType::Text),
                    text32 = conn.typeName(ColumnType::Text, 32), text64 = conn.typeName(ColumnType::Text, 64);
  conn.exec("CREATE TABLE AccountKeys (Name " + text32 + " NOT NULL, PublicKey " + text64 + " NOT NULL, AddedAt " +
            bigInt + " NOT NULL)");
  conn.exec("CREATE INDEX AccountKeysByName ON AccountKeys (Name)");
}

const std::vector<std::function<void(Connection&)>>& steps() {
  static const std::vector<std::function<void(Connection&)>> steps = {v1,  v2,  v3,  v4,  v5,  v6,  v7,  v8,  v9, v10,
                                                                      v11, v12, v13, v14, v15, v16, v17, v18, v19};
  return steps;
}

}  // namespace

int schemaVersion() { return static_cast<int>(steps().size()); }

int storedSchemaVersion(Connection& conn) {
  conn.exec("CREATE TABLE IF NOT EXISTS SchemaVersion (Version " + conn.typeName(ColumnType::Integer) + " NOT NULL)");
  auto version = conn.scalar("SELECT Version FROM SchemaVersion");
  if (!version) return 0;
  if (auto number = std::get_if<int64_t>(&*version)) return static_cast<int>(*number);
  return 0;
}

void migrate(Connection& conn) {
  int have = storedSchemaVersion(conn);
  if (have > schemaVersion())
    throw Error("database schema " + std::to_string(have) + " is newer than this server (" +
                std::to_string(schemaVersion()) + ")");
  for (; have < schemaVersion(); ++have) {
    Transaction transaction(conn);
    steps()[static_cast<size_t>(have)](conn);
    if (have == 0) conn.run("INSERT INTO SchemaVersion (Version) VALUES (?)", {int64_t{1}});
    else conn.run("UPDATE SchemaVersion SET Version = ?", {int64_t{have + 1}});
    transaction.commit();
  }
}

}  // namespace sarac::db
