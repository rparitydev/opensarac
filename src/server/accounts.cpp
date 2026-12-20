#include "server/accounts.h"

#include <algorithm>

namespace sarac::server {
namespace {

template <class A>
std::string toHex(const A& a) {
  static constexpr char kDigits[] = "0123456789abcdef";
  std::string s;
  for (uint8_t b : a) {
    s += kDigits[b >> 4];
    s += kDigits[b & 15];
  }
  return s;
}

template <class A>
void fromHex(const std::string& s, A& a) {
  auto digit = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; };
  if (s.size() != 2 * a.size()) throw db::Error("damaged account record");
  for (size_t i = 0; i < a.size(); ++i) {
    const int hi = digit(s[2 * i]), lo = digit(s[2 * i + 1]);
    if (hi < 0 || lo < 0) throw db::Error("damaged account record");
    a[i] = static_cast<uint8_t>(hi << 4 | lo);
  }
}

}  // namespace

std::optional<net::auth::Verifier> AccountStore::find(const std::string& name) {
  auto s = c_.prepare("SELECT Salt,Iterations,StoredKey,ServerKey FROM Accounts WHERE Name=?");
  s->bind(1, name);
  if (!s->step()) return std::nullopt;
  net::auth::Verifier v;
  fromHex(s->text(0), v.salt);
  v.iterations = static_cast<uint32_t>(s->integer(1));
  fromHex(s->text(2), v.storedKey);
  fromHex(s->text(3), v.serverKey);
  return v;
}

void AccountStore::create(const std::string& name, const net::auth::Verifier& v, int64_t wallSeconds) {
  c_.run("INSERT INTO Accounts (Name,Salt,Iterations,StoredKey,ServerKey,CreatedAt) VALUES (?,?,?,?,?,?)",
         {name, toHex(v.salt), int64_t{v.iterations}, toHex(v.storedKey), toHex(v.serverKey), wallSeconds});
}

bool AccountStore::remove(const std::string& name) { return c_.run("DELETE FROM Accounts WHERE Name=?", {name}) > 0; }

int AccountStore::removeOrphans() {
  return static_cast<int>(c_.run("DELETE FROM Accounts WHERE Name NOT IN (SELECT Name FROM Players)"));
}

bool AddressLimit::reached(const std::string& address, int64_t nowMs, int limit, int64_t windowMs) const {
  if (limit <= 0 || address.empty()) return false;  // 0 = no limit
  auto it = entries_.find(address);
  return it != entries_.end() && nowMs - it->second.sinceMs < windowMs && it->second.count >= limit;
}

void AddressLimit::add(const std::string& address, int64_t nowMs, int64_t windowMs) {
  if (address.empty()) return;
  std::erase_if(entries_, [&](const auto& e) { return nowMs - e.second.sinceMs >= windowMs; });
  Entry& e = entries_.try_emplace(address, Entry{nowMs, 0}).first->second;
  ++e.count;
}

}  // namespace sarac::server
