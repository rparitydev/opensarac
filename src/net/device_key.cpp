#include "net/device_key.h"

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>

#include <fstream>
#include <memory>
#include <stdexcept>

namespace sarac::net::auth {
namespace fs = std::filesystem;
namespace {

constexpr const char* kHeader = "OpenSARAC device key 1";

using Pkey = std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>;
using Mdctx = std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)>;
using Pctx = std::unique_ptr<EVP_PKEY_CTX, decltype(&EVP_PKEY_CTX_free)>;

Pkey privateKey(int type, const uint8_t* raw) {
  return Pkey(EVP_PKEY_new_raw_private_key(type, nullptr, raw, 32), EVP_PKEY_free);
}
Pkey publicKey(int type, const uint8_t* raw) {
  return Pkey(EVP_PKEY_new_raw_public_key(type, nullptr, raw, 32), EVP_PKEY_free);
}
PublicKey publicOf(EVP_PKEY* key) {
  PublicKey pub{};
  size_t size = pub.size();
  if (!key || EVP_PKEY_get_raw_public_key(key, pub.data(), &size) != 1 || size != pub.size())
    throw std::runtime_error("no public key");
  return pub;
}

}  // namespace

std::optional<DeviceKey> loadDeviceKey(const fs::path& file, std::string* err) {
  std::ifstream in(file);
  std::string header, hex;
  if (!in || !std::getline(in, header) || !std::getline(in, hex)) {
    if (err) *err = "cannot read " + file.string();
    return std::nullopt;
  }
  if (!header.empty() && header.back() == '\r') header.pop_back();
  if (!hex.empty() && hex.back() == '\r') hex.pop_back();
  DeviceKey key;
  auto digit = [](char ch) { return ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : -1; };
  bool ok = header == kHeader && hex.size() == 64;
  for (size_t i = 0; ok && i < 32; ++i) {
    const int hi = digit(hex[2 * i]), lo = digit(hex[2 * i + 1]);
    ok = hi >= 0 && lo >= 0;
    key.seed[i] = static_cast<uint8_t>(hi << 4 | lo);
  }
  OPENSSL_cleanse(hex.data(), hex.size());
  Pkey pkey = ok ? privateKey(EVP_PKEY_ED25519, key.seed.data()) : Pkey(nullptr, EVP_PKEY_free);
  if (!pkey) {
    OPENSSL_cleanse(key.seed.data(), key.seed.size());
    if (err) *err = file.string() + " is not a device key of OpenSARAC";
    return std::nullopt;
  }
  key.pub = publicOf(pkey.get());
  return key;
}

std::optional<DeviceKey> createDeviceKey(const fs::path& file, std::string* err) {
  DeviceKey key;
  if (RAND_bytes(key.seed.data(), static_cast<int>(key.seed.size())) != 1)
    throw std::runtime_error("no random numbers");
  key.pub = publicOf(privateKey(EVP_PKEY_ED25519, key.seed.data()).get());
  std::error_code ec;
  if (file.has_parent_path()) fs::create_directories(file.parent_path(), ec);
  const fs::path tmp = file.string() + ".new";
  {
    std::ofstream(tmp, std::ios::trunc).close();  // empty, restricted before the secret is written
    fs::permissions(tmp, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace, ec);
    std::ofstream out(tmp, std::ios::trunc);
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string hex;
    for (uint8_t byte : key.seed) {
      hex += kDigits[byte >> 4];
      hex += kDigits[byte & 15];
    }
    out << kHeader << "\n" << hex << "\n";
    OPENSSL_cleanse(hex.data(), hex.size());
    if (!out.flush()) {
      if (err) *err = "cannot write " + tmp.string();
      fs::remove(tmp, ec);
      return std::nullopt;
    }
  }
  fs::rename(tmp, file, ec);
  if (ec) {
    if (err) *err = "cannot write " + file.string() + ": " + ec.message();
    fs::remove(tmp, ec);
    return std::nullopt;
  }
  return key;
}

std::optional<DeviceKey> deviceKey(const fs::path& file, std::string* err) {
  std::error_code ec;
  if (fs::exists(file, ec)) return loadDeviceKey(file, err);
  return createDeviceKey(file, err);
}

void wipe(DeviceKey& key) { OPENSSL_cleanse(key.seed.data(), key.seed.size()); }

Signature signWith(const DeviceKey& key, const std::vector<uint8_t>& message) {
  Pkey pkey = privateKey(EVP_PKEY_ED25519, key.seed.data());
  Mdctx ctx(EVP_MD_CTX_new(), EVP_MD_CTX_free);
  Signature signature{};
  size_t size = signature.size();
  if (!pkey || !ctx || EVP_DigestSignInit(ctx.get(), nullptr, nullptr, nullptr, pkey.get()) != 1 ||
      EVP_DigestSign(ctx.get(), signature.data(), &size, message.data(), message.size()) != 1 ||
      size != signature.size())
    throw std::runtime_error("signing failed");
  return signature;
}

bool verifySignature(const PublicKey& pub, const std::vector<uint8_t>& message, const Signature& sig) {
  Pkey pkey = publicKey(EVP_PKEY_ED25519, pub.data());
  Mdctx ctx(EVP_MD_CTX_new(), EVP_MD_CTX_free);
  return pkey && ctx && EVP_DigestVerifyInit(ctx.get(), nullptr, nullptr, nullptr, pkey.get()) == 1 &&
         EVP_DigestVerify(ctx.get(), sig.data(), sig.size(), message.data(), message.size()) == 1;
}

bool validPublicKey(const PublicKey& pub) {
  const PublicKey zero{};
  return CRYPTO_memcmp(pub.data(), zero.data(), pub.size()) != 0 && publicKey(EVP_PKEY_ED25519, pub.data()) != nullptr;
}

Ephemeral ephemeral() {
  Ephemeral ephemeral;
  if (RAND_bytes(ephemeral.priv.data(), static_cast<int>(ephemeral.priv.size())) != 1)
    throw std::runtime_error("no random numbers");
  ephemeral.pub = publicOf(privateKey(EVP_PKEY_X25519, ephemeral.priv.data()).get());
  return ephemeral;
}

std::optional<Key> agree(const Key& priv, const PublicKey& peer) {
  Pkey mine = privateKey(EVP_PKEY_X25519, priv.data()), other = publicKey(EVP_PKEY_X25519, peer.data());
  if (!mine || !other) return std::nullopt;
  Pctx ctx(EVP_PKEY_CTX_new(mine.get(), nullptr), EVP_PKEY_CTX_free);
  Key out{};
  size_t size = out.size();
  if (!ctx || EVP_PKEY_derive_init(ctx.get()) != 1 || EVP_PKEY_derive_set_peer(ctx.get(), other.get()) != 1 ||
      EVP_PKEY_derive(ctx.get(), out.data(), &size) != 1 || size != out.size())
    return std::nullopt;
  const Key zero{};
  if (CRYPTO_memcmp(out.data(), zero.data(), out.size()) == 0) return std::nullopt;  // a small-order peer value
  return out;
}

std::vector<uint8_t> keyTranscript(const Exchange& x, const PublicKey& serverEph, const PublicKey& clientEph,
                                   const PublicKey& device) {
  static constexpr std::string_view kLabel = "OpenSARAC key login 1";
  std::vector<uint8_t> transcriptBytes(kLabel.begin(), kLabel.end());
  transcriptBytes.push_back(static_cast<uint8_t>(x.name.size()));
  transcriptBytes.insert(transcriptBytes.end(), x.name.begin(), x.name.end());
  for (const auto* nonce : {&x.clientNonce, &x.serverNonce})
    transcriptBytes.insert(transcriptBytes.end(), nonce->begin(), nonce->end());
  for (const auto* part : {&serverEph, &clientEph, &device})
    transcriptBytes.insert(transcriptBytes.end(), part->begin(), part->end());
  return transcriptBytes;
}

Key keySecret(const Key& shared, const std::vector<uint8_t>& transcriptBytes) {
  Key out{};
  unsigned int len = 0;
  if (!HMAC(EVP_sha256(), shared.data(), static_cast<int>(shared.size()), transcriptBytes.data(),
            transcriptBytes.size(), out.data(), &len) ||
      len != out.size())
    throw std::runtime_error("HMAC failed");
  return out;
}

}  // namespace sarac::net::auth
