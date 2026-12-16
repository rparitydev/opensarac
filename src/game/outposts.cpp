#include "game/outposts.h"

#include <sstream>

#include "core/textfile.h"

namespace sarac {

bool loadOutposts(const Vfs& vfs, std::vector<Outpost>& out) {
  out.clear();
  auto lines = loadTextLines(vfs, "CITY\\REMOTE.TXT");
  if (!lines) return false;
  Outpost* cur = nullptr;
  for (std::string l : *lines) {
    for (char& c : l)  // the original tokenizer also splits at "(),"
      if (c == '(' || c == ')' || c == ',' || c == '\t') c = ' ';
    std::istringstream ss(l);
    std::string k;
    if (!(ss >> k)) continue;
    if (k == "Remote") {
      if (out.size() >= 12) { cur = nullptr; continue; }  // DAT_00643964: 12 slots
      out.push_back({});
      cur = &out.back();
      continue;
    }
    if (!cur) continue;
    Outpost& o = *cur;
    if (k == "End") { cur = nullptr; continue; }
    if (k == "SupplyShop") o.kind = Outpost::SupplyShop;
    else if (k == "Repair") o.kind = Outpost::Repair;
    else if (k == "Upgrade") o.kind = Outpost::Upgrade;
    else if (k == "X") { int v = 0; ss >> v; o.x = (v - 0x200) * 0x1000; }
    else if (k == "Z") { int v = 0; ss >> v; o.z = (0x200 - v) * 0x1000; }
    else if (k == "DX") { int v = 0; ss >> v; o.sizeX = v << 12; }
    else if (k == "DZ") { int v = 0; ss >> v; o.sizeZ = v << 12; }
    else if (k == "Object") {
      OutpostPart& b = o.building;
      int a = 0, c = 0;
      ss >> b.model >> a >> c >> b.dirX >> b.dirZ;
      b.x = o.x + a * 100;
      b.z = o.z + c * 100;
      std::string d;
      if (ss >> d && d == "Docking")
        for (int px, py, pz; ss >> px >> py >> pz;) o.docking.push_back({px, py, pz});
    } else if (k == "Platform" && o.platforms.size() < 8) {
      OutpostPart p;
      int a = 0, c = 0;
      ss >> p.model >> p.modelBox >> a >> c >> p.dirX >> p.dirZ;
      p.x = o.x + a * 100;
      p.z = o.z + c * 100;
      o.platforms.push_back(p);
    } else if (k == "EnergyGun" && o.guns.size() < 8) {
      if (o.platforms.empty()) continue;  // "There is no control box for EnergyGun"
      OutpostPart g;
      int a = 0, c = 0;
      ss >> g.model >> a >> c >> g.dirX >> g.dirZ;
      g.x = o.x + a * 100;
      g.z = o.z + c * 100;
      g.platform = int(o.platforms.size()) - 1;
      o.guns.push_back(g);
    }
  }
  return !out.empty();
}

int outpostOwner(const Outpost& o) {
  int owner = 0;
  for (const OutpostPart& p : o.platforms) {
    if (p.box == 0) return 0;
    if (owner == 0) owner = p.box;
    if (p.box != owner) return 0;
  }
  return owner;
}

int placeControlBox(Outpost& o, int place, int city, bool stopped) {
  if (place < 0 || place >= int(o.platforms.size())) return 236;
  if (o.platforms[size_t(place)].box != 0) return 237;
  if (!stopped) return 140;
  o.platforms[size_t(place)].box = city;  // World: reset, the box flies there first (OWN_CONTROL_BOX_WEAPON)
  return 0;
}

bool inOutpostGunZone(const Outpost& o, double x, double z) {
  return o.x - kOutpostGunZone < x && x < o.x + kOutpostGunZone + o.sizeX && o.z - kOutpostGunZone < z &&
         z < o.z + kOutpostGunZone + o.sizeZ;
}

bool damageControlBox(Outpost& o, int place, int damage) {
  if (place < 0 || place >= int(o.platforms.size()) || o.platforms[size_t(place)].box == 0) return false;
  OutpostPart& p = o.platforms[size_t(place)];
  if (p.boxDamage < kControlBoxMaxDamage) {
    p.boxDamage += damage;
    return false;
  }
  p.box = 0;  // FUN_0051be40: +0x44 = 0, FUN_0051bc50(0) -> the slot object +0x3C again
  p.boxDamage = 0;
  return true;
}

std::vector<OutpostMissionEvent> checkOutpostMissions(const std::vector<int>& boxes, int home, int& recapture,
                                                      int& conquest) {
  std::vector<OutpostMissionEvent> ev;
  for (int c = 1; c <= 4; ++c) {
    int n = 0;
    for (int b : boxes) n += b == c;
    const int all = int(boxes.size());
    if (n == all && recapture) {
      ev.push_back({recapture, false});
      recapture = 0;
    }
    if (n == 0) continue;
    if ((n == all || n < 5) && conquest) {
      ev.push_back({conquest, false});
      conquest = 0;
    }
    if (n == all) continue;
    if (home && !recapture) {
      recapture = home;
      ev.push_back({home, true});
    }
    if (n > 4 && c != home && !conquest) {
      conquest = c;
      ev.push_back({c, true});
    }
  }
  return ev;
}

int outpostPlacePoints(int playerCity, int boxCity, int home, bool recapture, bool conquest) {
  if (playerCity == 0 || playerCity != boxCity) return -1;
  if (playerCity == home) return recapture ? 0x19 : 0x12;
  return conquest ? 0x18 : 0x10;
}

int outpostDestroyPoints(int playerCity, int boxCity, int home, bool* expel) {
  if (expel) *expel = false;
  if (playerCity == boxCity) {
    if (expel) *expel = true;
    return playerCity == home ? 0x14 : 0x13;
  }
  if (playerCity == 0 || playerCity != home) return 0x0F;
  return 0x11;
}

}  // namespace sarac
