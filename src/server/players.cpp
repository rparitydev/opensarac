#include "server/players.h"

namespace sarac::server {
namespace {

constexpr const char* kColumns =
    "UniqueIndex,Name,RealName,GameMode,GameArena,InGame,City,Rank,Score,Account,Kills,Downed,Crashes,LastExitTime,"
    "OrgX,OrgY,OrgZ,VDir,VRight,LightMask,CurrentCity,LastCity,CityFlags,ChatChannels1,ChatChannels2,ChatChannels3,"
    "ChatChannels4,CurrentChatChannel,ScramblerStatus,SalaryTime,BeaconFlags,RefineryCount,CargoSpaceType,"
    "UpgradeLicense,SaracType,CargoSpace1,CargoSpace2,CargoSpace3,CargoSpace4";

db::Value I(int64_t v) { return v; }

}  // namespace

PlayerRecord PlayerStore::read(db::Statement& s) {
  PlayerRecord p;
  int k = 0;
  auto i = [&] { return static_cast<int>(s.integer(k++)); };
  p.index = static_cast<uint32_t>(s.integer(k++));
  p.name = s.text(k++);
  p.realName = s.text(k++);
  p.gameMode = i(); p.gameArena = i(); p.inGame = i() != 0;
  p.city = i(); p.rank = i(); p.score = i(); p.account = i(); p.kills = i(); p.downed = i(); p.crashes = i();
  p.lastExitTime = s.integer(k++);
  p.orgX = i(); p.orgY = i(); p.orgZ = i(); p.vDir = i(); p.vRight = i(); p.lightMask = i();
  p.currentCity = i(); p.lastCity = i(); p.cityFlags = i();
  for (auto& c : p.chatChannels) c = i();
  p.currentChatChannel = i(); p.scramblerStatus = i();
  p.salaryTime = s.integer(k++);
  p.beaconFlags = i(); p.refineryCount = i(); p.cargoSpaceType = i(); p.upgradeLicense = i(); p.saracType = i();
  for (auto& c : p.cargoSpace) c = s.text(k++);
  return p;
}

std::optional<PlayerRecord> PlayerStore::find(const std::string& name, int gameMode) {
  auto s = c_.prepare(std::string("SELECT ") + kColumns + " FROM Players WHERE Name = ? AND GameMode = ?");
  s->bind(1, name);
  s->bind(2, I(gameMode));
  if (!s->step()) return std::nullopt;
  return read(*s);
}

std::optional<PlayerRecord> PlayerStore::byIndex(uint32_t index) {
  auto s = c_.prepare(std::string("SELECT ") + kColumns + " FROM Players WHERE UniqueIndex = ?");
  s->bind(1, I(index));
  if (!s->step()) return std::nullopt;
  return read(*s);
}

PlayerRecord PlayerStore::create(const std::string& name, const std::string& realName, int gameMode, int gameArena) {
  db::Transaction t(c_);
  auto max = c_.scalar("SELECT MaxPlayerIndex FROM CommonData");
  const int64_t next = (max ? std::get<int64_t>(*max) : 0) + 1;
  c_.run("UPDATE CommonData SET MaxPlayerIndex = ?", {I(next)});
  PlayerRecord p;
  p.index = static_cast<uint32_t>(next);
  p.name = name;
  p.realName = realName;
  p.gameMode = gameMode;
  p.gameArena = gameArena;
  p.inGame = true;
  p.chatChannels = {0, 20, 0, 0};  // the original server start values
  p.cargoSpace = {" ", " ", " ", " "};
  std::vector<db::Value> v = {I(p.index), p.name, p.realName, I(gameMode), I(gameArena), I(1)};
  for (int k = 0; k < 7; ++k) v.push_back(I(0));             // City .. Crashes
  v.push_back(I(0));                                         // LastExitTime
  for (int k = 0; k < 9; ++k) v.push_back(I(0));             // OrgX .. CityFlags
  for (int c : p.chatChannels) v.push_back(I(c));
  for (int k = 0; k < 2; ++k) v.push_back(I(0));             // CurrentChatChannel, ScramblerStatus
  v.push_back(I(0));                                         // SalaryTime
  for (int k = 0; k < 5; ++k) v.push_back(I(0));             // BeaconFlags .. SaracType
  for (const auto& c : p.cargoSpace) v.push_back(c);
  std::string q = std::string("INSERT INTO Players (") + kColumns + ") VALUES (?";
  for (size_t k = 1; k < v.size(); ++k) q += ",?";
  c_.run(q + ")", v);
  t.commit();
  return p;
}

void PlayerStore::update(const PlayerRecord& p) {
  c_.run("UPDATE Players SET GameArena=?,InGame=?,City=?,Rank=?,Score=?,Account=?,Kills=?,Downed=?,Crashes=?,"
         "LastExitTime=?,OrgX=?,OrgY=?,OrgZ=?,VDir=?,VRight=?,LightMask=?,CurrentCity=?,LastCity=?,CityFlags=?,"
         "ChatChannels1=?,ChatChannels2=?,ChatChannels3=?,ChatChannels4=?,CurrentChatChannel=?,ScramblerStatus=?,"
         "SalaryTime=?,BeaconFlags=?,RefineryCount=?,CargoSpaceType=?,UpgradeLicense=?,SaracType=? WHERE UniqueIndex=?",
         {I(p.gameArena), I(p.inGame ? 1 : 0), I(p.city), I(p.rank), I(p.score), I(p.account), I(p.kills),
          I(p.downed), I(p.crashes), I(p.lastExitTime), I(p.orgX), I(p.orgY), I(p.orgZ), I(p.vDir), I(p.vRight),
          I(p.lightMask), I(p.currentCity), I(p.lastCity), I(p.cityFlags), I(p.chatChannels[0]),
          I(p.chatChannels[1]), I(p.chatChannels[2]), I(p.chatChannels[3]), I(p.currentChatChannel),
          I(p.scramblerStatus), I(p.salaryTime), I(p.beaconFlags), I(p.refineryCount), I(p.cargoSpaceType),
          I(p.upgradeLicense), I(p.saracType), I(p.index)});
}

void PlayerStore::updateCargo(uint32_t index, int account, const std::array<std::string, 4>& cargo) {
  c_.run("UPDATE Players SET Account=?,CargoSpace1=?,CargoSpace2=?,CargoSpace3=?,CargoSpace4=? WHERE UniqueIndex=?",
         {I(account), cargo[0], cargo[1], cargo[2], cargo[3], I(index)});
}

void PlayerStore::addAccount(uint32_t index, int delta) {
  c_.run("UPDATE Players SET Account=Account+? WHERE UniqueIndex=?", {I(delta), I(index)});
}

void PlayerStore::addKillsScore(uint32_t index, int score) {
  c_.run("UPDATE Players SET Score=Score+?,Kills=Kills+1 WHERE UniqueIndex=?", {I(score), I(index)});
}

void PlayerStore::markAllNotInGame() { c_.run("UPDATE Players SET InGame=0 WHERE InGame=1"); }

bool PlayerStore::nameInGame(const std::string& name) {
  auto v = c_.scalar("SELECT COUNT(*) FROM Players WHERE Name=? AND InGame=1", {name});
  return v && std::get<int64_t>(*v) > 0;
}

std::array<int, 5> PlayerStore::membersPerCity(int gameMode) {
  std::array<int, 5> n{};
  for (int c = 1; c <= 4; ++c) {
    auto v = c_.scalar("SELECT COUNT(*) FROM Players WHERE GameMode=? AND City=?", {I(gameMode), I(c)});
    n[size_t(c)] = v ? static_cast<int>(std::get<int64_t>(*v)) : 0;
  }
  return n;
}

int PlayerStore::removeInactive(int64_t lastExitBefore) {
  db::Transaction t(c_);
  const std::vector<db::Value> p = {I(lastExitBefore)};
  c_.run("DELETE FROM Cameras WHERE UniqueIndex IN (SELECT UniqueIndex FROM Players WHERE LastExitTime<?)", p);
  c_.run("DELETE FROM MoneyTransactions WHERE UniqueIndex IN (SELECT UniqueIndex FROM Players WHERE LastExitTime<?)",
         p);
  const int n = static_cast<int>(c_.run("DELETE FROM Players WHERE LastExitTime<?", p));
  t.commit();
  return n;
}

int PlayerStore::count() {
  auto v = c_.scalar("SELECT COUNT(*) FROM Players");
  return v ? static_cast<int>(std::get<int64_t>(*v)) : 0;
}

void PlayerStore::addMoneyTransaction(const MoneyTransaction& t) {
  c_.run("INSERT INTO MoneyTransactions (UniqueIndex,Type,Account,lTime,Name) VALUES (?,?,?,?,?)",
         {I(t.index), I(t.type), I(t.amount), I(t.time), t.name});
}

std::vector<MoneyTransaction> PlayerStore::moneyTransactions(uint32_t index) {
  auto s = c_.prepare("SELECT UniqueIndex,Type,Account,lTime,Name FROM MoneyTransactions WHERE UniqueIndex=?");
  s->bind(1, I(index));
  std::vector<MoneyTransaction> out;
  while (s->step())
    out.push_back({static_cast<uint32_t>(s->integer(0)), static_cast<int>(s->integer(1)),
                   static_cast<int>(s->integer(2)), s->integer(3), s->text(4)});
  return out;
}

void PlayerStore::deleteMoneyTransactions(uint32_t index) {
  c_.run("DELETE FROM MoneyTransactions WHERE UniqueIndex=?", {I(index)});
}

std::vector<TopScore> PlayerStore::topScores(TopBy by, int modeLo, int modeHi, int limit) {
  const char* col = by == TopBy::Score ? "Score" : by == TopBy::Account ? "Account" : "Kills";
  auto s = c_.prepare(std::string("SELECT City,Rank,Score,Account,Kills,Name,InGame FROM Players WHERE ") + col +
                      ">0 AND GameMode>=? AND GameMode<=? ORDER BY " + col + " DESC, UniqueIndex");
  s->bind(1, I(modeLo));
  s->bind(2, I(modeHi));
  std::vector<TopScore> out;
  while (static_cast<int>(out.size()) < limit && s->step())
    out.push_back({static_cast<int>(s->integer(0)), static_cast<int>(s->integer(1)), static_cast<int>(s->integer(2)),
                   static_cast<int>(s->integer(3)), static_cast<int>(s->integer(4)), s->text(5), s->integer(6) != 0});
  return out;
}

}  // namespace sarac::server
