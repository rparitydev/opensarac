// Savegame (OpenSARAC's own text format; the original per-player file "<name>.nmhv" is not decoded yet,
// see docs/formats/savegame.md). One file per agent name.
#pragma once
#include <filesystem>
#include <optional>
#include <string>

#include "game/shop.h"

namespace sarac {

struct SaveGame {
  std::string name;
  int mode = 1;          // GameMode value
  int homeCity = 1;      // SEL_CITY id (1 Passage, 2 Gabriel, 3 Janus, 4 Demeter)
  Player player;
  std::vector<std::pair<int, int>> deviceDamage;  // (slot, damage in 1/10000) of the standard devices
  struct ArmorEntry { int slot = 0, itemId = 0, damage = 0, upgrades = 0; };  // upgrades: bit mask of levels
  std::vector<ArmorEntry> armor;                  // installed armor plates (layer 1)
  struct TankEntry { int slot = 0, itemId = 0, fill = 0, damage = 0; };
  std::vector<TankEntry> tanks;                   // installed oxygen / power tanks (layer 1)
  bool hasTanks = false;                          // "tanks" line present (saves from before life support: no)
};

bool writeSave(const std::filesystem::path& file, const SaveGame& s);
std::optional<SaveGame> readSave(const std::filesystem::path& file);
// Safe file name for an agent name (non-alphanumerics -> '_').
std::string saveFileName(const std::string& agentName);

}  // namespace sarac
