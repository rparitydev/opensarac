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
  auto t = loadTerrain(*vfs, err);
  if (!t) return false;
  terrain_ = std::make_unique<Terrain>(std::move(*t));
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

uint32_t MineField::lay(uint16_t owner, int ownerCity, const MineSim& m, uint32_t ownerPlayer) {
  Entry e;
  e.id = nextId_++;
  e.owner = owner;
  e.ownerPlayer = ownerPlayer;
  ++changes_;
  e.ownerCity = ownerCity;
  e.m = m;
  mines_.push_back(e);
  return e.id;
}

void MineField::attachOwner(uint32_t ownerPlayer, uint16_t station) {
  if (!ownerPlayer) return;
  for (Entry& e : mines_)
    if (e.ownerPlayer == ownerPlayer) e.owner = station;
}

void MineField::detachOwner(uint16_t station) {
  if (!station) return;
  for (Entry& e : mines_)
    if (e.owner == station) e.owner = 0;
}

void MineField::restore(std::vector<Entry> list) {
  mines_ = std::move(list);
  for (Entry& e : mines_) {
    e.owner = 0;
    e.version = 1;
    e.chainMs = 0;
    nextId_ = std::max(nextId_, e.id + 1);
  }
  ++changes_;
}

bool MineField::fuse(uint32_t id) {
  for (Entry& e : mines_)
    if (e.id == id && !e.m.fuse) {
      e.m.fuse = true;
      return true;
    }
  return false;
}

void MineField::ignite(uint16_t owner) {  // World::manualDetonate: every manual mine of the player goes off
  if (!owner) return;
  for (Entry& e : mines_)
    if (e.owner == owner && e.m.manual) e.m.fuse = true;
}

void MineField::triggerNear(const Vec3& p, float r) {
  for (Entry& e : mines_) {
    const Vec3 d = e.m.pos - p;
    if (d.x * d.x + d.y * d.y + d.z * d.z < r * r) e.m.fuse = true;
  }
}

// FUN_005494d0 / FUN_00533420 from the server's view: every submarine within (4000) takes the full damage, within
// (8000) a third, the layer's own one included; lying mines within 5000 follow 400 ms later (FUN_00549210).
void MineField::explode(size_t i, const std::vector<Ship>& ships) {
  const Entry e = mines_[i];
  mines_.erase(mines_.begin() + long(i));
  const DamageKind kind = mineDamageType(e.m);
  for (const Ship& s : ships) {
    const Vec3 d = s.pos - e.m.pos;
    const int dmg = mineBlast(e.m.damage, std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z));
    if (dmg > 0) hits_.push_back({s.station, e.owner, kind, e.m.fixed ? 0 : 3, std::min(dmg, 255)});
  }
  for (Entry& o : mines_) {  // the blast picture reaches 400 ms -> lying mines within 5000 cm (World: chainAt)
    const Vec3 d = o.m.pos - e.m.pos;
    if (o.m.fixed && !o.chainMs && fx::length3(int(d.x), int(d.y), int(d.z)) < kMineChainCm) o.chainMs = 400;
  }
  gone_.push_back({e.id, e.m.pos, true, e.m.damage});
  ++changes_;
}

void MineField::step(const std::vector<Ship>& ships, const AtWar& atWar) {
  if (!ground_) return;
  for (size_t i = 0; i < mines_.size();) {
    Entry& e = mines_[i];
    if (e.chainMs > 0 && (e.chainMs -= 20) <= 0) e.m.fuse = true;
    if (e.m.fuse) {  // set by a blast: goes off in its next tick
      explode(i, ships);
      continue;
    }
    if (mineArmed(e.m)) {
      // lying mines: |d| <= ship radius + 2000 (FUN_005494d0); armed depth charges: |d| < mine radius + 2000
      // (FUN_00522a90); then the gap to the ship's box < 2000 and the friend test from the layer's view
      bool hit = false;
      for (const Ship& s : ships) {
        int radius = 0;
        const std::array<int, 6>* b = box(s.shipClass, &radius);
        if (!b) continue;
        const Vec3 d = s.pos - e.m.pos;
        const int dist = fx::length3(int(d.x), int(d.y), int(d.z));
        const int pre = mineReach(e.m, radius, mineRadius_);
        if (dist > pre) continue;
        const int tag = e.m.smart ? e.m.tag : -1;
        if (!mineHostile(tag, s.city, [&](int c, int t) { return atWar(e.ownerCity, c, t); })) continue;
        const int g = mineShipGap(b->data(), s.pos, s.yaw, s.pitch, s.roll, e.m.pos);
        if (mineTouches(g)) { hit = true; break; }
      }
      if (hit) { explode(i, ships); continue; }
    }
    const MineSim before = e.m;
    if (mineMoveTick(e.m, ground_) || before.fixed != e.m.fixed) {
      // the clients see the position in steps of 1 m and the state changes
      if (before.settled != e.m.settled || before.fixed != e.m.fixed || int(before.pos.x / 100) != int(e.m.pos.x / 100) ||
          int(before.pos.y / 100) != int(e.m.pos.y / 100) || int(before.pos.z / 100) != int(e.m.pos.z / 100))
        ++e.version;
      ++changes_;
    }
    if (e.m.kind == 2 && before.timer > 0 && e.m.timer <= 0) ++e.version;  // armed
    ++i;
  }
}

}  // namespace sarac::server
