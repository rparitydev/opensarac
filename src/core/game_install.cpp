#include "core/game_install.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace sarac::install {
namespace {

std::string lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
  return s;
}

std::optional<fs::path> findFile(const fs::path& dir, const std::string& rel) {  // case-insensitive, '/' separated
  fs::path cur = dir;
  std::stringstream parts(rel);
  std::string part;
  while (std::getline(parts, part, '/')) {
    std::error_code ec;
    std::optional<fs::path> hit;
    for (const auto& e : fs::directory_iterator(cur, ec))
      if (lower(e.path().filename().string()) == lower(part)) {
        hit = e.path();
        break;
      }
    if (!hit) return std::nullopt;
    cur = *hit;
  }
  return cur;
}

bool holdsGame(const fs::path& dir) { return findFile(dir, "SARAC.EXE") && findFile(dir, "DATA.ALL"); }

std::string env(const char* name) {
  const char* v = std::getenv(name);
  return v ? std::string(v) : std::string();
}

}  // namespace

fs::path userConfigDir() {
#if defined(_WIN32)
  if (const std::string a = env("APPDATA"); !a.empty()) return fs::path(a) / "OpenSARAC";
  return fs::path("OpenSARAC");
#elif defined(__APPLE__)
  if (const std::string h = env("HOME"); !h.empty()) return fs::path(h) / "Library/Application Support/OpenSARAC";
  return fs::path("OpenSARAC");
#else
  if (const std::string x = env("XDG_CONFIG_HOME"); !x.empty()) return fs::path(x) / "opensarac";
  if (const std::string h = env("HOME"); !h.empty()) return fs::path(h) / ".config/opensarac";
  return fs::path("opensarac");
#endif
}

fs::path userConfigFile() { return userConfigDir() / "opensarac.cfg"; }

std::optional<std::string> valueFromConfig(const fs::path& cfgFile, const std::string& wantedKey) {
  std::ifstream f(cfgFile);
  std::string line;
  while (std::getline(f, line)) {
    if (const size_t c = line.find(';'); c != std::string::npos) line.erase(c);
    std::istringstream is(line);
    std::string key;
    if (!(is >> key) || lower(key) != lower(wantedKey)) continue;
    std::string rest;
    std::getline(is, rest);
    if (const size_t e = rest.find_first_not_of(" \t"); e != std::string::npos && rest[e] == '=') rest.erase(0, e + 1);
    const size_t a = rest.find_first_not_of(" \t"), b = rest.find_last_not_of(" \t\r");
    if (a == std::string::npos) continue;
    std::string v = rest.substr(a, b - a + 1);
    if (v.size() >= 2 && v.front() == '"' && v.back() == '"') v = v.substr(1, v.size() - 2);
    return v;
  }
  return std::nullopt;
}

std::optional<fs::path> gameDirFromConfig(const fs::path& cfgFile) {
  if (auto v = valueFromConfig(cfgFile, "GameDir")) return fs::path(*v);
  return std::nullopt;
}

Located locate(const std::string& cliDir, const char* argv0) {
  if (!cliDir.empty()) return {fs::path(cliDir), "command line"};
  if (const std::string e = env("OPENSARAC_DATA"); !e.empty()) return {fs::path(e), "OPENSARAC_DATA"};
  if (auto d = gameDirFromConfig(userConfigFile())) return {*d, userConfigFile().string()};
  std::vector<fs::path> tries{fs::path("assets/GameFiles/Sarac")};
  if (argv0 && *argv0) tries.push_back(fs::path(argv0).parent_path() / "../assets/GameFiles/Sarac");
  tries.push_back(fs::path("."));
  for (const fs::path& p : tries)
    if (holdsGame(p)) return {p, "default"};
  return {};
}

uint32_t crc32(const void* data, size_t n, uint32_t crc) {
  static const std::array<uint32_t, 256> table = [] {
    std::array<uint32_t, 256> t{};
    for (uint32_t i = 0; i < 256; ++i) {
      uint32_t c = i;
      for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
      t[i] = c;
    }
    return t;
  }();
  const auto* p = static_cast<const uint8_t*>(data);
  crc = ~crc;
  for (size_t i = 0; i < n; ++i) crc = table[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
  return ~crc;
}

const std::vector<Release>& knownReleases() {
  // the releases OpenSARAC was developed and tested with (the full self test passes with them)
  static const std::vector<Release> k{
      {0x137d26caU, 2113536U, "German release (build 5.7.2000, version 78)"},
  };
  return k;
}

Check check(const fs::path& dir) {
  Check c;
  std::error_code ec;
  if (dir.empty() || !fs::is_directory(dir, ec)) {
    c.missing = {"the game directory itself"};
    return c;
  }
  for (const char* req : {"SARAC.EXE", "DATA.ALL"})
    if (!findFile(dir, req)) c.missing.push_back(req);
  for (const char* opt : {"DA01.ALL", "DA02.ALL", "DA91.ALL", "SOUND/MENU.MID", "SOUND/SUBMARIN.MID"})
    if (!findFile(dir, opt)) c.notes.push_back(std::string(opt) + " not found (part of a complete installation)");
  c.ok = c.missing.empty();
  if (auto exe = findFile(dir, "SARAC.EXE")) {
    std::ifstream f(*exe, std::ios::binary);
    std::vector<char> buf(1 << 16);
    uint32_t crc = 0, size = 0;
    while (f.read(buf.data(), std::streamsize(buf.size())) || f.gcount() > 0) {
      crc = crc32(buf.data(), size_t(f.gcount()), crc);
      size += uint32_t(f.gcount());
    }
    for (const Release& r : knownReleases())
      if (r.exeCrc == crc && r.exeSize == size) c.version = r.name;
    if (c.version.empty()) {
      char hex[16];
      std::snprintf(hex, sizeof hex, "%08x", crc);
      c.notes.push_back("SARAC.EXE (CRC-32 " + std::string(hex) + ", " + std::to_string(size) +
                        " bytes) is not a release OpenSARAC was tested with - it may still work");
    }
  }
  return c;
}

std::string howTo(const Located& where, const Check& c) {
  std::string s;
  if (where.dir.empty()) {
    s = "The game data of The SARAC Project was not found.\n";
  } else {
    s = "The game directory " + where.dir.string() + " (from " + where.source + ") is not usable:";
    for (const std::string& m : c.missing) s += " missing " + m + ";";
    s += "\n";
  }
  s += "OpenSARAC needs the files of an installed copy of the original game (SARAC.EXE, DATA.ALL, DA*.ALL, SOUND).\n"
       "Point it at that directory in one of these ways:\n"
       "  - the command line: --data <game directory>\n"
       "  - the environment variable OPENSARAC_DATA=<game directory>\n"
       "  - the line \"GameDir = <game directory>\" in " +
       userConfigFile().string() + "\n";
  return s;
}

}  // namespace sarac::install
