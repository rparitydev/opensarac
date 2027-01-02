// How the player stands with a city, as the point rules read it (shared by the client and the server)
#pragma once

namespace sarac {

struct CityStanding {
  bool atWar = false;   // the player's home is at war with the city (FUN_004c3760 -> FUN_00422540)
  bool banned = false;  // the player is expelled from the city (FUN_004bfcb0, Player +0x3C2 bit city - 1)
};

}  // namespace sarac
