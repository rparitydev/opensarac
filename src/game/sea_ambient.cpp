// Floating particles and ground bubbles (game/sea_ambient.h).
#include "game/sea_ambient.h"

#include <algorithm>
#include <cmath>
#include "core/math_constants.h"
#include "core/terrain.h"
#include "game/audio.h"

namespace sarac {

void SeaAmbient::scatter(int cx, int cy, int cz) {
  constexpr int kSize = 0x1000;  // DAT_00643bf8
  if (particles.empty()) { particles.resize(20000 / 9); reset = true; }
  if (reset) {  // FUN_00536490 + FUN_00535ff0
    for (SeaParticle& q : particles) {
      q.p[0] = range(-kSize, kSize) + cx;
      q.p[1] = range(-kSize, kSize) + cy;
      q.p[2] = range(-kSize, kSize) + cz;
      for (int k = 0; k < 8; ++k) {
        const int a = range(-12, 12), b = range(-12, 12);
        q.ox[k] = a > 0 ? a + 8 : a - 8;
        q.oy[k] = b > 0 ? b + 8 : b - 8;
      }
    }
    reset = false;
  }
}

void SeaAmbient::updateBubbles(bool visualEffects, const Vec3& cam, uint32_t frameMs) {  // FUN_00535b20 (per frame)
  if (!visualEffects || !ctx_.terrain) { bubbles.clear(); return; }  // FUN_00532ef0
  static const char* const kFile[3] = {"object\\bubbles\\bubl_b.ob", "object\\bubbles\\bubl.ob",
                                       "object\\bubbles\\bubl_e.ob"};  // FUN_00535e60 kinds 0 / 1 / 2
  for (int k = 0; k < 3; ++k)
    if (!models[k]) models[k] = hooks_.model(kFile[k]);
  const uint32_t now = uint32_t(ctx_.clockMs);
  // FUN_004495e0 on the first facet: the flick (8 x 120 ms from the first draw, +0x70) has shown its last frame;
  // never drawn (+0x70 = 0) -> not finished
  auto finished = [&](const GroundBubble& b) {
    const SceneModel* m = b.in.model;
    if (!m || m->facetFlick.empty() || m->facetFlick[0].frames.empty() || b.in.flickFirst.empty()) return false;
    const SceneModel::Flick& fl = m->facetFlick[0];
    const uint32_t first = b.in.flickFirst[0];
    if (first == 0) return false;
    const int nf = int(fl.frames.size());
    if (fl.ms < 0) return nf <= int((now - first) / uint32_t(-fl.ms)) + 1;
    if (fl.ms == 0) return nf <= b.in.flickFrame[0] + 1;
    return nf <= int(now / uint32_t(fl.ms)) + 1;
  };
  auto make = [&](int kind, Vec3 p) {
    GroundBubble b;
    b.kind = kind;
    b.in = SceneObject{models[kind], p, 1, 0, 0, 1};  // FUN_00466fa0(name, x, y, z, 0, 0, 0x400)
    return b;
  };
  // FUN_00459590(ECX = bubble, EDX = 2 BUBBLE) at the object; FUN_00459b40 stops it when the object goes
  auto sound = [&](GroundBubble& b) {
    if (!ctx_.mixer) return;
    const float q[3] = {b.in.pos.x, b.in.pos.y, b.in.pos.z};
    b.voice = ctx_.mixer->play3d(Sfx::Bubble, q, 0.8f);
  };
  auto drop = [&](size_t i) {
    if (ctx_.mixer && bubbles[i].voice) ctx_.mixer->stop(bubbles[i].voice);
    bubbles.erase(bubbles.begin() + long(i));
  };
  // The list DAT_00643bd8 is walked with the next pointer read first: a successor (removed, appended at the end with
  // FUN_00425630) is reached in the same pass unless the old one was the last
  for (size_t i = 0; i < bubbles.size();) {
    GroundBubble& b = bubbles[i];
    const bool last = i + 1 == bubbles.size();
    const Vec3 d = b.in.pos - cam;
    const float dist = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);  // FUN_00575e72
    if (dist > 5000) { drop(i); continue; }
    int next = -1;
    if (b.kind == 2) {
      if (finished(b)) { drop(i); continue; }
    } else if (b.kind == 1) {
      // +0x24 < 500 or rand(0, 3000) < frame time -> the end animation
      if (b.projDist < 500 || range(0, 3000) < int(frameMs)) next = 2;
    } else if (finished(b)) {
      next = 1;
    }
    if (next < 0) { ++i; continue; }
    const Vec3 at = b.in.pos;  // the successor keeps the position (no ground placement, vtable +0x60 only)
    // **assumption** (A166): +0x24 of the new object is uninitialised heap memory in the original (operator new); it
    // is read in this pass when the successor is reached before its first draw. We take the predecessor's last drawn
    // distance: same position, same camera, so it is what the first draw would store.
    const float inherited = b.projDist;
    drop(i);
    bubbles.push_back(make(next, at));
    bubbles.back().projDist = inherited;
    if (starts.size() < 256) {
      const Vec3 dd = at - cam;
      starts.push_back({inherited, bubbles.back().projDist, std::sqrt(dd.x * dd.x + dd.y * dd.y + dd.z * dd.z)});
    }
    sound(bubbles.back());
    if (last) break;
  }
  const Terrain& t = *ctx_.terrain;
  // no limit in the original: it retries until 4 stand or a try lands on ground texture 10; ours stops after 10000
  // tries of one frame (own safety net against a hang, never reached in practice)
  for (int tries = 0; bubbles.size() < 4 && tries < 10000; ++tries) {
    const int dist = range(3000, 6000), ang = range(0, 0x3FF);
    const float a = float(ang) * kTwoPiF / 1024.0f;
    Vec3 p{cam.x + float(int(std::sin(a) * 1024.0f) * dist >> 10), 0,
           cam.z + float(int(std::cos(a) * 1024.0f) * dist >> 10)};  // FUN_0047b0e0 / FUN_0047b060
    // the map index is masked (+0x30 / +0x34) - the map wraps
    const int cx = ((int((p.x / t.cellSize + t.width / 2)) % t.width) + t.width) % t.width;
    const int cz = ((int((t.depth / 2 - p.z / t.cellSize)) % t.depth) + t.depth) % t.depth;
    if ((t.a[size_t(cz * t.width + cx)] >> 12) == 0xA) return;  // ground texture 10: no bubbles (and none this frame)
    const float ground = ctx_.ground(p.x, p.z);
    p.y = ground + 200;
    if (hooks_.inside(p)) continue;  // FUN_0054b3c0 at ground + 200
    // vtable +0x28 = FUN_004b04e0 (terrain +0x6C): y = ground - lowest part y
    p.y = ground - (models[0] ? float(models[0]->ob.minY) : 0.0f);
    bubbles.push_back(make(0, p));
    sound(bubbles.back());
  }
}

}  // namespace sarac
