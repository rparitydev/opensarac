#pragma once
// Animated sprites of the sea (FUN_0052b1f0, vtable 0x5957bc): explosions, clouds, blood and the smoking / bleeding
// emitters, rising and drifting ones. Own list and the .bi cache; the world draws them (World::drawEffects), lights
// them and reacts to the chain points (lying mines) and the burst decoys.

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include "core/sprite.h"
#include "game/debris.h"
#include "render/raster.h"

namespace sarac {

class Vfs;

// animated sprites (FUN_0052b1f0, vtable 0x5957bc): position, frame duration +0x9C (ms), size +0x94 (0 = .bi size);
// FUN_0052b350: +0x8C += 20 per tick, next frame when >= duration, gone after the last frame
struct SpriteEffect { const BiAnim* anim = nullptr; Vec3 pos; int frameMs = 100; int size = 0; int ageMs = 0;
                int speed = 0, inc = 0, maxSpeed = 0;  // rising sprite FUN_0052c2b0 / FUN_0052c370 (+0xA4/+0xA8/+0xA0)
                int burst = -1;
                int rise = 0;
                uint32_t lightId = 0;  // slot key in lightSlots_ (assigned at the first light pass)
                bool light = false;  // +0x3C (FUN_0052b1f0 param_4): all *expl.bi sprites; drawn as a light facet
                // bitmap operation of the sprite facet (+0x84 -> facet +0x5C, FUN_004b1c50 / FUN_00446e10):
                // 0 copy (keyed), 1 lighten, 2 darken - by the callers: expl.bi / blexpl.bi 1, lowexpl.bi 0,
                // blood.bi 2, cloud.bi 0
                int op = 0;
                Vec3 drift;
                bool cloudClass = false;  // vtable 0x59587c: +0x38 = FUN_00403260 (0) - never sets off mines  // FUN_0052c200: + direction +0xB4..BC * (speed +0xB0 * 20 / 1000) >> 10 per tick
                bool visible = true;  // vtable 0x5957fc (FUN_0052ba40, shredded animal): draw = ret, light only
                // vtable +0x34 per tick (FUN_0052b350), countdown +0x90 (0 at construction -> at once):
                // Smoke (base 0x5957bc / rising 0x5958bc, FUN_0052b480): cloud.bi at pos + rand(-s/2, s/2), 250 ms,
                // size s/3, rise 2500, next rand(140, 200); Bleed (0x5957fc, FUN_0052bae0): blood.bi at
                // pos + rand(-2s/3, 2s/3), 100 ms, rise +0xAC 2500, size s, darken, next rand(100, 160);
                // None: clouds (0x59587c) and blood (0x5959ac), +0x34 = FUN_00403330
                enum class Emit { None, Smoke, Bleed } emit = Emit::Smoke;
                int emitMs = 0;
              };  // rise (FUN_0052c5f0 +0xAC): y += rise >> 10 per tick (blood of the carcass pieces); burst:
                  // BURST_OBJECT id following this sprite

// How a sprite effect is shown: the arguments the callers pass to FUN_0052b1f0 besides the file and position
struct EffectSpec {
  int frameMs = 100;       // time per animation frame (+0x9C)
  int sizeCm = 0;          // edge length of the billboard, 0 = the size in the .bi file (+0x94)
  bool fixedFile = false;  // the file does not depend on the explosion option (FUN_0052ba40)
};

class SpriteEffects {
 public:
  explicit SpriteEffects(const Vfs& vfs) : vfs_(vfs) {}
  std::vector<SpriteEffect> list;
  const BiAnim* anim(const std::string& path);  // loaded once
  // FUN_0052b1f0 with the file, light, bitmap operation and cloud rise of the callers; explosions = false turns
  // EXPL.BI into LOWEXPL.BI unless spec.fixedFile; nullptr when the file is missing
  SpriteEffect* spawn(const std::string& bi, const Vec3& pos, const EffectSpec& spec, bool explosions);
  // FUN_0052b350 for every sprite (20 ms): emitters, frame, chain points (chainAt: the light sprites' 400 ms frame,
  // FUN_00549210), rise, drift and speed, end after the last frame; burst(e, end) for a sprite with a burst object
  // (the world moves it; returns whether the sprite ends)
  void tick(MsRand& rng, std::vector<Vec3>& chainAt, const std::function<bool(SpriteEffect&, bool)>& burst);

 private:
  const Vfs& vfs_;
  std::map<std::string, std::unique_ptr<BiAnim>> anims_;
};

}  // namespace sarac
