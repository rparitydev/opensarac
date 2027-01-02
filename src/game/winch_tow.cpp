// The winch and the winch tow (game/winch_tow.h).
#include "game/winch_tow.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include "core/fixmath.h"
#include "core/math_constants.h"
#include "game/sub.h"

namespace sarac {

TowFollow towFollowOfRows(const Vec3& pos, float yaw, float pitch, float roll) {
  TowFollow f;
  f.pos = pos;
  int sd[3], up[3], fw[3];
  subAxesRad(yaw, pitch, roll, sd, up, fw);
  anglesFromRows(sd, fw, f.a1, f.a2, f.a3);
  f.yaw = yaw;
  f.pitch = pitch;
  f.roll = roll;
  return f;
}

// FUN_0051eb30 (one tick of ms): not yet hanging (+0x1C0 = 0) and |towed - tower| = d >= 500: the time it still needs
// T = max((d - 400) / 250, |yaw diff| / 344, |pitch diff| / 344, |roll diff| / 344) * 1000 (DAT_005dadc4 = 250 cm/s,
// DAT_005dadc8 = 344 / 4096 turn per s); T >= ms: position = tower + (towed - tower) * ((T - ms) * 400 / T + d - 400)
// / d, each angle += trunc(diff * ms / T) (at least one unit towards it). Otherwise it hangs: the tower's rows and
// tower - up * 400 >> 10; true at the moment it starts hanging. A223, asm 0x51eb8e..0x51ec34: the targets
// are FUN_004c59a0 of the tower's rows as FUN_0051e890 (pitch asin(forward.y), roll asin(side.y), the heading of the
// forward row in x / z with its quadrant), compared with the towed one's fields +0x16C / +0x170 without wrapping and
// +0x174 wrapped to +-0x800; the rows are rebuilt from the identity with FUN_0051e920(+0x16C) / FUN_0051e9c0(+0x170) /
// FUN_0051ea60(+0x174), unshifted - so the shown pitch / roll are a1 / a2 in 4096ths of a turn.
bool towFollowStep(TowFollow& f, const Vec3& tpos, float tyaw, float tpitch, float troll, int ms) {
  const double d[3] = {double(f.pos.x) - tpos.x, double(f.pos.y) - tpos.y, double(f.pos.z) - tpos.z};
  const double len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
  if (!f.attached && len >= 500) {
    int tsd[3], tup[3], tfw[3], t1 = 0, t2 = 0, t3 = 0;
    subAxesRad(tyaw, tpitch, troll, tsd, tup, tfw);
    anglesFromRows(tsd, tfw, t1, t2, t3);
    const int dp = t1 - f.a1, dr = t2 - f.a2;
    int dy = t3 - f.a3;
    if (dy > 0x800) dy -= 0x1000;
    if (dy < -0x800) dy += 0x1000;
    // __ftol of each term (asm 0x51ec41..), the largest as unsigned
    const int64_t t = std::max({int64_t((len - 400.0) / 250.0 * 1000.0), int64_t(std::abs(dp) / 344.0 * 1000.0),
                                int64_t(std::abs(dr) / 344.0 * 1000.0), int64_t(std::abs(dy) / 344.0 * 1000.0)});
    if (t >= ms && t > 0) {
      const double k = ((double(t) - ms) * 400.0 / double(t) + len - 400.0) / len;
      f.pos = {float(tpos.x + d[0] * k), float(tpos.y + d[1] * k), float(tpos.z + d[2] * k)};
      auto step = [&](int diff, int& a) {
        if (diff == 0) return;
        int s = int(diff * double(ms) / double(t));
        if (s == 0) s = diff > 0 ? 1 : -1;
        a += s;
      };
      step(dp, f.a1);
      step(dr, f.a2);
      step(dy, f.a3);
      constexpr double kRad = 2.0 * kPi / 4096.0;
      f.yaw = float((f.a3 & 0xfff) * kRad);
      f.pitch = float(f.a1 * kRad);
      f.roll = float(f.a2 * kRad);
      return false;
    }
  }
  int sd[3], up[3], fw[3];
  subAxesRad(tyaw, tpitch, troll, sd, up, fw);
  f.pos = {float(int(tpos.x) - ((up[0] * 400) >> 10)), float(int(tpos.y) - ((up[1] * 400) >> 10)),
           float(int(tpos.z) - ((up[2] * 400) >> 10))};
  f.yaw = tyaw;
  f.pitch = tpitch;
  f.roll = troll;
  const bool now = !f.attached;
  f.attached = true;
  return now;
}

void winchRows(WinchAim& w, const int* up, const int* side, const int* fwd) {
  for (int k = 0; k < 3; ++k) {
    w.d[k] = -up[k];
    w.r[k] = side[k];
    w.f[k] = fwd[k];
  }
  {
    const int s = fx::sin4096(w.ay), c = fx::cos4096(w.ay);
    int t[3];
    for (int k = 0; k < 3; ++k) t[k] = w.d[k] * c + w.f[k] * s;
    for (int k = 0; k < 3; ++k) w.d[k] = t[k];
    fx::norm1024(w.d);
    fx::cross1024(w.d, w.r, w.f);
  }
  {
    const int s = fx::sin4096(w.ax), c = fx::cos4096(w.ax);
    int t[3];
    for (int k = 0; k < 3; ++k) t[k] = w.r[k] * c - w.d[k] * s;
    for (int k = 0; k < 3; ++k) w.r[k] = t[k];
    fx::norm1024(w.r);
    fx::cross1024(w.r, w.f, w.d);
  }
}

}  // namespace sarac
