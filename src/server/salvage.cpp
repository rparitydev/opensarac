#include "server/salvage.h"

#include <filesystem>
#include <fstream>
#include <sstream>

namespace sarac::server {

bool SalvageRules::load(const std::string& dir, std::string* err) {
  const std::filesystem::path p = std::filesystem::path(dir) / "salvage.cfg";
  std::ifstream in(p);
  if (!in) {
    if (err) *err = "salvage rules missing: " + p.string();
    return false;
  }
  SalvageRules r;
  std::string line;
  while (std::getline(in, line)) {
    if (const size_t c = line.find(';'); c != std::string::npos) line.resize(c);
    std::istringstream ss(line);
    std::string key;
    int v = 0;
    if (!(ss >> key >> v)) continue;
    if (key == "SalvageReach") r.salvageReach = v;
    else if (key == "LostKept") r.lostKept = v;
    else if (key == "LostSeconds") r.lostSeconds = v;
    else if (key == "CarcassItems") {
      r.carcassFirst = v;
      if (!(ss >> r.carcassLast)) r.carcassLast = v;
    } else if (key == "CarcassPerMinute") r.carcassPerMinute = v;
    else if (key == "CombatRenewMs") r.combatRenewMs = v;
  }
  if (r.salvageReach <= 0 || r.lostKept <= 0 || r.lostSeconds <= 0 || r.carcassPerMinute < 0 || r.combatRenewMs <= 0 ||
      r.carcassLast < r.carcassFirst) {
    if (err) *err = "salvage rules incomplete: " + p.string();
    return false;
  }
  *this = r;
  return true;
}

}  // namespace sarac::server
