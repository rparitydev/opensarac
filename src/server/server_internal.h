// Shared by the parts of the server (server*.cpp): file-local limits and helpers. Not part of the interface.
#pragma once

#include <cstdint>
#include <cstddef>

#include "render/raster.h"
#include "net/protocol.h"
#include "server/server.h"

namespace sarac::server {

inline constexpr int64_t kSalaryGapMs = 5000;  // own (A249): longest gap between two reports counted for the salary
// A215, own plausibility margins for the end of a weapon (0x0F): the client's report interval grows by 20 ms
// up to 1000 ms (Net_SendStatus); a weapon's last report is kept a minute (any flight ends earlier: range <= 50000 cm at
// >= 3000 cm/s, the net about 15 s); 3000 cm slack like the mine launch; at most so many relayed entries per receiver
inline constexpr int64_t kStatusGapMs = 1000;
inline constexpr int64_t kWeaponSeenMs = 60000;
inline constexpr int64_t kWeaponEndSlack = 3000;
// A215: a leaving player's torpedo copy flies on at the receivers at most so long after his last report
// (they drop a silent station after 4000 ms, Client::pruneOthers / RemoteSubs::kDropMs, and its copies explode)
inline constexpr int64_t kWeaponLeftMs = 4000;
inline constexpr size_t kMaxWeaponsShown = 4096;

// the original server: city, CityFlags & 0x3F, BeaconFlags
inline net::PlayerInfo playerInfo(const Server::Session& s) {
  return {s.station, static_cast<uint8_t>(s.player.city), static_cast<uint8_t>(s.player.cityFlags & 0x3F),
          static_cast<uint8_t>(s.player.beaconFlags & 0xFF), s.player.name, static_cast<uint8_t>(s.player.rank)};
}

// a net position inside the world (0..kWorldSize): reports outside it (forged / garbage) take no part in the police
inline bool netInWorld(const int32_t p[3]) {
  using net::kWorldSize;
  return p[0] >= 0 && p[0] < kWorldSize && p[2] >= 0 && p[2] < kWorldSize;
}
inline Vec3 worldOfNet(const int32_t p[3]) {
  using net::kWorldSize;
  const int32_t h = kWorldSize / 2;
  return Vec3{float(p[0] >= h ? p[0] - kWorldSize : p[0]), float(p[1]), float(p[2] >= h ? p[2] - kWorldSize : p[2])};
}

}  // namespace sarac::server
