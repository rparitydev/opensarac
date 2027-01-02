#include "server/players.h"

namespace sarac::server {
namespace {

constexpr const char* kColumns =
    "UniqueIndex,Name,RealName,GameMode,GameArena,InGame,City,Rank,Score,Account,Kills,Downed,Crashes,LastExitTime,"
    "OrgX,OrgY,OrgZ,VDir,VRight,LightMask,CurrentCity,LastCity,CityFlags,ChatChannels1,ChatChannels2,ChatChannels3,"
    "ChatChannels4,CurrentChatChannel,ScramblerStatus,SalaryTime,BeaconFlags,RefineryCount,CargoSpaceType,"
    "UpgradeLicense,SaracType,CargoSpace1,CargoSpace2,CargoSpace3,CargoSpace4";

db::Value asValue(int64_t value) { return value; }

}  // namespace

PlayerRecord PlayerStore::read(db::Statement& stmt) {
  PlayerRecord record;
  int column = 0;
  auto nextInt = [&] { return static_cast<int>(stmt.integer(column++)); };
  record.index = static_cast<uint32_t>(stmt.integer(column++));
  record.name = stmt.text(column++);
  record.realName = stmt.text(column++);
  record.gameMode = nextInt();
  record.gameArena = nextInt();
  record.inGame = nextInt() != 0;
  record.city = nextInt();
  record.rank = nextInt();
  record.score = nextInt();
  record.account = nextInt();
  record.kills = nextInt();
  record.downed = nextInt();
  record.crashes = nextInt();
  record.lastExitTime = stmt.integer(column++);
  record.orgX = nextInt();
  record.orgY = nextInt();
  record.orgZ = nextInt();
  record.vDir = nextInt();
  record.vRight = nextInt();
  record.lightMask = nextInt();
  record.currentCity = nextInt();
  record.lastCity = nextInt();
  record.cityFlags = nextInt();
  for (auto& channel : record.chatChannels) channel = nextInt();
  record.currentChatChannel = nextInt();
  record.scramblerStatus = nextInt();
  record.salaryTime = stmt.integer(column++);
  record.beaconFlags = nextInt();
  record.refineryCount = nextInt();
  record.cargoSpaceType = nextInt();
  record.upgradeLicense = nextInt();
  record.saracType = nextInt();
  for (auto& cargo : record.cargoSpace) cargo = stmt.text(column++);
  return record;
}

std::optional<PlayerRecord> PlayerStore::find(const std::string& name, int gameMode) {
  auto stmt = c_.prepare(std::string("SELECT ") + kColumns + " FROM Players WHERE Name = ? AND GameMode = ?");
  stmt->bind(1, name);
  stmt->bind(2, asValue(gameMode));
  if (!stmt->step()) return std::nullopt;
  return read(*stmt);
}

std::optional<PlayerRecord> PlayerStore::byIndex(uint32_t index) {
  auto stmt = c_.prepare(std::string("SELECT ") + kColumns + " FROM Players WHERE UniqueIndex = ?");
  stmt->bind(1, asValue(index));
  if (!stmt->step()) return std::nullopt;
  return read(*stmt);
}

PlayerRecord PlayerStore::create(const std::string& name, const std::string& realName, int gameMode, int gameArena) {
  db::Transaction transaction(c_);
  auto max = c_.scalar("SELECT MaxPlayerIndex FROM CommonData");
  const int64_t next = (max ? std::get<int64_t>(*max) : 0) + 1;
  c_.run("UPDATE CommonData SET MaxPlayerIndex = ?", {asValue(next)});
  PlayerRecord record;
  record.index = static_cast<uint32_t>(next);
  record.name = name;
  record.realName = realName;
  record.gameMode = gameMode;
  record.gameArena = gameArena;
  record.inGame = true;
  record.chatChannels = {0, 20, 0, 0};  // the original server start values
  record.cargoSpace = {" ", " ", " ", " "};
  std::vector<db::Value> values = {asValue(record.index), record.name,        record.realName,
                                   asValue(gameMode),     asValue(gameArena), asValue(1)};
  for (int k = 0; k < 7; ++k) values.push_back(asValue(0));             // City .. Crashes
  values.push_back(asValue(0));                                         // LastExitTime
  for (int k = 0; k < 9; ++k) values.push_back(asValue(0));             // OrgX .. CityFlags
  for (int channel : record.chatChannels) values.push_back(asValue(channel));
  for (int k = 0; k < 2; ++k) values.push_back(asValue(0));             // CurrentChatChannel, ScramblerStatus
  values.push_back(asValue(0));                                         // SalaryTime
  for (int k = 0; k < 5; ++k) values.push_back(asValue(0));             // BeaconFlags .. SaracType
  for (const auto& cargo : record.cargoSpace) values.push_back(cargo);
  std::string sql = std::string("INSERT INTO Players (") + kColumns + ") VALUES (?";
  for (size_t k = 1; k < values.size(); ++k) sql += ",?";
  c_.run(sql + ")", values);
  transaction.commit();
  return record;
}

void PlayerStore::update(const PlayerRecord& record) {
  c_.run(
      "UPDATE Players SET GameArena=?,InGame=?,City=?,Rank=?,Score=?,Account=?,Kills=?,Downed=?,Crashes=?,"
      "LastExitTime=?,OrgX=?,OrgY=?,OrgZ=?,VDir=?,VRight=?,LightMask=?,CurrentCity=?,LastCity=?,CityFlags=?,"
      "ChatChannels1=?,ChatChannels2=?,ChatChannels3=?,ChatChannels4=?,CurrentChatChannel=?,ScramblerStatus=?,"
      "SalaryTime=?,BeaconFlags=?,RefineryCount=?,CargoSpaceType=?,UpgradeLicense=?,SaracType=? WHERE UniqueIndex=?",
      {asValue(record.gameArena),
       asValue(record.inGame ? 1 : 0),
       asValue(record.city),
       asValue(record.rank),
       asValue(record.score),
       asValue(record.account),
       asValue(record.kills),
       asValue(record.downed),
       asValue(record.crashes),
       asValue(record.lastExitTime),
       asValue(record.orgX),
       asValue(record.orgY),
       asValue(record.orgZ),
       asValue(record.vDir),
       asValue(record.vRight),
       asValue(record.lightMask),
       asValue(record.currentCity),
       asValue(record.lastCity),
       asValue(record.cityFlags),
       asValue(record.chatChannels[0]),
       asValue(record.chatChannels[1]),
       asValue(record.chatChannels[2]),
       asValue(record.chatChannels[3]),
       asValue(record.currentChatChannel),
       asValue(record.scramblerStatus),
       asValue(record.salaryTime),
       asValue(record.beaconFlags),
       asValue(record.refineryCount),
       asValue(record.cargoSpaceType),
       asValue(record.upgradeLicense),
       asValue(record.saracType),
       asValue(record.index)});
}

void PlayerStore::updateCargo(uint32_t index, int account, const std::array<std::string, 4>& cargo) {
  c_.run("UPDATE Players SET Account=?,CargoSpace1=?,CargoSpace2=?,CargoSpace3=?,CargoSpace4=? WHERE UniqueIndex=?",
         {asValue(account), cargo[0], cargo[1], cargo[2], cargo[3], asValue(index)});
}

void PlayerStore::addAccount(uint32_t index, int delta) {
  c_.run("UPDATE Players SET Account=Account+? WHERE UniqueIndex=?", {asValue(delta), asValue(index)});
}

void PlayerStore::addKillsScore(uint32_t index, int score) {
  c_.run("UPDATE Players SET Score=Score+?,Kills=Kills+1 WHERE UniqueIndex=?", {asValue(score), asValue(index)});
}

void PlayerStore::markAllNotInGame() { c_.run("UPDATE Players SET InGame=0 WHERE InGame=1"); }

bool PlayerStore::nameInGame(const std::string& name) {
  auto result = c_.scalar("SELECT COUNT(*) FROM Players WHERE Name=? AND InGame=1", {name});
  return result && std::get<int64_t>(*result) > 0;
}

std::array<int, 5> PlayerStore::membersPerCity(int gameMode) {
  std::array<int, 5> counts{};
  for (int c = 1; c <= 4; ++c) {
    auto result =
        c_.scalar("SELECT COUNT(*) FROM Players WHERE GameMode=? AND City=?", {asValue(gameMode), asValue(c)});
    counts[size_t(c)] = result ? static_cast<int>(std::get<int64_t>(*result)) : 0;
  }
  return counts;
}

int PlayerStore::removeInactive(int64_t lastExitBefore) {
  db::Transaction transaction(c_);
  const std::vector<db::Value> params = {asValue(lastExitBefore)};
  c_.run("DELETE FROM Cameras WHERE UniqueIndex IN (SELECT UniqueIndex FROM Players WHERE LastExitTime<?)", params);
  c_.run("DELETE FROM MoneyTransactions WHERE UniqueIndex IN (SELECT UniqueIndex FROM Players WHERE LastExitTime<?)",
         params);
  const int removed = static_cast<int>(c_.run("DELETE FROM Players WHERE LastExitTime<?", params));
  transaction.commit();
  return removed;
}

int PlayerStore::count() {
  auto result = c_.scalar("SELECT COUNT(*) FROM Players");
  return result ? static_cast<int>(std::get<int64_t>(*result)) : 0;
}

void PlayerStore::addMoneyTransaction(const MoneyTransaction& entry) {
  c_.run("INSERT INTO MoneyTransactions (UniqueIndex,Type,Account,lTime,Name) VALUES (?,?,?,?,?)",
         {asValue(entry.index), asValue(entry.type), asValue(entry.amount), asValue(entry.time), entry.name});
}

std::vector<MoneyTransaction> PlayerStore::moneyTransactions(uint32_t index) {
  auto stmt = c_.prepare("SELECT UniqueIndex,Type,Account,lTime,Name FROM MoneyTransactions WHERE UniqueIndex=?");
  stmt->bind(1, asValue(index));
  std::vector<MoneyTransaction> out;
  while (stmt->step())
    out.push_back({static_cast<uint32_t>(stmt->integer(0)), static_cast<int>(stmt->integer(1)),
                   static_cast<int>(stmt->integer(2)), stmt->integer(3), stmt->text(4)});
  return out;
}

void PlayerStore::deleteMoneyTransactions(uint32_t index) {
  c_.run("DELETE FROM MoneyTransactions WHERE UniqueIndex=?", {asValue(index)});
}

std::vector<TopScore> PlayerStore::topScores(TopBy by, int modeLo, int modeHi, int limit) {
  const char* col = by == TopBy::Score ? "Score" : by == TopBy::Account ? "Account" : "Kills";
  auto stmt = c_.prepare(std::string("SELECT City,Rank,Score,Account,Kills,Name,InGame FROM Players WHERE ") + col +
                         ">0 AND GameMode>=? AND GameMode<=? ORDER BY " + col + " DESC, UniqueIndex");
  stmt->bind(1, asValue(modeLo));
  stmt->bind(2, asValue(modeHi));
  std::vector<TopScore> out;
  while (static_cast<int>(out.size()) < limit && stmt->step())
    out.push_back({static_cast<int>(stmt->integer(0)), static_cast<int>(stmt->integer(1)),
                   static_cast<int>(stmt->integer(2)), static_cast<int>(stmt->integer(3)),
                   static_cast<int>(stmt->integer(4)), stmt->text(5), stmt->integer(6) != 0});
  return out;
}

}  // namespace sarac::server
