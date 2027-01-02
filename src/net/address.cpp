#include "net/address.h"

#include <algorithm>
#include <mutex>
#include <thread>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/socket.h>
#endif

namespace sarac::net {
namespace {

bool isIp(int family, const std::string& text) {
  unsigned char buf[16];
  return inet_pton(family, text.c_str(), buf) == 1;
}

}  // namespace

std::string Address::str() const {
  const bool v6 = host.find(':') != std::string::npos;
  return (v6 ? "[" + host + "]" : host) + ":" + std::to_string(port);
}

std::optional<Address> parseAddress(const std::string& text) {
  Address address;
  std::string port;
  bool hasPort = false, v6 = false;
  if (!text.empty() && text[0] == '[') {
    const size_t closeBracket = text.find(']');
    if (closeBracket == std::string::npos) return std::nullopt;
    address.host = text.substr(1, closeBracket - 1);
    v6 = true;
    if (closeBracket + 1 < text.size()) {
      if (text[closeBracket + 1] != ':') return std::nullopt;
      hasPort = true;
      port = text.substr(closeBracket + 2);
    }
  } else if (std::count(text.begin(), text.end(), ':') > 1) {
    address.host = text;
    v6 = true;
  } else if (const size_t colon = text.find(':'); colon != std::string::npos) {
    address.host = text.substr(0, colon);
    hasPort = true;
    port = text.substr(colon + 1);
  } else {
    address.host = text;
  }
  if (hasPort) {
    if (port.empty() || port.size() > 5 ||
        !std::all_of(port.begin(), port.end(), [](char digit) { return digit >= '0' && digit <= '9'; }))
      return std::nullopt;
    const int portNumber = std::stoi(port);
    if (portNumber < 1 || portNumber > 65535) return std::nullopt;
    address.port = static_cast<uint16_t>(portNumber);
  }
  if (v6) {
    if (!isIp(AF_INET6, address.host)) return std::nullopt;
    address.numeric = true;
    return address;
  }
  if (address.host.empty() || address.host.size() > 253) return std::nullopt;
  for (unsigned char hostChar : address.host)
    if (hostChar <= ' ' || hostChar == 0x7F || hostChar == '/' || hostChar == '@' || hostChar == '[' || hostChar == ']')
      return std::nullopt;
  address.numeric = isIp(AF_INET, address.host);
  return address;
}

struct Lookup::Shared {
  std::mutex m;
  std::optional<std::vector<std::string>> result;
};

Lookup::Lookup(const std::string& host, Fn fn) : s_(std::make_shared<Shared>()) {
  std::thread([shared = s_, host, fn = std::move(fn)] {
    std::vector<std::string> resolved = fn(host);
    std::lock_guard lock(shared->m);
    shared->result = std::move(resolved);
  }).detach();
}

std::optional<std::vector<std::string>> Lookup::poll() const {
  std::lock_guard lock(s_->m);
  return s_->result;
}

// needs the networking library to be initialised (Windows: WSAStartup)
std::vector<std::string> Lookup::systemLookup(const std::string& host) {
  addrinfo hints{}, *list = nullptr;
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_DGRAM;
  hints.ai_flags = AI_ADDRCONFIG;  // no IPv6 addresses on a computer without IPv6
  std::vector<std::string> out;
  if (getaddrinfo(host.c_str(), nullptr, &hints, &list) != 0) return out;
  for (const addrinfo* i = list; i; i = i->ai_next) {
    char buf[INET6_ADDRSTRLEN] = {};
    const void* src = nullptr;
    if (i->ai_family == AF_INET) src = &reinterpret_cast<const sockaddr_in*>(i->ai_addr)->sin_addr;
    else if (i->ai_family == AF_INET6) src = &reinterpret_cast<const sockaddr_in6*>(i->ai_addr)->sin6_addr;
    if (!src || !inet_ntop(i->ai_family, src, buf, sizeof buf)) continue;
    if (std::find(out.begin(), out.end(), buf) == out.end()) out.push_back(buf);
  }
  freeaddrinfo(list);
  return out;
}

}  // namespace sarac::net
