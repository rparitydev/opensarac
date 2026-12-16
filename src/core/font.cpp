#include "core/font.h"

#include <algorithm>
#include <cctype>
#include <string>

namespace sarac {
namespace {
uint16_t blend565(uint16_t dst, uint16_t src, unsigned a) {  // a: 0..255
  const unsigned dr = dst >> 11, dg = (dst >> 5) & 63, db = dst & 31;
  const unsigned sr = src >> 11, sg = (src >> 5) & 63, sb = src & 31;
  return uint16_t(((dr * (255 - a) + sr * a) / 255) << 11 | ((dg * (255 - a) + sg * a) / 255) << 5 |
                  ((db * (255 - a) + sb * a) / 255));
}
}  // namespace

std::optional<Font> decodeFont(std::string_view name, const std::vector<uint8_t>& d) {
  if (d.size() < 4) return std::nullopt;
  std::string ext(name.substr(name.rfind('.') + 1));
  for (char& c : ext) c = char(std::tolower(static_cast<unsigned char>(c)));
  Font f;
  f.bpp = (!ext.empty() && ext.back() == '2') ? 2 : 1;
  f.alpha = (ext == "faa");
  const int n = int16_t(d[0] | d[1] << 8);
  f.height = int16_t(d[2] | d[3] << 8);
  if (n <= 0 || f.height <= 0 || d.size() < 4 + 2 * size_t(n)) return std::nullopt;
  f.widths.resize(size_t(n));
  for (int i = 0; i < n; ++i) f.widths[size_t(i)] = int16_t(d[4 + 2 * i] | d[5 + 2 * i] << 8);
  f.data.assign(d.begin() + 4 + 2 * n, d.end());
  size_t off = 0;
  for (int i = 0; i < n; ++i) {
    f.offsets.push_back(off);
    off += size_t(f.widths[size_t(i)]) * size_t(f.height) * size_t(f.bpp);
  }
  if (off > f.data.size()) return std::nullopt;
  if (f.bpp == 2) {  // FUN_0048aa50 / FUN_0048abc0: histogram of the non-zero colours (<= 256, first maximum wins)
    std::vector<std::pair<uint16_t, int>> hist;
    for (size_t i = 0; i + 1 < off; i += 2) {
      const uint16_t v = uint16_t(f.data[i] | f.data[i + 1] << 8);
      if (!v) continue;
      auto it = std::find_if(hist.begin(), hist.end(), [&](const auto& h) { return h.first == v; });
      if (it != hist.end()) ++it->second;
      else if (hist.size() < 0x100) hist.push_back({v, 1});
    }
    int best = -1;
    for (size_t i = 0; i < hist.size(); ++i)
      if (best < 0 || hist[i].second > hist[size_t(best)].second) best = int(i);
    if (best >= 0) f.dominant = hist[size_t(best)].first;
  }
  return f;
}

int Font::charWidth(uint8_t c) const {
  const int i = int(c) - firstChar;
  return (i >= 0 && i < glyphCount()) ? widths[size_t(i)] : 0;
}

int Font::textWidth(std::string_view s) const {
  int w = 0;
  for (char c : s) w += charWidth(uint8_t(c));
  return w;
}

void Font::draw(uint16_t* fb, int fbW, int fbH, int x, int y, std::string_view s, uint16_t color) const {
  for (char ch : s) {
    const int gi = int(uint8_t(ch)) - firstChar;
    if (gi < 0 || gi >= glyphCount()) continue;
    const int w = widths[size_t(gi)];
    const uint8_t* g = data.data() + offsets[size_t(gi)];
    for (int gy = 0; gy < height; ++gy) {
      const int py = y + gy;
      if (py < 0 || py >= fbH) continue;
      for (int gx = 0; gx < w; ++gx) {
        const int px = x + gx;
        if (px < 0 || px >= fbW) continue;
        uint16_t& dst = fb[size_t(py) * fbW + px];
        if (bpp == 2) {
          const size_t o = (size_t(gy) * w + gx) * 2;
          const uint16_t v = uint16_t(g[o] | g[o + 1] << 8);
          if (v) dst = v == dominant ? color : v;  // FUN_0048ad20: the dominant colour -> text colour
        } else {
          const uint8_t a = g[size_t(gy) * w + gx];
          if (a) dst = alpha ? blend565(dst, color, a) : color;
        }
      }
    }
    x += w;
  }
}

}  // namespace sarac
