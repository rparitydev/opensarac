// Password accounts of the server (table Accounts, A303): one per player name, for every game type; no password, only
// what a proof is checked with (net/auth.h). docs/server.md "Accounts"
#pragma once
#include <cstdint>
#include <map>
#include <optional>
#include <string>

#include "net/auth.h"
#include "server/db/database.h"

namespace sarac::server {

class AccountStore {
public:
  explicit AccountStore(db::Connection& c) : c_(c) {}
  std::optional<net::auth::Verifier> find(const std::string& name);
  void create(const std::string& name, const net::auth::Verifier& v, int64_t wallSeconds);  // throws if it exists
  bool remove(const std::string& name);  // the next login with the name sets a new password
  int removeOrphans();                   // accounts whose player records are all gone

private:
  db::Connection& c_;
};

// Counts events per remote address in a fixed window (wrong passwords, new accounts). Not stored: a restart forgets.
class AddressLimit {
public:
  bool reached(const std::string& address, int64_t nowMs, int limit, int64_t windowMs) const;
  void add(const std::string& address, int64_t nowMs, int64_t windowMs);

private:
  struct Entry { int64_t sinceMs = 0; int count = 0; };
  std::map<std::string, Entry> entries_;
};

}  // namespace sarac::server
