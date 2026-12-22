#include "core/own_texts.h"

#include <cstdint>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace sarac {
namespace {

std::string trim(std::string_view s) {
  const size_t a = s.find_first_not_of(" \t\r");
  if (a == std::string_view::npos) return {};
  const size_t b = s.find_last_not_of(" \t\r");
  return std::string(s.substr(a, b - a + 1));
}

// UTF-8 -> the fonts' single-byte code page: code points up to U+00FF as one byte, others as '?'
std::string toCodePage(std::string_view u) {
  std::string out;
  for (size_t i = 0; i < u.size();) {
    const unsigned char c = static_cast<unsigned char>(u[i]);
    if (c < 0x80) {
      out += char(c);
      ++i;
      continue;
    }
    int len = (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 1;
    uint32_t cp = len == 2 ? (c & 0x1F) : len == 3 ? (c & 0x0F) : (c & 0x07);
    bool ok = len > 1 && i + size_t(len) <= u.size();
    for (int k = 1; ok && k < len; ++k) {
      const unsigned char n = static_cast<unsigned char>(u[i + size_t(k)]);
      ok = (n & 0xC0) == 0x80;
      cp = (cp << 6) | (n & 0x3F);
    }
    out += ok && cp <= 0xFF ? char(cp) : '?';
    i += ok ? size_t(len) : 1;
  }
  return out;
}

}  // namespace

int OwnTexts::addContent(std::string_view content) {
  int n = 0;
  std::istringstream is{std::string(content)};
  std::string line;
  while (std::getline(is, line)) {
    const std::string t = trim(line);
    if (t.empty() || t[0] == '#') continue;
    const size_t eq = t.find('=');
    if (eq == std::string::npos) continue;
    const std::string key = trim(std::string_view(t).substr(0, eq));
    std::string val = std::string(std::string_view(t).substr(eq + 1));
    if (!val.empty() && val[0] == ' ') val.erase(0, 1);  // "key = text": one space after '=' belongs to the syntax
    if (val.size() >= 2 && val.front() == '"' && val.back() == '"') val = val.substr(1, val.size() - 2);
    if (key.empty()) continue;
    texts_[key] = toCodePage(val);
    ++n;
  }
  return n;
}

bool OwnTexts::load(const fs::path& dir, std::string_view language, std::string* error) {
  auto read = [&](const fs::path& p, std::string& out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
  };
  language_ = std::string(language);
  std::string c;
  const bool en = read(dir / "en.cfg", c);
  if (en) addContent(c);
  if (language == "en") {
    if (!en && error) *error = "cannot read " + (dir / "en.cfg").string();
    return en;
  }
  if (!read(dir / (std::string(language) + ".cfg"), c)) {
    if (error) *error = "cannot read " + (dir / (std::string(language) + ".cfg")).string();
    return false;
  }
  addContent(c);
  return true;
}

std::string OwnTexts::get(std::string_view key, std::initializer_list<std::string> args) const {
  return get(key, std::vector<std::string>(args));
}

std::string OwnTexts::get(std::string_view key, const std::vector<std::string>& args) const {
  const auto it = texts_.find(std::string(key));
  if (it == texts_.end()) return "[" + std::string(key) + "]";
  const std::string& t = it->second;
  std::string out;
  for (size_t i = 0; i < t.size(); ++i) {
    if (t[i] == '{' && i + 2 < t.size() && t[i + 1] >= '1' && t[i + 1] <= '9' && t[i + 2] == '}') {
      const size_t a = size_t(t[i + 1] - '1');
      if (a < args.size()) out += args[a];
      i += 2;
    } else {
      out += t[i];
    }
  }
  return out;
}

fs::path ownTextDir(const char* argv0) {
  std::error_code ec;
#ifdef SARAC_DEFAULT_LANG_DIR
  if (fs::exists(fs::path(SARAC_DEFAULT_LANG_DIR) / "en.cfg", ec)) return fs::path(SARAC_DEFAULT_LANG_DIR);
#endif
  const fs::path exe = argv0 && *argv0 ? fs::absolute(fs::path(argv0), ec).parent_path() : fs::current_path(ec);
  for (const fs::path& p : {exe / "../share/opensarac/config/lang", exe / "config/lang", exe / "../config/lang",
                            exe / "../Resources/config/lang", fs::path("config/lang")})
    if (fs::exists(p / "en.cfg", ec)) return fs::weakly_canonical(p, ec);
  return exe / "../share/opensarac/config/lang";
}

}  // namespace sarac
