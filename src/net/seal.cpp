#include "net/seal.h"

#include <algorithm>

#include "net/message.h"
#include "net/protocol.h"

namespace sarac::net {
namespace {
constexpr size_t kHead = 2 + 8, kTag = 16;
}

std::vector<uint8_t> Seal::wrap(const void* data, size_t size) {
  std::vector<uint8_t> frame = Writer(MsgType::Sealed).u64(++sent_).data();
  const auto* bytes = static_cast<const uint8_t*>(data);
  frame.insert(frame.end(), bytes, bytes + size);
  const auto frameTag = auth::tag(k_.send, frame.data() + 2, frame.size() - 2);
  frame.insert(frame.end(), frameTag.begin(), frameTag.end());
  return frame;
}

std::optional<std::vector<uint8_t>> Seal::unwrap(const std::vector<uint8_t>& frame) {
  if (frame.size() < kHead + kTag || peekType(frame) != MsgType::Sealed) return std::nullopt;
  std::array<uint8_t, kTag> got{};
  std::copy(frame.end() - kTag, frame.end(), got.begin());
  if (!auth::equalTag(got, auth::tag(k_.receive, frame.data() + 2, frame.size() - 2 - kTag))) return std::nullopt;
  uint64_t seq = 0;
  for (int i = 0; i < 8; ++i) seq |= uint64_t(frame[2 + i]) << (8 * i);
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
  return std::vector<uint8_t>(frame.begin() + kHead, frame.end() - kTag);
}

bool SealedTransport::send(ConnId conn, const void* data, size_t size, Delivery delivery) {
  auto it = seals_.find(conn);
  if (it == seals_.end()) return t_.send(conn, data, size, delivery);
  return t_.send(conn, it->second.seal.wrap(data, size), delivery);
}

void SealedTransport::seal(ConnId conn, const auth::SessionKeys& keys, std::vector<MsgType> raw) {
  seals_.insert_or_assign(conn, Conn{Seal(keys), std::move(raw)});
}

bool SealedTransport::open(Event& event) {
  if (event.type == Event::Type::Disconnected) seals_.erase(event.conn);
  if (event.type != Event::Type::Message) return true;
  auto it = seals_.find(event.conn);
  if (it == seals_.end()) {
    if (peekType(event.data) != MsgType::Sealed) return true;
    ++refused_;  // sealed before the keys exist: nothing to check it with
    return false;
  }
  if (const auto type = peekType(event.data);
      type && std::find(it->second.raw.begin(), it->second.raw.end(), *type) != it->second.raw.end())
    return true;
  if (auto inner = it->second.seal.unwrap(event.data)) {
    event.data = std::move(*inner);
    return true;
  }
  ++refused_;
  return false;
}

}  // namespace sarac::net
