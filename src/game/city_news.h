#pragma once
// City news channels 990..993 (Radio_FillNews FUN_0041f8a0): the lines of city c's notice board, rebuilt on every
// fill. Sources in the original order; most come from the server online (missions, attacks, structure missions).
#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace sarac {

struct CityNewsInput {
  std::function<std::string(int)> text;             // TEXTS.GX$
  std::array<std::string, 7> cityName{};            // city +0x120 of DAT_006396fc[1..6]
  std::function<bool(int a, int b)> atWar;          // City_AtWar FUN_00422540: city[b] +0x167 + a
  int beaconPrize = 0;      // DAT_00642d8c (BeaconPrize)
  int transportPrize = 0;   // DAT_00642d50 (Transport[1])
  int strategicPrize = 0;   // DAT_00642d7c (RemoteStructure[7])
  int structurePrize = 0;   // DAT_00642d78 (RemoteStructure[6])
  // Missions.cpp DAT_006398c4 {key = city, id, price, amount} (FUN_0047f2c0)
  struct Mission { int city = 0; std::string item; int amount = 0; };
  std::vector<Mission> missions;
  // outposts DAT_00643964 (FUN_0051d140): +8 owner, +0x70 attacked (server 0xA? FUN_004a89f0), +0x64 / +0x68 city of the
  // (strategic) structure mission; refineries DAT_0064372c (FUN_00519370): owner, +0x160 attacked (FUN_004a88a0);
  // transports DAT_0064eacc (FUN_00552e70): +0x2B8 city, +0x2D0 attacked (FUN_004a8d60), running = FUN_005516d0
  struct Outpost { int owner = 0; std::string square; int64_t attackedMs = 0; int strategicCity = 0, structureCity = 0; };
  struct Refinery { int city = 0; std::string square; int64_t attackedMs = 0; };
  struct Transport { int city = 0; std::string square; int64_t attackedMs = 0; bool running = true; };
  std::vector<Outpost> outposts;
  std::vector<Refinery> refineries;
  std::vector<Transport> transports;
  int64_t nowMs = 0;        // DAT_00640e74
  bool japanese = false;    // DAT_00639754 == 1: arguments swapped (259, 268)
};

struct CityNews {
  std::vector<std::string> lines;
  int64_t newestAttackMs = 0;  // DAT_00603b70: the news are rebuilt 120 s after the newest shown attack
};

// city 1..4 (channel - 0x3DD); others give nothing
CityNews cityNews(int city, const CityNewsInput& in);

}  // namespace sarac
