// Bitmap fonts (FONTS\*.FNP/FN2/FAA). Spec: docs/formats/fonts.md
#pragma once
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace sarac {

struct Font {
  int height = 0;
  int bpp = 1;                       // 1: 8-bit mask/alpha, 2: RGB565 colour glyphs
  bool alpha = false;                // FAA: 8-bit values are alpha; FNP: any non-zero = opaque
  uint16_t dominant = 0;             // FN2: most frequent non-zero glyph colour (FUN_0048abc0 -> +0x2C)
  int firstChar = 0x20;
  std::vector<int16_t> widths;
  std::vector<size_t> offsets;       // into data
  std::vector<uint8_t> data;

  int glyphCount() const { return int(widths.size()); }
  int charWidth(uint8_t c) const;
  int textWidth(std::string_view s) const;
  // Draws cp1252 text into an RGB565 framebuffer. For bpp 1, `color` is used (alpha-blended
  // for FAA); for bpp 2 (FN2, FUN_0048ad20 with +0x30 = 1) the glyph colours are drawn as they are, only the
  // dominant colour becomes `color`; 0 is transparent.
  void draw(uint16_t* fb, int fbW, int fbH, int x, int y, std::string_view s, uint16_t color) const;
};

std::optional<Font> decodeFont(std::string_view name, const std::vector<uint8_t>& d);

}  // namespace sarac
