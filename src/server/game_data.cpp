#include "server/game_data.h"

#include <cmath>

#include "game/world.h"
#include "net/protocol.h"

namespace sarac::server {

GameData::GameData() = default;
GameData::~GameData() = default;

bool GameData::load(const std::string& gameDir, bool combat, std::string* err) {
  vfs_ = Vfs::open(gameDir, err);
  if (!vfs_) return false;
  catalog_ = loadCatalog(*vfs_);
  classes_ = loadShipClasses(*vfs_);
  if (catalog_.items.empty() || classes_.empty()) {
    if (err) *err = "catalog or ship classes missing";
    return false;
  }
  templates_.clear();
  for (const ShipClass& c : classes_) {  // FrontEnd::loadShip
    Player p;
    p.ship.load(*vfs_, c.cargoType, c.hitPointsFactor);
    p.cargo.assign(size_t(c.bays()), -1);
    templates_.push_back(std::move(p));
  }
  ranks_ = loadRanks(*vfs_);
  world_ = std::make_unique<World>(*vfs_);
  // combat games place the objects of TRN\SARACC00.GLP (World::setCombatArena rebuilds the zone table)
  if (combat) world_->setCombatArena(0, 0, 200000, 200000);
  return true;
}

Player GameData::emptyPlayer(int shipClass) const {
  if (shipClass < 0 || shipClass >= int(templates_.size())) shipClass = 0;
  Player p = templates_[size_t(shipClass)];
  p.shipClass = shipClass;
  return p;
}

bool GameData::validCargo(int shipClass, const inv::Items& items) const {
  if (shipClass < 0 || shipClass >= int(templates_.size())) return false;
  Player p = emptyPlayer(shipClass);
  return inv::apply(p, catalog_, items);
}

bool GameData::spawn(long long key, int& itemId, float pos[3]) const {
  Vec3 v;
  if (!world_ || !world_->spawnByKey(key, itemId, v)) return false;
  pos[0] = v.x;
  pos[1] = v.y;
  pos[2] = v.z;
  return true;
}

bool GameData::cityArea(int sel, int& x, int& z, int& w, int& d) const {
  return world_ && world_->cityArea(sel, x, z, w, d);
}

bool GameData::cellOf(float x, float z, int& cx, int& cz) const {
  if (!world_ || world_->terrainWidth() <= 0) return false;
  cx = int(std::floor(world_->worldToCellX(x)));
  cz = int(std::floor(world_->worldToCellZ(z)));
  return true;
}

bool GameData::cellOfKey(long long key, int& cx, int& cz) const {
  if (!world_ || world_->terrainWidth() <= 0 || key < 0) return false;
  const long long cell = key / (256 * 64);
  cx = int(cell % world_->terrainWidth());
  cz = int(cell / world_->terrainWidth());
  return true;
}

bool GameData::gateCentre(int inst, int gate, float out[3]) const {
  Vec3 v;
  if (!world_ || !world_->gateCentre(inst, gate, v)) return false;
  out[0] = v.x;
  out[1] = v.y;
  out[2] = v.z;
  return true;
}

std::vector<GameData::ExitGate> GameData::exitGates(int cls, int sel, const std::vector<Vec3>& saracs) const {
  std::vector<ExitGate> v;
  const int c = World::cityIndexOfSel(sel);
  if (!world_ || c < 0 || cls < 0 || cls >= int(classes_.size())) return v;
  const float reach = classes_[size_t(cls)].dockingReach;
  for (const auto& [inst, gate] : world_->exitGateChoices(c, saracs, world_->classRadius(cls), reach))
    v.push_back({inst, gate, world_->gateExitPoint(inst, gate, reach)});
  return v;
}

const Animals* GameData::animals() const {
  return world_ && !world_->animalData().animals().empty() ? &world_->animalData() : nullptr;
}

float GameData::groundHeight(float x, float z) const { return world_ ? world_->groundHeight(x, z) : 0.0f; }
int GameData::depthDamageRate(int depth, bool deepHull) { return World::depthDamageRate(depth, 20, deepHull); }

const ObModel* GameData::animalOb(int type) const { return world_ ? world_->animalOb(type) : nullptr; }

bool GameData::insideObject(float x, float y, float z) const {
  return world_ && world_->insideObject(Vec3{x, y, z});
}
bool GameData::insideObjectNet(float x, float y, float z) const {
  // the world's objects lie around 0 (cellToWorldX), the reports are wrapped into 0..kWorldSize (net::wrapWorld)
  constexpr float kHalf = float(net::kWorldSize / 2);
  if (x >= kHalf) x -= float(net::kWorldSize);
  if (z >= kHalf) z -= float(net::kWorldSize);
  return world_ && world_->insideObject(Vec3{x, y, z});
}
bool GameData::policeBoat(int index, PoliceBoat& out) const { return world_ && world_->policeBoat(index, out); }
void GameData::policeChase(PoliceBoat& b, const Vec3& player) const {
  if (world_) world_->policeChase(b, player);
}
Vec3 GameData::groundNormal(float x, float z) const { return world_ ? world_->groundNormalAt(x, z) : Vec3{0, 1, 0}; }
float GameData::seaLevel() const { return world_ ? world_->seaLevel() : 0.0f; }

bool GameData::playerOf(int shipClass, const inv::Items& items, const inv::Ship& ship, Player& out) const {
  if (shipClass < 0 || shipClass >= int(templates_.size())) return false;
  Player p = emptyPlayer(shipClass);
  if (!inv::apply(p, catalog_, items) || !inv::applyShip(p, catalog_, ship)) return false;
  out = std::move(p);
  return true;
}

const std::vector<Outpost>& GameData::outposts() const {
  static const std::vector<Outpost> none;
  return world_ ? world_->outposts() : none;
}

const RefineryData& GameData::refineries() const {
  static const RefineryData none;
  return world_ ? world_->refineries() : none;
}

bool GameData::towerLaunch(int refinery, int place, int upgrades, const Vec3& target, torpedo_sim::Flight& f,
                           int& damage) const {
  return world_ && world_->towerLaunch(refinery, place, upgrades, target, f, damage);
}

int GameData::torpedoProbe(const torpedo_sim::Flight& f, Vec3 pts[10], bool objectAt[10], bool& ground) const {
  ground = false;
  return world_ ? world_->torpedoProbe(f, pts, objectAt, ground) : 0;
}

}  // namespace sarac::server
