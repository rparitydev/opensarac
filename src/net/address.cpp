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

bool isIp(int family, const std::string& s) {
  unsigned char buf[16];
  return inet_pton(family, s.c_str(), buf) == 1;
}

}  // namespace

std::string Address::str() const {
  const bool v6 = host.find(':') != std::string::npos;
  return (v6 ? "[" + host + "]" : host) + ":" + std::to_string(port);
}

std::optional<Address> parseAddress(const std::string& text) {
  Address a;
  std::string port;
  bool hasPort = false, v6 = false;
  if (!text.empty() && text[0] == '[') {
    const size_t e = text.find(']');
    if (e == std::string::npos) return std::nullopt;
    a.host = text.substr(1, e - 1);
    v6 = true;
    if (e + 1 < text.size()) {
      if (text[e + 1] != ':') return std::nullopt;
      hasPort = true;
      port = text.substr(e + 2);
    }
  } else if (std::count(text.begin(), text.end(), ':') > 1) {
    a.host = text;
    v6 = true;
  } else if (const size_t c = text.find(':'); c != std::string::npos) {
    a.host = text.substr(0, c);
    hasPort = true;
    port = text.substr(c + 1);
  } else {
    a.host = text;
  }
  if (hasPort) {
    if (port.empty() || port.size() > 5 || !std::all_of(port.begin(), port.end(), [](char c) { return c >= '0' && c <= '9'; }))
      return std::nullopt;
    const int n = std::stoi(port);
    if (n < 1 || n > 65535) return std::nullopt;
    a.port = static_cast<uint16_t>(n);
  }
  if (v6) {
    if (!isIp(AF_INET6, a.host)) return std::nullopt;
    a.numeric = true;
    return a;
  }
  if (a.host.empty() || a.host.size() > 253) return std::nullopt;
  for (unsigned char c : a.host)
    if (c <= ' ' || c == 0x7F || c == '/' || c == '@' || c == '[' || c == ']') return std::nullopt;
  a.numeric = isIp(AF_INET, a.host);
  return a;
}

struct Lookup::Shared {
  std::mutex m;
  std::optional<std::vector<std::string>> result;
};

Lookup::Lookup(const std::string& host, Fn fn) : s_(std::make_shared<Shared>()) {
  std::thread([s = s_, host, fn = std::move(fn)] {
    std::vector<std::string> r = fn(host);
    std::lock_guard lock(s->m);
    s->result = std::move(r);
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
