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
PublicKey publicOf(EVP_PKEY* k) {
  PublicKey p{};
  size_t n = p.size();
  if (!k || EVP_PKEY_get_raw_public_key(k, p.data(), &n) != 1 || n != p.size()) throw std::runtime_error("no public key");
  return p;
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
  DeviceKey k;
  auto digit = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; };
  bool ok = header == kHeader && hex.size() == 64;
  for (size_t i = 0; ok && i < 32; ++i) {
    const int hi = digit(hex[2 * i]), lo = digit(hex[2 * i + 1]);
    ok = hi >= 0 && lo >= 0;
    k.seed[i] = static_cast<uint8_t>(hi << 4 | lo);
  }
  OPENSSL_cleanse(hex.data(), hex.size());
  Pkey p = ok ? privateKey(EVP_PKEY_ED25519, k.seed.data()) : Pkey(nullptr, EVP_PKEY_free);
  if (!p) {
    OPENSSL_cleanse(k.seed.data(), k.seed.size());
    if (err) *err = file.string() + " is not a device key of OpenSARAC";
    return std::nullopt;
  }
  k.pub = publicOf(p.get());
  return k;
}

std::optional<DeviceKey> createDeviceKey(const fs::path& file, std::string* err) {
  DeviceKey k;
  if (RAND_bytes(k.seed.data(), static_cast<int>(k.seed.size())) != 1) throw std::runtime_error("no random numbers");
  k.pub = publicOf(privateKey(EVP_PKEY_ED25519, k.seed.data()).get());
  std::error_code ec;
  if (file.has_parent_path()) fs::create_directories(file.parent_path(), ec);
  const fs::path tmp = file.string() + ".new";
  {
    std::ofstream(tmp, std::ios::trunc).close();  // empty, restricted before the secret is written
    fs::permissions(tmp, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace, ec);
    std::ofstream out(tmp, std::ios::trunc);
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string hex;
    for (uint8_t b : k.seed) {
      hex += kDigits[b >> 4];
      hex += kDigits[b & 15];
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
  return k;
}

std::optional<DeviceKey> deviceKey(const fs::path& file, std::string* err) {
  std::error_code ec;
  if (fs::exists(file, ec)) return loadDeviceKey(file, err);
  return createDeviceKey(file, err);
}

void wipe(DeviceKey& k) { OPENSSL_cleanse(k.seed.data(), k.seed.size()); }

Signature signWith(const DeviceKey& k, const std::vector<uint8_t>& m) {
  Pkey p = privateKey(EVP_PKEY_ED25519, k.seed.data());
  Mdctx ctx(EVP_MD_CTX_new(), EVP_MD_CTX_free);
  Signature s{};
  size_t n = s.size();
  if (!p || !ctx || EVP_DigestSignInit(ctx.get(), nullptr, nullptr, nullptr, p.get()) != 1 ||
      EVP_DigestSign(ctx.get(), s.data(), &n, m.data(), m.size()) != 1 || n != s.size())
    throw std::runtime_error("signing failed");
  return s;
}

bool verifySignature(const PublicKey& pub, const std::vector<uint8_t>& m, const Signature& sig) {
  Pkey p = publicKey(EVP_PKEY_ED25519, pub.data());
  Mdctx ctx(EVP_MD_CTX_new(), EVP_MD_CTX_free);
  return p && ctx && EVP_DigestVerifyInit(ctx.get(), nullptr, nullptr, nullptr, p.get()) == 1 &&
         EVP_DigestVerify(ctx.get(), sig.data(), sig.size(), m.data(), m.size()) == 1;
}

bool validPublicKey(const PublicKey& pub) {
  const PublicKey zero{};
  return CRYPTO_memcmp(pub.data(), zero.data(), pub.size()) != 0 && publicKey(EVP_PKEY_ED25519, pub.data()) != nullptr;
}

Ephemeral ephemeral() {
  Ephemeral e;
  if (RAND_bytes(e.priv.data(), static_cast<int>(e.priv.size())) != 1) throw std::runtime_error("no random numbers");
  e.pub = publicOf(privateKey(EVP_PKEY_X25519, e.priv.data()).get());
  return e;
}

std::optional<Key> agree(const Key& priv, const PublicKey& peer) {
  Pkey mine = privateKey(EVP_PKEY_X25519, priv.data()), other = publicKey(EVP_PKEY_X25519, peer.data());
  if (!mine || !other) return std::nullopt;
  Pctx ctx(EVP_PKEY_CTX_new(mine.get(), nullptr), EVP_PKEY_CTX_free);
  Key out{};
  size_t n = out.size();
  if (!ctx || EVP_PKEY_derive_init(ctx.get()) != 1 || EVP_PKEY_derive_set_peer(ctx.get(), other.get()) != 1 ||
      EVP_PKEY_derive(ctx.get(), out.data(), &n) != 1 || n != out.size())
    return std::nullopt;
  const Key zero{};
  if (CRYPTO_memcmp(out.data(), zero.data(), out.size()) == 0) return std::nullopt;  // a small-order peer value
  return out;
}

std::vector<uint8_t> keyTranscript(const Exchange& x, const PublicKey& serverEph, const PublicKey& clientEph,
                                   const PublicKey& device) {
  static constexpr std::string_view kLabel = "OpenSARAC key login 1";
  std::vector<uint8_t> t(kLabel.begin(), kLabel.end());
  t.push_back(static_cast<uint8_t>(x.name.size()));
  t.insert(t.end(), x.name.begin(), x.name.end());
  for (const auto* a : {&x.clientNonce, &x.serverNonce}) t.insert(t.end(), a->begin(), a->end());
  for (const auto* a : {&serverEph, &clientEph, &device}) t.insert(t.end(), a->begin(), a->end());
  return t;
}

Key keySecret(const Key& shared, const std::vector<uint8_t>& t) {
  Key out{};
  unsigned int len = 0;
  if (!HMAC(EVP_sha256(), shared.data(), static_cast<int>(shared.size()), t.data(), t.size(), out.data(), &len) ||
      len != out.size())
    throw std::runtime_error("HMAC failed");
  return out;
}

}  // namespace sarac::net::auth
