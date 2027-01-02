#include "game/joystick.h"

#include <algorithm>
#include <cstdlib>
#include <fstream>

namespace sarac::joy {

namespace {
int muldiv(int a, int b, int c) { return c == 0 ? 0 : int(int64_t(a) * b / c); }  // FUN_00575edd (imul / idiv)
}

bool loadCalib(const std::filesystem::path& file, Calib& c) {
  std::ifstream f(file, std::ios::binary);
  int32_t v[11];
  if (!f || !f.read(reinterpret_cast<char*>(v), sizeof v) || f.peek() != std::char_traits<char>::eof()) return false;
  c = Calib{v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8], v[9], v[10]};
  return true;
}

bool saveCalib(const std::filesystem::path& file, const Calib& c) {
  const int32_t v[11] = {c.xMin, c.xC, c.xMax, c.yMin, c.yC, c.yMax, c.rMin, c.rC, c.rMax, c.zMin, c.zMax};
  std::ofstream f(file, std::ios::binary | std::ios::trunc);
  return f && f.write(reinterpret_cast<const char*>(v), sizeof v);
}

Derived derive(const Calib& c) {
  Derived d;
  d.dead = (c.xMax - c.xMin) / 16;
  d.sxNeg = (c.xC - c.xMin - d.dead) * 2 / 3;
  d.sxPos = (c.xMax - c.xC - d.dead) * 2 / 3;
  const int yDead = (c.yMax - c.yMin) / 16;
  d.syNeg = (c.yC - c.yMin - yDead) * 2 / 3;
  d.syPos = (c.yMax - c.yC - yDead) * 2 / 3;
  d.rDead = std::abs(c.rMax - c.rMin) / 16;
  d.srNeg = std::abs(c.rC - c.rMin) - d.rDead;
  d.srPos = std::abs(c.rMax - c.rC) - d.rDead;
  const int range = c.zMax - c.zMin;
  d.z1 = c.zMin + muldiv(range, 1, 20);
  d.z5 = c.zMin + muldiv(range, 5, 20);
  d.z13 = c.zMin + muldiv(range, 13, 20);
  d.z19 = c.zMin + muldiv(range, 19, 20);
  return d;
}

int stickAxis(int v, int c, int dead, int sNeg, int sPos) {
  if (std::abs(v - c) < dead) return 0;
  if (v < c) return -muldiv(0x200, c - dead - v, sNeg);
  return muldiv(0x200, v - dead - c, sPos);
}

int rudderAxis(int r, const Calib& c, const Derived& d) {
  const int dead = d.rDead;
  if (std::abs(r - c.rC) < dead) return 0;
  if (c.rMax < c.rMin) {  // 0x4626bf: inverted
    if (r < c.rC) return muldiv(0x200, c.rC - dead - r, d.srPos);
    return -muldiv(0x200, r - dead - c.rC, d.srNeg);
  }
  if (r < c.rC) return -muldiv(0x200, c.rC - dead - r, d.srNeg);
  return muldiv(0x200, r - dead - c.rC, d.srPos);
}

bool throttleTarget(int z, const Calib& c, const Derived& d, int& last, int& target) {
  if (last == kThrottleUnset) { last = z; return false; }
  if (z == last) return false;
  if (std::abs(z - last) < std::abs(c.zMax - c.zMin) / 25) return false;
  last = z;
  if (c.zMin > c.zMax) {  // 0x4627bd: inverted axis
    if (z > d.z1) target = 100;
    else if (z > d.z13) target = muldiv(100, z - d.z13, d.z1 - d.z13);
    else if (z > d.z19) target = 0;
    else target = -10;
  } else {
    if (z < d.z1) target = 100;
    else if (z < d.z13) target = 100 - muldiv(100, z - d.z1, d.z13 - d.z1);
    else if (z < d.z19) target = 0;
    else target = -10;
  }
  return true;
}

int povView(int pov) {
  switch (pov) {
    case 0: return 8;
    case 90: return 7;
    case 180: return 6;
    case 270: return 5;
    case -1: return -1;
    default: return 0;
  }
}

namespace {
constexpr FfEffect kFf[14] = {
    // bit, continuous, kind, duration, period, direction, magnitude, offset, attack, level, fade, level
    {0x1, true, FfEffect::Sine, -1, 100000, 4500, 1000, 0, 100, 0, 100, 0, {}, 0},       // 0x44c590: slow
    {0x2, true, FfEffect::Sine, -1, 100000, 4500, 3500, 0, 100, 0, 100, 0, {}, 0},       // 0x44c5c0: fast
    {0x10, true, FfEffect::SawUp, -1, 142857, 0, 6000, 500, 5000, 2000, 5000, 2000, {}, 0},  // 0x44c5f0: contact
    {0x4, true, FfEffect::SawUp, -1, 142857, 4500, 3000, 500, 5000, 2000, 5000, 2000, {}, 0},  // 0x44c620
    {0x8, true, FfEffect::SawUp, -1, 142857, 4500, 4000, 500, 5500, 2000, 5500, 2000, {}, 0},  // 0x44c660
    {0x20, true, FfEffect::Sine, -1, 125000, 4500, 4500, 0, 5000, 0, 5000, 3000, {}, 0},  // 0x44c6a0: teleport
    {0x40, false, FfEffect::Square, 400000, 250000, 0, 5000, 0, 6000, 3000, 7000, 3000, {}, 0},  // 0x44c6d0: dock
    {0x80, false, FfEffect::Square, 800000, 200000, 4500, 7000, 1000, 5000, 9000, 10000, 0, {}, 0},  // destroyed
    {0x100, false, FfEffect::Square, 200000, 200000, 4500, 4000, 1000, 5000, 9000, 10000, 0, {}, 0},  // hit <= 50
    {0x200, false, FfEffect::Square, 200000, 200000, 4500, 7000, 1000, 5000, 9000, 10000, 0, {}, 0},  // hit > 50
    {0x400, false, FfEffect::Custom, 500000, 100000, 0, 0, 0, 0, 0, 0, 0, {0, 5000, 5000, 5000, 0}, 5},  // harpoon/net
    {0x800, false, FfEffect::Custom, 400000, 100000, 0, 0, 0, 0, 0, 0, 0, {0, 10000, 30000, 0, 0}, 4},  // torpedo
    {0x1000, false, FfEffect::Custom, 500000, 100000, 0, 0, 0, 0, 0, 0, 0, {0, 20000, 60000, 60000, 0}, 5},  // heavy
    {0x2000, false, FfEffect::Custom, 500000, 100000, 0, 0, 0, 0, 0, 0, 0, {0, -20000, -60000, -60000, 0}, 5},  // mines
};
}  // namespace

const FfEffect* ffEffects() { return kFf; }

const FfEffect* ffEffect(uint32_t bit) {
  for (const FfEffect& e : kFf)
    if (e.bit == bit) return &e;
  return nullptr;
}

int ffHitDirection(int face) {
  switch (face) {
    case 1: return 0;
    case 2: return 18000;
    case 4: return 13500;
    case 5: return 27000;
    case 6: return 9000;
    default: return 4500;
  }
}

bool calibAbortKey(int sdlKeycode) {
  constexpr int kMask = 0x40000000;  // SDLK_SCANCODE_MASK
  // a character (WM_CHAR, type 2): letters, digits, Space, Return, Esc, Tab, ...
  if (!(sdlKeycode & kMask)) return sdlKeycode > 0;
  const int sc = sdlKeycode & ~kMask;
  if (sc >= 58 && sc <= 69) return true;   // F1..F12 (scancode table 0x5B2F10: 0x3B..0x44, 0x57, 0x58)
  if (sc >= 73 && sc <= 82) return true;   // Insert, Home, PageUp, (Delete), End, PageDown, arrows
  if (sc >= 84 && sc <= 99) return true;   // keypad: a character with Num Lock, else a navigation code (keypad 5)
  return false;                            // Print 70, Scroll Lock 71, Pause 72, Num Lock 83, Caps 57, modifiers ...
}

Raw fromPad(const Pad& p) {
  Raw r;
  r.ok = true;
  auto axis = [](int v) { return std::clamp(v + 32768, 0, 65535); };
  r.x = axis(p.lx);
  r.y = axis(p.ly);
  r.r = axis(p.rx);
  r.z = std::clamp(32767 + muldiv(p.lt - p.rt, 32768, 32767), 0, 65535);  // one axis for both triggers
  const int dx = (p.right ? 1 : 0) - (p.left ? 1 : 0), dy = (p.down ? 1 : 0) - (p.up ? 1 : 0);
  static constexpr int kPov[3][3] = {{315, 0, 45}, {270, -1, 90}, {225, 180, 135}};
  r.pov = kPov[dy + 1][dx + 1];
  for (int i = 0; i < 10; ++i)
    if (p.button[i]) r.buttons |= 1u << i;
  return r;
}

int rumbleLevel(const FfEffect& e, int64_t ms) {
  if (ms < 0) return 0;
  const int64_t len = e.durationUs < 0 ? -1 : e.durationUs / 1000;
  if (len >= 0 && ms >= len) return -1;
  if (e.kind == FfEffect::Custom) {  // linear between the samples, magnitudes clipped like DirectInput (+-10000)
    const int64_t per = std::max(1, e.periodUs / 1000);
    const int i = int(ms / per);
    if (i + 1 >= e.sampleCount) return std::min(10000, std::abs(e.samples[e.sampleCount - 1]));
    const int a = std::min(10000, std::abs(e.samples[i])), b = std::min(10000, std::abs(e.samples[i + 1]));
    return a + int((b - a) * (ms - i * per) / per);
  }
  const int full = std::min(10000, e.magnitude + std::abs(e.offset));
  const int64_t att = e.attackUs / 1000, fade = e.fadeUs / 1000;
  if (att > 0 && ms < att) return e.attackLevel + int((full - e.attackLevel) * ms / att);
  if (len >= 0 && fade > 0 && ms > len - fade) return full + int((e.fadeLevel - full) * (ms - (len - fade)) / fade);
  return full;
}

void Rumble::start(uint32_t bit, int64_t nowMs) {
  const FfEffect* e = ffEffect(bit);
  if (!e) return;
  for (int i = 0; i < n_; ++i)
    if (runs_[i].bit == bit) {
      if (!e->continuous) runs_[i].at = nowMs;  // a one-shot effect starts again
      return;
    }
  if (n_ < 14) runs_[n_++] = Run{bit, nowMs};
}

void Rumble::stop(uint32_t bit) {
  for (int i = 0; i < n_; ++i)
    if (runs_[i].bit == bit) {
      runs_[i] = runs_[--n_];
      return;
    }
}

bool Rumble::running(uint32_t bit) const {
  for (int i = 0; i < n_; ++i)
    if (runs_[i].bit == bit) return true;
  return false;
}

void Rumble::levels(int64_t nowMs, uint16_t& low, uint16_t& high) {
  int lo = 0, hi = 0;
  for (int i = 0; i < n_;) {
    const FfEffect& e = *ffEffect(runs_[i].bit);
    const int v = rumbleLevel(e, nowMs - runs_[i].at);
    if (v < 0) { runs_[i] = runs_[--n_]; continue; }
    (e.kind == FfEffect::Sine ? hi : lo) = std::max(e.kind == FfEffect::Sine ? hi : lo, v);
    ++i;
  }
  low = uint16_t(int64_t(lo) * 65535 / 10000);
  high = uint16_t(int64_t(hi) * 65535 / 10000);
}

}  // namespace sarac::joy
