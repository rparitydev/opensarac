// Login with name and password (own addition, A303): salted challenge-response after RFC 5802 (SCRAM) with
// HMAC-SHA-256 and PBKDF2. The password never leaves the client; the server stores only values it can check a proof
// with, and proves in return that it knows the account. docs/protocol.md "Accounts"
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace sarac::net::auth {

constexpr size_t kSaltLen = 16, kKeyLen = 32;
constexpr size_t kMinPasswordChars = 8, kMaxPasswordBytes = 200;
// limits the client accepts from a server: below, a stolen value would be cheap to guess; above, the login would hang
constexpr uint32_t kMinIterations = 100000, kMaxIterations = 5000000;

using Salt = std::array<uint8_t, kSaltLen>;
using Key = std::array<uint8_t, kKeyLen>;

// what the server keeps per name
struct Verifier {
  Salt salt{};
  uint32_t iterations = 0;
  Key storedKey{}, serverKey{};
};

// everything both sides must agree on; a proof is valid only for exactly these values
struct Exchange {
  std::string name;
  Key clientNonce{}, serverNonce{};
  Salt salt{};
  uint32_t iterations = 0;
};

// the client's secrets for one password and salt
struct ClientKeys {
  Key clientKey{}, storedKey{}, serverKey{};
};

bool validPassword(std::string_view utf8);  // length (characters / bytes) and no control characters

Key randomKey();   // cryptographic random numbers; throws std::runtime_error when there are none
Salt randomSalt();

ClientKeys deriveKeys(std::string_view password, const Salt& salt, uint32_t iterations);  // slow on purpose
Key clientProof(const ClientKeys& k, const Exchange& x);
Key serverProof(const Key& serverKey, const Exchange& x);
bool checkClientProof(const Verifier& v, const Exchange& x, const Key& proof);
bool equal(const Key& a, const Key& b);  // time does not depend on the content
void wipe(std::string& secret);          // overwrites and clears

}  // namespace sarac::net::auth
