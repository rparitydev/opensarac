#include "core/city.h"

#include <cstdio>
#include <cstring>
#include <sstream>

#include "core/textfile.h"
#include "core/vfs.h"

namespace sarac {

std::optional<City> loadCity(const Vfs& vfs, const std::string& ciName) {
  auto lines = loadTextLines(vfs, ciName);
  if (!lines) return std::nullopt;
  City c;
  for (const std::string& raw : *lines) {
    std::istringstream ss(raw);
    std::string key;
    ss >> key;
    if (key == "Name") {  // FUN_004212a0: '_' -> ' ' from the second character on (+0x121)
      ss >> c.name;
      for (size_t k = 1; k < c.name.size(); ++k)
        if (c.name[k] == '_') c.name[k] = ' ';
    }
    else if (key == "X") ss >> c.cellX;
    else if (key == "Z") ss >> c.cellZ;
    else if (key == "DX") ss >> c.cellDX;
    else if (key == "DZ") ss >> c.cellDZ;
    else if (key == "MAPX") ss >> c.mapX;
    else if (key == "MAPZ") ss >> c.mapZ;
    else if (key == "MenuOrg" || key == "MenuDir") {
      std::string rest;
      std::getline(ss, rest);
      int v[3] = {0, 0, 0};
      std::sscanf(rest.c_str(), " ( %d , %d , %d )", &v[0], &v[1], &v[2]);
      for (int i = 0; i < 3; ++i) (key == "MenuOrg" ? c.menuOrg : c.menuDir)[i] = key == "MenuOrg" ? v[i] * 100 : v[i];
    }
    else if (key == "Object") {
      CityObject o;
      int a = 0, b = 0;
      ss >> o.file >> o.flag >> a >> b;
      o.ox = a * 100;
      o.oz = b * 100;
      std::string rest;
      std::getline(ss, rest);
      if (auto p = rest.find('('); p != std::string::npos)
        std::sscanf(rest.c_str() + p, "( %d , %d )", &o.dirX, &o.dirZ);
      if (auto p = rest.find("Docking"); p != std::string::npos) {
        for (size_t q = rest.find('(', p); q != std::string::npos; q = rest.find('(', q + 1)) {
          std::array<int, 3> g{};
          if (std::sscanf(rest.c_str() + q, "( %d , %d , %d )", &g[0], &g[1], &g[2]) == 3) o.docks.push_back(g);
        }
        o.hasDock = !o.docks.empty();
        if (o.hasDock) for (int k = 0; k < 3; ++k) o.dock[k] = o.docks[0][size_t(k)];
      }
      if (auto p = rest.find("Teleport"); p != std::string::npos)
        for (size_t q = rest.find('(', p); q != std::string::npos; q = rest.find('(', q + 1)) {
          std::array<int, 3> g{};
          if (std::sscanf(rest.c_str() + q, "( %d , %d , %d )", &g[0], &g[1], &g[2]) == 3) o.teleports.push_back(g);
        }
      c.objects.push_back(std::move(o));
    }
  }
  return c;
}

std::vector<City> loadAllCities(const Vfs& vfs) {
  std::vector<City> out;
  // FUN_00474b00 loads six cities into DAT_00639700[0..5]: passage, gabriel, janus, demeter, pirate, pirate2. OpenSARAC
  // keeps its own index order for the first four (0 Gabriel, 1 Janus, 2 Demeter, 3 Passage) and appends the pirates
  // (4 Pirate, 5 Pirate2 = SEL ids 5 / 6)
  for (const char* n : {"CITY\\GABRIEL.CIT", "CITY\\JANUS.CIT", "CITY\\DEMETER.CIT", "CITY\\PASSAGE.CIT",
                        "CITY\\PIRATE.CIT", "CITY\\PIRATE2.CIT"})
    if (auto c = loadCity(vfs, n)) out.push_back(std::move(*c));
  return out;
}

}  // namespace sarac
