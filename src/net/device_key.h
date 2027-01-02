// Login with a key of the device (own addition, A313): an Ed25519 key pair in a file of the user configuration, its
// public half registered with the account after a password login. Later logins sign the exchange instead of proving the
// password, and agree on the session's secret with X25519 - nothing to remember or to guess, and a relay of the login
// learns nothing. The password stays the way back (a new device, a lost file). docs/protocol.md "Device keys"
#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "net/auth.h"

namespace sarac::net::auth {

using PublicKey = std::array<uint8_t, 32>;
using Signature = std::array<uint8_t, 64>;

struct DeviceKey {
  std::array<uint8_t, 32> seed{};  // the private key (RFC 8032)
  PublicKey pub{};
};

// The file: the line "OpenSARAC device key 1", then the seed as 64 hex digits. Created with owner-only access.
std::optional<DeviceKey> loadDeviceKey(const std::filesystem::path& file, std::string* err = nullptr);
std::optional<DeviceKey> createDeviceKey(const std::filesystem::path& file, std::string* err = nullptr);
// the file's key, a new one when there is no file yet (a damaged file is not replaced: nullopt + err)
std::optional<DeviceKey> deviceKey(const std::filesystem::path& file, std::string* err = nullptr);
void wipe(DeviceKey& key);  // overwrites the private key

Signature signWith(const DeviceKey& key, const std::vector<uint8_t>& message);
bool verifySignature(const PublicKey& pub, const std::vector<uint8_t>& message, const Signature& sig);
bool validPublicKey(const PublicKey& pub);  // a point OpenSSL takes as an Ed25519 key

// X25519: a fresh pair per login, and the shared secret (nullopt: an invalid peer value)
struct Ephemeral {
  Key priv{};
  PublicKey pub{};
};
Ephemeral ephemeral();
std::optional<Key> agree(const Key& priv, const PublicKey& peer);

// What a key login signs: the exchange, both ephemeral values and the device key
std::vector<uint8_t> keyTranscript(const Exchange& x, const PublicKey& serverEph, const PublicKey& clientEph,
                                   const PublicKey& device);
// the secret of the session keys of a key login: HMAC(shared, transcript)
Key keySecret(const Key& shared, const std::vector<uint8_t>& transcript);

}  // namespace sarac::net::auth
