// Animated sprites (game/sprite_effects.h).
#include "game/sprite_effects.h"

#include <algorithm>
#include "core/vfs.h"
#include "game/tick.h"

namespace sarac {

const BiAnim* SpriteEffects::anim(const std::string& path) {
  if (auto it = anims_.find(path); it != anims_.end()) return it->second.get();
  auto a = loadBi(vfs_, path);
  auto& slot = anims_[path];
  if (a) slot = std::make_unique<BiAnim>(std::move(*a));
  return slot.get();
}

SpriteEffect* SpriteEffects::spawn(const std::string& bi, const Vec3& pos, const EffectSpec& spec, bool explosions) {
  const bool lowExplosion = !spec.fixedFile && !explosions && bi == "OBJECT\\EXPL\\EXPL.BI";
  const std::string file = lowExplosion ? "OBJECT\\EXPL\\LOWEXPL.BI" : bi;
  const BiAnim* a = anim(file);
  if (!a) return nullptr;
  list.push_back({a, pos, std::max(1, spec.frameMs), spec.sizeCm, 0});
  SpriteEffect& e = list.back();
  e.light = file.find("EXPL.BI") != std::string::npos;  // EXPL / LOWEXPL / BLEXPL (FUN_0052b1f0 param_4 = 1)
  // bitmap operation (FUN_0052b1f0 param_6 at every call site): lighten for expl / blexpl, copy for lowexpl and
  // cloud, darken for blood (FUN_0052c5f0 callers 0x47ff81 / 0x5436ab)
  e.op = file.find("LOWEXPL") != std::string::npos ? 0 : e.light ? 1 : file.find("BLOOD") != std::string::npos ? 2 : 0;
  if (file.find("CLOUD") != std::string::npos || file.find("BLOOD") != std::string::npos) e.emit = SpriteEffect::Emit::None;
  if (file.find("CLOUD") != std::string::npos) {
    e.cloudClass = true;
    // FUN_0052c060: rising cloud, +0xA0 = 2500 at every caller, +0xA8 = 2500 * 20 / (frames * frame time)
    e.maxSpeed = 2500;
    e.inc = (2500 * 20) / std::max(1, int(a->frames.size()) * e.frameMs);
  }
  return &e;
}

void SpriteEffects::tick(MsRand& rng, std::vector<Vec3>& chainAt, const std::function<bool(SpriteEffect&, bool)>& burst) {
std::vector<SpriteEffect> emitted;
  for (size_t i = 0; i < list.size();) {  // FUN_0052b350
    SpriteEffect& e = list[i];
    if (e.emit != SpriteEffect::Emit::None && (e.emitMs -= kTickMs) < 1) {  // vtable +0x34 (see Effect::emit)
      const int s = e.size > 0 ? e.size : e.anim->size;
      const bool smoke = e.emit == SpriteEffect::Emit::Smoke;
      const int h = smoke ? s / 2 : 2 * s / 3;
      const Vec3 at = e.pos + Vec3{float(rng.range(-h, h)), float(rng.range(-h, h)),
                                   float(rng.range(-h, h))};
      if (const BiAnim* an = anim(smoke ? "OBJECT\\CLOUD\\CLOUD.BI" : "OBJECT\\BLOOD\\BLOOD.BI")) {
        SpriteEffect c{an, at, smoke ? 250 : 100, smoke ? s / 3 : s, 0};
        c.emit = SpriteEffect::Emit::None;
        c.cloudClass = smoke;
        if (smoke) {
          c.maxSpeed = 2500;
          c.inc = (2500 * 20) / std::max(1, int(an->frames.size()) * 250);
        } else {
          c.rise = 2500;  // +0xAC, +0xB0 = 0: constant
          c.op = 2;
        }
        emitted.push_back(c);
      }
      e.emitMs = smoke ? rng.range(140, 200) : rng.range(100, 160);
    }
    const int frameBefore = e.ageMs / e.frameMs;
    e.ageMs += kTickMs;  // integer ms like +0x8C (a float sum reaches 599.99 after 30 ticks)
    // FUN_0052b350: on the frame change to n, vtable +0x38 (light +0x3C; clouds 0) and n * ms >= 400 > (n - 1) * ms
    // -> FUN_00549210(position, 5000): every lying mine within 5000 cm goes off (chain reaction)
    if (const int n = e.ageMs / e.frameMs;
        n > frameBefore && e.light && !e.cloudClass && n * e.frameMs > 399 && (n - 1) * e.frameMs < 400)
      chainAt.push_back(e.pos);
    if (e.rise) e.pos.y = float(int(e.pos.y) + (e.rise >> 10));  // FUN_0052c730 (vtable 0x5959AC +0x14)
    e.pos = e.pos + e.drift;
    if (e.maxSpeed > 0) {  // FUN_0052c370
      if (e.speed < e.maxSpeed) e.speed += e.inc;
      e.pos.y = float(int(e.pos.y) + perTick(e.speed));
    }
    bool end = e.ageMs / e.frameMs >= int(e.anim->frames.size());
    if (e.burst >= 0 && burst) end = burst(e, end);  // FUN_0052c590 (the world moves the burst object)
    if (end) list.erase(list.begin() + long(i));
    else ++i;
  }
  list.insert(list.end(), emitted.begin(), emitted.end());
}

}  // namespace sarac
