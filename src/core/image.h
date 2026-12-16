// Image formats CCC / CLZ / BLZ / RLE and animated FL2 titles. Spec: docs/formats/images.md
#pragma once
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace sarac {

struct Image {
  int width = 0, height = 0;
  int bpp = 2;                  // 2 = RGB565 (pixels16), 1 = 8-bit (pixels8)
  std::vector<uint16_t> pixels16;
  std::vector<uint8_t> pixels8;
  // FUN_004942b0 (image +0x28): the picture contains a 0 pixel -> drawn with the keyed span routines (0 = transparent)
  bool keyed = false;
  void updateKeyed() {
    keyed = false;
    if (bpp == 2) { for (uint16_t p : pixels16) if (p == 0) { keyed = true; break; } }
    else { for (uint8_t p : pixels8) if (p == 0) { keyed = true; break; } }
  }
};

// FUN_0056d2b0: LZW with fixed 16-bit codes.
std::vector<uint8_t> lzw16Decode(const uint8_t* data, size_t len, size_t expected = 0);

std::optional<Image> decodeCCC(const std::vector<uint8_t>& d);
std::optional<Image> decodeLZ(const std::vector<uint8_t>& d, int bpp);  // CLZ: 2, BLZ: 1
std::optional<Image> decodeRLE(const std::vector<uint8_t>& d);
// Picks the decoder from the file extension (like FUN_00492f70).
std::optional<Image> decodeImage(std::string_view name, const std::vector<uint8_t>& d);

// Animated dialog title *.FL2 (Flick.cpp, FUN_0044df20): FLC-like 128-byte header (magic 0xAF12 at +4, frames +6,
// width +8, height +0xA, first frame +0x50, 0 = 0x80), frames of chunks; the data keeps the file from the first frame.
struct Flick {
  int width = 0, height = 0, frames = 0;
  std::vector<uint8_t> data;  // from the first frame to the end of the file (+0x18 of the flick)
};
std::optional<Flick> decodeFlick(const std::vector<uint8_t>& d);

// Player of a flick (FUN_0044e0a0 object, 0x34 bytes): canvas w*h RGB565 kept between frames (delta chunks).
// step() = vtable +4 FUN_0044e1d0: after the last frame either the first frame again (ring 0) or, with ring 1 (the
// dialog element FUN_00430d20 sets +0x20 = 1), frame 2 from the position saved when frame 2 was first decoded.
struct FlickPlayer {
  const Flick* flick = nullptr;
  std::vector<uint16_t> canvas;
  int index = 0;           // +0x1C: frames decoded in this round
  size_t pos = 0;          // +0x18: offset of the next frame in flick->data
  size_t second = 0;       // +0x24: offset of frame 2
  bool ring = true;        // +0x20
  explicit FlickPlayer(const Flick* f = nullptr);
  void step();
};

}  // namespace sarac
