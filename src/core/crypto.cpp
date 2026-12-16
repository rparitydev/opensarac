#include "core/crypto.h"

#include <cstring>
#include <utility>

namespace sarac {
namespace {

inline uint32_t ror(uint32_t x, unsigned n) { return (x >> n) | (x << (32 - n)); }
inline uint32_t rol(uint32_t x, unsigned n) { return (x << n) | (x >> (32 - n)); }
inline uint32_t swap16lo(uint32_t x) {  // xchg bh,bl
  return (x & 0xFFFF0000u) | ((x & 0xFFu) << 8) | ((x >> 8) & 0xFFu);
}
inline uint32_t load32(const uint8_t* p) {
  return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
}
inline void store32(uint8_t* p, uint32_t v) {
  p[0] = uint8_t(v);
  p[1] = uint8_t(v >> 8);
  p[2] = uint8_t(v >> 16);
  p[3] = uint8_t(v >> 24);
}

// Chained dword transform shared by both ciphers; `swap` selects the type-4 variant.
void chain(uint8_t* buf, size_t len, const CipherKey& key, bool swap) {
  const size_t cnt = len >> 2;
  if (cnt == 0) return;
  uint32_t kd[32];
  for (int i = 0; i < 32; ++i) kd[i] = load32(key.data() + 4 * i);
  auto pre = [swap](uint32_t w) { return ror(swap ? swap16lo(w) : w, 13); };
  uint32_t prev = pre(load32(buf));
  store32(buf, prev ^ uint32_t(len) ^ 0xAAAAAAAAu ^ kd[0]);
  unsigned ki = 0;
  for (size_t i = 1; i < cnt; ++i) {
    uint32_t rawPrev = rol(prev, 13);
    if (swap) rawPrev = swap16lo(rawPrev);
    const uint32_t cur = pre(load32(buf + 4 * i));
    store32(buf + 4 * i, (rawPrev & kd[ki]) ^ cur);
    ki = (ki + 1) & 31;
    prev = cur;
  }
}

}  // namespace

void decryptType4(uint8_t* buf, size_t len, const CipherKey& key) {
  if (len >= 0x40) {
    size_t i = len - 0x21;
    unsigned ki = unsigned(i & 0x7F);
    for (size_t n = len - 0x20; n > 0; --n) {
      const size_t j = i + (key[ki] & 0x1F) + 1;
      std::swap(buf[i], buf[j]);
      ki = ki == 0 ? 0x7F : ki - 1;
      --i;
    }
  }
  chain(buf, len, key, true);
}

void decryptBFile(uint8_t* buf, size_t len, const CipherKey& key) { chain(buf, len, key, false); }

void decodeName(uint8_t* s, size_t len) {
  for (size_t i = 0; i < len; ++i) s[i] ^= uint8_t(len + i);
}

}  // namespace sarac
