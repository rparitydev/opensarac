#include "server/combat.h"

namespace sarac::server {

net::GameInfo gameInfo(int gameMode, int arena) {
  net::GameInfo info;
  info.gameMode = static_cast<uint8_t>(gameMode);
  if (gameMode == kTeamCombat || gameMode == kFreeForAll) {
    if (arena < 1 || arena > 10) arena = 1;  // original: unknown arena -> arena 1
    const ArenaRect& arenaRect = kArenas[static_cast<size_t>(arena - 1)];
    info.arena = static_cast<uint8_t>(arena);
    info.x0 = net::kWorldSize / 2 + arenaRect.x * 100;
    info.z0 = net::kWorldSize / 2 + arenaRect.z * 100;
    info.dx = arenaRect.dx * 100;
    info.dz = arenaRect.dz * 100;
  } else {
    info.dx = info.dz = net::kWorldSize;
  }
  return info;
}

// the original server (file address): counters per cause; team counters only in team combat.
void applyExitCause(uint8_t cause, Stats& first, Stats* second, int teamFirst, int teamSecond, bool teamCombat,
                    net::TeamScores& teams) {
  auto team = [&](int teamIndex) -> net::TeamScore* {
    return teamCombat && teamIndex >= 0 && teamIndex < 4 ? &teams.team[teamIndex] : nullptr;
  };
  using namespace net;
  switch (cause) {
    case CauseCrash:
      ++first.crashes;
      if (auto* score = team(teamFirst)) ++score->crashes;
      break;
    case CauseMutual:  // both stations kills and downed, both teams
      ++first.kills;
      ++first.downed;
      if (second) {
        ++second->kills;
        ++second->downed;
      }
      if (auto* score = team(teamFirst)) {
        ++score->kills;
        ++score->losses;
      }
      if (auto* score = team(teamSecond)) {
        ++score->kills;
        ++score->losses;
      }
      break;
    case CauseKilled:
      ++first.kills;
      if (second) ++second->downed;
      if (auto* score = team(teamFirst)) ++score->kills;
      if (auto* score = team(teamSecond)) ++score->losses;
      break;
    case CauseCrash2:
      ++first.crashes;
      break;
    case CauseDownedTeam:
      ++first.downed;
      // **assumption** A210: the original indexes the team table here one slot further than in the other causes
      // (city * 4 + 4 instead of (city - 1) * 4 + 4); OpenSARAC counts the own team
      if (auto* score = team(teamFirst)) ++score->losses;
      break;
    case CauseDowned:
    case CauseDowned2:
    case CauseDowned3:
      ++first.downed;
      break;
    default:
      break;
  }
}

}  // namespace sarac::server
