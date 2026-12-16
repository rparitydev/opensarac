// Terrain TRN\SARAC.TRN (1024x1024 cells). Spec: docs/formats/terrain.md
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <array>
#include <vector>

namespace sarac {
class Vfs;

struct Terrain {
  // Header (5 x u16), see Terrain.cpp FUN_00539760: GridStep=16, HeightStep=2048, W=1024, D=1024,
  // optional 5th field (default 7). Cell size = GridStep << 8 = 4096 world units (confirmed via
  // FUN_00540760). Height = (a & 0xFFF) << (log2(HeightStep) - 4) = raw * 128 (confirmed:
  // 12-bit terrain class FUN_00543f70 / getter FUN_00550110).
  int gridStep = 16, heightStep = 2048;
  int heightScale = 128;  // world units per raw height step (HeightStep >> 4)
  // sea level (terrain +0x5C, FUN_00539760: second header field << 8 = 524288 for HeightStep 2048)
  int seaLevel() const { return heightStep << 8; }
  int cellSize = 4096;    // world units per cell
  int width = 1024, depth = 1024;
  int header4 = 7;
  std::vector<uint16_t> a, b;   // per cell: a = height (12 bit) | texture << 12, b = class

  int heightRaw(int cx, int cz) const;     // index wrapped (FUN_00549ec0 masks), 0..4095
  int texture(int cx, int cz) const;       // 0..11 -> index into TRN\SARAC.GT$
  // FUN_00549ec0 -> FUN_00549bc0 (TERRAIN2 vtable +0x6C): the cell is quartered while its corners are not planar
  // enough (|A - B - C + D| > cell * level / 32, levels 8/4/2, DAT_005dc5c8 = 1), then interpolated linearly over the
  // triangle (top-left or bottom-right of the diagonal); integer arithmetic like the original. World units.
  float heightAt(float wx, float wz) const;
  // DAT_005dc5c8 (1; Strg Alt F3 FUN_004608d0 toggles it, no debug flag needed): 0 = no quartering
  static inline bool quartering = true;
  float heightAtBilinear(float wx, float wz) const;  // the former interpolation (tests)
  // FUN_0054a040: normal of the cell triangle under the point (no quartering): top-left (A - B, S, C - A), bottom-right
  // (C - D, S, D - B) in cell space (rows = -z); out: x, y, z with y = cell size (not normalised)
  void normalAt(float wx, float wz, float& nx, float& ny, float& nz) const;
  // FUN_00543f70 (end): per 32 x 32-cell block (r = column block, c = row block) min / max over its 1024 cells of
  // seaLevel - height + 30000 (height = vtable +0x54 = raw * heightScale, the cell's corner) -> table +0x2DD4 / +0x2DD8
  // (stored at k = r * 32 + c; read by FUN_0047ffe0 as +0x2DD4 + 8 * (i - 32 * j) = k - 992)
  std::array<int, 2> blockDepth(int r, int c) const;
  std::vector<std::string> textureNames;   // from TRN\SARAC.GT$
};

std::optional<Terrain> loadTerrain(const Vfs& vfs, std::string* error = nullptr);

}  // namespace sarac
