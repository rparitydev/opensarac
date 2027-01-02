#include "net/auth.h"

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <openssl/sha.h>

#include <algorithm>
#include <stdexcept>

namespace sarac::net::auth {
namespace {

void random(uint8_t* out, size_t size) {
  if (RAND_bytes(out, static_cast<int>(size)) != 1) throw std::runtime_error("no random numbers");
}

Key hmac(const Key& key, const uint8_t* data, size_t size) {
  Key out{};
  unsigned int len = 0;
  if (!HMAC(EVP_sha256(), key.data(), static_cast<int>(key.size()), data, size, out.data(), &len) || len != out.size())
    throw std::runtime_error("HMAC failed");
  return out;
}

Key hmac(const Key& key, std::string_view text) {
  return hmac(key, reinterpret_cast<const uint8_t*>(text.data()), text.size());
}

Key sha256(const Key& key) {
  Key out{};
  SHA256(key.data(), key.size(), out.data());
  return out;
}

// the AuthMessage of RFC 5802 in an own unambiguous form: label, length and bytes of the name, fixed size fields
std::vector<uint8_t> transcript(const Exchange& x) {
  static constexpr std::string_view kLabel = "OpenSARAC login 1";
  std::vector<uint8_t> transcriptBytes(kLabel.begin(), kLabel.end());
  transcriptBytes.push_back(static_cast<uint8_t>(x.name.size()));
  transcriptBytes.insert(transcriptBytes.end(), x.name.begin(), x.name.end());
  transcriptBytes.insert(transcriptBytes.end(), x.clientNonce.begin(), x.clientNonce.end());
  transcriptBytes.insert(transcriptBytes.end(), x.serverNonce.begin(), x.serverNonce.end());
  transcriptBytes.insert(transcriptBytes.end(), x.salt.begin(), x.salt.end());
  for (int i = 0; i < 4; ++i) transcriptBytes.push_back(static_cast<uint8_t>(x.iterations >> (8 * i)));
  return transcriptBytes;
}

Key sign(const Key& key, const Exchange& x) {
  const auto bytes = transcript(x);
  return hmac(key, bytes.data(), bytes.size());
}

}  // namespace

bool validPassword(std::string_view password) {
  if (password.size() > kMaxPasswordBytes) return false;
  size_t chars = 0;
  for (char ch : password) {
    const auto byte = static_cast<unsigned char>(ch);
    if (byte < 0x20 || byte == 0x7F) return false;
    if ((byte & 0xC0) != 0x80) ++chars;
  }
  return chars >= kMinPasswordChars;
}

Key randomKey() {
  Key key{};
  random(key.data(), key.size());
  return key;
}

Salt randomSalt() {
  Salt salt{};
  random(salt.data(), salt.size());
  return salt;
}

ClientKeys deriveKeys(std::string_view password, const Salt& salt, uint32_t iterations) {
  Key salted{};
  if (PKCS5_PBKDF2_HMAC(password.data(), static_cast<int>(password.size()), salt.data(), static_cast<int>(salt.size()),
                        static_cast<int>(iterations), EVP_sha256(), static_cast<int>(salted.size()), salted.data()) != 1)
    throw std::runtime_error("PBKDF2 failed");
  ClientKeys keys;
  keys.clientKey = hmac(salted, "Client Key");
  keys.storedKey = sha256(keys.clientKey);
  keys.serverKey = hmac(salted, "Server Key");
  OPENSSL_cleanse(salted.data(), salted.size());
  return keys;
}

Key clientProof(const ClientKeys& keys, const Exchange& x) {
  Key proof = sign(keys.storedKey, x);
  for (size_t i = 0; i < proof.size(); ++i) proof[i] ^= keys.clientKey[i];
  return proof;
}

Key serverProof(const Key& serverKey, const Exchange& x) { return sign(serverKey, x); }

bool checkClientProof(const Verifier& verifier, const Exchange& x, const Key& proof) {
  Key clientKey{};
  const bool ok = checkClientProof(verifier, x, proof, clientKey);
  OPENSSL_cleanse(clientKey.data(), clientKey.size());
  return ok;
}

bool checkClientProof(const Verifier& verifier, const Exchange& x, const Key& proof, Key& clientKey) {
  clientKey = sign(verifier.storedKey, x);
  for (size_t i = 0; i < clientKey.size(); ++i) clientKey[i] ^= proof[i];
  if (equal(sha256(clientKey), verifier.storedKey)) return true;
  OPENSSL_cleanse(clientKey.data(), clientKey.size());
  return false;
}

namespace {
Key sessionSecret(const Key& secret, const Exchange& x) {
  static constexpr std::string_view kLabel = "OpenSARAC session 1";
  std::vector<uint8_t> input(kLabel.begin(), kLabel.end());
  const auto tr = transcript(x);
  input.insert(input.end(), tr.begin(), tr.end());
  return hmac(secret, input.data(), input.size());
}
}  // namespace

SessionKeys sessionKeys(const Key& secret, const Exchange& x, bool client) {
  Key secretKey = sessionSecret(secret, x);
  const Key c2s = hmac(secretKey, "client to server"), s2c = hmac(secretKey, "server to client");
  OPENSSL_cleanse(secretKey.data(), secretKey.size());
  return client ? SessionKeys{c2s, s2c} : SessionKeys{s2c, c2s};
}

Key sessionMask(const Key& secret, const Exchange& x, std::string_view label) {
  Key secretKey = sessionSecret(secret, x);
  const Key mask = hmac(secretKey, std::string("mask ") + std::string(label));
  OPENSSL_cleanse(secretKey.data(), secretKey.size());
  return mask;
}

void xorInto(Key& value, const Key& mask) {
  for (size_t i = 0; i < value.size(); ++i) value[i] ^= mask[i];
}

std::array<uint8_t, 16> tag(const Key& key, const uint8_t* data, size_t size) {
  const Key full = hmac(key, data, size);
  std::array<uint8_t, 16> shortTag{};
  std::copy_n(full.begin(), shortTag.size(), shortTag.begin());
  return shortTag;
}

bool equalTag(const std::array<uint8_t, 16>& lhs, const std::array<uint8_t, 16>& rhs) {
  return CRYPTO_memcmp(lhs.data(), rhs.data(), lhs.size()) == 0;
}

bool equal(const Key& lhs, const Key& rhs) { return CRYPTO_memcmp(lhs.data(), rhs.data(), lhs.size()) == 0; }

void wipe(std::string& secret) {
  if (!secret.empty()) OPENSSL_cleanse(secret.data(), secret.size());
  secret.clear();
}

}  // namespace sarac::net::auth
