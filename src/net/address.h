// Server addresses as the player types them, and the lookup of host names without blocking the caller.
#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace sarac::net {

constexpr uint16_t kDefaultPort = 27100;  // server.cfg "Port", --connect without a port

struct Address {
  std::string host;  // name, IPv4 or IPv6 without brackets
  uint16_t port = kDefaultPort;
  bool numeric = false;  // an IP address: no lookup needed
  std::string str() const;  // "host:port", IPv6 in brackets
};
// "host", "host:port", "1.2.3.4[:port]", "::1", "[::1][:port]"; nullopt: not an address (empty, bad port, spaces)
std::optional<Address> parseAddress(const std::string& text);

// Looks a host name up on its own thread; an abandoned lookup ends by itself.
class Lookup {
public:
  using Fn = std::function<std::vector<std::string>(const std::string& host)>;  // numeric addresses, best first
  explicit Lookup(const std::string& host, Fn fn = systemLookup);
  // nullopt: still running; empty: the name is unknown
  std::optional<std::vector<std::string>> poll() const;
  static std::vector<std::string> systemLookup(const std::string& host);

private:
  struct Shared;
  std::shared_ptr<Shared> s_;
};

}  // namespace sarac::net
