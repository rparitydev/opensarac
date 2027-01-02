#include "render/compose.h"

#include <algorithm>
#include <charconv>

namespace sarac::screen {
namespace {
constexpr int kW = 640, kH = 480;
}

std::optional<Size> parse(std::string_view s) {
  if (s == "window") return Size{640, 480, true};
  const size_t x = s.find('x');
  if (x == std::string_view::npos) return std::nullopt;
  Size r;
  const auto a = std::from_chars(s.data(), s.data() + x, r.w), b = std::from_chars(s.data() + x + 1, s.data() + s.size(), r.h);
  if (a.ec != std::errc() || a.ptr != s.data() + x || b.ec != std::errc() || b.ptr != s.data() + s.size()) return std::nullopt;
  if (r.w < 320 || r.h < 240 || r.w > 7680 || r.h > 4320) return std::nullopt;
  return r;
}

std::string value(const Size& s) {
  if (s.window) return "window";
  if (s.original()) return "";
  return std::to_string(s.w) + "x" + std::to_string(s.h);
}

std::string label(const Size& s) { return s.window ? "" : std::to_string(s.w) + "X" + std::to_string(s.h); }

std::vector<Size> parseList(std::string_view list) {
  std::vector<Size> r;
  size_t i = 0;
  while (i < list.size()) {
    while (i < list.size() && (list[i] == ',' || list[i] == ' ' || list[i] == '\t')) ++i;
    size_t j = i;
    while (j < list.size() && list[j] != ',' && list[j] != ' ' && list[j] != '\t') ++j;
    if (j > i)
      if (auto s = parse(list.substr(i, j - i)); s && !s->window && !s->original()) {
        bool seen = false;
        for (const Size& o : r) seen = seen || (o.w == s->w && o.h == s->h);
        if (!seen) r.push_back(*s);
      }
    i = j;
  }
  return r;
}

Rect fit(int outW, int outH, int w, int h) {
  if (outW <= 0 || outH <= 0 || w <= 0 || h <= 0) return {};
  Rect r;
  if (int64_t(outW) * h >= int64_t(outH) * w) {  // wider output: bars left and right
    r.h = outH;
    r.w = int(int64_t(outH) * w / h);
  } else {
    r.w = outW;
    r.h = int(int64_t(outW) * h / w);
  }
  r.x = (outW - r.w) / 2;
  r.y = (outH - r.h) / 2;
  return r;
}

Rect uiRect(const Rect& s) {
  Rect r = s;
  if (int64_t(s.w) * 3 >= int64_t(s.h) * 4) {
    r.w = s.h * 4 / 3;
    r.x = s.x + (s.w - r.w) / 2;
  } else {
    r.h = s.w * 3 / 4;
    r.y = s.y + (s.h - r.h) / 2;
  }
  return r;
}

namespace {
template <class T>
void downscaleT(const T* scene, int W, int H, T* fb) {
  const Rect u = uiRect({0, 0, W, H});
  for (int y = 0; y < kH; ++y) {
    const int sy = std::clamp(u.y + int((int64_t(2 * y + 1) * u.h) / (2 * kH)), 0, H - 1);
    for (int x = 0; x < kW; ++x) {
      const int sx = std::clamp(u.x + int((int64_t(2 * x + 1) * u.w) / (2 * kW)), 0, W - 1);
      fb[size_t(y) * kW + x] = scene[size_t(sy) * W + sx];
    }
  }
}
}  // namespace

void downscale(const uint16_t* scene, int W, int H, uint16_t* fb) { downscaleT(scene, W, H, fb); }
void downscale(const uint8_t* scene, int W, int H, uint8_t* fb) { downscaleT(scene, W, H, fb); }

namespace {
uint32_t argb(uint16_t v, uint32_t a) {
  const uint32_t r = (v >> 11) & 31, g = (v >> 5) & 63, b = v & 31;
  return a << 24 | ((r << 3) | (r >> 2)) << 16 | ((g << 2) | (g >> 4)) << 8 | ((b << 3) | (b >> 2));
}
}  // namespace

void overlay(const uint16_t* fb, const uint16_t* base, uint32_t* argbPixels) {
  for (size_t i = 0; i < size_t(kW) * kH; ++i) argbPixels[i] = argb(fb[i], fb[i] != base[i] ? 0xFF : 0);
}

std::vector<uint16_t> compose(const uint16_t* scene, int W, int H, const uint16_t* fb, const uint16_t* base) {
  std::vector<uint16_t> out(scene, scene + size_t(W) * H);
  const Rect u = uiRect({0, 0, W, H});
  for (int y = 0; y < u.h; ++y) {
    const int fy = std::min(kH - 1, int(int64_t(y) * kH / u.h));
    for (int x = 0; x < u.w; ++x) {
      const int fx = std::min(kW - 1, int(int64_t(x) * kW / u.w));
      const size_t i = size_t(fy) * kW + fx;
      if (fb[i] != base[i]) out[size_t(u.y + y) * W + u.x + x] = fb[i];
    }
  }
  return out;
}

bool toUi(const Rect& ui, float x, float y, int& lx, int& ly) {
  if (ui.w <= 0 || ui.h <= 0 || x < ui.x || y < ui.y || x >= ui.x + ui.w || y >= ui.y + ui.h) return false;
  lx = std::clamp(int((x - ui.x) * kW / ui.w), 0, kW - 1);
  ly = std::clamp(int((y - ui.y) * kH / ui.h), 0, kH - 1);
  return true;
}

void fromUi(const Rect& ui, int lx, int ly, float& x, float& y) {
  x = ui.x + (lx + 0.5f) * ui.w / kW;
  y = ui.y + (ly + 0.5f) * ui.h / kH;
}

namespace {
// RGB565 <-> 8-bit channels
void split(uint16_t v, int& r, int& g, int& b) {
  r = ((v >> 11) & 31) * 255 / 31;
  g = ((v >> 5) & 63) * 255 / 63;
  b = (v & 31) * 255 / 31;
}
uint16_t join(int r, int g, int b) {
  return uint16_t((std::clamp(r, 0, 255) * 31 + 127) / 255 << 11 | (std::clamp(g, 0, 255) * 63 + 127) / 255 << 5 |
                  (std::clamp(b, 0, 255) * 31 + 127) / 255);
}
// one pass of a box blur (radius 2) along rows or columns of a kBlurW x kBlurH picture of 3 channels, edges held
void boxPass(std::vector<int>& c, bool rows) {
  const int n = rows ? kBlurW : kBlurH, lines = rows ? kBlurH : kBlurW;
  std::vector<int> line(size_t(n) * 3);
  for (int l = 0; l < lines; ++l) {
    auto at = [&](int i) { return size_t(rows ? l * kBlurW + i : i * kBlurW + l) * 3; };
    for (int i = 0; i < n; ++i)
      for (int k = 0; k < 3; ++k) {
        int sum = 0;
        for (int d = -2; d <= 2; ++d) sum += c[at(std::clamp(i + d, 0, n - 1)) + k];
        line[size_t(i) * 3 + k] = sum / 5;
      }
    for (int i = 0; i < n; ++i)
      for (int k = 0; k < 3; ++k) c[at(i) + k] = line[size_t(i) * 3 + k];
  }
}
}  // namespace

void blurred(const uint16_t* fb, uint32_t* small) {
  constexpr int bx = kW / kBlurW, by = kH / kBlurH;
  std::vector<int> c(size_t(kBlurW) * kBlurH * 3, 0);
  for (int y = 0; y < kH; ++y)
    for (int x = 0; x < kW; ++x) {
      int r, g, b;
      split(fb[size_t(y) * kW + x], r, g, b);
      int* o = &c[size_t((y / by) * kBlurW + x / bx) * 3];
      o[0] += r, o[1] += g, o[2] += b;
    }
  for (int& v : c) v /= bx * by;
  for (int pass = 0; pass < 3; ++pass) {
    boxPass(c, true);
    boxPass(c, false);
  }
  for (size_t i = 0; i < size_t(kBlurW) * kBlurH; ++i)
    small[i] = 0xFF000000u | uint32_t(c[i * 3] * kBlurDim / 256) << 16 | uint32_t(c[i * 3 + 1] * kBlurDim / 256) << 8 |
               uint32_t(c[i * 3 + 2] * kBlurDim / 256);
}

FRect blurSource(const Rect& out) {
  FRect r{0, 0, float(kBlurW), float(kBlurH)};
  if (out.w <= 0 || out.h <= 0) return r;
  if (int64_t(out.w) * kBlurH >= int64_t(out.h) * kBlurW) {  // wider than 4:3: the full width, a band of rows
    r.h = float(kBlurW) * out.h / out.w;
    r.y = (kBlurH - r.h) / 2;
  } else {
    r.w = float(kBlurH) * out.w / out.h;
    r.x = (kBlurW - r.w) / 2;
  }
  return r;
}

std::vector<uint16_t> composeFlat(const uint16_t* fb, int W, int H, const uint32_t* small) {
  std::vector<uint16_t> out(size_t(W) * H, 0);
  if (small) {  // bilinear, like the renderer's linear scaling of the small texture
    const FRect s = blurSource({0, 0, W, H});
    for (int y = 0; y < H; ++y) {
      const float fy = std::clamp(s.y + (y + 0.5f) * s.h / H - 0.5f, 0.0f, float(kBlurH - 1));
      const int y0 = int(fy), y1 = std::min(kBlurH - 1, y0 + 1);
      const float ty = fy - y0;
      for (int x = 0; x < W; ++x) {
        const float fx = std::clamp(s.x + (x + 0.5f) * s.w / W - 0.5f, 0.0f, float(kBlurW - 1));
        const int x0 = int(fx), x1 = std::min(kBlurW - 1, x0 + 1);
        const float tx = fx - x0;
        int c[4][3];
        const uint32_t p[4] = {small[y0 * kBlurW + x0], small[y0 * kBlurW + x1], small[y1 * kBlurW + x0],
                               small[y1 * kBlurW + x1]};
        for (int k = 0; k < 4; ++k) c[k][0] = p[k] >> 16 & 255, c[k][1] = p[k] >> 8 & 255, c[k][2] = p[k] & 255;
        int m[3];
        for (int k = 0; k < 3; ++k)
          m[k] = int((c[0][k] * (1 - tx) + c[1][k] * tx) * (1 - ty) + (c[2][k] * (1 - tx) + c[3][k] * tx) * ty + 0.5f);
        out[size_t(y) * W + x] = join(m[0], m[1], m[2]);
      }
    }
  }
  const Rect u = uiRect({0, 0, W, H});
  for (int y = 0; y < u.h; ++y) {
    const int fy = std::min(kH - 1, int(int64_t(y) * kH / u.h));
    for (int x = 0; x < u.w; ++x)
      out[size_t(u.y + y) * W + u.x + x] = fb[size_t(fy) * kW + std::min(kW - 1, int(int64_t(x) * kW / u.w))];
  }
  return out;
}

}  // namespace sarac::screen
