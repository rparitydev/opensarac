#include "game/animal_grid.h"

#include <algorithm>

namespace sarac {

void AnimalGrid::build(const std::vector<Animal>& animals, float halfWidth) {
  half = halfWidth;
  squares.assign(size_t(kSquares * kSquares), {});
  for (int i = 0; i < int(animals.size()); ++i) {
    const Animal& an = animals[size_t(i)];
    const int sx = std::clamp(int((an.cx + half) / kSquareCm), 0, kSquares - 1);
    const int sz = std::clamp(int((an.cz + half) / kSquareCm), 0, kSquares - 1);
    squares[size_t(sx * kSquares + sz)].push_back(i);
  }
}

int AnimalGrid::askFor(float x, float z) {
  const int sx = square(x), sz = square(z);
  if (sx < 0 || sz < 0 || sx >= kSquares || sz >= kSquares || asked == sx * kSquares + sz) return -1;
  asked = sx * kSquares + sz;
  const std::vector<int>& sq = squares[size_t(asked)];
  return sq.empty() ? -1 : sq.front();
}

float AnimalGrid::radiusOf(const ObModel* box) {
  if (!box) return 100;
  return std::max({float(box->maxX - box->minX), float(box->maxY - box->minY), float(box->maxZ - box->minZ)}) / 2;
}

}  // namespace sarac
