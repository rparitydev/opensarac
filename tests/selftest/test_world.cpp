// The test hooks of TestWorld that are not inline (tests/selftest/test_world.h).
#include "test_world.h"

#include <set>

namespace sarac {

void TestWorld::debugFireTorpedo(const Vec3& from, const Vec3& dir, int damage, WeaponType netType) {
  Torpedo torpedo;
  torpedo.pos = from;
  torpedo.dir = dir;
  torpedo.dI[0] = int(dir.x * 1024);
  torpedo.dI[1] = int(dir.y * 1024);
  torpedo.dI[2] = int(dir.z * 1024);
  torpedo.range = 35000;
  torpedo.maxSpeed = 6000;
  torpedo.speed = 3000;
  torpedo.damage = damage;
  torpedo.netType = netType;
  torpedo.model = model(netType == WeaponType::Harpoon ? "object\\weapon\\harpoon\\harpoon.ob"
                                                       : "object\\weapon\\torpedo\\torpedo.ob");
  torpedo.netId = nextWeaponId();
  torpedoes_.push_back(torpedo);
}

int TestWorld::debugFlick(const std::string& file, int* frames, int* ms, int* distinct) {
  const Model* flickModel = model(file);
  int count = 0;
  if (!flickModel) return 0;
  for (const Model::Flick& flick : flickModel->facetFlick)
    if (!flick.frames.empty()) {
      if (count++ == 0) {
        *frames = int(flick.frames.size());
        *ms = flick.ms;
        std::set<const Image*> images(flick.frames.begin(), flick.frames.end());
        *distinct = int(images.size());
      }
    }
  return count;
}

int TestWorld::debugNetCopyRadius(uint16_t station) const {
  Vec3 pos, dir;
  int radius = 0;
  return station != 0 && netFrame(station, pos, dir, radius) ? radius : -1;
}

bool TestWorld::debugTowFollow(Vec3& pos, float& yaw, float& pitch, float& roll, int angles[3], const Vec3& tpos,
                               float tyaw, float tpitch, float troll, int ms, int steps) {
  TowFollow follow = towFollowOfRows(pos, yaw, pitch, roll);
  bool hooked = false;
  for (int i = 0; i < steps; ++i) hooked = towFollowStep(follow, tpos, tyaw, tpitch, troll, ms) || hooked;
  pos = follow.pos;
  yaw = follow.yaw;
  pitch = follow.pitch;
  roll = follow.roll;
  angles[0] = follow.a1;
  angles[1] = follow.a2;
  angles[2] = follow.a3;
  return hooked;
}

}  // namespace sarac
