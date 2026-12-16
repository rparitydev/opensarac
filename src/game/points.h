// Points ("Punkte", Player +0x3C4) and their prizes, docs/gameplay/11_economy_points.md. CITY\RANKS.GX$ (loader FUN_004c4d00): the 13
// rank lines "<name> <points> c1 c2 c3 c4 c5 c6 <double> c8 c9" (table DAT_00642a70, 0x30 bytes per rank) and the prize
// lines Level1..5 (4 values), Maat (2), BeaconPrize, Transport (3), RemoteStructure (8), MissionMaterial,
// AnimalKill (6), FishInNet. FUN_004c3920(event, index, expel) adds FUN_004c5250(event, index) (clamped at 0) in the
// single player (with VNet the server gets FUN_004ad8c0 instead); expel != 0 first calls FUN_004bfd10 (home city lost).
#pragma once
#include <array>
#include <functional>
#include <string>
#include <vector>

namespace sarac {
class Vfs;

struct PrizeTable {
  struct RankRow {
    std::string name;            // +0x00 (underscores -> spaces, FUN_004c4d00; "Maat " keeps its space)
    long points = 0;             // +0x04 threshold
    std::array<int, 6> c{};      // +0x08 .. +0x1C (columns 3..8 of the line)
    double factor = 0;           // +0x20 (double column)
    std::array<int, 2> d{};      // +0x28 / +0x2C (last two columns)
  };
  std::vector<RankRow> ranks;
  std::array<std::array<int, 4>, 5> level{};   // DAT_00642ce0.. (Level1..Level5)
  std::array<int, 2> maat{};                   // DAT_00642d58 / d5c
  int beacon = 0;                              // DAT_00642d8c
  std::array<int, 3> transport{};              // DAT_00642d4c..
  std::array<int, 8> remote{};                 // DAT_00642d60..
  int missionMaterial = 0;                     // DAT_00642d88
  std::array<int, 6> animalKill{};             // DAT_00642d34..
  int fishInNet = 0;                           // DAT_00642d84
};

PrizeTable loadPrizes(const Vfs& vfs);
int rankOf(const PrizeTable& t, long points);   // FUN_004c5230 (highest rank whose threshold <= points)

// FUN_004c5250 event codes (ECX) used by the single player code
enum PointEvent {
  kPtBeaconOwnCityWar = 2,   // rank c[3] (+0x14): beacon of the docked city sold while it is at war (FUN_004f1320)
  kPtBeaconOwnCity = 3,      // rank c[4] (+0x18): beacon of the docked city sold
  kPtBeaconPrize = 4,        // BeaconPrize: beacon of a city at war with the docked one
  kPtMaatEnemy = 5,          // Maat[0]: police boat of a city at war / that banned the player destroyed
  kPtMaatNeutral = 6,        // Maat[1]: police boat of another city destroyed
  kPtMaatOwn = 7,            // -Maat[0]: police boat of the home city destroyed (and expelled)
  kPtMissionMaterial = 0x1A, // mission goods sold (FUN_004f1320 -> FUN_0047f0e0)
  kPtAnimalKill = 0x1F,      // AnimalKill[index] (FUN_00402870: index = TrupIndex - 60)
  kPtFishInNet = 0x20,       // FishInNet * count (FUN_00405180)
};
// FUN_004c5250: all 0x21 cases (index = rank for the rank columns, level - 1 for Level, table index otherwise)
long prize(const PrizeTable& t, int event, int index);
// FUN_004c3920: single player points += prize, below 0 -> 0. With VNet (DAT_005c6010) FUN_004ad8c0 sends the event to
// the server instead (0x90, expel in bit 7) and the server's 0x91 sets the points: set pointsSink() while online
// (events > 0x1E are not sent: the server's the original server rejects them, AnimalKill / FishInNet)
using PointsSink = std::function<void(int event, int index, bool expel)>;
PointsSink& pointsSink();
void awardPoints(long& points, const PrizeTable& t, int event, int index, bool expel = false);

}  // namespace sarac
