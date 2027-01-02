// Network transport of OpenSARAC: a narrow interface over GameNetworkingSockets, so the server and
// client code never touch the library directly. docs/protocol.md
//
// Model: an endpoint (server or client) owns one Transport; connections are numbered handles; poll() delivers events
// (connected, disconnected, message) in arrival order. Reliable = ordered and guaranteed (login, trade, chat, world
// events); Unreliable = latest-wins state (the 250 ms status packets of the original).
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace sarac::net {

using ConnId = uint32_t;  // 0 = none

enum class Delivery { Reliable, Unreliable };

struct Event {
  enum class Type { Connected, Disconnected, Message } type = Type::Message;
  ConnId conn = 0;
  std::vector<uint8_t> data;  // Message
  std::string reason;         // Disconnected (local or remote reason / problem text); Connected: the remote address
                              // without port, IPv6 only its /64 network (for limits per address)
};

struct ConnStats {
  int pingMs = -1;
  float quality = -1;        // 0..1 delivered packet fraction (local), -1 unknown
  float outBytesPerSec = 0, inBytesPerSec = 0;
};

class Transport {
public:
  virtual ~Transport() = default;
  // Server: accept connections on `port` (1..65535; GNS needs a fixed port); false + error text on failure.
  virtual bool listen(uint16_t port, std::string* err = nullptr) = 0;
  virtual uint16_t listenPort() const = 0;
  // Client: start connecting to "host:port" (numeric IPv4/IPv6 address); 0 + error text on failure. The
  // Connected event follows in poll().
  virtual ConnId connect(const std::string& address, std::string* err = nullptr) = 0;
  virtual bool send(ConnId conn, const void* data, size_t size, Delivery delivery) = 0;
  bool send(ConnId conn, const std::vector<uint8_t>& data, Delivery delivery) {
    return send(conn, data.data(), data.size(), delivery);
  }
  // Closes the connection (reliable data still pending is flushed first); no Disconnected event for own closes.
  virtual void close(ConnId conn, const std::string& reason = {}) = 0;
  // Appends all pending events.
  virtual void poll(std::vector<Event>& out) = 0;
  virtual ConnStats stats(ConnId conn) const = 0;
};

// Library lifetime (once per process; reference counted). Must succeed before createTransport().
bool initNetworking(std::string* err = nullptr);
void shutdownNetworking();

std::unique_ptr<Transport> createTransport();

}  // namespace sarac::net
