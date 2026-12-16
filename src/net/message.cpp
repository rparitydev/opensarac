#include "net/message.h"

#include <stdexcept>

namespace sarac::net {

Writer& Writer::str(std::string_view s) {
  if (s.size() > 0xFFFF) throw std::length_error("message string too long");
  u16(static_cast<uint16_t>(s.size()));
  buf_.insert(buf_.end(), s.begin(), s.end());
  return *this;
}

Writer& Writer::blob(const std::vector<uint8_t>& b) {
  u32(static_cast<uint32_t>(b.size()));
  buf_.insert(buf_.end(), b.begin(), b.end());
  return *this;
}

uint64_t Reader::le(int n) {
  if (fail_ || n_ - pos_ < static_cast<size_t>(n)) {
    fail_ = true;
    return 0;
  }
  uint64_t v = 0;
  for (int i = 0; i < n; ++i) v |= static_cast<uint64_t>(p_[pos_ + i]) << (8 * i);
  pos_ += static_cast<size_t>(n);
  return v;
}

std::string Reader::str(size_t maxLen) {
  const size_t len = u16();
  if (fail_ || len > maxLen || n_ - pos_ < len) {
    fail_ = true;
    return {};
  }
  std::string s(reinterpret_cast<const char*>(p_ + pos_), len);
  pos_ += len;
  return s;
}

std::vector<uint8_t> Reader::blob(size_t maxLen) {
  const size_t len = u32();
  if (fail_ || len > maxLen || n_ - pos_ < len) {
    fail_ = true;
    return {};
  }
  std::vector<uint8_t> b(p_ + pos_, p_ + pos_ + len);
  pos_ += len;
  return b;
}

}  // namespace sarac::net
