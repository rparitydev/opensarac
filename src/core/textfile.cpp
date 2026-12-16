#include "core/textfile.h"

#include "core/crypto.h"
#include "core/vfs.h"

namespace sarac {

std::string dollarName(std::string_view name) {
  std::string s(name);
  auto dot = s.rfind('.');
  if (dot == std::string::npos) {
    s += ".$";
    return s;
  }
  while (s.size() < dot + 4) s += '_';  // extension padded to 3 chars like the original
  s.resize(dot + 4);
  s.back() = '$';
  return s;
}

std::optional<std::vector<std::string>> loadTextLines(const Vfs& vfs, std::string_view name) {
  std::vector<std::string> lines;
  if (auto plain = vfs.read(name)) {  // plain text (modding/debugging)
    std::string cur;
    for (uint8_t c : *plain) {
      if (c == '\n') {
        if (!cur.empty() && cur.back() == '\r') cur.pop_back();
        lines.push_back(std::move(cur));
        cur.clear();
      } else {
        cur += char(c);
      }
    }
    if (!cur.empty()) lines.push_back(std::move(cur));
    return lines;
  }
  auto enc = vfs.read(dollarName(name));
  if (!enc) return std::nullopt;
  decryptBFile(enc->data(), enc->size(), vfs.key());
  for (size_t p = 0; p < enc->size();) {
    const size_t n = (*enc)[p];
    const size_t end = std::min(enc->size(), p + 1 + n);
    std::string line(enc->begin() + long(p + 1), enc->begin() + long(end));
    while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
    lines.push_back(std::move(line));
    p = end;
  }
  return lines;
}

}  // namespace sarac
