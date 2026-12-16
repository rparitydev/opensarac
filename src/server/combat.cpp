#include "server/combat.h"

namespace sarac::server {

net::GameInfo gameInfo(int gameMode, int arena) {
  net::GameInfo g;
  g.gameMode = static_cast<uint8_t>(gameMode);
  if (gameMode == kTeamCombat || gameMode == kFreeForAll) {
    if (arena < 1 || arena > 10) arena = 1;  // original: unknown arena -> arena 1
    const ArenaRect& a = kArenas[static_cast<size_t>(arena - 1)];
    g.arena = static_cast<uint8_t>(arena);
    g.x0 = net::kWorldSize / 2 + a.x * 100;
    g.z0 = net::kWorldSize / 2 + a.z * 100;
    g.dx = a.dx * 100;
    g.dz = a.dz * 100;
  } else {
    g.dx = g.dz = net::kWorldSize;
  }
  return g;
}

// the original server (file address): counters per cause; team counters only in team combat.
void applyExitCause(uint8_t cause, Stats& first, Stats* second, int teamFirst, int teamSecond, bool teamCombat,
                    net::TeamScores& teams) {
  auto team = [&](int t) -> net::TeamScore* { return teamCombat && t >= 0 && t < 4 ? &teams.team[t] : nullptr; };
  using namespace net;
  switch (cause) {
    case CauseCrash:
      ++first.crashes;
      if (auto* t = team(teamFirst)) ++t->crashes;
      break;
    case CauseMutual:  // both stations kills and downed, both teams
      ++first.kills;
      ++first.downed;
      if (second) {
        ++second->kills;
        ++second->downed;
      }
      if (auto* t = team(teamFirst)) { ++t->kills; ++t->losses; }
      if (auto* t = team(teamSecond)) { ++t->kills; ++t->losses; }
      break;
    case CauseKilled:
      ++first.kills;
      if (second) ++second->downed;
      if (auto* t = team(teamFirst)) ++t->kills;
      if (auto* t = team(teamSecond)) ++t->losses;
      break;
    case CauseCrash2:
      ++first.crashes;
      break;
    case CauseDownedTeam:
      ++first.downed;
      // **assumption** A210: the original indexes the team table here one slot further than in the other causes
      // (city * 4 + 4 instead of (city - 1) * 4 + 4); OpenSARAC counts the own team
      if (auto* t = team(teamFirst)) ++t->losses;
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
