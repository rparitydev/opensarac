#include "game/itemhelp.h"

namespace sarac {
namespace {
bool isEndPar(const std::string& l) {  // FUN_00464d80: ".EndPar" (any case) at the line start
  static const char* k = ".endpar";
  if (l.size() < 7) return false;
  for (int i = 0; i < 7; ++i)
    if ((l[size_t(i)] | 0x20) != k[i]) return false;
  return true;
}
bool space(char c) { return c == ' ' || c == '\t'; }

// FUN_004652d0: count the words; while the line is narrower than the limit, one more space after word k (k = 1, 2,
// .. words - 1, then again from 1)
std::string justify(const std::string& line, const std::function<int(const std::string&)>& width, int limit) {
  int words = 0;
  for (size_t i = 0; i < line.size();) {
    while (i < line.size() && space(line[i])) ++i;
    if (i >= line.size()) break;
    ++words;
    while (i < line.size() && !space(line[i])) ++i;
  }
  if (words < 2) return line;
  std::string s = line;
  int k = 1;
  while (width(s) < limit) {
    // copy k words (with the whitespace before each), then one extra space, then the rest
    size_t i = 0;
    for (int n = 0; n < k; ++n) {
      while (i < s.size() && space(s[i])) ++i;
      while (i < s.size() && !space(s[i])) ++i;
    }
    s.insert(i, " ");
    if (++k == words) k = 1;
  }
  return s;
}

// FUN_00464e10: as many characters of src as fit; returns the rest
std::string cut(std::string& out, const std::string& src, const std::function<int(const std::string&)>& width,
                int limit) {
  out.clear();
  size_t i = 0;
  while (i < src.size()) {
    out.push_back(src[i]);
    if (width(out) > limit) {
      out.pop_back();
      break;
    }
    ++i;
  }
  if (out.empty() && i < src.size()) {  // a single character wider than the box: take it anyway (no endless loop)
    out.push_back(src[i]);
    ++i;
  }
  return src.substr(i);
}
}  // namespace

std::vector<std::string> wrapItemHelp(const std::vector<std::string>& raw,
                                      const std::function<int(const std::string&)>& width, int limit) {
  const std::string indent = "   ";  // DAT_005b6770
  std::vector<std::string> out;
  std::string line = indent;
  bool first = true, parStart = true;  // local_3fc / local_3f8
  for (const std::string& l : raw) {
    if (isEndPar(l)) {
      if (!parStart) {
        out.push_back(line);
        line = indent;
        parStart = first = true;
      }
      continue;
    }
    size_t i = 0;
    while (true) {
      while (i < l.size() && space(l[i])) ++i;
      if (i >= l.size()) break;
      size_t j = i;
      while (j < l.size() && !space(l[j])) ++j;
      const std::string word = l.substr(i, j - i);
      i = j;
      std::string cand = line;
      if (!first) cand += ' ';
      cand += word;
      if (width(cand) > limit) {
        std::string rest = first ? cand : word;
        if (!first) out.push_back(justify(line, width, limit));
        std::string piece;
        while (true) {  // the word (with the indent when it starts the line) in pieces of the box width
          rest = cut(piece, rest, width, limit);
          if (rest.empty()) { line = piece; break; }
          out.push_back(piece);
        }
        first = false;
      } else {
        line = cand;
        first = false;
      }
      parStart = false;
    }
  }
  if (!parStart) out.push_back(line);
  return out;
}

}  // namespace sarac
