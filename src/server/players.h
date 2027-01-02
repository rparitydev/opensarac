// Player records of the server (tables Players / MoneyTransactions / Cameras). docs/database.md
#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "server/db/database.h"

namespace sarac::server {

struct PlayerRecord {
  uint32_t index = 0;  // UniqueIndex (allocated from CommonData.MaxPlayerIndex)
  std::string name, realName;
  int gameMode = 0, gameArena = 0;
  bool inGame = false;
  int city = 0, rank = 0, score = 0, account = 0, kills = 0, downed = 0, crashes = 0;
  int64_t lastExitTime = 0;  // Unix seconds
  int orgX = 0, orgY = 0, orgZ = 0, vDir = 0, vRight = 0, lightMask = 0;
  int currentCity = 0, lastCity = 0, cityFlags = 0;
  std::array<int, 4> chatChannels{};
  int currentChatChannel = 0, scramblerStatus = 0;
  int64_t salaryTime = 0;  // Unix seconds
  int beaconFlags = 0, refineryCount = 0, cargoSpaceType = 0, upgradeLicense = 0, saracType = 0;
  std::array<std::string, 4> cargoSpace;
};

// the original server with the expel flag: the bit of the home in CityFlags, last home =
// home, home 0 - for every home 1..6 like the original, also the pirate homes 5 / 6 (A276); without a
// home (0) the original would set bit 31 (1 << -1) - nothing happens then. True if expelled.
inline bool expelFromHome(PlayerRecord& record) {
  if (record.city < 1 || record.city > 6) return false;
  record.cityFlags |= 1 << (record.city - 1);
  record.lastCity = record.city;
  record.city = 0;
  return true;
}

struct MoneyTransaction {
  uint32_t index = 0;
  int type = 0, amount = 0;
  int64_t time = 0;
  std::string name;
};

struct TopScore {
  int city = 0, rank = 0, score = 0, account = 0, kills = 0;
  std::string name;
  bool inGame = false;
};

class PlayerStore {
public:
 explicit PlayerStore(db::Connection& conn) : c_(conn) {}

 // the original server
 std::optional<PlayerRecord> find(const std::string& name, int gameMode);
 std::optional<PlayerRecord> byIndex(uint32_t index);
 // the original server: next UniqueIndex, original start values (InGame 1, ChatChannels2 = 20, cargo " ", rest 0)
 PlayerRecord create(const std::string& name, const std::string& realName, int gameMode, int gameArena);
 // UpdatePlayerByIndex (all fields except identity and cargo)
 void update(const PlayerRecord& record);
 // the original server
 void updateCargo(uint32_t index, int account, const std::array<std::string, 4>& cargo);
 // CITY (the original server counts the players of each city): records of the game mode per city 1..4
 std::array<int, 5> membersPerCity(int gameMode);
 // the original server (credits to offline players: refinery account, transport revenue)
 void addAccount(uint32_t index, int delta);
 // the original server
 void addKillsScore(uint32_t index, int score);
 // UpdateAllPlayersNotInAGame (server start)
 void markAllNotInGame();
 // SelectPlayerByName: is a player of this name currently in a game?
 bool nameInGame(const std::string& name);
 // DeleteUnusedCameras / DeleteUnusedMoneyTransactions / the original server (PlayerOfflineLifeDays); returns players
 int removeInactive(int64_t lastExitBefore);
 int count();

 void addMoneyTransaction(const MoneyTransaction& entry);
 std::vector<MoneyTransaction> moneyTransactions(uint32_t index);
 void deleteMoneyTransactions(uint32_t index);

 enum class TopBy { Score, Account, Kills };
 // the original server*: value > 0, gameMode in [modeLo, modeHi], descending, at most `limit`
 std::vector<TopScore> topScores(TopBy by, int modeLo, int modeHi, int limit);

private:
 PlayerRecord read(db::Statement& stmt);
 db::Connection& c_;
};

}  // namespace sarac::server
