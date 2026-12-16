// City definitions CITY\*.CI$ (text). Parser in the original: FUN_004212a0.
// Placement (confirmed via BETON terrain cells): city corner = cell (X, Z); world corner
// x = (X - 512) * 4096, z = (512 - Z) * 4096; object offsets are a*100, b*100 world units from
// the corner (+z towards smaller rows); direction (dx, dz) with 1024 = 1.0.
#pragma once
#include <array>
#include <optional>
#include <string>
#include <vector>

namespace sarac {
class Vfs;

struct CityObject {
  std::string file;   // e.g. "object\\gabriel\\1\\gor1.ob"
  int flag = 0;       // first number (stored as byte, meaning open)
  int ox = 0, oz = 0; // offset in world units (file value * 100)
  int dirX = 0, dirZ = 1024;
  bool hasDock = false;
  int dock[3] = {0, 0, 0};  // first "Docking (x,y,z)" gate: relative to the object, world units
  std::vector<std::array<int, 3>> docks;
  std::vector<std::array<int, 3>> teleports;  // "Teleport (..) (..)" landing pads (FUN_00420fc0, TELEPORT object)  // all gates ("Docking (..) (..)", FUN_004212a0 -> FUN_00420400)
};

struct City {
  std::string name;
  int cellX = 0, cellZ = 0, cellDX = 0, cellDZ = 0;
  int mapX = 0, mapZ = 0;
  int menuOrg[3] = {0, 0, 0};  // absolute world position (file value * 100), camera of the city screen
  int menuDir[3] = {0, -1024, 0};
  std::vector<CityObject> objects;
};

std::optional<City> loadCity(const Vfs& vfs, const std::string& ciName);  // e.g. "CITY\\GABRIEL.CIT"
std::vector<City> loadAllCities(const Vfs& vfs);  // Gabriel, Janus, Demeter, Passage, Pirate, Pirate2

}  // namespace sarac
