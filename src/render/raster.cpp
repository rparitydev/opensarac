#include "render/raster.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace sarac {
namespace {
inline uint16_t shade565(uint16_t c, int l) {  // l: 0..512 (256 = unchanged, above brightens with clamping)
  if (l == 256) return c;
  const int r = std::min(31, ((c >> 11) * l) >> 8), g = std::min(63, (((c >> 5) & 63) * l) >> 8),
            b = std::min(31, ((c & 31) * l) >> 8);
  return uint16_t(r << 11 | g << 5 | b);
}
inline uint16_t mix565(uint16_t a, uint16_t b, int t) {  // t: 0..256 towards b
  const int ar = a >> 11, ag = (a >> 5) & 63, ab = a & 31;
  const int br = b >> 11, bg = (b >> 5) & 63, bb = b & 31;
  return uint16_t((ar + (((br - ar) * t) >> 8)) << 11 | (ag + (((bg - ag) * t) >> 8)) << 5 |
                  (ab + (((bb - ab) * t) >> 8)));
}
}  // namespace

Rasterizer::Rasterizer(int w, int h) : w_(w), h_(h), zbuf_(size_t(w) * h) {}

namespace {
// FUN_0044f4e0: colour table of 16 fog levels, per channel weight w / 64 of the original colour, the rest fog colour
// (DAT_005b18ee R, DAT_005b190e G, DAT_005b192e B; level 0 = unchanged) - red fades first, blue lasts longest
constexpr int kFogW[3][17] = {{64, 63, 57, 51, 45, 39, 33, 27, 21, 15, 9, 3, 0, 0, 0, 0, 0},
                              {64, 63, 58, 53, 48, 43, 38, 33, 28, 23, 18, 13, 8, 3, 0, 0, 0},
                              {64, 63, 59, 55, 51, 47, 43, 39, 35, 31, 27, 23, 19, 15, 11, 7, 3}};
}  // namespace

uint16_t Rasterizer::fogMix(uint16_t c, float f) const {
  // FUN_0044f4e0 (RGB565 branch, asm 0x44f6ad..): per level k = 1..16 and channel: floor(((64 - w_k) * fog8 + step *
  // w_k * value) / div) with step / div 8 / 512 (red, blue) and 4 / 256 (green), fog8 = FUN_0045c4b0/c0/d0 of the fog
  // colour; level 0 = the colour itself. The pixel uses the whole level floor(16 f) (the spans index the table by the
  // level, FUN_0044fc60: 1/16 steps); from level 16 on the fog colour.
  const int lv = int(f * 16.0f);
  if (lv <= 0) return c;
  if (lv >= 16) return fog_;
  return uint16_t(fogLut_[0][lv][c >> 11] << 11 | fogLut_[1][lv][(c >> 5) & 63] << 5 | fogLut_[2][lv][c & 31]);
}

void Rasterizer::begin(const Camera& cam, uint16_t* fb, uint16_t fogColor) {
  cam_ = cam;
  lights_.clear();  // set again by the scene (World::draw) after begin()
  mask_ = nullptr;
  fb_ = fb;
  if (fogColor != fog_ || !fogLutOk_) {
    const int f8[3] = {(fogColor >> 8) & 0xF8, (fogColor >> 3) & 0xFC, (fogColor & 31) << 3};
    for (int k = 0; k <= 16; ++k)
      for (int v = 0; v < 64; ++v) {
        fogLut_[0][k][v & 31] = uint8_t(((64 - kFogW[0][k]) * f8[0] + 8 * kFogW[0][k] * (v & 31)) / 512);
        fogLut_[1][k][v] = uint8_t(((64 - kFogW[1][k]) * f8[1] + 4 * kFogW[1][k] * v) / 256);
        fogLut_[2][k][v & 31] = uint8_t(((64 - kFogW[2][k]) * f8[2] + 8 * kFogW[2][k] * (v & 31)) / 512);
      }
    fogLutOk_ = true;
  }
  fog_ = fogColor;
  std::fill(zbuf_.begin(), zbuf_.end(), 0.0f);  // stores 1/z; 0 = infinitely far
  cy_ = std::cos(cam.yaw);
  sy_ = std::sin(cam.yaw);
  cp_ = std::cos(cam.pitch);
  sp_ = std::sin(cam.pitch);
  cr_ = std::cos(cam.roll);
  sr_ = std::sin(cam.roll);
  focal_ = cam.focalPx > 0 ? cam.focalPx : (h_ * 0.5f) / std::tan(cam.fovY * 0.5f);
  cx0_ = cam.centerX >= 0 ? cam.centerX : w_ * 0.5f;
  cy0_ = cam.centerY >= 0 ? cam.centerY : h_ * 0.5f;
}

void Rasterizer::depthLine(Vec3 a, Vec3 b, uint16_t col, float occZ) {
  if (!fb_ || a.z < cam_.nearZ || b.z < cam_.nearZ) return;  // FUN_004b2220 / FUN_00539060: both points projected
  int x0 = int(cx0_ + a.x * focal_ / a.z), y0 = int(cy0_ - a.y * focal_ / a.z);
  const int x1 = int(cx0_ + b.x * focal_ / b.z), y1 = int(cy0_ - b.y * focal_ / b.z);
  const int dx = std::abs(x1 - x0), dy = -std::abs(y1 - y0), sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
  const int steps = std::max(dx, -dy);
  if (steps > 8 * (w_ + h_)) return;  // a projection far off the screen (near the near plane): skip
  const float iza = 1.0f / a.z, izb = 1.0f / b.z;
  int err = dx + dy;
  for (int n = 0;; ++n) {
    if (x0 >= 0 && y0 >= 0 && x0 < w_ && y0 < h_) {
      const float t = steps > 0 ? float(n) / float(steps) : 0.0f;
      const float z = 1.0f / (iza + (izb - iza) * t);  // 1/z is linear on the screen
      const float occ = occZ > 0 ? occZ : z - std::max(8.0f, z * 0.02f);
      const float stored = zbuf_[size_t(y0) * w_ + x0];
      if (stored <= 0 || 1.0f / stored >= occ) fb_[size_t(y0) * w_ + x0] = col;
    }
    if (x0 == x1 && y0 == y1) break;
    const int e2 = 2 * err;
    if (e2 >= dy) { err += dy; x0 += sx; }
    if (e2 <= dx) { err += dx; y0 += sy; }
  }
}

Vec3 Rasterizer::toCamera(Vec3 w) const {
  const Vec3 d = w - cam_.pos;
  // yaw around y, then pitch around x
  const float x = d.x * cy_ - d.z * sy_;
  const float z1 = d.x * sy_ + d.z * cy_;
  const float y = d.y * cp_ - z1 * sp_;
  const float z = d.y * sp_ + z1 * cp_;
  return {x * cr_ + y * sr_, y * cr_ - x * sr_, z};
}

namespace {
Vec3 crossV(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
float dotV(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
}  // namespace

float Rasterizer::lightAt(int x, int y) const {
  float sum = 0;
  for (size_t i = 0; i < lights_.size(); ++i) {
    if (!(lightMask_ >> i & 1)) continue;
    const PointLight& l = lights_[i];
    const float dx = l.sx - float(x), dy = l.sy - float(y), d2 = dx * dx + dy * dy, r2 = l.r * l.r;
    if (d2 < r2) sum += l.strength * (1.0f - d2 / r2);
  }
  return sum;
}

void Rasterizer::triangle(const RVertex& a, const RVertex& b, const RVertex& c, const Image* tex, uint16_t flat) {
  add_ = a.add;
  lightMask_ = 0;
  if (!lights_.empty() && !lit_ && blend_ == Blend::Opaque) {  // FUN_0044ff10 -> FUN_0044ffb0 per polygon
    Vec3 n = crossV(b.p - a.p, c.p - a.p);
    const Vec3 m = (a.p + b.p + c.p) * (1.0f / 3.0f);
    if (dotV(n, m) > 0) n = n * -1.0f;  // the visible side
    const float nl = std::sqrt(dotV(n, n));
    for (size_t i = 0; i < lights_.size() && i < 32; ++i) {
      const Vec3 d = lights_[i].cam - m;
      const float dl = std::sqrt(dotV(d, d));
      if (nl <= 0 || dl <= 0 || dotV(n, d) / (nl * dl) >= -float(0x4B000) / float(1 << 20)) lightMask_ |= 1u << i;
    }
  }
  // Clip against near plane (Sutherland–Hodgman on z >= nearZ), then fan-triangulate.
  RVertex in[3] = {a, b, c}, out[4];
  int n = 0;
  const float nz = cam_.nearZ;
  for (int i = 0; i < 3; ++i) {
    const RVertex& p = in[i];
    const RVertex& q = in[(i + 1) % 3];
    const bool pin = p.p.z >= nz, qin = q.p.z >= nz;
    if (pin) out[n++] = p;
    if (pin != qin) {
      const float t = (nz - p.p.z) / (q.p.z - p.p.z);
      RVertex r;
      r.p = p.p + (q.p - p.p) * t;
      r.u = p.u + (q.u - p.u) * t;
      r.v = p.v + (q.v - p.v) * t;
      r.light = p.light + (q.light - p.light) * t;
      out[n++] = r;
    }
  }
  if (n < 3) return;
  SV s[4];
  for (int i = 0; i < n; ++i) {
    const float iz = 1.0f / out[i].p.z;
    s[i] = {cx0_ + out[i].p.x * focal_ * iz, cy0_ - out[i].p.y * focal_ * iz, iz, out[i].u * iz,
            out[i].v * iz, out[i].light};
  }
  rasterize(s[0], s[1], s[2], tex, flat);
  if (n == 4) rasterize(s[0], s[2], s[3], tex, flat);
}

float Rasterizer::fogLevel(float z) const {
  // FUN_0044fc60 with DAT_005b18ec = 1 (constant, never written): quadratic - u = depth / step (fog end = 16 steps),
  // level in 1/16 steps = (int(u) * u) (asm: (v >> 16) * v >> 16), 256 = full fog; plus the view darkness (fogBias);
  // light facets: second step, no darkness (FUN_0044fa30). **approximation**: per pixel instead of per vertex
  auto quad = [](float frac) {
    const float u = std::max(frac, 0.0f) * 16.0f;
    return std::floor(u) * u / 256.0f;
  };
  if (lit_ && cam_.fogEndLit > 0) return std::clamp(quad(z / cam_.fogEndLit), 0.0f, 1.0f);
  const float f = quad((z - cam_.fogStart) / (cam_.fogEnd - cam_.fogStart));
  return std::clamp(f + cam_.fogBias, 0.0f, 1.0f);
}

void Rasterizer::rasterize(const SV& a, const SV& b, const SV& c, const Image* tex, uint16_t flat) {
  const float area = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
  if (std::fabs(area) < 1e-6f) return;
  const int minx = std::max(0, int(std::floor(std::min({a.x, b.x, c.x}))));
  const int maxx = std::min(w_ - 1, int(std::ceil(std::max({a.x, b.x, c.x}))));
  const int miny = std::max(0, int(std::floor(std::min({a.y, b.y, c.y}))));
  const int maxy = std::min(h_ - 1, int(std::ceil(std::max({a.y, b.y, c.y}))));
  if (minx > maxx || miny > maxy) return;
  const float inv = 1.0f / area;
  // Barycentric edge functions, evaluated incrementally per row.
  auto edge = [](const SV& p, const SV& q, float x, float y) { return (q.x - p.x) * (y - p.y) - (q.y - p.y) * (x - p.x); };
  const int tw = tex ? tex->width : 1, th = tex ? tex->height : 1;
  for (int y = miny; y <= maxy; ++y) {
    const float py = y + 0.5f;
    float w0 = edge(b, c, minx + 0.5f, py), w1 = edge(c, a, minx + 0.5f, py), w2 = edge(a, b, minx + 0.5f, py);
    const float d0 = -(c.y - b.y), d1 = -(a.y - c.y), d2 = -(b.y - a.y);
    uint16_t* row = fb_ + size_t(y) * w_;
    float* zrow = zbuf_.data() + size_t(y) * w_;
    // span fillers (FUN_004510a0 & co.): the fog level (FUN_0044fc60, with the headlight mask FUN_0044fcb0; with point
    // lights FUN_0044fd40 / FUN_0044fd60 -> FUN_0044ff60, clamped at 0) only at support points of the span - its
    // start, then every DAT_005b1398 pixels (FUN_0049a8e9: 640 wide -> 0x20, 800 -> 0x28, 320 -> 0x14) while
    // DAT_005b13a0 (step / 5) + step pixels remain, and its end - linear in between (the span of this triangle; the
    // original spans whole polygons, **approximation** A140)
    std::vector<std::pair<int, float>> sup;
    if (blend_ == Blend::Opaque) {
      int xl = -1, xr = -1;
      float e0 = w0, e1 = w1, e2 = w2;
      rowIz_.resize(size_t(maxx - minx + 1));
      for (int x = minx; x <= maxx; ++x, e0 += d0, e1 += d1, e2 += d2) {
        rowIz_[size_t(x - minx)] = (e0 * inv) * a.iz + (e1 * inv) * b.iz + (e2 * inv) * c.iz;  // as in the pixel loop
        if (area > 0 ? (e0 >= 0 && e1 >= 0 && e2 >= 0) : (e0 <= 0 && e1 <= 0 && e2 <= 0)) { if (xl < 0) xl = x; xr = x; }
      }
      if (xl >= 0) {
        const int step = spanStep_, rest = step / 5;
        auto at = [&](int x) {  // fog (+ mask) - light at pixel x of this row
          const float iz = rowIz_[size_t(x - minx)];
          float f = fogLevel(iz > 0 ? 1.0f / iz : 1e9f);
          if (mask_ && !lit_ && blend_ == Blend::Opaque) {
            // A314: left and right of the mask its edge columns (a screen wider than the mask; at 640x480 the mask
            // covers the 3D window)
            const int mx = std::clamp((x - maskX_) >> 1, 0, maskW_ - 1), my = (y - maskY_) >> 1;
            if (my >= 0 && my < maskH_)
              f = std::min(1.0f, f + float((*mask_)[size_t(my) * maskW_ + mx]) / 256.0f);
          }
          return lightMask_ ? std::max(0.0f, f - lightAt(x, y)) : f;
        };
        int x = xl;
        sup.push_back({x, at(x)});
        while (x + rest + step <= xr) { x += step; sup.push_back({x, at(x)}); }
        if (xr > x) sup.push_back({xr, at(xr)});
      }
    }
    size_t si = 0;
    for (int x = minx; x <= maxx; ++x, w0 += d0, w1 += d1, w2 += d2) {
      const bool inside = area > 0 ? (w0 >= 0 && w1 >= 0 && w2 >= 0) : (w0 <= 0 && w1 <= 0 && w2 <= 0);
      if (!inside) continue;
      const float l0 = w0 * inv, l1 = w1 * inv, l2 = w2 * inv;
      const float iz = l0 * a.iz + l1 * b.iz + l2 * c.iz;
      if (iz <= zrow[x]) continue;
      const float z = 1.0f / iz;
      uint16_t col = flat;
      if (tex) {
        const int u = int((l0 * a.uz + l1 * b.uz + l2 * c.uz) * z);
        const int v = int((l0 * a.vz + l1 * b.vz + l2 * c.vz) * z);
        const int tu = ((u % tw) + tw) % tw, tv = ((v % th) + th) % th;
        col = tex->bpp == 2 ? tex->pixels16[size_t(tv) * tw + tu] : uint16_t(tex->pixels8[size_t(tv) * tw + tu] * 0x0841);
        if (blend_ == Blend::Lighten || blend_ == Blend::Darken) {
          if (col == 0) continue;  // "or ax, ax; je"
          uint32_t d = row[x];
          for (const uint32_t m : {0xF800u, 0x07E0u, 0x001Fu}) {
            const int tc = int(col & m), dc = int(d & m);
            if (blend_ == Blend::Lighten ? tc > dc : dc > tc)
              d = (d & ~m) | (uint32_t(blend_ == Blend::Lighten ? tc - ((tc - dc) >> 2) : tc + ((dc - tc) >> 2)) & m);
          }
          row[x] = uint16_t(d);
          continue;
        }
        if (blend_ == Blend::Light) {
          const uint32_t a = col & 0x1F, d = row[x];
          uint32_t o = 0;
          for (const uint32_t m : {0x001Fu, 0xF800u, 0x07E0u}) o |= (((d & m) * (128 - a) + (0xFFFFu & m) * a) >> 7) & m;
          row[x] = fogMix(uint16_t(o), fogLevel(z));
          continue;
        }
        if (col == 0 && tex->keyed) continue;  // FUN_00573192 / FUN_0057324e: texel 0 skipped (image +0x28)
      }
      zrow[x] = iz;
      col = shade565(col, int(l0 * a.l + l1 * b.l + l2 * c.l));
      if (add_ > 0) {  // FUN_0057302f: + L per 5-bit channel, + 2L green
        col = uint16_t(std::min(31, (col >> 11) + add_) << 11 | std::min(63, ((col >> 5) & 63) + 2 * add_) << 5 |
                       std::min(31, (col & 31) + add_));
      }
      float f = 0;
      if (sup.empty()) {
        f = fogLevel(z);
      } else {
        while (si + 1 < sup.size() && sup[si + 1].first <= x) ++si;
        if (si + 1 < sup.size()) {
          const auto& p0 = sup[si];
          const auto& p1 = sup[si + 1];
          f = p0.second + (p1.second - p0.second) * float(x - p0.first) / float(p1.first - p0.first);
        } else {
          f = sup[si].second;
        }
      }
      row[x] = fogMix(col, f);
      if (ids_) ids_[size_t(y) * w_ + x] = id_;
    }
  }
}

}  // namespace sarac
