#include "core/terrain.h"

#include <algorithm>
#include <cmath>

#include "core/textfile.h"
#include "core/vfs.h"

namespace sarac {

// cell index wrapped like the original (& in_ECX[0xC] / [0xD] = width - 1 / depth - 1, FUN_00549ec0); clamped if the
// size is no power of two
static int wrapIndex(int i, int n) { return (n & (n - 1)) == 0 ? (i & (n - 1)) : std::clamp(i, 0, n - 1); }

int Terrain::heightRaw(int cx, int cz) const {
  cx = wrapIndex(cx, width);
  cz = wrapIndex(cz, depth);
  return a[size_t(cz) * width + cx] & 0x0FFF;
}

std::array<int, 2> Terrain::blockDepth(int r, int c) const {
  int lo = 0, hi = 0;  // lo: 0 = unset (the original's sentinel), as in the asm
  for (int i = 0; i < 32; ++i)
    for (int j = 0; j < 32; ++j) {
      const int v = seaLevel() - heightRaw(r * 32 + i, c * 32 + j) * heightScale + 30000;
      if (v < lo || lo == 0) lo = v;
      if (hi < v) hi = v;
    }
  return {lo, hi};
}

int Terrain::texture(int cx, int cz) const {
  cx = wrapIndex(cx, width);
  cz = wrapIndex(cz, depth);
  return a[size_t(cz) * width + cx] >> 12;
}

float Terrain::heightAt(float wx, float wz) const {
  // cell space: x to the right, z = rows (row r = world z (depth/2 - r) * cell, so the "top" edge of the original
  // (larger world z) is the smaller row)
  const int S0 = cellSize;
  int sh = 0;
  while ((1 << sh) < S0) ++sh;
  const int ix = int(std::floor(wx)), iz = int(std::floor(wz));
  const int c0 = ix >= 0 ? ix >> sh : -((-ix + S0 - 1) >> sh), r0 = iz >= 0 ? iz >> sh : -((-iz + S0 - 1) >> sh);
  auto h = [&](int cx, int cz) { return heightRaw(cx, cz) * int(heightScale); };  // vtable +0x54
  int A = h(c0, r0), B = h(c0 + 1, r0), C = h(c0, r0 + 1), D = h(c0 + 1, r0 + 1);
  int X = c0 << sh, T = r0 << sh;  // left edge, top edge (in rows)
  int S = S0, s = sh, level = 8;
  const int px = ix, pz = iz;
  auto half = [](int a) { return a / 2; };  // cdq / sub / sar: towards zero
  auto quarter = [](int a) { return a / 4; };
  for (;;) {
    const int d = std::abs(A - B - C + D);
    if (level <= 1 || d <= S0 * level / 8 / 4 || !quartering) break;  // DAT_005dc5c8 (Strg Alt F3)
    S /= 2;
    --s;
    level /= 2;
    const bool left = px - X < S, top = pz - T < S;
    if (left && top) {
      const int nB = half(A + B), nC = half(A + C), nD = quarter(A + B + C + D);
      B = nB; C = nC; D = nD;
    } else if (left) {
      const int nA = half(A + C), nB = quarter(A + B + C + D), nD = half(C + D);
      A = nA; B = nB; D = nD;
      T += S;
    } else if (top) {
      const int nA = half(A + B), nC = quarter(A + B + C + D), nD = half(B + D);
      A = nA; C = nC; D = nD;
      X += S;
    } else {
      const int nA = quarter(A + B + C + D), nB = half(B + D), nC = half(C + D);
      A = nA; B = nB; C = nC;
      X += S;
      T += S;
    }
  }
  auto mulShift = [](int a, int b, int sft) { return int((long long)a * b >> sft); };  // FUN_00575f34
  const int dx = px - X, dt = pz - T;
  if (S - dt > dx)  // top-left triangle (A)
    return float(A + mulShift(dt, C - A, s) + mulShift(dx, B - A, s));
  return float(D - mulShift(dt - S, B - D, s) + mulShift(S - dx, C - D, s));  // bottom-right triangle (D): asm 0x549e20 sub
}

void Terrain::normalAt(float wx, float wz, float& nx, float& ny, float& nz) const {
  const int S = cellSize;
  const int ix = int(std::floor(wx)), iz = int(std::floor(wz));
  const int c0 = int(std::floor(float(ix) / float(S))), r0 = int(std::floor(float(iz) / float(S)));
  auto h = [&](int cx, int cz) { return float(heightRaw(cx, cz) * int(heightScale)); };
  const float A = h(c0, r0), B = h(c0 + 1, r0), C = h(c0, r0 + 1), D = h(c0 + 1, r0 + 1);
  const int dx = ix - c0 * S, dt = iz - r0 * S;
  ny = float(S);
  // world z grows against the rows: the z component is (lower row - upper row) seen in world z
  if (S - dt > dx) { nx = A - B; nz = C - A; }
  else { nx = C - D; nz = D - B; }
}

float Terrain::heightAtBilinear(float wx, float wz) const {
  const float fx = wx / cellSize, fz = wz / cellSize;
  const int x0 = int(std::floor(fx)), z0 = int(std::floor(fz));
  const float tx = fx - x0, tz = fz - z0;
  const float h00 = float(heightRaw(x0, z0)), h10 = float(heightRaw(x0 + 1, z0));
  const float h01 = float(heightRaw(x0, z0 + 1)), h11 = float(heightRaw(x0 + 1, z0 + 1));
  const float h = (h00 * (1 - tx) + h10 * tx) * (1 - tz) + (h01 * (1 - tx) + h11 * tx) * tz;
  return h * heightScale;
}

std::optional<Terrain> loadTerrain(const Vfs& vfs, std::string* error) {
  auto d = vfs.read("TRN\\SARAC.TRN");
  if (!d || d->size() < 10) {
    if (error) *error = "TRN\\SARAC.TRN missing";
    return std::nullopt;
  }
  auto rd = [&](size_t o) { return uint16_t((*d)[o] | (*d)[o + 1] << 8); };
  Terrain t;
  t.gridStep = rd(0);
  t.heightStep = rd(2);
  t.width = rd(4);
  t.depth = rd(6);
  t.cellSize = t.gridStep << 8;
  t.heightScale = t.heightStep >> 4;
  const size_t n = size_t(t.width) * t.depth;
  const size_t hdr = (d->size() == n * 4 + 10) ? 10 : 8;  // 5th field only present in the 10-byte variant
  if (hdr == 10) t.header4 = rd(8);
  if (d->size() < hdr + n * 4) {
    if (error) *error = "TRN\\SARAC.TRN truncated";
    return std::nullopt;
  }
  t.a.resize(n);
  t.b.resize(n);
  for (size_t i = 0; i < n; ++i) {
    t.a[i] = rd(hdr + 4 * i);
    t.b[i] = rd(hdr + 2 + 4 * i);
  }
  if (auto lines = loadTextLines(vfs, vfs.local("TRN\\SARAC.TTT"))) t.textureNames = *lines;
  return t;
}

}  // namespace sarac
