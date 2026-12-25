#pragma once
// Internal to the world (game/world*.cpp): helpers shared by its files.

#include "game/world.h"

#include <array>
#include <memory>
#include <string>
#include <vector>

namespace sarac::world_detail {
inline void netAxes(const Vec3& dir, Vec3& side, Vec3& up) {  // the net's rows: side = (0,1,0) x dir, up = dir x side
  const float l = std::sqrt(dir.x * dir.x + dir.z * dir.z);
  side = l > 1e-4f ? Vec3{dir.z / l, 0, -dir.x / l} : Vec3{1, 0, 0};
  up = {dir.y * side.z - dir.z * side.y, dir.z * side.x - dir.x * side.z, dir.x * side.y - dir.y * side.x};
}
// fog colour FUN_0045c450(0, 0x29, 0x37) passed to FUN_0044f330 (FUN_00474b00): RGB (0, 41, 55)
inline constexpr uint16_t kWaterColor = (0 >> 3) << 11 | (41 >> 2) << 5 | (55 >> 3);

// Texture coordinates per facet vertex, reimplementing Load.cpp FUN_0046bae0 (see ob_objects.md).
inline std::vector<std::array<float, 2>> computeUV(const ObModel& ob, const ObFacet& f, int W, int H,
                                            const std::array<float, 6>& box) {
  const size_t n = f.idx.size();
  std::vector<std::array<float, 2>> uv(n, {0, 0});
  auto P = [&](size_t j) { const auto& p = ob.points[size_t(f.idx[j])]; return Vec3{float(p[0]), float(p[1]), float(p[2])}; };
  if (f.map == ObFacet::Fit4 && n == 4) {
    uv = {{{0, 0}}, {{float(W), 0}}, {{float(W), float(H)}}, {{0, float(H)}}};
    return uv;
  }
  if (!f.uv.empty()) {  // tag 0x46: entry vi refers to file-order vertex -> idx position n-1-vi
    for (const auto& e : f.uv) {
      const size_t j = n - 1 - size_t(e[0]);
      if (j < n) uv[j] = {float(std::clamp(e[1], 0, W - 1)), float(std::clamp(e[2], 0, H - 1))};
    }
    return uv;
  }
  if (f.map == ObFacet::Box) {
    // FUN_00466790: type from "Mapping y/x/z" (0/1/2) or "y-/x-/z-" (3/4/5) (parser FUN_004677b0); jump table
    // 0x466e2c: 0/3 (x,z), 1/4 (z,y), 2/5 (x,y), each u = W*(a - min)/(max - min), v = H*(b - min)/(max - min)
    // over the (texture, group, type) box; u mirrored (W - u) for types 3, 4 and 2 (not 5); then v = H - v and both
    // clamped to [1/16, size - 1/16] (16.16 fixed point)
    const int t = f.mapType % 3;
    const bool mirror = f.mapType == 3 || f.mapType == 4 || f.mapType == 2;
    for (size_t j = 0; j < n; ++j) {
      const Vec3 p = P(j);
      float a, b, a0, a1, b0, b1;
      if (t == 2) { a = p.x; b = p.y; a0 = box[0]; a1 = box[3]; b0 = box[1]; b1 = box[4]; }
      else if (t == 1) { a = p.z; b = p.y; a0 = box[2]; a1 = box[5]; b0 = box[1]; b1 = box[4]; }
      else { a = p.x; b = p.z; a0 = box[0]; a1 = box[3]; b0 = box[2]; b1 = box[5]; }
      float u = (a - a0) / std::max(1.0f, a1 - a0) * W;
      if (mirror) u = W - u;
      const float v = H - (b - b0) / std::max(1.0f, b1 - b0) * H;
      uv[j] = {std::clamp(u, 1.0f / 16, W - 1.0f / 16), std::clamp(v, 1.0f / 16, H - 1.0f / 16)};
    }
    return uv;
  }
  // Planar: basis from edge idx1->idx0 and the orthogonalised edge idx1->idx2, 4 world units per texel.
  const Vec3 p0 = P(0), p1 = P(1), p2 = P(2);
  Vec3 d1 = p0 - p1, d2 = p2 - p1;
  const float dd = d1.x * d1.x + d1.y * d1.y + d1.z * d1.z;
  if (dd <= 0) return uv;
  const float k = (d1.x * d2.x + d1.y * d2.y + d1.z * d2.z) / dd;
  d2 = d2 - d1 * k;
  const float l1 = std::sqrt(dd), l2 = std::sqrt(std::max(1e-6f, d2.x * d2.x + d2.y * d2.y + d2.z * d2.z));
  std::vector<std::array<float, 2>> a(n);  // in file order (reverse of idx)
  for (size_t kk = 0; kk < n; ++kk) {
    const Vec3 p = P(n - 1 - kk);
    a[kk] = {(p.x * d1.x + p.y * d1.y + p.z * d1.z) / l1 / 4, (p.x * d2.x + p.y * d2.y + p.z * d2.z) / l2 / 4};
  }
  for (size_t kk = 1; kk < n; ++kk) { a[kk][0] -= a[0][0]; a[kk][1] -= a[0][1]; }
  a[0] = {0, 0};
  const float ra = a[1][0], rb = a[1][1], rl = std::sqrt(ra * ra + rb * rb);
  if (rl > 0) {
    for (size_t kk = 1; kk < n; ++kk) {
      const float u = a[kk][0], v = a[kk][1];
      a[kk] = {(v * rb + u * ra) / rl, (v * ra - u * rb) / rl};
    }
  }
  float minU = 0, maxU = 0, maxV = 0;
  for (const auto& e : a) { minU = std::min(minU, e[0]); }
  for (auto& e : a) e[0] -= minU;
  for (const auto& e : a) { maxU = std::max(maxU, e[0]); maxV = std::max(maxV, e[1]); }
  if (f.map == ObFacet::Stretch) {
    for (auto& e : a) { e[0] = maxU > 0 ? e[0] * W / maxU : 0; e[1] = maxV > 0 ? e[1] * H / maxV : 0; }
  } else if (maxU > W - 1 || maxV > H - 1) {
    const float s2 = std::min((W - 1) / std::max(1.0f, maxU), (H - 1) / std::max(1.0f, maxV));
    for (auto& e : a) { e[0] *= s2; e[1] *= s2; }
  }
  for (size_t j = 0; j < n; ++j) {
    const auto& e = a[n - 1 - j];
    uv[j] = {std::clamp(e[0], 0.0f, float(W - 1)), std::clamp(H - e[1], 0.0f, float(H - 1))};
  }
  return uv;
}

// FUN_00493b50 (Mngr_obj.cpp, 16-bit, DAT_005c4620 == 2): textures whose name starts with TRN\HICOLOR get every
// pixel, and OBJECT* textures their non-zero pixels, brightened by 0x3C per 8-bit channel (FUN_0045c4b0/c0/d0 ->
// +0x3C, max 0xFF -> FUN_0045c450); not for names containing EXPL, CLOUD, BLOOD, BUBBLES, \LIGHTS\ or ICO (A200)
inline void brightenOnLoad(Image& img, const std::string& name) {
  if (img.bpp != 2) return;
  std::string up = name;
  for (char& ch : up) ch = char(std::toupper(static_cast<unsigned char>(ch)));
  const bool ground = up.rfind("TRN\\HICOLOR", 0) == 0;
  bool object = up.rfind("OBJECT", 0) == 0;
  for (const char* ex : {"EXPL", "CLOUD", "BLOOD", "BUBBLES", "\\LIGHTS\\", "ICO"})
    if (up.find(ex) != std::string::npos) object = false;
  if (!ground && !object) return;
  for (uint16_t& v : img.pixels16) {
    if (!ground && v == 0) continue;
    const int r = std::min(0xFF, int((v >> 8) & 0xF8) + 0x3C), g = std::min(0xFF, int((v >> 3) & 0xFC) + 0x3C),
              b = std::min(0xFF, int((v & 31) << 3) + 0x3C);
    v = uint16_t((r & 0xF8) << 8 | (g & 0xFC) << 3 | b >> 3);
  }
}

inline std::unique_ptr<Image> halve(const Image& src) {  // 2x2 box filter, RGB565
  auto dst = std::make_unique<Image>();
  dst->width = std::max(1, src.width / 2);
  dst->height = std::max(1, src.height / 2);
  dst->pixels16.resize(size_t(dst->width) * dst->height);
  for (int y = 0; y < dst->height; ++y)
    for (int x = 0; x < dst->width; ++x) {
      int r = 0, g = 0, b = 0;
      for (int k = 0; k < 4; ++k) {
        const uint16_t v = src.pixels16[size_t(2 * y + k / 2) * src.width + 2 * x + k % 2];
        r += v >> 11; g += (v >> 5) & 63; b += v & 31;
      }
      dst->pixels16[size_t(y) * dst->width + x] = uint16_t((r / 4) << 11 | (g / 4) << 5 | (b / 4));
    }
  return dst;
}

inline std::string dirOf(const std::string& path) {
  const auto p = path.rfind('\\');
  return p == std::string::npos ? std::string() : path.substr(0, p + 1);
}
}  // namespace sarac::world_detail
