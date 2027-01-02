// The original game data on the server: the server checks the clients with the game's own rules and
// therefore does not start without them (GameDir). Catalog (TRN\*.GL$, TEXT), ship classes with their cargo spaces
// (TRN\PLAYER.GXT, ShipSystems), and a world without a player for the seabed objects (World::spawnByKey: deterministic
// placement FUN_00548ce0, the same for every client). docs/server.md
#pragma once
#include <memory>
#include <string>
#include <vector>

#include "core/catalog.h"
#include "core/vfs.h"
#include "game/animals.h"
#include "game/inventory.h"
#include "core/object.h"
#include "game/outposts.h"
#include "game/police.h"
#include "game/refineries.h"
#include "game/shipyard.h"
#include "game/shop.h"
#include "game/sub.h"
#include "game/torpedo_sim.h"

namespace sarac {
class World;
}

namespace sarac::server {

class GameData {
public:
  GameData();
  ~GameData();
  bool load(const std::string& gameDir, bool combat, std::string* err = nullptr);
  bool ready() const { return world_ != nullptr; }
  const Catalog& catalog() const { return catalog_; }
  int shipClasses() const { return int(classes_.size()); }
  // an empty player of that ship class: cargo space sized and its bay table loaded (FrontEnd::loadShip)
  Player emptyPlayer(int shipClass) const;
  // the items fit the class's cargo space (inv::apply)
  bool validCargo(int shipClass, const inv::Items& items) const;
  // the seabed object with this spawn key: catalog id and position (world coordinates, not wrapped)
  bool spawn(long long key, int& itemId, float pos[3]) const;
  // the area of SEL_CITY `sel` (1..6) in world coordinates (World::cityArea): x / z corner, w / d size
  bool cityArea(int sel, int& x, int& z, int& width, int& depth) const;
  // the refineries of REFINERY.TX$ (the clients' layout, all free)
  const RefineryData& refineries() const;
  // the outposts of CITY\REMOTE.TX$ (platform positions, kinds; all boxes empty)
  const std::vector<Outpost>& outposts() const;
  // A258: what the server needs to price the dry dock, the shipyard and the teleporter like the client
  const Vfs& vfs() const { return *vfs_; }
  const std::vector<ShipClass>& classes() const { return classes_; }
  const std::vector<Rank>& ranks() const { return ranks_; }
  float groundHeight(float x, float z) const;
  // A282: a point inside a static object (cities, refineries, outposts, big seabed objects;
  // World::insideObject) in world coordinates (around 0)
  bool insideObject(float x, float y, float z) const;
  // the same for a net position (0..kWorldSize), taken back to the world's first. The movement check
  // uses it (A292: before it got the net positions as they are and found objects only where
  // both world coordinates are positive)
  bool insideObjectNet(float x, float y, float z) const;
  Vec3 groundNormal(float x, float z) const;  // World::groundNormalAt
  // A293: a police boat of the world (index (city - 1) * 8 + n: geometry, sector) and its attack
  // movement (Police::chase, world coordinates)
  bool policeBoat(int index, PoliceBoat& out) const;
  void policeChase(PoliceBoat& boat, const Vec3& player) const;
  static int depthDamageRate(int depth, bool deepHull);  // World::depthDamageRate per 20-ms tick (FUN_004bf650)
  const ObModel* animalOb(int type) const;  // World::animalOb
  // the animals of ANIMALS.TX$ distributed like the clients (FUN_0047ffe0, fixed seed); nullptr without data
  const Animals* animals() const;
  // the cell of a world position, the cell of a spawn key (key / (256 * 64)), a docking gate's centre
  bool cellOf(float x, float z, int& cx, int& cz) const;
  bool cellOfKey(long long key, int& cx, int& cz) const;
  bool gateCentre(int inst, int gate, float out[3]) const;
  // A307: the gates a SARAC of class cls may leave city sel (1..6) through, with the others' SARACs (world coordinates)
  // within 3 x its radius of a gate's exit making it busy (World::exitGateChoices), and the exit places
  struct ExitGate { int inst = -1, gate = -1; Vec3 at; };
  std::vector<ExitGate> exitGates(int cls, int sel, const std::vector<Vec3>& saracs) const;
  float seaLevel() const;
  // a player of that class with the server's items and ship parts (inv::apply / inv::applyShip); false = they do not fit
  bool playerOf(int shipClass, const inv::Items& items, const inv::Ship& ship, Player& out) const;
  // the launch of a tower torpedo and one tick's probe (World::towerLaunch / torpedoProbe)
  bool towerLaunch(int refinery, int place, int upgrades, const Vec3& target, torpedo_sim::Flight& flight,
                   int& damage) const;
  int torpedoProbe(const torpedo_sim::Flight& flight, Vec3 pts[10], bool objectAt[10], bool& ground) const;

 private:
  std::unique_ptr<Vfs> vfs_;
  Catalog catalog_;
  std::vector<ShipClass> classes_;
  std::vector<Player> templates_;  // per class
  std::vector<Rank> ranks_;
  std::unique_ptr<World> world_;
};

}  // namespace sarac::server
