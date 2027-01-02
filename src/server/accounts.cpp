#include "server/accounts.h"

#include <algorithm>

namespace sarac::server {
namespace {

template <class A>
std::string toHex(const A& bytes) {
  static constexpr char kDigits[] = "0123456789abcdef";
  std::string hex;
  for (uint8_t byte : bytes) {
    hex += kDigits[byte >> 4];
    hex += kDigits[byte & 15];
  }
  return hex;
}

template <class A>
void fromHex(const std::string& hex, A& bytes) {
  auto digit = [](char ch) { return ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : -1; };
  if (hex.size() != 2 * bytes.size()) throw db::Error("damaged account record");
  for (size_t i = 0; i < bytes.size(); ++i) {
    const int hi = digit(hex[2 * i]), lo = digit(hex[2 * i + 1]);
    if (hi < 0 || lo < 0) throw db::Error("damaged account record");
    bytes[i] = static_cast<uint8_t>(hi << 4 | lo);
  }
}

}  // namespace

std::optional<net::auth::Verifier> AccountStore::find(const std::string& name) {
  auto stmt = c_.prepare("SELECT Salt,Iterations,StoredKey,ServerKey FROM Accounts WHERE Name=?");
  stmt->bind(1, name);
  if (!stmt->step()) return std::nullopt;
  net::auth::Verifier verifier;
  fromHex(stmt->text(0), verifier.salt);
  verifier.iterations = static_cast<uint32_t>(stmt->integer(1));
  fromHex(stmt->text(2), verifier.storedKey);
  fromHex(stmt->text(3), verifier.serverKey);
  return verifier;
}

void AccountStore::create(const std::string& name, const net::auth::Verifier& verifier, int64_t wallSeconds) {
  c_.run("INSERT INTO Accounts (Name,Salt,Iterations,StoredKey,ServerKey,CreatedAt) VALUES (?,?,?,?,?,?)",
         {name, toHex(verifier.salt), int64_t{verifier.iterations}, toHex(verifier.storedKey),
          toHex(verifier.serverKey), wallSeconds});
}

bool AccountStore::update(const std::string& name, const net::auth::Verifier& verifier) {
  return c_.run("UPDATE Accounts SET Salt=?,Iterations=?,StoredKey=?,ServerKey=? WHERE Name=?",
                {toHex(verifier.salt), int64_t{verifier.iterations}, toHex(verifier.storedKey),
                 toHex(verifier.serverKey), name}) > 0;
}

bool AccountStore::remove(const std::string& name) {
  removeKeys(name);
  return c_.run("DELETE FROM Accounts WHERE Name=?", {name}) > 0;
}

int AccountStore::removeOrphans() {
  c_.run("DELETE FROM AccountKeys WHERE Name NOT IN (SELECT Name FROM Players)");
  return static_cast<int>(c_.run("DELETE FROM Accounts WHERE Name NOT IN (SELECT Name FROM Players)"));
}

std::vector<net::auth::PublicKey> AccountStore::keys(const std::string& name) {
  auto stmt = c_.prepare("SELECT PublicKey FROM AccountKeys WHERE Name=? ORDER BY AddedAt");
  stmt->bind(1, name);
  std::vector<net::auth::PublicKey> out;
  while (stmt->step()) {
    net::auth::PublicKey key{};
    fromHex(stmt->text(0), key);
    out.push_back(key);
  }
  return out;
}

bool AccountStore::addKey(const std::string& name, const net::auth::PublicKey& key, int64_t wallSeconds) {
  for (const auto& have : keys(name))
    if (have == key) return false;
  c_.run("INSERT INTO AccountKeys (Name,PublicKey,AddedAt) VALUES (?,?,?)", {name, toHex(key), wallSeconds});
  return true;
}

int AccountStore::removeKeys(const std::string& name) {
  return static_cast<int>(c_.run("DELETE FROM AccountKeys WHERE Name=?", {name}));
}

bool AddressLimit::reached(const std::string& address, int64_t nowMs, int limit, int64_t windowMs) const {
  if (limit <= 0 || address.empty()) return false;  // 0 = no limit
  auto it = entries_.find(address);
  return it != entries_.end() && nowMs - it->second.sinceMs < windowMs && it->second.count >= limit;
}

void AddressLimit::add(const std::string& address, int64_t nowMs, int64_t windowMs) {
  if (address.empty()) return;
  std::erase_if(entries_, [&](const auto& entry) { return nowMs - entry.second.sinceMs >= windowMs; });
  Entry& entry = entries_.try_emplace(address, Entry{nowMs, 0}).first->second;
  ++entry.count;
}

}  // namespace sarac::server
