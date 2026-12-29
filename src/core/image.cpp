#include "core/image.h"

#include <algorithm>
#include <cctype>
#include <string>

namespace sarac {
namespace {
uint16_t rd16(const std::vector<uint8_t>& d, size_t o) { return uint16_t(d[o] | d[o + 1] << 8); }
}  // namespace

std::vector<uint8_t> lzw16Decode(const uint8_t* data, size_t len, size_t expected) {
  constexpr uint32_t kEnd = 0x101, kFirst = 0x102, kMax = 0x4000;
  // Dictionary as (prefix code, last byte, length) like the original tables.
  std::vector<uint16_t> prefix(kMax), length(kMax);
  std::vector<uint8_t> suffix(kMax), first(kMax);
  for (uint32_t i = 0; i < 256; ++i) {
    suffix[i] = first[i] = uint8_t(i);
    length[i] = 1;
  }
  std::vector<uint8_t> out;
  out.reserve(expected);
  const size_t ncodes = len / 2;
  size_t pos = 0;
  auto code = [&](size_t i) -> uint32_t { return i < ncodes ? uint32_t(data[2 * i] | data[2 * i + 1] << 8) : kEnd; };
  auto emit = [&](uint32_t c) {  // append string of code c
    const size_t start = out.size();
    out.resize(start + length[c]);
    for (size_t k = start + length[c]; k-- > start;) {
      out[k] = suffix[c];
      c = prefix[c];
    }
  };
  for (;;) {
    uint32_t prev = code(pos++);
    if (prev >= 256) break;  // a block starts with a literal byte; any other code (0x101 = kEnd) ends the stream
    emit(prev);
    uint32_t next = kFirst;
    for (;;) {
      const uint32_t c = code(pos++);
      if (c == kEnd) break;
      uint8_t firstByte;
      if (c < next && (c < 256 || c >= kFirst)) {
        firstByte = first[c];
        emit(c);
      } else {  // KwKwK
        firstByte = first[prev];
        emit(prev);
        out.push_back(firstByte);
      }
      if (next < kMax) {
        prefix[next] = uint16_t(prev);
        suffix[next] = firstByte;
        first[next] = first[prev];
        length[next] = uint16_t(length[prev] + 1);
        ++next;
      }
      prev = c;
    }
    if (pos >= ncodes) break;
  }
  return out;
}

std::optional<Image> decodeCCC(const std::vector<uint8_t>& d) {
  if (d.size() < 4) return std::nullopt;
  Image img;
  img.width = rd16(d, 0);
  img.height = rd16(d, 2);
  const size_t n = size_t(img.width) * img.height;
  if (d.size() < 4 + 2 * n) return std::nullopt;
  img.pixels16.resize(n);
  for (size_t i = 0; i < n; ++i) img.pixels16[i] = rd16(d, 4 + 2 * i);
  return img;
}

std::optional<Image> decodeLZ(const std::vector<uint8_t>& d, int bpp) {
  if (d.size() < 4) return std::nullopt;
  Image img;
  img.width = rd16(d, 0);
  img.height = rd16(d, 2);
  img.bpp = bpp;
  const size_t n = size_t(img.width) * img.height;
  auto raw = lzw16Decode(d.data() + 4, d.size() - 4, n * size_t(bpp));
  raw.resize(n * size_t(bpp), 0);
  if (bpp == 2) {
    img.pixels16.resize(n);
    for (size_t i = 0; i < n; ++i) img.pixels16[i] = uint16_t(raw[2 * i] | raw[2 * i + 1] << 8);
  } else {
    img.pixels8 = std::move(raw);
  }
  return img;
}

std::optional<Image> decodeRLE(const std::vector<uint8_t>& d) {
  if (d.size() < 5) return std::nullopt;
  Image img;
  img.width = rd16(d, 0);
  img.height = rd16(d, 2);
  img.bpp = 1;
  const uint8_t mode = d[4];
  size_t p = 5;
  auto& out = img.pixels8;
  if (mode == 0) {
    for (; p + 1 < d.size(); p += 2) out.insert(out.end(), d[p], d[p + 1]);
  } else if (mode == 1) {
    if (d.size() < 7) return std::nullopt;
    const uint8_t pal[2] = {d[5], d[6]};
    for (p = 7; p < d.size(); ++p) out.insert(out.end(), d[p] & 0x7F, pal[d[p] >> 7]);
  } else if (mode == 2) {
    const size_t n = d[5];
    uint8_t pal[16] = {};
    for (size_t i = 0; i < std::min<size_t>(n, 16); ++i) pal[i] = d[6 + i];
    for (p = 6 + n; p + 2 < d.size(); p += 3) {
      out.insert(out.end(), d[p], pal[d[p + 1] & 15]);
      out.insert(out.end(), d[p + 2], pal[d[p + 1] >> 4]);
    }
  } else {
    return std::nullopt;
  }
  out.resize(size_t(img.width) * img.height, 0);
  return img;
}

std::optional<Flick> decodeFlick(const std::vector<uint8_t>& d) {
  if (d.size() < 0x80 || rd16(d, 4) != 0xAF12) return std::nullopt;
  Flick f;
  f.frames = rd16(d, 6);
  f.width = rd16(d, 8);
  f.height = rd16(d, 0xA);
  uint32_t first = uint32_t(d[0x50] | d[0x51] << 8 | d[0x52] << 16 | uint32_t(d[0x53]) << 24);
  if (first == 0) first = 0x80;  // FUN_0044df20: +0x50 = 0 -> 0x80
  if (first > d.size() || f.width <= 0 || f.height <= 0) return std::nullopt;
  f.data.assign(d.begin() + first, d.end());
  return f;
}

FlickPlayer::FlickPlayer(const Flick* f) : flick(f) {
  if (f) canvas.assign(size_t(f->width) * f->height, 0);
}

namespace {
uint32_t rd32(const std::vector<uint8_t>& d, size_t o) {
  return uint32_t(d[o] | d[o + 1] << 8 | d[o + 2] << 16 | uint32_t(d[o + 3]) << 24);
}

// FUN_0044e670: chunk type 0xAA, data from the u16 subtype on; 0xF = full picture (per row: s16 n <= 0 copies -n
// pixels, n > 0 repeats the next pixel n times), 7 = delta (u16 first row, u16 end row; per row: 0x7FFF x sets the
// column - which is NOT reset per row -, 0 ends the row, n < 0 copies -n pixels, n > 0 repeats the next pixel); other
// subtypes are ignored (the 8-bit FLC chunks 7/0xC/0xF/0x10 of FUN_0044e1d0 do not occur in the files).
// Writes are clipped to the canvas (the original trusts the data).
void flickChunk(const std::vector<uint8_t>& d, size_t p, size_t end, std::vector<uint16_t>& cv, int w, int h) {
  auto u16 = [&](size_t o) -> uint16_t { return o + 1 < end ? uint16_t(d[o] | d[o + 1] << 8) : 0; };
  auto put = [&](int x, int y, uint16_t v) {
    if (x >= 0 && x < w && y >= 0 && y < h) cv[size_t(y) * w + x] = v;
  };
  const uint16_t sub = u16(p);
  p += 2;
  if (sub == 0xF) {
    for (int y = 0; y < h && p < end; ++y)
      for (int x = 0; x < w && p < end;) {
        const int n = int16_t(u16(p));
        p += 2;
        if (n <= 0) {
          for (int k = 0; k < -n; ++k) put(x + k, y, u16(p + 2 * size_t(k)));
          p += size_t(-n) * 2;
          x += -n;
        } else {
          const uint16_t v = u16(p);
          p += 2;
          for (int k = 0; k < n; ++k) put(x + k, y, v);
          x += n;
        }
      }
  } else if (sub == 7) {
    const int y0 = u16(p), y1 = u16(p + 2);
    p += 4;
    int x = 0;
    for (int y = y0; y < y1 && p < end; ++y)
      while (p < end) {
        uint16_t t = u16(p);
        p += 2;
        if (t == 0x7FFF) {
          x = u16(p);
          t = u16(p + 2);
          p += 4;
        }
        if (t == 0) break;
        const int n = int16_t(t);
        if (n < 0) {
          for (int k = 0; k < -n; ++k) put(x + k, y, u16(p + 2 * size_t(k)));
          p += size_t(-n) * 2;
          x += -n;
        } else {
          const uint16_t v = u16(p);
          p += 2;
          for (int k = 0; k < n; ++k) put(x + k, y, v);
          x += n;
        }
      }
  }
}
}  // namespace

void FlickPlayer::step() {
  if (!flick || flick->frames <= 0) return;
  const std::vector<uint8_t>& d = flick->data;
  if (index == flick->frames) {
    if (!ring) {
      pos = 0;
      index = 0;
    } else {
      index = 1;
      pos = second;
    }
  }
  if (++index == 2) second = pos;
  if (pos + 16 > d.size()) return;
  const size_t frameEnd = std::min(d.size(), pos + rd32(d, pos));
  size_t q = pos + 16;  // frame header (u32 size, u16 0xF1FA, ...) is 16 bytes; the chunk count is not used
  while (q + 6 <= frameEnd) {
    const uint32_t cs = rd32(d, q);
    if (cs < 6) break;
    if (rd16(d, q + 4) == 0xAA) flickChunk(d, q + 6, std::min(frameEnd, q + cs), canvas, flick->width, flick->height);
    q += cs;
  }
  pos = frameEnd;
}

std::optional<Image> decodeImage(std::string_view name, const std::vector<uint8_t>& d) {
  std::string ext;
  if (auto dot = name.rfind('.'); dot != std::string_view::npos) ext = std::string(name.substr(dot + 1));
  for (char& c : ext) c = char(std::toupper(static_cast<unsigned char>(c)));
  if (ext == "CCC") return decodeCCC(d);
  if (ext == "CLZ") return decodeLZ(d, 2);
  if (ext == "BLZ") return decodeLZ(d, 1);
  if (ext == "RLE") return decodeRLE(d);
  return std::nullopt;
}

}  // namespace sarac
