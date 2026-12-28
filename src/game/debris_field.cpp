// Debris of destroyed objects in the sea (game/debris_field.h).
#include "game/debris_field.h"

#include <cmath>

namespace sarac {

// FUN_0046d790 (vtable +0x48 of the boat)
void DebrisField::spawn(const SceneModel* m, const Vec3& pos, const Vec3& side, const Vec3& up, const Vec3& dir, uint32_t now,
                        MsRand& rnd) {
  if (!m) return;
  int slot = -1;
  for (size_t i = 0; i < models.size(); ++i)
    if (models[i] == m) slot = int(i);
  if (slot < 0) { models.push_back(m); slot = int(models.size()) - 1; }
  auto i3 = [](const Vec3& v, float s) {
    return std::array<int, 3>{int(std::lround(v.x * s)), int(std::lround(v.y * s)), int(std::lround(v.z * s))};
  };
  const auto p = i3(pos, 1), sd = i3(side, 1024), u = i3(up, 1024), d = i3(dir, 1024);
  for (const DebrisPiece& pc : splitDebris(m->ob)) {  // FUN_00534540: one object per piece, then the wreck is gone
    Debris db = makeDebris(m->ob, pc, p, d, u, sd, now, rnd);
    db.model = slot;
    list.push_back(std::move(db));
  }
}

void DebrisField::tick(uint32_t now, MsRand& rnd, const std::function<void(const std::array<int, 3>&)>& cloud) {
  for (size_t i = 0; i < list.size();) {
    bool smoke = false;
    if (!tickDebris(list[i], now, rnd, smoke)) {
      list.erase(list.begin() + long(i));
      continue;
    }
    if (smoke && cloud) {
      cloud(list[i].pos);  // the world starts the smoke cloud above the piece
    }
    ++i;
  }
}

}  // namespace sarac
