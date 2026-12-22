#include "net/seal.h"

#include <algorithm>

#include "net/message.h"
#include "net/protocol.h"

namespace sarac::net {
namespace {
constexpr size_t kHead = 2 + 8, kTag = 16;
}

std::vector<uint8_t> Seal::wrap(const void* data, size_t size) {
  std::vector<uint8_t> f = Writer(MsgType::Sealed).u64(++sent_).data();
  const auto* p = static_cast<const uint8_t*>(data);
  f.insert(f.end(), p, p + size);
  const auto t = auth::tag(k_.send, f.data() + 2, f.size() - 2);
  f.insert(f.end(), t.begin(), t.end());
  return f;
}

std::optional<std::vector<uint8_t>> Seal::unwrap(const std::vector<uint8_t>& f) {
  if (f.size() < kHead + kTag || peekType(f) != MsgType::Sealed) return std::nullopt;
  std::array<uint8_t, kTag> got{};
  std::copy(f.end() - kTag, f.end(), got.begin());
  if (!auth::equalTag(got, auth::tag(k_.receive, f.data() + 2, f.size() - 2 - kTag))) return std::nullopt;
  uint64_t seq = 0;
  for (int i = 0; i < 8; ++i) seq |= uint64_t(f[2 + i]) << (8 * i);
  if (seq == 0) return std::nullopt;
  if (seq > highest_) {
    const uint64_t shift = seq - highest_;
    window_ = shift >= 64 ? 0 : window_ << shift;
    window_ |= 1;
    highest_ = seq;
  } else {
    const uint64_t back = highest_ - seq;
    if (back >= 64 || (window_ >> back & 1)) return std::nullopt;
    window_ |= uint64_t(1) << back;
  }
  return std::vector<uint8_t>(f.begin() + kHead, f.end() - kTag);
}

bool SealedTransport::send(ConnId c, const void* data, size_t size, Delivery d) {
  auto it = seals_.find(c);
  if (it == seals_.end()) return t_.send(c, data, size, d);
  return t_.send(c, it->second.seal.wrap(data, size), d);
}

void SealedTransport::seal(ConnId c, const auth::SessionKeys& k, std::vector<MsgType> raw) {
  seals_.insert_or_assign(c, Conn{Seal(k), std::move(raw)});
}

bool SealedTransport::open(Event& e) {
  if (e.type == Event::Type::Disconnected) seals_.erase(e.conn);
  if (e.type != Event::Type::Message) return true;
  auto it = seals_.find(e.conn);
  if (it == seals_.end()) {
    if (peekType(e.data) != MsgType::Sealed) return true;
    ++refused_;  // sealed before the keys exist: nothing to check it with
    return false;
  }
  if (const auto type = peekType(e.data);
      type && std::find(it->second.raw.begin(), it->second.raw.end(), *type) != it->second.raw.end())
    return true;
  if (auto inner = it->second.seal.unwrap(e.data)) {
    e.data = std::move(*inner);
    return true;
  }
  ++refused_;
  return false;
}

}  // namespace sarac::net
