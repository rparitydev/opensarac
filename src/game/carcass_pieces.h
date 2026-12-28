#pragma once
// The pieces a carcass falls apart into (FUN_00543750 / FUN_00543350 / FUN_00543460): they drift, turn, sink, land
// and become ground carcasses; meat pieces (classes 60..69) bleed while falling and lying.

#include <cstdint>
#include <functional>
#include <vector>

#include "core/catalog.h"
#include "game/world_objects.h"

namespace sarac {

// falling carcass piece (FUN_00543350, 0x3C bytes): +0x10 object, +0x14/+0x1C heading, +0x20 speed, +0x24 vertical
// speed, +0x28 timer after landing, +0x2C turning axis, +0x30 blood timer, +0x34 landed
struct CarcassPiece {
  const CatalogItem* item = nullptr;
  const SceneModel* model = nullptr;
  Vec3 pos;
  Vec3 side{1, 0, 0}, up{0, 1, 0}, dir{0, 0, 1};
  int hx = 0, hz = 1024, hs = 0, vs = 0, axis = 0, timer = 0, blood = 0, variant = 0;
  bool landed = false;
};

// the MSVC rand formula (0x343FD, 0x269EC3, bits 16..30); FUN_0047b1f0 range(a, b) = a + next % (b - a + 1)
struct MsvcRand {
  uint32_t seed = 1;
  int next() { seed = seed * 0x343FDu + 0x269EC3u; return int((seed >> 16) & 0x7FFF); }
  int range(int a, int b) { return next() % (b - a + 1) + a; }
};

// FUN_00543750: the pieces of carcass item `it` (count rand(place[2], place[3])) at `at` in the animal's frame, at
// random points of its object box (nullptr: at `at`); seed = (item id * 64 + cell z * width + cell x) & 0x7FFF. The
// variant: k < place[1] -> k, else rand(place[1], variants - 1); the item's own model when it has no variant model.
void spawnCarcassPieces(std::vector<CarcassPiece>& out, const CatalogItem& it, uint32_t seed, const Vec3& at,
                        const Vec3& side, const Vec3& up, const Vec3& dir, const ObModel* box,
                        const std::vector<const SceneModel*>& variants, const std::function<const SceneModel*()>& itemModel);
// FUN_00543460 for a piece not landed yet, one 20 ms step: turn, drift, sink; with vs < 1 and its turned box in the
// ground it is lifted out and lands (timer 5000 ms for meat, else 0). ground(x, z) = terrain height.
void carcassPieceFall(CarcassPiece& p, const std::function<float(float, float)>& ground);
inline bool meatPiece(const CarcassPiece& p) { return p.item && p.item->id >= 60 && p.item->id <= 69; }
// the blood timer of a meat piece (+0x30, -20 per step): true when a cloud is due; it restarts at
// rand(1500 - timer / 10, 2000 - timer / 10) (asm 0x5436c2)
bool carcassPieceBleeds(CarcassPiece& p, MsvcRand& r);

}  // namespace sarac
