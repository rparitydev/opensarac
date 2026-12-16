#include "core/pe.h"

#include <cstring>
#include <fstream>
#include <iterator>

namespace sarac {
namespace {
uint32_t rd32(const std::vector<uint8_t>& d, size_t o) {
  return o + 4 <= d.size() ? uint32_t(d[o]) | uint32_t(d[o + 1]) << 8 | uint32_t(d[o + 2]) << 16 |
                                 uint32_t(d[o + 3]) << 24
                           : 0;
}
uint16_t rd16(const std::vector<uint8_t>& d, size_t o) {
  return o + 2 <= d.size() ? uint16_t(d[o] | d[o + 1] << 8) : 0;
}
}  // namespace

std::optional<PeImage> PeImage::load(const std::filesystem::path& path) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return std::nullopt;
  PeImage pe;
  pe.data_.assign(std::istreambuf_iterator<char>(f), {});
  const auto& d = pe.data_;
  const uint32_t lfanew = rd32(d, 0x3C);
  if (lfanew + 24 > d.size() || std::memcmp(d.data() + lfanew, "PE\0\0", 4) != 0) return std::nullopt;
  const uint16_t nsec = rd16(d, lfanew + 6);
  const uint16_t optSize = rd16(d, lfanew + 20);
  const size_t opt = lfanew + 24;
  const uint32_t imageBase = rd32(d, opt + 28);
  size_t off = opt + optSize;
  for (unsigned i = 0; i < nsec; ++i, off += 40) {
    pe.sections_.push_back({imageBase + rd32(d, off + 12), rd32(d, off + 8), rd32(d, off + 16),
                            rd32(d, off + 20)});
  }
  return pe;
}

bool PeImage::readVa(uint32_t va, void* out, size_t n) const {
  for (const auto& s : sections_) {
    if (va >= s.va && va + n <= s.va + s.rsize) {
      const size_t o = s.rptr + (va - s.va);
      if (o + n > data_.size()) return false;
      std::memcpy(out, data_.data() + o, n);
      return true;
    }
  }
  return false;
}

}  // namespace sarac
