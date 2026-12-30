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
#include "game/world_context.h"

namespace sarac {

struct Refinery;

// TRANSPORT_SHIP (Transpor.cpp, FUN_005514f0 phases +0x2BC, FUN_005516d0 motion): 1 descend 10000 cm onto the
// refinery in 6667 ms, 2 lift 2000 cm (1000 cm/s), 3 pause 5000 ms, 4 set down, 5 turn + climb, 6 travel 1805 cm/s
// over the ground (+4500 near the refinery, +2000 beyond 20000 cm), 8..11 turn to the gate and approach, 12 into
// the opened gate (4000 ms) -> FUN_00552a50 (ship and goods copy deleted)
// TRANSPORT_SHIP (Transpor.cpp, vtable 0x595E90). Route from the constructor FUN_00550740 (cm, directions 1024 long):
// L +0x20C docking point on the refinery, dir +0x218, H0 +0x224 = L - dir * 2000, W1 +0x230 (city rectangle + 40000,
// ground + 2000; W1w +0x23C its torus copy near the refinery), D1 +0x248, P2 +0x254, G +0x260 (gate), D2 +0x26C,
// gd +0x278 (into the gate); phase times T5 +0x284, T8 +0x288, T9 +0x28C, T10 +0x290, T6 +0x2A0, T7 +0x2A4, T11 +0x2A8
struct TransportShip {
  Vec3 pos;
  float yaw = 0, t = 0;  // heading of the forward row +0x80 (always horizontal), elapsed ms since +0x2C8
  int phase = 1;         // +0x2BC (FUN_005514f0)
  int refinery = -1, citySel = 0, inst = -1, gate = -1;
  bool opened = false;   // +0x2B0
  int damage = 0, id = 0;  // +0x2D8 / 10000 (hit points, maximum +0x2D4 = DAT_005ddb48 = 600)
  std::string city;
  std::array<int, 3> L{}, dir{}, H0{}, W1{}, W1w{}, D1{}, P2{}, G{}, D2{}, gd{};
  int T5 = 0, T6 = 0, T7 = 0, T8 = 0, T9 = 0, T10 = 0, T11 = 0, rate5 = 0;
  double climb5 = 0;  // +0x298 (cm/ms, down positive)
  std::vector<std::pair<int, int>> goods;  // +0x2DC: copy of the refinery contents (catalogue id, units)
  bool net = false, own = false;  // a ship of the server / +0x304 == 1 (the receiver's ship)
  int64_t attackedMs = 0;  // +0x2D0: game time of the last 0x9F (FUN_004a8d60), city news text 556 (FUN_00552e70)
  std::vector<uint32_t> minesReported;  // server mines reported for this ship (0x99 once per mine)
};

// the reports for the server: 0x6B hit (value = points), 0x99 mine (mine = server mine id), 0x7A arrived
struct TransportShipReport { int kind = 0; uint16_t id = 0; int value = 0; uint32_t mine = 0; };

class Transports {
 public:
  explicit Transports(const WorldContext& ctx) : ctx_(ctx) {}

  std::vector<TransportShip> ships;
  std::vector<TransportShipReport> out;
  const SceneModel* model = nullptr;  // object\refinery\transpor\transp.ob, loaded with the first ship
  bool away = false;                  // advanceTransports: no mine contacts on the skipped way

  // FUN_00550740 / FUN_00552100 for a ship with refinery, goods and city set: destination city, the third gate of the
  // city (FUN_004222b0(2, ..)), the route points and the phase times. false = the city has no such gate
  bool planRoute(TransportShip& t, const Refinery& r) const;
  // FUN_005516d0 with the phase of FUN_005514f0 for all ships; mineContacts(i) runs for a server ship from phase 4
  // (lying-mine contacts, not on a skipped way); empty = none
  void update(float dt, const std::vector<Refinery>& refineries, const std::function<void(size_t)>& mineContacts);

  int wayMs(uint16_t id) const;  // FUN_00552530: the sum of the phase times (0x6F answer to 0x6E)
  bool known(uint16_t id) const { for (const auto& t : ships) if (t.net && t.id == id) return true; return false; }
  int indexOf(uint16_t id) const { for (size_t i = 0; i < ships.size(); ++i) if (ships[i].id == id) return int(i); return -1; }
  // TRANSPORT_SHIP vtable 0x595E90: +0x20 FUN_004b10c0 (point test): index of the ship whose model box holds p, or -1
  int hitBy(const Vec3& p, int radius) const;
  // FUN_005514f0 phase +0x2BC from the elapsed time (1 wait, 2 lift, 3 pause, 4 and later = 4); vtable +0x74
  // FUN_005528c0 = phase not 0..3 (lying-mine contact FUN_00533d40 and lying-mine blasts FUN_005494d0)
  static int phase(const TransportShip& t) { return t.phase; }
  int clearance(const TransportShip& t) const;                // vtable +0x38 FUN_0051f090
  bool cityObstacle(const TransportShip& t, int sel, int& height) const;  // FUN_005523b0
  int mineGap(const TransportShip& t, const Vec3& m) const;   // FUN_005494d0 box gap (-1 none)

 private:
  const WorldContext& ctx_;
};

}  // namespace sarac
