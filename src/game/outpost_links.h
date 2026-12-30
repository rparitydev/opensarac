// The world's side of the outposts (game/outposts.h holds the data and the rules shared with the server): the object
// instances of their parts, the refusal message shown once per approach (FUN_0051b830), the control box launch
// waiting for the server's echo (CITY_CONTROL_BOX +0xBC) and the outgoing messages (A262).
#pragma once
#include <array>
#include <string>
#include <vector>

#include "render/raster.h"
#include "game/outposts.h"
#include "game/shop.h"

namespace sarac {

// A262: online the outposts are the server's. kind 0 = launch request (0x42 FUN_005121f0: the box stays in the
// weapon bay until the server's echo), 1 = arrived (0x44 FUN_0051d8c0), 2 = own direct hit (0x46 FUN_0051bce0);
// explosions of lying mines are dealt by the server (0xA2 not sent)
struct OutpostNet { int kind = 0, outpost = 0, platform = 0, city = 0, damage = 0; Vec3 pos; std::array<int, 3> dir{}; };

struct OutpostLaunch { int outpost = -1, platform = 0, city = 0; };  // CITY_CONTROL_BOX +0xBC (waiting for 0x42)

struct OutpostLinks {
  std::vector<std::vector<int>> platformInst;  // instance index per platform
  std::vector<std::vector<int>> gunInst;       // instance index per gun
  std::vector<int> buildingInst;               // instance index of the building
  int warned = -1;                             // outpost whose refusal message (FUN_0051b830) was shown
  std::string warnText;
  OutpostLaunch pending;
  std::vector<OutpostNet> out;
  // the refusal `msg` at outpost `oi`: true when it is to be shown (a new outpost or another text); remembers it
  bool warnOnce(int oi, const std::string& msg);
};

// the savegame entry of outpost `oi` (its boxes) replaced or added
void recordOutpostBoxes(std::vector<Player::OutpostState>& v, int oi, const Outpost& o);

}  // namespace sarac
