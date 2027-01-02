// The sonar display (game/sonar_display.h): keys, the blit with the artifact disturbance, the second view.
#include "game/sonar_display.h"

#include <algorithm>
#include <cmath>
#include "core/math_constants.h"

namespace sarac {

void SonarDisplay::cycleRange() {  // FUN_0043bc50(0)
  range = range < 100000 ? range * 2 : 25000;
  last = -1e9;
}

void SonarDisplay::cycleView() {  // FUN_004bef00
  if (circles) {
    circles = false;
  } else {
    circles = true;
    relief = !relief;
  }
  last = -1e9;
}

void SonarDisplay::drawMiniAt(uint16_t* fb, int x, int y, int w, int h, double clockMs,
                              const std::function<void()>& render) {
  // swap the cockpit sonar state with the mini view's own picture, draw, swap back
  std::swap(pix, miniPix);
  std::swap(texts, miniTexts);
  std::swap(last, miniLast);
  const int ox = left, oy = top, ow = width, oh = height;
  if (miniRect != std::array<int, 4>{x, y, w, h}) {  // moved into / out of a dialog widget: new picture at once
    miniRect = {x, y, w, h};
    last = clockMs - 0x201;
  }
  left = x; top = y; width = w; height = h;
  draw(fb, clockMs, render);
  left = ox; top = oy; width = ow; height = oh;
  std::swap(pix, miniPix);
  std::swap(texts, miniTexts);
  std::swap(last, miniLast);
}

void SonarDisplay::draw(uint16_t* fb, double clockMs, const std::function<void()>& render) {
  if (clockMs - last > 0x200) {
    render();
    last = clockMs;
  }
  const int w = width, h = height;
  if (pix.size() != size_t(w) * size_t(h)) return;
  const int n = int(pix.size());
  const int k = (noise - 2) / 8 + 1;  // cdq / and 7 / sar 3: towards zero
  for (int y = 0; y < h; ++y) {
    int off = 0;
    if (noise > 0 && y > 0 && y < h - 1) {
      // FUN_0047b0e0(3t + 32y) = round(1024 sin(a * 2pi / 1024)) (table, by formula); * noise / 4096 towards zero;
      // FUN_0047b1f0(-k, k) = rand() % (2k + 1) - k with MSVC rand (global state seeded from the system timer
      // FUN_0047b230 and reseeded elsewhere - not reproducible in the original either; own state here)
      const int a = int((uint32_t(clockMs) * 3u + uint32_t(32 * y)) & 0x3ffu);
      const int sn = int(std::lround(1024.0 * std::sin(double(a) * 2.0 * kPi / 1024.0)));
      rng = rng * 0x343fdu + 0x269ec3u;
      const int rnd = int((rng >> 16) & 0x7fffu);
      off = sn * noise / 4096 + rnd % (2 * k + 1) - k;
    }
    for (int x = 0; x < w; ++x) {
      const int src = std::clamp(y * w + x + off, 0, n - 1);  // the original reads across row ends
      const int sxp = left + x, syp = top + y;
      if (sxp >= 0 && sxp < 640 && syp >= 0 && syp < 480) fb[syp * 640 + sxp] = pix[size_t(src)];
    }
  }
}

void SonarDisplay::stampTexts() {
  if (textRenderer)
    for (const SonarText& t : texts) textRenderer(pix, width, height, t.x - left, t.y - top, t.text, t.color, t.centred);
}

}  // namespace sarac
