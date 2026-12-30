#pragma once
// Debris of destroyed objects in the sea (FUN_00534540, game/debris.h): the pieces with their models. The world draws
// them (World::drawScene), tests them in collisions and starts their smoke clouds.

#include <array>
#include <cstdint>
#include <functional>
#include <vector>
#include "game/debris.h"
#include "game/world_objects.h"

namespace sarac {

struct DebrisField {
  std::vector<Debris> list;
  std::vector<const SceneModel*> models;  // Debris::model indexes this
  // FUN_00534540: one piece per block of the model at pos with the given axes (side, up, dir), then the wreck is gone
  void spawn(const SceneModel* m, const Vec3& pos, const Vec3& side, const Vec3& up, const Vec3& dir, uint32_t now,
             MsRand& rnd);
  // per 20-ms tick (FUN_0052c890): pieces past their life go; cloud(position) when a piece starts to smoke
  void tick(uint32_t now, MsRand& rnd, const std::function<void(const std::array<int, 3>&)>& cloud);
};

}  // namespace sarac
