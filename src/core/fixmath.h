// Integer helpers of SARAC.EXE (Mathlib), rebuilt from their tables by formula (nothing copied from the EXE).
#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include "core/math_constants.h"

namespace sarac::fx {

// FUN_00575e24: 64-bit square root through the table 0x5b99f4 = floor(sqrt(i) * 65536) (13-bit mantissa, even shift,
// rounding right shift)
inline uint32_t sqrt64(uint64_t v) {
  uint32_t hi = uint32_t(v >> 32), lo = uint32_t(v);
  int shift = 0;
  if (hi != 0) {
    int b = 31;
    while (!(hi >> b)) --b;
    const int cl = (b + 1) & 31;  // shrd masks the count
    lo = cl ? uint32_t((uint64_t(hi) << (32 - cl)) | (lo >> cl)) : lo;
    shift = b + 1;
  }
  if (lo >= 0x2000) {
    int b = 31;
    while (!(lo >> b)) --b;
    int cl = b - 12;
    shift += cl;
    if (shift & 1) { ++cl; ++shift; }
    lo >>= cl;
  }
  uint32_t r = uint32_t(std::floor(std::sqrt(double(lo)) * 65536.0));
  int c = (shift >> 1) - 16;
  if (c >= 0) return r << c;
  c = -c;
  r += (1u << c) >> 1;
  return r >> c;
}
// FUN_00576028 (ECX, EDX): |(x, z)|; FUN_00575e72 (ECX, EDX, stack): |(x, y, z)| - 64-bit sums of squares
inline int length2(int x, int z) { return int(sqrt64(uint64_t(int64_t(x) * x + int64_t(z) * z))); }
inline int length3(int x, int y, int z) {
  return int(sqrt64(uint64_t(int64_t(x) * x + int64_t(y) * y + int64_t(z) * z)));
}
// FUN_00575edd (ECX, EDX, stack divisor): ECX * EDX / divisor (64-bit imul, idiv: towards zero)
inline int mulDiv(int a, int b, int div) { return div ? int(int64_t(a) * b / div) : 0; }
// FUN_00575e98 (ECX value, EDX shift, stack divisor): (value << shift) / divisor in 64 bit (idiv)
inline int shiftDiv(int value, int shift, int div) { return int((int64_t(value) << shift) / div); }
// FUN_0047b160: arcsine table 0x5b91f0 = round(asin(i / 1024) * 1024 / 2pi) for 0..1023, +-256 beyond, odd
inline int asin1024(int c) {
  if (c > 0x3ff) return 0x100;
  if (c < -0x3ff) return -0x100;
  const int a = std::abs(c);
  const int t = int(std::lround(std::asin(double(a) / 1024.0) * 1024.0 / (2.0 * kPi)));
  return c < 0 ? -t : t;
}
// FUN_0047b1a0: 0x100 - FUN_0047b160 (arccosine in 1024ths of a turn)
inline int acos1024(int c) { return 0x100 - asin1024(c); }
// FUN_0047b0e0 / FUN_0047b060: round(1024 sin / cos(a * 2pi / 1024)), a taken modulo 1024 (tables, exact by formula)
inline int sin1024(int a) {
  a &= 0x3FF;
  return int(std::lround(1024.0 * std::sin(a * kTwoPi / 1024.0)));
}
inline int cos1024(int a) {
  a &= 0x3FF;
  return int(std::lround(1024.0 * std::cos(a * kTwoPi / 1024.0)));
}

// Quarter wave table 0x5C7B04 = trunc(1024 cos(i * 2pi / 4096)), i = 0..0x400 (checked against the EXE in the
// selftest); FUN_004c58b0 (cos) / FUN_004c5900 (sin) mirror it by quadrant, a in 4096ths of a turn
inline int quarterCos(int i) { return int(1024.0 * std::cos(double(i) * kTwoPi / 4096.0)); }
inline int cos4096(int a) {
  a &= 0xFFF;
  if (a & 0x800) return (a & 0x400) ? quarterCos(0x1000 - a) : -quarterCos(a - 0x800);
  return (a & 0x400) ? -quarterCos(0x800 - a) : quarterCos(a);
}
inline int sin4096(int a) {
  a &= 0xFFF;
  if (a & 0x800) return (a & 0x400) ? -quarterCos(a - 0xC00) : -quarterCos(0xC00 - a);
  return (a & 0x400) ? quarterCos(a - 0x400) : quarterCos(0x400 - a);
}
// FUN_00553290(10): v * 1024 / |v| (64-bit shift division); FUN_00553370: n(a x b), zero -> (1024, 0, 0)
inline void norm1024(int v[3]) {
  const int l = length3(v[0], v[1], v[2]);
  if (l != 0) for (int k = 0; k < 3; ++k) v[k] = shiftDiv(v[k], 10, l);
}
// returns false when a x b is zero (out is then (1024, 0, 0))
inline bool cross1024(const int a[3], const int b[3], int out[3]) {
  const int c[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - b[0] * a[1]};
  const int l = length3(c[0], c[1], c[2]);
  if (l == 0) {
    out[0] = 0x400;
    out[1] = 0;
    out[2] = 0;
    return false;
  }
  for (int k = 0; k < 3; ++k) out[k] = shiftDiv(c[k], 10, l);
  return true;
}

// The same for integer vectors held as std::array (positions, rows of the 1024 frames)
using Vec3i = std::array<int, 3>;
inline void norm1024(Vec3i& v) { norm1024(v.data()); }
inline Vec3i cross1024(const Vec3i& a, const Vec3i& b) {
  Vec3i out{};
  cross1024(a.data(), b.data(), out.data());
  return out;
}
// FUN_005536d0(10): the horizontal pair (x, z) scaled to length 1024 (unchanged when zero)
inline void norm1024(int& x, int& z) {
  const int l = length2(x, z);
  if (l != 0) {
    x = shiftDiv(x, 10, l);
    z = shiftDiv(z, 10, l);
  }
}
// signed v / 1024 towards zero as the original writes it: (v + ((v >> 31) & 0x3FF)) >> 10
inline int div1024(int v) { return (v + ((v >> 31) & 0x3FF)) >> 10; }

}  // namespace sarac::fx
