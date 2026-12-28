// Bleeding animals (FUN_0047fc40 start, FUN_0047fc80 per entry, FUN_00402940 hit point): a hit by a guided torpedo
// or harpoon makes the animal bleed from the model point nearest to the hit along its forward row, every
// rand(300, 400) ms for at most 900000 ms. The blood sprite, the animal's place and its points are the world's.
#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <vector>

#include "render/raster.h"

namespace sarac {

constexpr uint32_t kBleedMs = 900000;

struct Bleed {
  int animal = -1;
  uint32_t next = 0, end = 0;  // +0x10 clock of the next drop, +0x14 the end
  int point = 0;               // model point
};

inline Bleed startBleedAt(int animal, uint32_t now, int delayMs, int point) {
  return {animal, now + uint32_t(delayMs), now + kBleedMs, point};
}

// the hit projected onto the forward row (+0x80, >> 10), then the first model point with the smallest |proj - z|;
// -1 without points
inline int bleedPoint(const Vec3& forward, const Vec3& d, const std::vector<std::array<int, 3>>& pts) {
  const int proj = (int(std::lround(forward.x * 1024)) * int(d.x) + int(std::lround(forward.y * 1024)) * int(d.y) +
                    int(std::lround(forward.z * 1024)) * int(d.z)) >> 10;
  int best = -1, bestD = 0x7fffffff;
  for (size_t k = 0; k < pts.size(); ++k)
    if (const int dz = std::abs(proj - pts[k][2]); dz < bestD) {
      bestD = dz;
      best = int(k);
    }
  return best;
}

// A322: a bleed point must be one of the model's points (a foreign 0x35 carries it unchecked in the original)
inline bool bleedPointValid(int point, size_t points) { return point >= 0 && size_t(point) < points; }

inline bool bleedOver(const Bleed& b, uint32_t now) { return now > b.end; }
inline bool bleedDue(const Bleed& b, uint32_t now) { return b.next < now; }

}  // namespace sarac
