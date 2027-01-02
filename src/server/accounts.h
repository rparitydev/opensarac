// Password accounts of the server (table Accounts, A303): one per player name, for every game type; no password, only
// what a proof is checked with (net/auth.h). docs/server.md "Accounts"
#pragma once
#include <cstdint>
#include <map>
#include <optional>
#include <string>

#include <vector>

#include "net/auth.h"
#include "net/device_key.h"
#include "server/db/database.h"

namespace sarac::server {

class AccountStore {
public:
 explicit AccountStore(db::Connection& conn) : c_(conn) {}
 std::optional<net::auth::Verifier> find(const std::string& name);
 void create(const std::string& name, const net::auth::Verifier& verifier, int64_t wallSeconds);  // throws if it exists
 bool update(const std::string& name,
             const net::auth::Verifier& verifier);  // A310: a new password; false: no such account
 bool remove(const std::string& name);  // the next login with the name sets a new password (device keys go too)
 // A313: the device keys of a name; add: false when it is already there
 std::vector<net::auth::PublicKey> keys(const std::string& name);
 bool addKey(const std::string& name, const net::auth::PublicKey& key, int64_t wallSeconds);
 int removeKeys(const std::string& name);
 int removeOrphans();  // accounts whose player records are all gone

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
