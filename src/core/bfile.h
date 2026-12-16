// Sequential reader for compiled B_FILE data (Mngr_fil.cpp: GetBYTE/GetWORD/GetDWORD/GetName).
#pragma once
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace sarac {

class BReader {
 public:
  explicit BReader(const std::vector<uint8_t>& d) : d_(d) {}
  bool eof() const { return p_ >= d_.size(); }
  size_t pos() const { return p_; }
  size_t remaining() const { return d_.size() - p_; }

  uint8_t u8() {
    need(1);
    return d_[p_++];
  }
  int16_t i16() {
    need(2);
    const int16_t v = int16_t(d_[p_] | d_[p_ + 1] << 8);
    p_ += 2;
    return v;
  }
  int32_t i32() {
    need(4);
    const int32_t v = int32_t(uint32_t(d_[p_]) | uint32_t(d_[p_ + 1]) << 8 | uint32_t(d_[p_ + 2]) << 16 |
                              uint32_t(d_[p_ + 3]) << 24);
    p_ += 4;
    return v;
  }
  // GetName: u8 n, then n bytes with s[i] ^= (n + i).
  std::string name() {
    const size_t n = u8();
    need(n);
    std::string s(n, '\0');
    for (size_t i = 0; i < n; ++i) s[i] = char(d_[p_ + i] ^ uint8_t(n + i));
    p_ += n;
    return s;
  }

 private:
  void need(size_t n) const {
    if (p_ + n > d_.size()) throw std::runtime_error("B_FILE read past end");
  }
  const std::vector<uint8_t>& d_;
  size_t p_ = 0;
};

}  // namespace sarac
