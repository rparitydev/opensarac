#include "game/debris.h"

#include <algorithm>
#include <cstdlib>
#include <functional>

#include "core/fixmath.h"

namespace sarac {
namespace {

using P3 = std::array<int, 3>;

P3 cross(const P3& a, const P3& b) {  // FUN_00553370: n(a x b), 1024
  const int x = a[1] * b[2] - a[2] * b[1], y = a[2] * b[0] - a[0] * b[2], z = a[0] * b[1] - b[0] * a[1];
  const int l = fx::length3(x, y, z);
  if (l == 0) return {0x400, 0, 0};
  return {fx::shiftDiv(x, 10, l), fx::shiftDiv(y, 10, l), fx::shiftDiv(z, 10, l)};
}
void norm3(P3& v) {  // FUN_00553290(10)
  const int l = fx::length3(v[0], v[1], v[2]);
  if (l != 0) for (int& c : v) c = fx::shiftDiv(c, 10, l);
}

}  // namespace

int MsRand::range(int lo, int hi) {
  if (lo > hi) std::swap(lo, hi);
  const int span = hi - lo;
  if (span < 10000) return next() % (span + 1) + lo;
  return int((uint64_t(uint32_t(next())) * uint32_t(span)) >> 15) + lo;  // FUN_00575f26(rand, span, 15)
}

std::vector<DebrisPiece> splitDebris(const ObModel& m) {
  std::vector<DebrisPiece> out;
  if (m.blocks.empty()) return out;
  const size_t nb = m.blocks.size();
  std::vector<std::vector<int>> kids(m.facets.size());  // nested blocks per facet, in list order (prepended)
  for (size_t b = 1; b < nb; ++b)
    if (m.blocks[b].parentFacet >= 0) kids[size_t(m.blocks[b].parentFacet)].insert(kids[size_t(m.blocks[b].parentFacet)].begin(), int(b));
  std::vector<uint8_t> detached(nb, 0);
  std::function<int(int)> blockSize, facetSize;
  facetSize = [&](int f) {  // FUN_00436680: closed ring of |dx| + |dy| + |dz|, plus the attached blocks
    const auto& idx = m.facets[size_t(f)].idx;
    int s = 0;
    for (size_t k = 0; k + 1 < idx.size(); ++k) {
      const auto& a = m.points[size_t(idx[k])];
      const auto& b = m.points[size_t(idx[k + 1])];
      s += std::abs(a[0] - b[0]) + std::abs(a[1] - b[1]) + std::abs(a[2] - b[2]);
    }
    if (idx.size() >= 2) {
      const auto& a = m.points[size_t(idx.back())];
      const auto& b = m.points[size_t(idx.front())];
      s += std::abs(a[0] - b[0]) + std::abs(a[1] - b[1]) + std::abs(a[2] - b[2]);
    }
    for (int c : kids[size_t(f)])
      if (!detached[size_t(c)]) s += blockSize(c);
    return s;
  };
  blockSize = [&](int b) {  // FUN_00436730
    int s = 0;
    for (int f : m.blocks[size_t(b)].facets) s += facetSize(f);
    return s;
  };
  int lastSize = 0;  // DAT_006200f4
  std::function<int(int)> find, findF;
  findF = [&](int f) {  // FUN_00436780
    for (int c : kids[size_t(f)]) {
      if (detached[size_t(c)]) continue;
      const int r = find(c);
      lastSize = blockSize(r);
      if (lastSize >= 1000) {
        if (r == c) detached[size_t(c)] = 1;
        return r;
      }
    }
    return -1;
  };
  find = [&](int b) {  // FUN_00436750: the facet list +0x10 is in reverse file order
    const auto& fs = m.blocks[size_t(b)].facets;
    for (auto it = fs.rbegin(); it != fs.rend(); ++it)
      if (const int r = findF(*it); r >= 0) return r;
    lastSize = blockSize(b);
    return b;
  };
  for (;;) {
    const int r = find(0);
    DebrisPiece p;
    p.size = lastSize;
    std::function<void(int)> collect = [&](int b) {
      for (int f : m.blocks[size_t(b)].facets) {
        p.facets.push_back(f);
        for (int c : kids[size_t(f)])
          if (!detached[size_t(c)]) collect(c);
      }
    };
    collect(r);
    // FUN_00436400 / FUN_00436430: mean of the distinct points of the facets
    std::vector<int> seen;
    int64_t sx = 0, sy = 0, sz = 0;
    for (int f : p.facets)
      for (int v : m.facets[size_t(f)].idx)
        if (std::find(seen.begin(), seen.end(), v) == seen.end()) {
          seen.push_back(v);
          sx += m.points[size_t(v)][0]; sy += m.points[size_t(v)][1]; sz += m.points[size_t(v)][2];
        }
    if (!seen.empty()) {
      const int n = int(seen.size());
      p.centre = {int(int32_t(sx) / n), int(int32_t(sy) / n), int(int32_t(sz) / n)};
    }
    out.push_back(std::move(p));
    if (r == 0) break;
    detached[size_t(r)] = 1;  // (already set by FUN_00436780 for the block it returned)
  }
  return out;
}

Debris makeDebris(const ObModel& m, const DebrisPiece& p, const P3& pos, const P3& dir, const P3& up, const P3& side,
                  uint32_t now, MsRand& rnd) {
  Debris d;
  const int life = rnd.range(-1000, 1000);  // FUN_00534540
  d.mask.assign(m.facets.size(), 0);
  for (int f : p.facets) d.mask[size_t(f)] = 1;
  d.pts = m.points;
  for (auto& q : d.pts)
    for (int k = 0; k < 3; ++k) q[size_t(k)] -= p.centre[size_t(k)];
  d.dir = dir; d.up = up; d.side = side;
  for (int k = 0; k < 3; ++k) d.pos[size_t(k)] = pos[size_t(k)] + p.centre[size_t(k)];  // FUN_004367d0 (not rotated)
  d.axis = rnd.range(0, 5);  // FUN_00436a20
  P3 v{rnd.next() - 0x4000, rnd.next() - 0x4000, rnd.next() - 0x4000};  // base: replaced by FUN_0052c790
  (void)v;
  d.vel = {rnd.next() - 0x4000, rnd.next() - 0x4000, rnd.next() - 0x4000};
  norm3(d.vel);
  d.end = now + uint32_t(life + 10000);
  d.size = std::max(p.size, 2000);
  return d;
}

bool tickDebris(Debris& d, uint32_t now, MsRand& rnd, bool& cloud) {
  cloud = false;
  d.smoke -= 20;
  if (d.size > 8000 && d.smoke < 1) {  // cloud.bi at (x, y + 100, z)
    cloud = true;
    d.smoke = rnd.range(0x8C, 0xC8);
  }
  if (d.end <= now) return false;
  if (d.landed) return true;
  constexpr int kStep = 0x50;
  auto add = [](P3& a, const P3& b, int sgn) { for (int k = 0; k < 3; ++k) a[size_t(k)] += sgn * (kStep * b[size_t(k)] >> 10); };
  switch (d.axis) {  // FUN_004b0820 .. FUN_004b0aa0, re-orthonormalised (FUN_00553370)
    case 0: case 1:
      add(d.dir, d.side, d.axis == 0 ? -1 : 1);
      d.side = cross(d.up, d.dir);
      d.dir = cross(d.side, d.up);
      break;
    case 2: case 3:
      add(d.dir, d.up, d.axis == 2 ? 1 : -1);
      d.up = cross(d.dir, d.side);
      d.dir = cross(d.side, d.up);
      break;
    case 4: case 5:
      add(d.up, d.side, d.axis == 5 ? 1 : -1);
      d.side = cross(d.up, d.dir);
      d.up = cross(d.dir, d.side);
      break;
    default: break;
  }
  for (int k = 0; k < 3; ++k) d.pos[size_t(k)] += d.vel[size_t(k)] * 0x14 >> 10;
  d.vel[1] += -4 - (d.size >> 11);
  for (int k : {0, 2}) {
    int& v = d.vel[size_t(k)];
    if (v >= 6) v -= 5;
    else if (v <= -6) v += 5;
  }
  return true;
}

}  // namespace sarac
