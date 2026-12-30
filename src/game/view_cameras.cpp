// Orbit camera and remote camera view (game/view_cameras.h).
#include "game/view_cameras.h"

#include <algorithm>

#include "core/fixmath.h"

namespace sarac {

void OrbitCamera::step(int ms, int objectRadius) {
  auto wrap = [](int& v) { if (v >= 0x400) v -= 0x400; else if (v < -0x400) v += 0x400; };
  if (held[0]) yaw -= ms >> 2;    // 1: clockwise (FUN_0045fb70)
  if (held[1]) yaw += ms >> 2;    // 2: counter-clockwise (FUN_0045fba0)
  if (held[2]) dist -= ms << 2;   // 3: zoom in (FUN_0045fbd0)
  if (held[3]) dist += ms << 2;   // 4: zoom out (FUN_0045fc00)
  if (held[4]) pitch += ms >> 2;  // 5: from above (FUN_0045fc30)
  if (held[5]) pitch -= ms >> 2;  // 6: from below (FUN_0045fc60)
  wrap(yaw);
  wrap(pitch);
  // FUN_00456d00 (asm 0x457027): minimum distance (r * 14) / 10 with r = object +0x18 (largest point distance of the
  // model, Ob_ReadVertices); FUN_0045fc00 / FUN_00458d90: at most 20000
  const int r = objectRadius;
  dist = std::clamp(dist, r * 14 / 10, 20000);
}

void PhotoView::reset(const Player::Camera* c) {
  lastMs = 0;
  if (!c) return;
  for (int k = 0; k < 3; ++k) { f[k] = c->f[k]; u[k] = c->u[k]; s[k] = c->s[k]; }
}

// FUN_004b4410 (left) / FUN_004b44b0 (right): forward -/+= side * t >> 10, side = n(up x forward), forward = n(side x
// up); FUN_004b4550 (up) / FUN_004b45f0 (down): forward +/-= up * t >> 10, up = n(forward x side), forward = n(side x up)
// (FUN_00553370: dest = n(a x b)); t = DAT_00640e74 - DAT_00642a68 (0 for the first event), then DAT_00642a68 = now
void PhotoView::key(Key k, double clockMs) {
  const int t = lastMs != 0 ? int(clockMs - lastMs) : 0;
  const int* by = (k == PhotoLeft || k == PhotoRight) ? s : u;
  const int sg = (k == PhotoRight || k == PhotoUp) ? 1 : -1;
  for (int i = 0; i < 3; ++i) f[i] += sg * ((by[i] * t) >> 10);
  if (k == PhotoLeft || k == PhotoRight) fx::cross1024(u, f, s);
  else fx::cross1024(f, s, u);
  fx::cross1024(s, u, f);
  lastMs = clockMs != 0 ? clockMs : 1;
}

}  // namespace sarac
