// Sealed messages (own addition, A312): after the login every message of a connection carries a sequence number and a
// tag of the session keys (auth::sessionKeys). Whoever relays the connection without knowing the account can then not
// add, change or repeat a message - the transport's encryption alone authenticates no one (A206). docs/protocol.md
//
// Frame: u16 MsgType::Sealed, u64 sequence (1, 2, ...), the inner message, 16-byte tag over sequence + inner message.
// A sequence is taken once; unreliable messages may come out of order within the last 64.
#pragma once
#include <cstdint>
#include <map>
#include <optional>
#include <vector>

#include "net/auth.h"
#include "net/message.h"
#include "net/transport.h"

namespace sarac::net {

class Seal {
 public:
  explicit Seal(const auth::SessionKeys& keys) : k_(keys) {}
  std::vector<uint8_t> wrap(const void* data, size_t size);
  // the inner message; nullopt: no sealed frame, wrong tag, a sequence already taken or older than the window
  std::optional<std::vector<uint8_t>> unwrap(const std::vector<uint8_t>& frame);

 private:
  auth::SessionKeys k_;
  uint64_t sent_ = 0, highest_ = 0, window_ = 0;  // window_ bit i: highest_ - i was taken
};

// A transport whose connections can be sealed. Sending seals by itself; received messages are opened with open() in
// the order they are handled, so that a message after the one that sealed the connection is already checked.
class SealedTransport final : public Transport {
 public:
  explicit SealedTransport(Transport& inner) : t_(inner) {}
  bool listen(uint16_t port, std::string* err = nullptr) override { return t_.listen(port, err); }
  uint16_t listenPort() const override { return t_.listenPort(); }
  ConnId connect(const std::string& address, std::string* err = nullptr) override { return t_.connect(address, err); }
  using Transport::send;
  bool send(ConnId conn, const void* data, size_t size, Delivery delivery) override;
  void close(ConnId conn, const std::string& reason = {}) override {
    seals_.erase(conn);
    t_.close(conn, reason);
  }
  void poll(std::vector<Event>& out) override { t_.poll(out); }
  ConnStats stats(ConnId conn) const override { return t_.stats(conn); }

  // from now on c sends sealed and takes only sealed messages, and plain ones of the types in raw (the client: a Reject
  // of a server that refuses the login before it could seal; a new challenge after an unknown device key)
  void seal(ConnId conn, const auth::SessionKeys& keys, std::vector<MsgType> raw = {});
  void unseal(ConnId conn) { seals_.erase(conn); }
  bool sealed(ConnId conn) const { return seals_.count(conn) != 0; }
  // A received message as it is handled: false = drop it (counted). Unsealed connections take plain messages only;
  // a disconnect forgets the keys.
  bool open(Event& event);
  int refused() const { return refused_; }

 private:
  struct Conn {
    Seal seal;
    std::vector<MsgType> raw;
  };
  Transport& t_;
  std::map<ConnId, Conn> seals_;
  int refused_ = 0;
};

}  // namespace sarac::net
