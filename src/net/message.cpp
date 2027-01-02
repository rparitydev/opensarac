#include "net/message.h"

#include <stdexcept>

namespace sarac::net {

Writer& Writer::str(std::string_view text) {
  if (text.size() > 0xFFFF) throw std::length_error("message string too long");
  u16(static_cast<uint16_t>(text.size()));
  buf_.insert(buf_.end(), text.begin(), text.end());
  return *this;
}

Writer& Writer::blob(const std::vector<uint8_t>& bytes) {
  u32(static_cast<uint32_t>(bytes.size()));
  buf_.insert(buf_.end(), bytes.begin(), bytes.end());
  return *this;
}

uint64_t Reader::le(int byteCount) {
  if (fail_ || n_ - pos_ < static_cast<size_t>(byteCount)) {
    fail_ = true;
    return 0;
  }
  uint64_t value = 0;
  for (int i = 0; i < byteCount; ++i) value |= static_cast<uint64_t>(p_[pos_ + i]) << (8 * i);
  pos_ += static_cast<size_t>(byteCount);
  return value;
}

std::string Reader::str(size_t maxLen) {
  const size_t len = u16();
  if (fail_ || len > maxLen || n_ - pos_ < len) {
    fail_ = true;
    return {};
  }
  std::string text(reinterpret_cast<const char*>(p_ + pos_), len);
  pos_ += len;
  return text;
}

std::vector<uint8_t> Reader::blob(size_t maxLen) {
  const size_t len = u32();
  if (fail_ || len > maxLen || n_ - pos_ < len) {
    fail_ = true;
    return {};
  }
  std::vector<uint8_t> bytes(p_ + pos_, p_ + pos_ + len);
  pos_ += len;
  return bytes;
}

}  // namespace sarac::net
