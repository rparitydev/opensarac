// The kinds of the transport ship messages (the original server_TRANSPORT), with the numbers of the network form:
// the client's reports to the server (TransportReport, also what the world reports going out: TransportShipReport)
// and the server's news of the ships (TransportInfo). docs/protocol.md
#pragma once
#include <cstdint>

namespace sarac {

// client -> server
enum class TransportReportKind : uint8_t {
  Call = 0,     // send a ship from a refinery to a city (0x6D FUN_004ad1a0)
  WayTime = 1,  // the way time in ms, the answer to WayTimeWanted (0x6F FUN_004ad1d0)
  Hit = 2,      // a hit on a ship, value = damage points (0x6B FUN_004ad170)
  Mine = 3,     // a ship ran into a mine, mine = the server's mine (0x99 FUN_004adbe0)
  Arrived = 4,  // the ship arrived in the city, only the owner's client (0x7A FUN_004ad2e0)
  ListAll = 5,  // send me all ships (0x68 FUN_004ad150)
};

// server -> client
enum class TransportInfoKind : uint8_t {
  Started = 0,              // 0x6A
  Listed = 1,               // 0x69
  WayTimeWanted = 2,        // 0x6E, only the id
  Attacked = 3,             // 0x9F, only the id
  Destroyed = 4,            // 0x6C, only the id
  DestroyedByReceiver = 5,  // 0x78, the id and the cargo it drops
};

constexpr uint8_t toByte(TransportReportKind kind) { return static_cast<uint8_t>(kind); }
constexpr uint8_t toByte(TransportInfoKind kind) { return static_cast<uint8_t>(kind); }

}  // namespace sarac
