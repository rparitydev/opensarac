#include "core/game_install.h"

#include "core/edition.h"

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

namespace {

struct ConfigLine {
  std::string key, value, comment;  // comment: from the ';' on
};
// "key = value ; comment", the '=' is optional; a value in quotes may contain ';'
std::optional<ConfigLine> parseLine(std::string line) {
  if (!line.empty() && line.back() == '\r') line.pop_back();
  const size_t k = line.find_first_not_of(" \t");
  if (k == std::string::npos || line[k] == ';') return std::nullopt;
  size_t e = line.find_first_of(" \t=;", k);
  if (e == std::string::npos) e = line.size();
  ConfigLine r;
  r.key = line.substr(k, e - k);
  size_t v = line.find_first_not_of(" \t", e);
  if (v != std::string::npos && line[v] == '=') v = line.find_first_not_of(" \t", v + 1);
  if (v == std::string::npos) return r;
  if (line[v] == '"') {  // the closing quote: only a comment may follow it
    for (size_t q = line.find('"', v + 1); q != std::string::npos; q = line.find('"', q + 1)) {
      const size_t n = line.find_first_not_of(" \t", q + 1);
      if (n != std::string::npos && line[n] != ';') continue;
      r.value = line.substr(v + 1, q - v - 1);
      if (n != std::string::npos) r.comment = line.substr(n);
      return r;
    }
  }
  const size_t c = line.find(';', v);
  if (c != std::string::npos) r.comment = line.substr(c);
  r.value = line.substr(v, c == std::string::npos ? c : c - v);
  r.value.erase(r.value.find_last_not_of(" \t") + 1);
  return r;
}

}  // namespace

std::optional<std::string> valueFromConfig(const fs::path& cfgFile, const std::string& wantedKey) {
  std::ifstream f(cfgFile);
  std::string line;
  while (std::getline(f, line))
    if (auto l = parseLine(line); l && lower(l->key) == lower(wantedKey) && !l->value.empty()) return l->value;
  return std::nullopt;
}

bool setConfigValue(const fs::path& cfgFile, const std::string& key, const std::string& value, std::string* err) {
  auto fail = [&](const std::string& why) {
    if (err) *err = cfgFile.string() + ": " + why;
    return false;
  };
  std::string text = key + " = " + value;
  auto kept = [&] {
    const auto l = parseLine(text);
    return l && l->value == value;
  };
  const bool remove = value.empty();  // an empty value takes the key out of the file
  if (!remove && !kept()) text = key + " = \"" + value + "\"";
  if (!remove && (value.find_first_of("\r\n") != std::string::npos || !kept())) return fail("cannot store " + key);
  if (remove && !fs::exists(cfgFile)) return true;

  std::error_code ec;
  fs::path target = cfgFile;
  if (fs::is_symlink(cfgFile, ec)) target = fs::canonical(cfgFile, ec);
  if (ec && fs::is_symlink(cfgFile)) return fail("broken link");
  std::string all;
  const bool exists = fs::exists(target, ec);
  if (exists) {
    std::ifstream f(target, std::ios::binary);
    if (!f) return fail("cannot read");
    all.assign(std::istreambuf_iterator<char>(f), {});
    if (f.bad()) return fail("cannot read");
  }
  const std::string nl = all.find("\r\n") != std::string::npos ? "\r\n" : "\n";
  std::string out;
  bool done = false;
  for (size_t p = 0; p < all.size();) {
    const size_t e = all.find('\n', p);
    const size_t next = e == std::string::npos ? all.size() : e + 1;
    const std::string line = all.substr(p, (e == std::string::npos ? all.size() : e) - p);
    const auto l = done && !remove ? std::nullopt : parseLine(line);
    if (l && lower(l->key) == lower(key)) {
      if (!remove) out += text + (l->comment.empty() ? "" : "  " + l->comment) + nl;
      done = true;
    } else {
      out.append(all, p, next - p);
    }
    p = next;
  }
  if (!done && !remove) {
    if (!out.empty() && out.back() != '\n') out += nl;
    out += text + nl;
  }
  if (out == all) return true;
  if (!target.parent_path().empty()) fs::create_directories(target.parent_path(), ec);
  fs::path tmp = target;  // written beside it and renamed: a full disk cannot destroy the file
  tmp += ".new";
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    f << out;
    f.flush();
    if (!f) {
      f.close();
      fs::remove(tmp, ec);
      return fail("cannot write");
    }
  }
  if (exists) fs::permissions(tmp, fs::status(target, ec).permissions(), ec);
  fs::rename(tmp, target, ec);
  if (ec) {
    std::error_code ignored;
    fs::remove(tmp, ignored);
    return fail("cannot write");
  }
  return true;
}

Online chooseOnline(const std::string& cliServer, const std::string& cliName, bool offline, const fs::path& cfgFile,
                    std::string* err) {
  Online o;
  if (offline) return o;
  o.server = cliServer;
  o.name = cliName;
  if (!cliServer.empty()) setConfigValue(cfgFile, "Server", cliServer, err);
  if (!cliName.empty()) setConfigValue(cfgFile, "Name", cliName, err);
  if (o.server.empty()) {
    o.server = valueFromConfig(cfgFile, "Server").value_or("");
    o.serverFromConfig = !o.server.empty();
  }
  if (o.name.empty()) o.name = valueFromConfig(cfgFile, "Name").value_or("");
  return o;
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

std::optional<fs::path> findGameIn(const fs::path& picked, int maxDepth, int maxDirs) {
  std::error_code ec;
  if (picked.empty() || !fs::is_directory(picked, ec)) return std::nullopt;
  std::vector<std::pair<fs::path, int>> queue{{picked, 0}};
  for (size_t i = 0; i < queue.size() && int(i) < maxDirs; ++i) {
    const auto [dir, depth] = queue[i];
    if (holdsGame(dir)) return dir;
    if (depth >= maxDepth) continue;
    std::vector<fs::path> subs;
    for (fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end;
         it.increment(ec)) {
      const std::string n = it->path().filename().string();
      std::error_code ec2;
      if (!n.empty() && n[0] != '.' && it->is_directory(ec2) && !it->is_symlink(ec2)) subs.push_back(it->path());
    }
    std::sort(subs.begin(), subs.end());  // the same answer on every system
    for (auto& s : subs) queue.emplace_back(std::move(s), depth + 1);
  }
  return std::nullopt;
}

std::optional<fs::path> adoptGameDir(const fs::path& picked, const fs::path& cfgFile, std::string* err) {
  auto found = findGameIn(picked);
  if (!found) {
    if (err) *err = "no SARAC.EXE with DATA.ALL in " + picked.string() + " or its subfolders";
    return std::nullopt;
  }
  std::error_code ec;
  const fs::path abs = fs::absolute(*found, ec);
  if (!ec) found = abs.lexically_normal();
  if (!setConfigValue(cfgFile, "GameDir", found->string(), err)) return std::nullopt;
  return found;
}

std::string setupLanguage(const std::string& configured, const std::vector<std::string>& preferred) {
  if (const auto e = parseEdition(configured)) return *e == Edition::German ? "de" : "en";  // ja: English texts
  for (const std::string& p : preferred) {
    const std::string l = lower(p.substr(0, 2));
    if (l == "de" || l == "en") return l;
  }
  return "en";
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
