#include "core/vfs.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>

#include "core/pe.h"

namespace fs = std::filesystem;

namespace sarac {
namespace {
constexpr uint32_t kKeyVa = 0x5C2EEC;  // SARAC.EXE .data, 128 bytes
constexpr size_t kDirEntry = 0x30;
constexpr char kMagic[12] = {'A', 'l', 'l', ' ', 'i', 'n', ' ', 'o', 'n', 'e', '!', '\0'};

std::optional<fs::path> findCaseInsensitive(const fs::path& dir, std::string_view name) {
  std::error_code ec;
  for (const auto& e : fs::directory_iterator(dir, ec)) {
    const std::string n = e.path().filename().string();
    if (n.size() == name.size() &&
        std::equal(n.begin(), n.end(), name.begin(), [](char a, char b) {
          return std::toupper(static_cast<unsigned char>(a)) == std::toupper(static_cast<unsigned char>(b));
        }))
      return e.path();
  }
  return std::nullopt;
}
}  // namespace

std::string Vfs::normalize(std::string_view name) {
  std::string s(name);
  for (char& c : s) {
    c = (c == '/') ? '\\' : static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  }
  while (!s.empty() && s.front() == '\\') s.erase(s.begin());
  return s;
}

std::unique_ptr<Vfs> Vfs::open(const fs::path& gameDir, std::string* error) {
  auto v = std::unique_ptr<Vfs>(new Vfs());
  v->dir_ = gameDir;
  auto exe = findCaseInsensitive(gameDir, "SARAC.EXE");
  auto pe = exe ? PeImage::load(*exe) : std::nullopt;
  if (!pe || !pe->readVa(kKeyVa, v->key_.data(), v->key_.size())) {
    if (error) *error = "SARAC.EXE not found or unreadable in " + gameDir.string();
    return nullptr;
  }
  v->exe_ = std::move(pe);
  auto data = findCaseInsensitive(gameDir, "DATA.ALL");
  if (!data) {
    if (error) *error = "DATA.ALL not found in " + gameDir.string();
    return nullptr;
  }
  if (!v->addContainer(*data, error)) return nullptr;
  for (int i = 0; i < 100; ++i) {
    char n[16];
    std::snprintf(n, sizeof n, "DA%02d.ALL", i);
    if (auto p = findCaseInsensitive(gameDir, n)) {
      if (!v->addContainer(*p, error)) return nullptr;
    }
  }
  // Loose files (relative paths inside the game dir) override archive entries.
  std::error_code ec;
  for (auto it = fs::recursive_directory_iterator(gameDir, ec); it != fs::recursive_directory_iterator(); ++it) {
    if (!it->is_regular_file()) continue;
    const std::string rel = fs::relative(it->path(), gameDir, ec).generic_string();
    v->looseFiles_[normalize(rel)] = it->path();
  }
  v->edition_ = chooseEdition(*v, std::nullopt).edition;  // the user's --lang / "Language =" overrides it later
  return v;
}

std::unique_ptr<Vfs> Vfs::empty() { return std::unique_ptr<Vfs>(new Vfs()); }

bool Vfs::addContainer(const fs::path& p, std::string* error) {
  std::ifstream f(p, std::ios::binary);
  char hdr[16];
  if (!f.read(hdr, 16) || std::memcmp(hdr, kMagic, 12) != 0) {
    if (error) *error = p.string() + ": not an 'All in one!' container";
    return false;
  }
  const uint8_t cipher = uint8_t(hdr[12]), flag = uint8_t(hdr[13]);
  const int16_t count = int16_t(uint8_t(hdr[14]) | uint8_t(hdr[15]) << 8);
  if (count <= 0) return true;
  std::vector<uint8_t> dir(size_t(count) * kDirEntry);
  f.seekg(-std::streamoff(dir.size()), std::ios::end);
  if (!f.read(reinterpret_cast<char*>(dir.data()), std::streamsize(dir.size()))) {
    if (error) *error = p.string() + ": truncated directory";
    return false;
  }
  if (flag && cipher == 4) {
    decryptType4(dir.data(), dir.size(), key_);
  } else if (flag) {
    if (error) *error = p.string() + ": unsupported cipher type " + std::to_string(cipher);
    return false;
  }
  const int idx = int(containers_.size());
  containers_.push_back(p);
  for (int i = 0; i < count; ++i) {
    const uint8_t* e = dir.data() + size_t(i) * kDirEntry;
    std::string name(reinterpret_cast<const char*>(e), strnlen(reinterpret_cast<const char*>(e), 0x28));
    auto rd = [e](int o) { return uint32_t(e[o]) | uint32_t(e[o + 1]) << 8 | uint32_t(e[o + 2]) << 16 | uint32_t(e[o + 3]) << 24; };
    entries_[normalize(name)] = Entry{name, idx, rd(0x28), rd(0x2C)};
  }
  return true;
}

bool Vfs::exists(std::string_view name) const {
  const auto n = normalize(name);
  return looseFiles_.count(n) || entries_.count(n);
}

std::optional<std::vector<uint8_t>> Vfs::read(std::string_view name) const {
  const auto n = normalize(name);
  if (auto it = looseFiles_.find(n); it != looseFiles_.end()) {
    std::ifstream f(it->second, std::ios::binary);
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(f), {});
  }
  auto it = entries_.find(n);
  if (it == entries_.end()) return std::nullopt;
  std::ifstream f(containers_[size_t(it->second.container)], std::ios::binary);
  std::vector<uint8_t> buf(it->second.size);
  f.seekg(it->second.offset);
  if (!f.read(reinterpret_cast<char*>(buf.data()), std::streamsize(buf.size()))) return std::nullopt;
  return buf;
}

std::vector<std::string> Vfs::list() const {
  std::vector<std::string> out;
  out.reserve(entries_.size());
  for (const auto& [k, e] : entries_) out.push_back(e.name);
  std::sort(out.begin(), out.end());
  return out;
}

}  // namespace sarac
