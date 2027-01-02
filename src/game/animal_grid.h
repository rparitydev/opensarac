#pragma once
// The animals' square index (32 x 32 squares of 131072 cm over the map, by their path centre) and the per-type radius:
// near searches look at the 3 x 3 squares around a place; online the player's square is asked for when it changes
// (FUN_004b9230 -> 0x37 with its first animal, FUN_00483290).

#include <vector>

#include "core/object.h"
#include "game/animal_message.h"
#include "game/animals.h"
#include "render/raster.h"

namespace sarac {

// A264: an animal message going out (kinds: World::takeAnimalNet)
struct AnimalNet {
  AnimalNetKind kind = AnimalNetKind::AttackAsk;
  int animal = 0, value = 0, ageMs = 0;
  Vec3 pos, dir, up;
  bool shredded = false;
};

struct AnimalGrid {
  static constexpr int kSquares = 32;
  static constexpr float kSquareCm = 131072.0f;
  std::vector<std::vector<int>> squares;  // kSquares * kSquares (x * 32 + z) -> indices into the animal list
  float half = 0;                         // half the map width (cm)
  int asked = -1;                         // the player's square (+0x35C / +0x360) last asked for (0x37)
  std::vector<float> radius;              // per type: model bounding radius (object +0x18)

  // every animal in the square of its centre (clamped to the map); half = map width / 2
  void build(const std::vector<Animal>& animals, float halfWidth);
  // the square column / row of a world coordinate (not clamped: outside the map it is < 0 or > 31)
  int square(float v) const { return int((v + half) / kSquareCm); }
  // the animals of square (x, z); nullptr outside the map
  const std::vector<int>* at(int x, int z) const {
    return x < 0 || z < 0 || x >= kSquares || z >= kSquares ? nullptr : &squares[size_t(x * kSquares + z)];
  }
  // FUN_004b9230: the player at (x, z) - when the square changed (inside the map) the first animal there to ask for,
  // -1 when there is nothing to ask (unchanged, outside, or an empty square)
  int askFor(float x, float z);
  // the radius of a type: half the largest edge of its object box, 100 without an object
  static float radiusOf(const ObModel* box);
};

}  // namespace sarac
