// Combat rules of the server: arenas, statistics per exit cause (as in the original server), team
// counters (losses, kills, crashes, members; sent every 20 s as 0x7E in team combat only). docs/server.md
#pragma once
#include <array>
#include <cstdint>

#include "net/protocol.h"

namespace sarac::server {

constexpr int kTeamCombat = 1, kFreeForAll = 2;  // game types (original game-type table)
constexpr int64_t kTeamScoresMs = 20000;         // original: every 20 s

// Arena n (1..10) in m relative to the world centre: x, z, dx, dz (original arena table; arena 1 = world centre).
struct ArenaRect { int x, z, dx, dz; };
constexpr std::array<ArenaRect, 10> kArenas = {{{-1000, -1000, 2000, 2000}, {-2000, -2000, 2000, 2000},
                                                {0, -2000, 2000, 2000},     {2000, -2000, 2000, 2000},
                                                {-2000, 0, 2000, 2000},     {0, 0, 2000, 2000},
                                                {2000, 0, 2000, 2000},      {-2000, 2000, 2000, 2000},
                                                {0, 2000, 2000, 2000},      {2000, 2000, 2000, 2000}}};
// Game info for a game type and arena: combat games get the arena in world cm, the full game the whole world.
net::GameInfo gameInfo(int gameMode, int arena);

// Statistics of one player (record kills, downed, crashes).
struct Stats { int kills = 0, downed = 0, crashes = 0; };
// Effect of an exit cause. first = shooter (or the reporter without shooter), second = the reporter.
// teamFirst/teamSecond = team index 0..3 or -1; teams are only counted in team combat.
void applyExitCause(uint8_t cause, Stats& first, Stats* second, int teamFirst, int teamSecond, bool teamCombat,
                    net::TeamScores& teams);

}  // namespace sarac::server
