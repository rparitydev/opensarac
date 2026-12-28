#include "game/world_context.h"

#include <cmath>
#include <cstdio>
#include <utility>
#include "core/city.h"
#include "core/terrain.h"

namespace sarac {

std::string MessageBox::pop() {
  std::string m = std::move(text);
  text.clear();
  ms = nextMs;
  nextMs = 3000;
  silent = nextSilent;
  nextSilent = false;
  return m;
}

float WorldContext::ground(float x, float z) const {
  // Terrain::heightAt() works in "cell space" (x = cx*cell, z = cz*cell)
  const Terrain& t = *terrain;
  const float cx = x / t.cellSize + t.width / 2, cz = t.depth / 2 - z / t.cellSize;
  return t.heightAt(cx * t.cellSize, cz * t.cellSize);
}

std::string WorldContext::mapSquare(float x, float z) const {  // FUN_0054f3a0: "%c%d%d", letters without 'I'
  const Terrain& t = *terrain;
  const int S = 12, offX = t.width / 2, offZ = t.depth / 2;
  const int px = int(std::lround(x)), pz = int(std::lround(z));
  const int mxp = ((px >> S) + offX) * 45 >> 10, myp = (offZ - (pz >> S) - 1) * 45 >> 10;
  char letter = char('A' + (myp / 9) * 5 + mxp / 9);
  if (letter > 'H') ++letter;  // no 'I'
  char buf[16];
  std::snprintf(buf, sizeof buf, "%c%d%d", letter, myp % 9 + 1, mxp % 9 + 1);
  return buf;
}

std::string WorldContext::cityName(int sel) const {
  static const int kWorld[] = {-1, 3, 0, 1, 2, 4, 5};
  return sel >= 1 && sel <= 6 && kWorld[sel] < int(cities.size()) ? cities[size_t(kWorld[sel])].name : std::string();
}

bool WorldContext::cityRect(int sel, int& x, int& z, int& w, int& d) const {
  static const int kWorld[] = {-1, 3, 0, 1, 2, 4, 5};  // SEL_CITY -> world order (cityName)
  if (sel < 1 || sel > 6 || kWorld[sel] >= int(cities.size()) || !terrain) return false;
  const City& c = cities[size_t(kWorld[sel])];
  const Terrain& t = *terrain;
  auto cellToWorldX = [&](float cx) { return (cx - t.width / 2) * t.cellSize; };
  auto cellToWorldZ = [&](float cz) { return (t.depth / 2 - cz) * t.cellSize; };
  const float cs = cellToWorldX(1.0f) - cellToWorldX(0.0f);
  x = int(cellToWorldX(float(c.cellX)));
  z = int(cellToWorldZ(float(c.cellZ)));
  w = int(float(c.cellDX) * cs);
  d = int(float(c.cellDZ) * cs);
  return true;
}

void WorldContext::playAt(Sfx s, const Vec3& at, float volume) const {  // FUN_00459590
  const float p[3] = {at.x, at.y, at.z};
  mixer->play3d(s, p, volume);
}

}  // namespace sarac
