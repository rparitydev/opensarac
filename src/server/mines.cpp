#include "server/mines.h"

#include <algorithm>
#include <cmath>

#include "core/object.h"
#include "core/terrain.h"
#include "core/vfs.h"
#include "core/fixmath.h"
#include "game/sub.h"

namespace sarac::server {

MineField::MineField() = default;
MineField::~MineField() = default;
MineField::MineField(MineField&&) noexcept = default;
MineField& MineField::operator=(MineField&&) noexcept = default;

bool MineField::load(const std::string& gameDir, std::string* err) {
  auto vfs = Vfs::open(gameDir, err);
  if (!vfs) return false;
  auto terrain = loadTerrain(*vfs, err);
  if (!terrain) return false;
  terrain_ = std::make_unique<Terrain>(std::move(*terrain));
  // World::groundHeight: world x / z -> cell space (x / cell + width / 2, depth / 2 - z / cell)
  ground_ = [tr = terrain_.get()](float x, float z) {
    return tr->heightAt((x / float(tr->cellSize) + float(tr->width / 2)) * float(tr->cellSize),
                        (float(tr->depth / 2) - z / float(tr->cellSize)) * float(tr->cellSize));
  };
  const auto classes = loadShipClasses(*vfs);
  for (size_t i = 0; i < classes.size(); ++i) {
    const std::string file = classes[i].model.empty() ? "object\\sarac\\yellow\\sarac.ob" : classes[i].model;
    if (auto ob = loadObject(*vfs, file)) {
      ShipInfo& si = ships_[int(i)];
      si.box = {ob->maxX, ob->minX, ob->maxY, ob->minY, ob->maxZ, ob->minZ};
      si.radius = ob->radius;
      si.dockingCoord = classes[i].dockingCoord;
      si.noisePercent = classes[i].noisePercent;
    }
  }
  if (auto ob = loadObject(*vfs, "object\\weapon\\mine\\mine.ob")) mineRadius_ = ob->radius;
  return true;
}

void MineField::setFlat(float y, const std::array<int, 6>& box, int radius, int mineRadius) {
  ground_ = [y](float, float) { return y; };
  mineRadius_ = mineRadius;
  flatShip_.box = box;
  flatShip_.radius = radius;
  flat_ = true;
}

const ShipInfo* MineField::ship(int shipClass) const {
  if (flat_) return &flatShip_;
  auto it = ships_.find(shipClass);
  if (it == ships_.end()) it = ships_.find(0);
  return it == ships_.end() ? nullptr : &it->second;
}

const std::array<int, 6>* MineField::box(int shipClass, int* radius) const {
  const ShipInfo* si = ship(shipClass);
  if (!si) return nullptr;
  *radius = si->radius;
  return &si->box;
}

uint32_t MineField::lay(uint16_t owner, int ownerCity, const MineSim& sim, uint32_t ownerPlayer) {
  Entry entry;
  entry.id = nextId_++;
  entry.owner = owner;
  entry.ownerPlayer = ownerPlayer;
  ++changes_;
  entry.ownerCity = ownerCity;
  entry.m = sim;
  mines_.push_back(entry);
  return entry.id;
}

void MineField::attachOwner(uint32_t ownerPlayer, uint16_t station) {
  if (!ownerPlayer) return;
  for (Entry& mine : mines_)
    if (mine.ownerPlayer == ownerPlayer) mine.owner = station;
}

void MineField::detachOwner(uint16_t station) {
  if (!station) return;
  for (Entry& mine : mines_)
    if (mine.owner == station) mine.owner = 0;
}

void MineField::restore(std::vector<Entry> list) {
  mines_ = std::move(list);
  for (Entry& mine : mines_) {
    mine.owner = 0;
    mine.version = 1;
    mine.chainMs = 0;
    nextId_ = std::max(nextId_, mine.id + 1);
  }
  ++changes_;
}

bool MineField::fuse(uint32_t id) {
  for (Entry& mine : mines_)
    if (mine.id == id && !mine.m.fuse) {
      mine.m.fuse = true;
      return true;
    }
  return false;
}

void MineField::ignite(uint16_t owner) {  // World::manualDetonate: every manual mine of the player goes off
  if (!owner) return;
  for (Entry& mine : mines_)
    if (mine.owner == owner && mine.m.manual) mine.m.fuse = true;
}

void MineField::triggerNear(const Vec3& pos, float radius) {
  for (Entry& mine : mines_) {
    const Vec3 delta = mine.m.pos - pos;
    if (delta.x * delta.x + delta.y * delta.y + delta.z * delta.z < radius * radius) mine.m.fuse = true;
  }
}

// FUN_005494d0 / FUN_00533420 from the server's view: every submarine within (4000) takes the full damage, within
// (8000) a third, the layer's own one included; lying mines within 5000 follow 400 ms later (FUN_00549210).
void MineField::explode(size_t index, const std::vector<Ship>& ships) {
  const Entry mine = mines_[index];
  mines_.erase(mines_.begin() + long(index));
  const DamageKind kind = mineDamageType(mine.m);
  for (const Ship& ship : ships) {
    const Vec3 delta = ship.pos - mine.m.pos;
    const int dmg = mineBlast(mine.m.damage, std::sqrt(delta.x * delta.x + delta.y * delta.y + delta.z * delta.z));
    if (dmg > 0) hits_.push_back({ship.station, mine.owner, kind, mine.m.fixed ? 0 : 3, std::min(dmg, 255)});
  }
  for (Entry& other : mines_) {  // the blast picture reaches 400 ms -> lying mines within 5000 cm (World: chainAt)
    const Vec3 delta = other.m.pos - mine.m.pos;
    if (other.m.fixed && !other.chainMs && fx::length3(int(delta.x), int(delta.y), int(delta.z)) < kMineChainCm)
      other.chainMs = 400;
  }
  gone_.push_back({mine.id, mine.m.pos, true, mine.m.damage});
  ++changes_;
}

void MineField::step(const std::vector<Ship>& ships, const AtWar& atWar) {
  if (!ground_) return;
  for (size_t i = 0; i < mines_.size();) {
    Entry& mine = mines_[i];
    if (mine.chainMs > 0 && (mine.chainMs -= 20) <= 0) mine.m.fuse = true;
    if (mine.m.fuse) {  // set by a blast: goes off in its next tick
      explode(i, ships);
      continue;
    }
    if (mineArmed(mine.m)) {
      // lying mines: |d| <= ship radius + 2000 (FUN_005494d0); armed depth charges: |d| < mine radius + 2000
      // (FUN_00522a90); then the gap to the ship's box < 2000 and the friend test from the layer's view
      bool hit = false;
      for (const Ship& ship : ships) {
        int radius = 0;
        const std::array<int, 6>* shipBox = box(ship.shipClass, &radius);
        if (!shipBox) continue;
        const Vec3 delta = ship.pos - mine.m.pos;
        const int dist = fx::length3(int(delta.x), int(delta.y), int(delta.z));
        const int pre = mineReach(mine.m, radius, mineRadius_);
        if (dist > pre) continue;
        const int tag = mine.m.smart ? mine.m.tag : -1;
        if (!mineHostile(tag, ship.city, [&](int cityA, int cityB) { return atWar(mine.ownerCity, cityA, cityB); }))
          continue;
        const int gap = mineShipGap(shipBox->data(), ship.pos, ship.yaw, ship.pitch, ship.roll, mine.m.pos);
        if (mineTouches(gap)) {
          hit = true;
          break;
        }
      }
      if (hit) { explode(i, ships); continue; }
    }
    const MineSim before = mine.m;
    if (mineMoveTick(mine.m, ground_) || before.fixed != mine.m.fixed) {
      // the clients see the position in steps of 1 m and the state changes
      if (before.settled != mine.m.settled || before.fixed != mine.m.fixed ||
          int(before.pos.x / 100) != int(mine.m.pos.x / 100) || int(before.pos.y / 100) != int(mine.m.pos.y / 100) ||
          int(before.pos.z / 100) != int(mine.m.pos.z / 100))
        ++mine.version;
      ++changes_;
    }
    if (mine.m.kind == 2 && before.timer > 0 && mine.m.timer <= 0) ++mine.version;  // armed
    ++i;
  }
}

}  // namespace sarac::server
