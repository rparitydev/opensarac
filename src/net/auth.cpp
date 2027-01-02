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

void random(uint8_t* p, size_t n) {
  if (RAND_bytes(p, static_cast<int>(n)) != 1) throw std::runtime_error("no random numbers");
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

Key sha256(const Key& k) {
  Key out{};
  SHA256(k.data(), k.size(), out.data());
  return out;
}

// the AuthMessage of RFC 5802 in an own unambiguous form: label, length and bytes of the name, fixed size fields
std::vector<uint8_t> transcript(const Exchange& x) {
  static constexpr std::string_view kLabel = "OpenSARAC login 1";
  std::vector<uint8_t> t(kLabel.begin(), kLabel.end());
  t.push_back(static_cast<uint8_t>(x.name.size()));
  t.insert(t.end(), x.name.begin(), x.name.end());
  t.insert(t.end(), x.clientNonce.begin(), x.clientNonce.end());
  t.insert(t.end(), x.serverNonce.begin(), x.serverNonce.end());
  t.insert(t.end(), x.salt.begin(), x.salt.end());
  for (int i = 0; i < 4; ++i) t.push_back(static_cast<uint8_t>(x.iterations >> (8 * i)));
  return t;
}

Key sign(const Key& key, const Exchange& x) {
  const auto t = transcript(x);
  return hmac(key, t.data(), t.size());
}

}  // namespace

bool validPassword(std::string_view password) {
  if (password.size() > kMaxPasswordBytes) return false;
  size_t chars = 0;
  for (char ch : password) {
    const auto c = static_cast<unsigned char>(ch);
    if (c < 0x20 || c == 0x7F) return false;
    if ((c & 0xC0) != 0x80) ++chars;
  }
  return chars >= kMinPasswordChars;
}

Key randomKey() {
  Key k{};
  random(k.data(), k.size());
  return k;
}

Salt randomSalt() {
  Salt s{};
  random(s.data(), s.size());
  return s;
}

ClientKeys deriveKeys(std::string_view password, const Salt& salt, uint32_t iterations) {
  Key salted{};
  if (PKCS5_PBKDF2_HMAC(password.data(), static_cast<int>(password.size()), salt.data(), static_cast<int>(salt.size()),
                        static_cast<int>(iterations), EVP_sha256(), static_cast<int>(salted.size()), salted.data()) != 1)
    throw std::runtime_error("PBKDF2 failed");
  ClientKeys k;
  k.clientKey = hmac(salted, "Client Key");
  k.storedKey = sha256(k.clientKey);
  k.serverKey = hmac(salted, "Server Key");
  OPENSSL_cleanse(salted.data(), salted.size());
  return k;
}

Key clientProof(const ClientKeys& k, const Exchange& x) {
  Key p = sign(k.storedKey, x);
  for (size_t i = 0; i < p.size(); ++i) p[i] ^= k.clientKey[i];
  return p;
}

Key serverProof(const Key& serverKey, const Exchange& x) { return sign(serverKey, x); }

bool checkClientProof(const Verifier& v, const Exchange& x, const Key& proof) {
  Key clientKey{};
  const bool ok = checkClientProof(v, x, proof, clientKey);
  OPENSSL_cleanse(clientKey.data(), clientKey.size());
  return ok;
}

bool checkClientProof(const Verifier& v, const Exchange& x, const Key& proof, Key& clientKey) {
  clientKey = sign(v.storedKey, x);
  for (size_t i = 0; i < clientKey.size(); ++i) clientKey[i] ^= proof[i];
  if (equal(sha256(clientKey), v.storedKey)) return true;
  OPENSSL_cleanse(clientKey.data(), clientKey.size());
  return false;
}

namespace {
Key sessionSecret(const Key& secret, const Exchange& x) {
  static constexpr std::string_view kLabel = "OpenSARAC session 1";
  std::vector<uint8_t> t(kLabel.begin(), kLabel.end());
  const auto tr = transcript(x);
  t.insert(t.end(), tr.begin(), tr.end());
  return hmac(secret, t.data(), t.size());
}
}  // namespace

SessionKeys sessionKeys(const Key& secret, const Exchange& x, bool client) {
  Key k = sessionSecret(secret, x);
  const Key c2s = hmac(k, "client to server"), s2c = hmac(k, "server to client");
  OPENSSL_cleanse(k.data(), k.size());
  return client ? SessionKeys{c2s, s2c} : SessionKeys{s2c, c2s};
}

Key sessionMask(const Key& secret, const Exchange& x, std::string_view label) {
  Key k = sessionSecret(secret, x);
  const Key m = hmac(k, std::string("mask ") + std::string(label));
  OPENSSL_cleanse(k.data(), k.size());
  return m;
}

void xorInto(Key& value, const Key& mask) {
  for (size_t i = 0; i < value.size(); ++i) value[i] ^= mask[i];
}

std::array<uint8_t, 16> tag(const Key& key, const uint8_t* data, size_t size) {
  const Key full = hmac(key, data, size);
  std::array<uint8_t, 16> t{};
  std::copy_n(full.begin(), t.size(), t.begin());
  return t;
}

bool equalTag(const std::array<uint8_t, 16>& a, const std::array<uint8_t, 16>& b) {
  return CRYPTO_memcmp(a.data(), b.data(), a.size()) == 0;
}

bool equal(const Key& a, const Key& b) { return CRYPTO_memcmp(a.data(), b.data(), a.size()) == 0; }

void wipe(std::string& secret) {
  if (!secret.empty()) OPENSSL_cleanse(secret.data(), secret.size());
  secret.clear();
}

}  // namespace sarac::net::auth
