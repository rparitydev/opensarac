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
void v1(Connection& c) {
  const auto I = c.typeName(ColumnType::Integer), B = c.typeName(ColumnType::BigInt),
             T32 = c.typeName(ColumnType::Text, 32), T30 = c.typeName(ColumnType::Text, 30),
             T = c.typeName(ColumnType::Text);
  auto nn = [](const std::string& name, const std::string& type) { return name + " " + type + " NOT NULL"; };
  std::string players = "CREATE TABLE Players (" + nn("UniqueIndex", I) + "," + nn("Name", T32) + "," +
                        nn("RealName", T32);
  for (const char* col : {"GameMode", "GameArena", "InGame", "City", "Rank", "Score", "Account", "Kills", "Downed",
                          "Crashes"})
    players += "," + nn(col, I);
  players += "," + nn("LastExitTime", B);
  for (const char* col : {"OrgX", "OrgY", "OrgZ", "VDir", "VRight", "LightMask", "CurrentCity", "LastCity", "CityFlags",
                          "ChatChannels1", "ChatChannels2", "ChatChannels3", "ChatChannels4", "CurrentChatChannel",
                          "ScramblerStatus"})
    players += "," + nn(col, I);
  players += "," + nn("SalaryTime", B);
  for (const char* col : {"BeaconFlags", "RefineryCount", "CargoSpaceType", "UpgradeLicense", "SaracType"})
    players += "," + nn(col, I);
  for (const char* col : {"CargoSpace1", "CargoSpace2", "CargoSpace3", "CargoSpace4"}) players += "," + nn(col, T);
  players += ", PRIMARY KEY (UniqueIndex))";
  c.exec(players);
  c.exec("CREATE INDEX PlayersNameIndex ON Players(Name)");
  c.exec("CREATE TABLE Cameras (" + nn("UniqueIndex", I) + "," + nn("VOrgX", I) + "," + nn("VOrgY", I) + "," +
         nn("VOrgZ", I) + "," + nn("VDir", I) + "," + nn("VRight", I) + "," + nn("lTime", B) + "," + nn("Title", T30) +
         ", PRIMARY KEY (UniqueIndex, Title), FOREIGN KEY (UniqueIndex) REFERENCES Players(UniqueIndex))");
  c.exec("CREATE TABLE MoneyTransactions (" + nn("UniqueIndex", I) + "," + nn("Type", I) + "," + nn("Account", I) +
         "," + nn("lTime", B) + "," + nn("Name", T32) +
         ", FOREIGN KEY (UniqueIndex) REFERENCES Players(UniqueIndex))");
  c.exec("CREATE INDEX MoneyTransactionsIndex ON MoneyTransactions(UniqueIndex)");
  c.exec("CREATE TABLE CommonData (" + nn("MaxPlayerIndex", I) + ")");
  c.run("INSERT INTO CommonData (MaxPlayerIndex) VALUES (?)", {int64_t{0}});
}

// Version 2 (own, **assumption** A217): the server's mines survive a restart. One row per mine with the
// complete simulation state; the owner is the player's UniqueIndex (stations change with every login). Positions in cm
// as Real; no foreign key (mines of a removed player stay until they go off).
void v2(Connection& c) {
  const auto I = c.typeName(ColumnType::Integer), B = c.typeName(ColumnType::BigInt), R = c.typeName(ColumnType::Real);
  auto nn = [](const std::string& name, const std::string& type) { return name + " " + type + " NOT NULL"; };
  std::string t = "CREATE TABLE Mines (" + nn("Id", B) + "," + nn("OwnerIndex", I) + "," + nn("OwnerCity", I);
  for (const char* col : {"PosX", "PosY", "PosZ", "DirX", "DirY", "DirZ"}) t += "," + nn(col, R);
  for (const char* col : {"Kind", "HSpeed", "VSpeed", "Settled", "Timer", "Damage", "Fixed", "Manual", "Smart", "Stealth",
                          "Tag"})
    t += "," + nn(col, I);
  t += ", PRIMARY KEY (Id))";
  c.exec(t);
}

// Version 3: the cities' economy: one row per city (SEL_CITY 1..6) with the stocks, the consumption factor, the war flags (bit i = + i), the
// current prices and the time of the last price calculation (Unix seconds).
void v3(Connection& c) {
  const auto I = c.typeName(ColumnType::Integer), B = c.typeName(ColumnType::BigInt), T32 = c.typeName(ColumnType::Text, 32);
  auto nn = [](const std::string& name, const std::string& type) { return name + " " + type + " NOT NULL"; };
  std::string t = "CREATE TABLE Cities (" + nn("CityIndex", I) + "," + nn("Name", T32);
  for (const char* col : {"Stock1", "Stock2", "Stock3", "Stock4"}) t += "," + nn(col, B);
  for (const char* col : {"Usage", "WarFlags", "Buy1", "Buy2", "Buy3", "Buy4", "Sell1", "Sell2", "Sell3", "Sell4"})
    t += "," + nn(col, I);
  t += "," + nn("LastCalc", B) + ", PRIMARY KEY (CityIndex))";
  c.exec(t);
}

// Version 4: the city missions (CITY + k * 0x1C: goods, amount still wanted, price per 100 units),
// one row per running mission (CityIndex 1..4, Slot = component 0..3).
void v4(Connection& c) {
  const auto I = c.typeName(ColumnType::Integer), B = c.typeName(ColumnType::BigInt);
  auto nn = [](const std::string& name, const std::string& type) { return name + " " + type + " NOT NULL"; };
  c.exec("CREATE TABLE CityMissions (" + nn("CityIndex", I) + "," + nn("Slot", I) + "," + nn("Ware", I) + "," +
         nn("Rest", B) + "," + nn("Price", B) + ", PRIMARY KEY (CityIndex, Slot))");
}

// Version 5: the refineries: owner per refinery (player index, name, city, city-owned bit 7) and the places of the
// REFINERY.TX$ layout with unit level, damage (RefineryPlace::damage) and the time the unit was set (Unix seconds).
void v5(Connection& c) {
  const auto I = c.typeName(ColumnType::Integer), B = c.typeName(ColumnType::BigInt), T32 = c.typeName(ColumnType::Text, 32);
  auto nn = [](const std::string& name, const std::string& type) { return name + " " + type + " NOT NULL"; };
  c.exec("CREATE TABLE Refineries (" + nn("RefineryIndex", I) + "," + nn("OwnerIndex", B) + "," + nn("OwnerName", T32) +
         "," + nn("OwnerCity", I) + "," + nn("CityOwned", I) + ", PRIMARY KEY (RefineryIndex))");
  c.exec("CREATE TABLE RefineryPlaces (" + nn("RefineryIndex", I) + "," + nn("Place", I) + "," + nn("Level", I) + "," +
         nn("Damage", B) + "," + nn("PlacedTime", B) + ", PRIMARY KEY (RefineryIndex, Place))");
}

// Version 6: the refinery account (REFINERY) of an owned refinery.
void v6(Connection& c) {
  c.exec("ALTER TABLE Refineries ADD COLUMN Account " + c.typeName(ColumnType::BigInt) + " NOT NULL DEFAULT 0");
}

// Version 7: automatic transport and the refinery mailbox.
void v7(Connection& c) {
  c.exec("ALTER TABLE Refineries ADD COLUMN AutoTransport " + c.typeName(ColumnType::Integer) + " NOT NULL DEFAULT 0");
  c.exec("CREATE TABLE RefineryMessages (RefineryIndex " + c.typeName(ColumnType::Integer) + " NOT NULL, Seq " +
         c.typeName(ColumnType::Integer) + " NOT NULL, Time " + c.typeName(ColumnType::BigInt) + " NOT NULL, Name " +
         c.typeName(ColumnType::Text) + " NOT NULL, Body " + c.typeName(ColumnType::Text) +
         " NOT NULL, PRIMARY KEY (RefineryIndex, Seq))");
}

// Version 8: price regulators (REFINERY) and the raw goods stock (the original server).
void v8(Connection& c) {
  c.exec("ALTER TABLE Refineries ADD COLUMN Regulators " + c.typeName(ColumnType::Text) + " NOT NULL DEFAULT ''");
  c.exec("CREATE TABLE RefineryGoods (RefineryIndex " + c.typeName(ColumnType::Integer) + " NOT NULL, Seq " +
         c.typeName(ColumnType::Integer) + " NOT NULL, ItemId " + c.typeName(ColumnType::Integer) + " NOT NULL, Units " +
         c.typeName(ColumnType::Integer) + " NOT NULL, PRIMARY KEY (RefineryIndex, Seq))");
}

// Version 9: the factory - automatic production (REFINERY), leftover points (..) and the
// queue / store (the original server; List 0 = queue, 1 = store).
void v9(Connection& c) {
  c.exec("ALTER TABLE Refineries ADD COLUMN AutoProduction " + c.typeName(ColumnType::Integer) + " NOT NULL DEFAULT 0");
  c.exec("ALTER TABLE Refineries ADD COLUMN Points " + c.typeName(ColumnType::Text) + " NOT NULL DEFAULT ''");
  c.exec("CREATE TABLE RefineryOrders (RefineryIndex " + c.typeName(ColumnType::Integer) + " NOT NULL, List " +
         c.typeName(ColumnType::Integer) + " NOT NULL, Seq " + c.typeName(ColumnType::Integer) + " NOT NULL, ItemId " +
         c.typeName(ColumnType::Integer) + " NOT NULL, Count " + c.typeName(ColumnType::Integer) + " NOT NULL, Mask " +
         c.typeName(ColumnType::Integer) + " NOT NULL, PRIMARY KEY (RefineryIndex, List, Seq))");
  // the remote cameras (original table Cameras: player, VOrg, two rows, lTime, Title)
  c.exec("CREATE TABLE PlayerCameras (PlayerIndex " + c.typeName(ColumnType::Integer) + " NOT NULL, Seq " +
         c.typeName(ColumnType::Integer) + " NOT NULL, Name " + c.typeName(ColumnType::Text) + " NOT NULL, X " +
         c.typeName(ColumnType::Integer) + " NOT NULL, Y " + c.typeName(ColumnType::Integer) + " NOT NULL, Z " +
         c.typeName(ColumnType::Integer) + " NOT NULL, Yaw " + c.typeName(ColumnType::Integer) + " NOT NULL, Pitch " +
         c.typeName(ColumnType::Integer) + " NOT NULL, Rows " + c.typeName(ColumnType::Text) + " NOT NULL, Time " +
         c.typeName(ColumnType::BigInt) + " NOT NULL, PRIMARY KEY (PlayerIndex, Seq))");
}

// Version 10: the transport ships in flight (TRANSPORT / ONE_TRANSPORT; the original keeps them in a file,
// the original server). Flags: 1 automatic, 2 a city's refinery, 4 way time reported.
void v10(Connection& c) {
  const std::string I = c.typeName(ColumnType::Integer), B = c.typeName(ColumnType::BigInt), T = c.typeName(ColumnType::Text);
  c.exec("CREATE TABLE Transports (Ident " + I + " NOT NULL PRIMARY KEY, RefineryIndex " + I + " NOT NULL, City " + I +
         " NOT NULL, Flags " + I + " NOT NULL, OwnerIndex " + I + " NOT NULL, OwnerName " + T + " NOT NULL, StartTime " +
         B + " NOT NULL, WayTime " + I + " NOT NULL, Damage " + I + " NOT NULL, Notice " + B + " NOT NULL, Goods " + T +
         " NOT NULL)");
}

// Version 11: the refinery's own name (REFINERY, the original server) and upgrade prices,
// the torpedo towers' shots left and level mask (in the refinery place records; -1 = stored before: a full tower) and
// the refinery bonus of the cities per calculation (CITIES ring of 180 days, the original server).
void v11(Connection& c) {
  const std::string I = c.typeName(ColumnType::Integer), B = c.typeName(ColumnType::BigInt), T = c.typeName(ColumnType::Text);
  c.exec("ALTER TABLE Refineries ADD COLUMN Name " + T + " NOT NULL DEFAULT ''");
  c.exec("ALTER TABLE Refineries ADD COLUMN UpgradePrices " + T + " NOT NULL DEFAULT ''");
  c.exec("ALTER TABLE RefineryPlaces ADD COLUMN Ammo " + I + " NOT NULL DEFAULT -1");
  c.exec("ALTER TABLE RefineryPlaces ADD COLUMN Upgrades " + I + " NOT NULL DEFAULT 0");
  c.exec("CREATE TABLE RefineryBonus (Time " + B + " NOT NULL, City " + I + " NOT NULL, Amount " + B +
         " NOT NULL, PRIMARY KEY (Time, City))");
}

// A262: outposts (the original server, the original's own file)
void v12(Connection& c) {
  const std::string I = c.typeName(ColumnType::Integer), B = c.typeName(ColumnType::BigInt), T = c.typeName(ColumnType::Text);
  c.exec("CREATE TABLE Outposts (OutpostIndex " + I + " PRIMARY KEY, Owner " + I + " NOT NULL, Home " + I +
         " NOT NULL, Recapture " + I + " NOT NULL, Conquest " + I + " NOT NULL)");
  c.exec("CREATE TABLE OutpostPlatforms (OutpostIndex " + I + " NOT NULL, Platform " + I + " NOT NULL, Box " + I +
         " NOT NULL, Damage " + I + " NOT NULL, Income " + B + " NOT NULL, PlayerIndex " + B + " NOT NULL, PlayerCity " + I +
         " NOT NULL, Rank " + I + " NOT NULL, Name " + T + " NOT NULL, PRIMARY KEY (OutpostIndex, Platform))");
}

// A263: damage of the police boats (MAAT_RECORD, the original keeps it in the city data)
void v13(Connection& c) {
  const std::string I = c.typeName(ColumnType::Integer);
  c.exec("CREATE TABLE PoliceBoats (City " + I + " NOT NULL, Boat " + I + " NOT NULL, Damage " + I +
         " NOT NULL, PRIMARY KEY (City, Boat))");
}

// A264: killed animals (FULL_GAME), their age at the save
void v14(Connection& c) {
  const std::string I = c.typeName(ColumnType::Integer);
  c.exec("CREATE TABLE Animals (Id " + I + " NOT NULL PRIMARY KEY, AgeMs " + I + " NOT NULL)");
}

// A265: seabed objects taken (TERRAIN facet change array), the Unix time of the taking
void v15(Connection& c) {
  const std::string I = c.typeName(ColumnType::Integer);
  c.exec("CREATE TABLE TakenObjects (SpawnKey " + I + " NOT NULL PRIMARY KEY, TakenAt " + I + " NOT NULL)");
}

// A267: objects lost by players, for everybody (original 0x18 +1 cell objects)
void v16(Connection& c) {
  const std::string I = c.typeName(ColumnType::Integer), T = c.typeName(ColumnType::Text);
  c.exec("CREATE TABLE Deposits (Id " + I + " NOT NULL PRIMARY KEY, Owner " + T + " NOT NULL, Item " + T +
         " NOT NULL, X " + I + " NOT NULL, Y " + I + " NOT NULL, Z " + I + " NOT NULL, LostAt " + I + " NOT NULL)");
}

// A271: containers of destroyed transport ships and meat of killed animals the server knows
void v17(Connection& c) {
  const std::string I = c.typeName(ColumnType::Integer);
  c.exec("CREATE TABLE SalvagePools (Kind " + I + " NOT NULL, Item " + I + " NOT NULL, Count " + I + " NOT NULL, X " + I +
         " NOT NULL, Y " + I + " NOT NULL, Z " + I + " NOT NULL, CreatedAt " + I + " NOT NULL)");
}

// A303: password accounts, one per player name (binary values as hex text); agents of older databases have none
void v18(Connection& c) {
  const std::string I = c.typeName(ColumnType::Integer), B = c.typeName(ColumnType::BigInt),
                    T = c.typeName(ColumnType::Text), T32 = c.typeName(ColumnType::Text, 32);
  c.exec("CREATE TABLE Accounts (Name " + T32 + " NOT NULL PRIMARY KEY, Salt " + T + " NOT NULL, Iterations " + I +
         " NOT NULL, StoredKey " + T + " NOT NULL, ServerKey " + T + " NOT NULL, CreatedAt " + B + " NOT NULL)");
}

// A313: device keys of the accounts (Ed25519 public keys as hex text), several per name
void v19(Connection& c) {
  const std::string B = c.typeName(ColumnType::BigInt), T = c.typeName(ColumnType::Text),
                    T32 = c.typeName(ColumnType::Text, 32), T64 = c.typeName(ColumnType::Text, 64);
  c.exec("CREATE TABLE AccountKeys (Name " + T32 + " NOT NULL, PublicKey " + T64 + " NOT NULL, AddedAt " + B +
         " NOT NULL)");
  c.exec("CREATE INDEX AccountKeysByName ON AccountKeys (Name)");
}

const std::vector<std::function<void(Connection&)>>& steps() {
  static const std::vector<std::function<void(Connection&)>> s = {v1, v2, v3, v4, v5, v6, v7, v8, v9, v10, v11, v12, v13,
                                                                  v14, v15, v16, v17, v18, v19};
  return s;
}

}  // namespace

int schemaVersion() { return static_cast<int>(steps().size()); }

int storedSchemaVersion(Connection& c) {
  c.exec("CREATE TABLE IF NOT EXISTS SchemaVersion (Version " + c.typeName(ColumnType::Integer) + " NOT NULL)");
  auto v = c.scalar("SELECT Version FROM SchemaVersion");
  if (!v) return 0;
  if (auto p = std::get_if<int64_t>(&*v)) return static_cast<int>(*p);
  return 0;
}

void migrate(Connection& c) {
  int have = storedSchemaVersion(c);
  if (have > schemaVersion())
    throw Error("database schema " + std::to_string(have) + " is newer than this server (" +
                std::to_string(schemaVersion()) + ")");
  for (; have < schemaVersion(); ++have) {
    Transaction t(c);
    steps()[static_cast<size_t>(have)](c);
    if (have == 0) c.run("INSERT INTO SchemaVersion (Version) VALUES (?)", {int64_t{1}});
    else c.run("UPDATE SchemaVersion SET Version = ?", {int64_t{have + 1}});
    t.commit();
  }
}

}  // namespace sarac::db
