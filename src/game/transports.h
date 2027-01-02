#pragma once
// Transport ships (TRANSPORT_SHIP, Transpor.cpp): route, flight phases and reports of the ships that carry refinery
// goods to a city gate. The world starts them (model, light cones, ident), damages and destroys them; this class owns
// the ships and moves them through the world context (terrain, cities, gates, clock, messages, sound).

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>
#include "game/transport_message.h"
#include "game/world_context.h"

namespace sarac {

struct Refinery;

// TRANSPORT_SHIP (Transpor.cpp, FUN_005514f0 phases +0x2BC, FUN_005516d0 motion): twelve phases from the refinery's
// dock to the city's third gate, drawn with their route points and durations in docs/gameplay/13_refineries.md (13.8
// Transport ship); after phase 12 the ship and its goods copy are deleted (FUN_00552a50)
// TRANSPORT_SHIP (Transpor.cpp, vtable 0x595E90). The route comes from the constructor FUN_00550740 and FUN_00552100:
// positions in cm, directions (x, 0, z) 1024 long. The original's names of the fields stay at the end of each
// comment.
struct TransportShip {
  Vec3 pos;
  float yaw = 0;        // heading of the forward row +0x80 (always horizontal)
  float elapsedMs = 0;  // game time since the start; the phase follows from it (+0x2C8)
  int phase = 1;        // +0x2BC (FUN_005514f0)
  int refinery = -1, citySel = 0;  // start refinery, destination city 1..6
  // scene object with the destination gate and the gate in it (the city's third gate, +0x2C0 / +0x2C4)
  int gateObject = -1, gateIndex = -1;
  bool gateOpened = false;  // the gate was opened in phase 12 (+0x2B0)
  int damage = 0, id = 0;  // +0x2D8 / 10000 (hit points, maximum +0x2D4 = DAT_005ddb48 = 600)
  std::string city;
  std::array<int, 3> dockPoint{};   // where the ship hangs at the refinery's dock in phase 3 (L, +0x20C)
  std::array<int, 3> dockDir{};     // the refinery's direction, the heading at the dock (dir, +0x218)
  std::array<int, 3> holdPoint{};   // 2000 in front of the dock: arrival from above, start of departure (H0, +0x224)
  std::array<int, 3> cityWaypoint{};  // dock point clamped into the city rectangle + 40000, ground + 2000 (W1, +0x230)
  std::array<int, 3> cityWaypointWrapped{};  // the same in the torus copy next to the refinery (W1w, +0x23C)
  std::array<int, 3> departDir{};   // hold point -> city waypoint (D1, +0x248)
  std::array<int, 3> gateStart{};   // in front of the gate at gate height, start of the entry (P2, +0x254)
  std::array<int, 3> gateEnd{};     // 1100 in front of the gate centre, end of the entry (G, +0x260)
  std::array<int, 3> approachDir{};  // city waypoint -> gate start (D2, +0x26C)
  std::array<int, 3> gateDir{};     // into the gate, against the gate's normal (gd, +0x278)
  // durations of the route phases 5..11 in ms
  int turnOutMs = 0;       // 5: turn to the departure direction and climb to ground + 4500 (T5, +0x284)
  int cruiseMs = 0;        // 6: flight to the city waypoint at 1805 cm/s (T6, +0x2A0)
  int climbMs = 0;         // 7: climb by 20000 at the city waypoint (T7, +0x2A4)
  int turnToGateMs = 0;    // 8: turn to the approach direction (T8, +0x288)
  int approachMs = 0;      // 9: flight to the gate start at ground + 22000 (T9, +0x28C)
  int descendMs = 0;       // 10: descent to the gate height (T10, +0x290)
  int turnIntoGateMs = 0;  // 11: turn into the gate (T11, +0x2A8)
  int turnOutRate = 0;     // phase 5 turn rate, units of 1024 per turn and second (+0x294)
  double climbOutCmPerMs = 0;  // phase 5 height change, cm/ms, down positive (+0x298)
  std::vector<std::pair<int, int>> goods;  // +0x2DC: copy of the refinery contents (catalogue id, units)
  bool net = false, own = false;  // a ship of the server / +0x304 == 1 (the receiver's ship)
  int64_t attackedMs = 0;  // +0x2D0: game time of the last 0x9F (FUN_004a8d60), city news text 556 (FUN_00552e70)
  std::vector<uint32_t> minesReported;  // server mines reported for this ship (0x99 once per mine)
};

// the reports for the server: 0x6B hit (value = points), 0x99 mine (mine = server mine id), 0x7A arrived
struct TransportShipReport {
  TransportReportKind kind = TransportReportKind::Hit;
  uint16_t id = 0;
  int value = 0;
  uint32_t mine = 0;
};

class Transports {
 public:
  explicit Transports(const WorldContext& ctx) : ctx_(ctx) {}

  std::vector<TransportShip> ships;
  std::vector<TransportShipReport> out;
  const SceneModel* model = nullptr;  // object\refinery\transpor\transp.ob, loaded with the first ship
  bool away = false;                  // advanceTransports: no mine contacts on the skipped way

  // FUN_00550740 / FUN_00552100 for a ship with refinery, goods and city set: destination city, the third gate of the
  // city (FUN_004222b0(2, ..)), the route points and the phase times. false = the city has no such gate
  bool planRoute(TransportShip& ship, const Refinery& refinery) const;
  // FUN_005516d0 with the phase of FUN_005514f0 for all ships; mineContacts(i) runs for a server ship from phase 4
  // (lying-mine contacts, not on a skipped way); empty = none
  void update(float dt, const std::vector<Refinery>& refineries, const std::function<void(size_t)>& mineContacts);

  int wayMs(uint16_t id) const;  // FUN_00552530: the sum of the phase times (0x6F answer to 0x6E)
  bool known(uint16_t id) const {
    for (const auto& ship : ships)
      if (ship.net && ship.id == id) return true;
    return false;
  }
  int indexOf(uint16_t id) const {
    for (size_t i = 0; i < ships.size(); ++i)
      if (ships[i].id == id) return int(i);
    return -1;
  }
  // TRANSPORT_SHIP vtable 0x595E90: +0x20 FUN_004b10c0 (point test): index of the ship whose model box holds the point, or -1
  int hitBy(const Vec3& point, int radius) const;
  // FUN_005514f0 phase +0x2BC from the elapsed time (1 wait, 2 lift, 3 pause, 4 and later = 4); vtable +0x74
  // FUN_005528c0 = phase not 0..3 (lying-mine contact FUN_00533d40 and lying-mine blasts FUN_005494d0)
  static int phase(const TransportShip& ship) { return ship.phase; }
  int clearance(const TransportShip& ship) const;             // vtable +0x38 FUN_0051f090
  bool cityObstacle(const TransportShip& ship, int sel, int& height) const;  // FUN_005523b0
  int mineGap(const TransportShip& ship, const Vec3& mine) const;  // FUN_005494d0 box gap (-1 none)

 private:
  const WorldContext& ctx_;
};

}  // namespace sarac
