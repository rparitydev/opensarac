#include "server/salvage.h"

#include <filesystem>
#include <fstream>
#include <sstream>

namespace sarac::server {

bool SalvageRules::load(const std::string& dir, std::string* err) {
  const std::filesystem::path path = std::filesystem::path(dir) / "salvage.cfg";
  std::ifstream in(path);
  if (!in) {
    if (err) *err = "salvage rules missing: " + path.string();
    return false;
  }
  SalvageRules rules;
  std::string line;
  while (std::getline(in, line)) {
    if (const size_t comment = line.find(';'); comment != std::string::npos) line.resize(comment);
    std::istringstream ss(line);
    std::string key;
    int value = 0;
    if (!(ss >> key >> value)) continue;
    if (key == "SalvageReach") rules.salvageReach = value;
    else if (key == "LostKept") rules.lostKept = value;
    else if (key == "LostSeconds") rules.lostSeconds = value;
    else if (key == "CarcassItems") {
      rules.carcassFirst = value;
      if (!(ss >> rules.carcassLast)) rules.carcassLast = value;
    } else if (key == "CarcassPerMinute") rules.carcassPerMinute = value;
    else if (key == "CombatRenewMs") rules.combatRenewMs = value;
  }
  if (rules.salvageReach <= 0 || rules.lostKept <= 0 || rules.lostSeconds <= 0 || rules.carcassPerMinute < 0 ||
      rules.combatRenewMs <= 0 || rules.carcassLast < rules.carcassFirst) {
    if (err) *err = "salvage rules incomplete: " + path.string();
    return false;
  }
  *this = rules;
  return true;
}

}  // namespace sarac::server
