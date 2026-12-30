#pragma once
// Floating particles and ground bubbles of the sea ("Visuelle Effekte"): their state, the scattering of the particles
// around the camera and the life of the ground bubbles. Both draw from one MSVC rand state like the original's shared
// C rand. The world draws them (World::drawParticles, the bubbles among the scene objects).

#include <cstdint>
#include <functional>
#include <string>
#include <vector>
#include "game/world_context.h"
#include "game/world_objects.h"

namespace sarac {

// FUN_00532e50 -> FUN_005364f0(20000, 0x1000): 20000 / 9 = 2222 groups of a centre and 8 screen offsets in a cube of
// +-0x1000 cm around the camera; drawn after the scene (FUN_005365c0)
struct SeaParticle { int p[3] = {0, 0, 0}; int ox[8] = {}, oy[8] = {}; };
// ground bubbles (FUN_005359f0(4) / FUN_00535b20): at most 4 objects object\bubbles\bubl_b.ob (start) -> bubl.ob
// (loop) -> bubl_e.ob (end) on the ground 3000..6000 cm around the camera
// +0x24 = distance of the last visibility test (FUN_00543b40 -> FUN_004af810 when drawn); a pooled object gets
// 1000 (FUN_00535e60), a new one leaves it uninitialised in the original (here 1000 too, **assumption** A166)
struct GroundBubble { int kind = 0; SceneObject in; float projDist = 1000; int voice = 0; };
// tests (A166): per successor (predecessor +0x24, successor start +0x24, distance at the creation)
struct BubbleStart { float pred, start, actual; };

class SeaAmbient {
 public:
  struct Hooks {
    std::function<const SceneModel*(const std::string&)> model;  // loaded once by the world
    std::function<bool(const Vec3&)> inside;                     // FUN_0054b3c0: inside a scene object
  };
  SeaAmbient(const WorldContext& ctx, Hooks hooks) : ctx_(ctx), hooks_(std::move(hooks)) {}

  std::vector<SeaParticle> particles;
  bool reset = true;   // DAT_00643c84: new positions around the camera (view change, FUN_00458b40)
  uint32_t rng = 1;    // MSVC rand (FUN_0057a9a9) for FUN_0047b1f0
  int drawn = 0;       // particle groups drawn in the last frame
  std::vector<GroundBubble> bubbles;
  std::vector<BubbleStart> starts;
  const SceneModel* models[3] = {nullptr, nullptr, nullptr};

  int range(int a, int b) {  // FUN_0047b1f0 on the shared state
    if (a > b) std::swap(a, b);
    rng = rng * 0x343FD + 0x269EC3;
    return int((rng >> 16) & 0x7FFF) % (b - a + 1) + a;
  }
  // FUN_00536490 + FUN_00535ff0: the 2222 groups (created on first use) around (cx, cy, cz) when `reset` is set
  void scatter(int cx, int cy, int cz);
  // FUN_00535b20 (per frame): ends, successors and new bubbles around the camera; all gone without visual effects
  void updateBubbles(bool visualEffects, const Vec3& cam, uint32_t frameMs);

 private:
  const WorldContext& ctx_;
  Hooks hooks_;
};

}  // namespace sarac
