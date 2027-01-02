#include "game/hud.h"

#include <sstream>

#include "core/font.h"
#include "core/math_constants.h"
#include "core/textfile.h"
#include "core/vfs.h"
#include "game/ui.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace sarac {

std::vector<HudElement> loadOnScreen(const Vfs& vfs) {
  std::vector<HudElement> out;
  auto lines = loadTextLines(vfs, vfs.local("CABIN\\ONSCREEN.TXT"));
  if (!lines) return out;
  for (const std::string& l : *lines) {
    std::istringstream ss(l);
    std::string t;
    if (!(ss >> t) || t == "OnScreenDisplay") continue;
    HudElement e;
    if (t == "e") {
      e.capsule = true;
      if (!(ss >> t)) continue;
    }
    static const struct { const char* name; HudElement::Type type; } kTypes[] = {
        {"Text", HudElement::Text},           {"HorzScale", HudElement::HorzScale},
        {"RHorzScale", HudElement::RHorzScale}, {"VertScale", HudElement::VertScale},
        {"RVertScale", HudElement::RVertScale}, {"Compass", HudElement::Compass},
        {"Anglemeter", HudElement::Anglemeter}, {"GunHyroscope", HudElement::GunHyroscope},
        {"GunSight", HudElement::GunSight},     {"Hyroscope", HudElement::Hyroscope},
        {"Emergency", HudElement::Emergency}};
    for (const auto& k : kTypes)
      if (t == k.name) e.type = k.type;
    ss >> e.x >> e.y;
    switch (e.type) {
      case HudElement::Text: {
        std::string a;
        ss >> a >> e.label;
        e.align = a == "Right" ? 1 : a == "Left2" ? 2 : a == "Right2" ? 3 : 0;
        std::getline(ss >> std::ws, e.value);
        break;
      }
      case HudElement::HorzScale: case HudElement::RHorzScale: case HudElement::VertScale:
      case HudElement::RVertScale:
        ss >> e.w >> e.h >> e.n;
        break;
      case HudElement::Emergency:
        std::getline(ss >> std::ws, e.label);
        break;
      default:
        ss >> e.w >> e.h;
        break;
    }
    e.color = rgb565(0, 200, 0);  // FUN_0045c500(0, 200, 0)
    e.blinkColor = rgb565(255, 0, 0);
    out.push_back(e);
  }
  return out;
}


namespace {
void hline(Framebuffer& fb, int x1, int x2, int y, uint16_t c) {  // FUN_00465570: ECX..EDX inclusive at y
  if (x2 < x1) std::swap(x1, x2);
  for (int x = x1; x <= x2; ++x) fb.set(x, y, c);
}
void vline(Framebuffer& fb, int x, int y1, int y2, uint16_t c) {  // FUN_00465470: x, EDX..stack inclusive
  if (y2 < y1) std::swap(y1, y2);
  for (int y = y1; y <= y2; ++y) fb.set(x, y, c);
}
void line(Framebuffer& fb, int x0, int y0, int x1, int y1, uint16_t c) {
  // FUN_00465960: x0 == x1 / y0 == y1 -> FUN_00465470 / FUN_00465570; |dy| < |dx| -> FUN_004657f0 from the left
  // point, else FUN_00465680 from the upper one (asm 0x576c8d..: start pixel, e = -major, per step e += 2 minor,
  // while e >= 0 minor step and e -= 2 major) -> minor offset floor((2 i |minor| + major) / (2 major))
  if (x0 == x1) { vline(fb, x0, y0, y1, c); return; }
  if (y0 == y1) { hline(fb, x0, x1, y0, c); return; }
  const int dx = std::abs(x1 - x0), dy = std::abs(y1 - y0);
  if (dy < dx) {
    if (x1 < x0) { std::swap(x0, x1); std::swap(y0, y1); }
    const int sy = y1 < y0 ? -1 : 1;
    for (int i = 0; i <= dx; ++i) fb.set(x0 + i, y0 + sy * ((2 * i * dy + dx) / (2 * dx)), c);
  } else {
    if (y1 < y0) { std::swap(x0, x1); std::swap(y0, y1); }
    const int sx = x1 < x0 ? -1 : 1;
    for (int i = 0; i <= dy; ++i) fb.set(x0 + sx * ((2 * i * dx + dy) / (2 * dy)), y0 + i, c);
  }
}
}  // namespace

void drawHudElement(Framebuffer& fb, Ui& ui, const Font& f, const HudElement& e, bool blinkPhase) {
  const uint16_t green = rgb565(0, 200, 0), orange = rgb565(255, 128, 0);
  const uint16_t col = e.blink && blinkPhase ? e.blinkColor : e.color;
  auto bar = [&](int x, int y, int w, int h, uint16_t c) {  // FUN_00576ff2
    for (int yy = y; yy < y + h; ++yy)
      for (int xx = x; xx < x + w; ++xx) fb.set(xx, yy, c);
  };
  switch (e.type) {
    case HudElement::Text: {
      std::string s = e.label;
      if (!e.value.empty()) s += (s.empty() ? "" : " ") + e.value;
      const int w = f.textWidth(s);
      ui.drawText(fb, f, e.align == 1 || e.align == 3 ? e.x - w : e.x, e.y, s, col);
      break;
    }
    case HudElement::HorzScale: case HudElement::RHorzScale:
    case HudElement::VertScale: case HudElement::RVertScale: {
      // segments w x h with 1 px gap, |v| = +0x34 in percent:
      // HORZ_SCALE (FUN_0043cd00): n|v|/100 filled from the left, (0,200,0) or (200,0,0) for v < 0;
      // RED_HORZ_SCALE (FUN_0043cf80): the same, filled segments 0/1/2 (255,0,0)/(255,130,0)/(255,255,0);
      // VERT_SCALE (FUN_0043c650): the top (100-|v|)n/100 empty, the rest below filled (0,200,0);
      // RED_VERT_SCALE (FUN_0043c910): the same, the bottom segments n-1/n-2/n-3 red/orange/yellow;
      // empty segments (0,100,0)
      const bool vert = e.type == HudElement::VertScale || e.type == HudElement::RVertScale;
      const bool red = e.type == HudElement::RHorzScale || e.type == HudElement::RVertScale;
      const int a = std::min(std::abs(e.pct), 100);
      const int filled = vert ? e.n - (100 - a) * e.n / 100 : std::min(e.n, e.n * a / 100);
      for (int k = 0; k < e.n; ++k) {
        const int fromEnd = vert ? e.n - 1 - k : k;  // 0 = the warning end (left / bottom)
        uint16_t c = rgb565(0, 100, 0);
        if (fromEnd < filled) {
          c = !vert && !red && e.pct < 0 ? rgb565(200, 0, 0) : green;
          if (red && fromEnd < 3)
            c = fromEnd == 0 ? rgb565(255, 0, 0) : fromEnd == 1 ? rgb565(255, 130, 0) : rgb565(255, 255, 0);
        }
        if (vert) bar(e.x, e.y + k * (e.h + 1), e.w, e.h, c);
        else bar(e.x + k * (e.w + 1), e.y, e.w, e.h, c);
      }
      break;
    }
    case HudElement::Compass: {
      // FUN_0043dcf0 (ctor FUN_0043db80: step = w/9, width 9 step): heading a = ((0x100 - dir) & 0x3FF) * 360 >> 10,
      // i = (a + 5) / 10, shift = (10i - a + 5) * step / 10; base line y+h; 9 ticks from i - 4 at x + shift + k step,
      // every 3rd long (h/2) and labelled N/E/S/W or "%d" (10 deg) centred at the top y, others h/4; (0,200,0);
      // pointer (255,128,0) below the base line: rows y+h+2..y+h+5 of half width 0..3 around x + 4.5 step
      const int step = e.w / 9, W = step * 9, base = e.y + e.h, h2 = e.h / 2;
      const int a = (int(std::lround(e.angle * 1024.0 / 360.0)) & 0x3FF) * 360 >> 10;
      const int i = (a + 5) / 10, shift = (i * 10 - a + 5) * step / 10;
      int v = i - 4 < 0 ? i + 32 : i - 4;
      hline(fb, e.x, e.x + W, base, green);
      for (int k = 0; k < 9; ++k, ++v) {
        if (v > 35) v -= 36;
        const int tx = e.x + shift + k * step;
        if (v % 3 == 0) {
          vline(fb, tx, base - h2, base, green);
          const std::string lab = v == 0 ? "N" : v == 9 ? "E" : v == 18 ? "S" : v == 27 ? "W" : std::to_string(v * 10);
          ui.drawText(fb, f, tx - f.textWidth(lab) / 2, e.y, lab, green);
        } else {
          vline(fb, tx, base - h2 / 2, base, green);
        }
      }
      const int cx = e.x + W / 2;
      for (int r = 0; r < 4; ++r) hline(fb, cx - r, cx + r, base + 2 + r, orange);
      break;
    }
    case HudElement::Anglemeter: {
      // FUN_0043e1e0 (ctor: step = h/5, q = w/4): pitch p = asin(+0x84) * 360 >> 10, i = round(p / 10),
      // shift = (10i - p + 5) step / 10; 5 ticks v = i-2+k at Yk = y+h - shift - k step: spine piece at x around Yk
      // (first to y+h, last to y) and tick x..x+q (v = 0: +3) in green (0, 75..240, 0) by v, labels "0" at x+q+5 /
      // "%d" |10v| at x+q+2, centred on Yk; pitch limits +0x334/+0x338 as red lines x+1..x+q at
      // y+h - step(m - p + 25)/10 when 0 <= m - p + 25 <= 50; pointer (255,128,0) left of x at y + h/2, "+" / "-"
      // left at the top / bottom (half size q/2)
      const int step = e.h / 5, q = e.w / 4, fh2 = f.height / 2;
      const int p = int(std::lround(e.angle * 1024.0 / 360.0)) * 360 >> 10;
      const int i = p >= -5 ? (p + 5) / 10 : (p - 5) / 10;
      const int shift = (i * 10 - p + 5) * step / 10;
      for (int k = 0; k < 5; ++k) {
        const int v = i - 2 + k;
        const uint16_t c = rgb565(0, v < -5 ? 75 : v > 6 ? 240 : (v + 10) * 15, 0);
        const int yk = e.y + e.h - k * step - shift;
        const int y1 = k == 4 ? e.y : yk - step + step / 2, y2 = k == 0 ? e.y + e.h : yk + step / 2;
        vline(fb, e.x, y1, y2, c);
        hline(fb, e.x, e.x + q + (v == 0 ? 3 : 0), yk, c);
        const std::string lab = std::to_string(std::abs(v * 10));
        ui.drawText(fb, f, e.x + q + (v == 0 ? 5 : 2), yk - fh2, lab, c);
      }
      for (int m : e.marks) {
        const int d = (m * 360 >> 15) - p + 25;
        if (d >= 0 && d <= 50) hline(fb, e.x + 1, e.x + q, e.y + e.h - step * d / 10, rgb565(200, 0, 0));
      }
      const int cy = e.y + e.h / 2;
      for (int r = 0; r < 4; ++r) vline(fb, e.x - 2 - r, cy - r, cy + r, orange);
      const int s = q / 2;
      hline(fb, e.x - 2 * s - 3, e.x - 3, e.y + s, orange);
      hline(fb, e.x - 2 * s - 3, e.x - 3, e.y + e.h - s, orange);
      vline(fb, e.x - s - 3, e.y, e.y + 2 * s, orange);
      break;
    }
    case HudElement::GunHyroscope: {
      // FUN_0043d990: fixed marks x-w/2..x-w/4 and x+w/4..x+w/2 at y; the world vertical as two pieces from r/2 to
      // r (r = w/2): s = right x forward horizontally = cos(roll), c = |sin(roll)|, dy = r s >> 10, dx = r c >> 10
      // (<= 2 -> 0); the upper end leans right when the right axis points up (+0x9C >= 0), all (0,200,0)
      const int r = e.w / 2, q = e.w / 4;
      const double rr = e.angle * kPiShort / 180.0;
      const int s1024 = int(std::cos(rr) * 1024.0), c1024 = int(std::abs(std::sin(rr)) * 1024.0);
      const int dy = r * s1024 >> 10;
      int dx = r * c1024 >> 10;
      if (dx <= 2) dx = 0;
      hline(fb, e.x - r, e.x - q, e.y, green);
      hline(fb, e.x + q, e.x + r, e.y, green);
      const int sx = std::sin(rr) <= 0 ? 1 : -1;  // right.y = -cos(pitch) sin(roll) (basis as World docking)
      line(fb, e.x + sx * dx, e.y - dy, e.x + sx * (dx / 2), e.y - dy / 2, green);
      line(fb, e.x - sx * dx, e.y + dy, e.x - sx * (dx / 2), e.y + dy / 2, green);
      break;
    }
    default: break;  // Emergency (cockpit lamp, World::emergencyLamp) / GunSight / Hyroscope (not in the file)
  }
}

std::vector<HudElement> layoutOnScreen(const std::vector<HudElement>& in, const Font& f, const Font& f2, int vx, int vy,
                                       int vw, int vh) {
  if (vy == 0) return in;  // DAT_0063972a == 0: the positions of the file
  std::vector<HudElement> out = in;
  const int W = vw, H = vh;
  auto sx = [&](int v) { return v * W / 640; };
  auto sy = [&](int v) { return v * H / 480; };
  auto clampX = [&](int x, int w) { return W < x + w ? W - w - 2 : x; };
  auto clampY = [&](int y, int h) { return H < y + h ? H - h - 2 : y; };
  for (HudElement& e : out) {
    switch (e.type) {
      case HudElement::Text: {
        std::string s = e.label;
        if (!e.value.empty()) s += (s.empty() ? "" : " ") + e.value;
        const bool right = e.align == 1 || e.align == 3, two = e.align >= 2;
        if (!right) {  // FUN_0043bc90 (Left / Left2): width / height of font 2 (+0x14 / +0x18)
          const int w = two ? std::max(f2.textWidth(e.label), f2.textWidth(e.value)) : f2.textWidth(s);
          const int h = two ? 2 * f2.height + 2 : f2.height;
          e.x = clampX(sx(e.x), w);
          e.y = clampY(sy(e.y), h);
        } else {  // FUN_0043c180 / FUN_0043c430: x * W / 640 - width (drawn right-aligned), height of the font in use
          const int h = two ? 2 * f.height + 2 : f.height;
          e.x = sx(e.x);
          e.y = clampY(sy(e.y), h);
        }
        break;
      }
      case HudElement::HorzScale: case HudElement::RHorzScale: {  // FUN_0043cc30
        const int segW = ((e.w + 1) * W + W / 2) / 640 - 1, segH = (e.h * H + H / 2) / 480;
        const int total = (segW + 1) * e.n;
        e.x = clampX(sx(e.x), total);
        e.y = clampY(sy(e.y), e.h);  // +0x18 = the unscaled height
        e.w = segW;
        e.h = segH;
        break;
      }
      case HudElement::VertScale: case HudElement::RVertScale: {  // FUN_0043c580
        const int segW = (e.w * W + W / 2) / 640, segH = (e.h * H + H / 2) / 480;
        e.x = clampX(sx(e.x), e.w);  // +0x14 = the unscaled width
        e.y = clampY(sy(e.y), (e.h + 1) * e.n);  // +0x18 = (h + 1) n, unscaled
        e.w = segW;
        e.h = segH;
        break;
      }
      case HudElement::Compass: {  // FUN_0043dbe0: width a multiple of 9 ticks, half height, + font height + 1
        const int step = sx(e.w) / 9, half = sy(e.h) / 2;
        e.x = clampX(sx(e.x), step * 9);
        e.y = clampY(sy(e.y), f.height + 1 + half);
        e.w = step * 9;
        e.h = 2 * half;
        break;
      }
      case HudElement::Anglemeter: {  // FUN_0043e0c0: q = (w W / 640) / 4, width "45" + 2 + q; step = (h H / 480) / 5
        const int q = sx(e.w) / 4, step = sy(e.h) / 5;
        e.x = clampX(sx(e.x), f.textWidth("45") + 2 + q);
        e.y = clampY(sy(e.y), step * 5);
        e.w = q * 4;
        e.h = step * 5;
        break;
      }
      case HudElement::GunHyroscope:  // FUN_0043d890
        e.x = sx(e.x);
        e.y = sy(e.y);
        e.w = sx(e.w);
        e.h = sy(e.h);
        break;
      default:  // Emergency FUN_0043e8d0 and the rest: position only
        e.x = sx(e.x);
        e.y = sy(e.y);
        break;
    }
    e.x += vx;
    e.y += vy;
  }
  return out;
}

}  // namespace sarac
