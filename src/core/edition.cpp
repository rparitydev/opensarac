#include "core/edition.h"

#include <algorithm>
#include <cctype>

#include "core/textfile.h"
#include "core/vfs.h"

namespace sarac {

const char* editionName(Edition e) {
  switch (e) {
    case Edition::Japanese: return "Japanese";
    case Edition::German: return "German";
    default: return "English";
  }
}

const char* editionTextLanguage(Edition e) { return e == Edition::German ? "de" : "en"; }

std::optional<Edition> parseEdition(std::string_view s) {
  std::string l(s);
  for (char& c : l) c = char(std::tolower(static_cast<unsigned char>(c)));
  if (l == "en" || l == "english" || l == "e" || l == "t") return Edition::English;
  if (l == "de" || l == "german" || l == "deutsch" || l == "g") return Edition::German;
  if (l == "ja" || l == "japanese" || l == "jp" || l == "j") return Edition::Japanese;
  return std::nullopt;
}

namespace {
char letterFor(Edition e, bool lower) {
  const char c = e == Edition::German ? 'G' : 'J';
  return lower ? char(std::tolower(c)) : c;
}
}  // namespace

std::string editionFileName(std::string_view englishName, Edition e) {
  std::string s(englishName);
  if (e == Edition::English) return s;
  const size_t dot = s.rfind('.');
  const size_t sep = s.find_last_of("\\/");
  if (dot == std::string::npos || dot + 1 >= s.size() || (sep != std::string::npos && sep > dot)) return s;
  s[dot + 1] = letterFor(e, std::islower(static_cast<unsigned char>(s[dot + 1])) != 0);
  return s;
}

std::string editionSuffixName(std::string_view englishName, Edition e) {
  std::string s(englishName);
  if (e == Edition::English) return s;
  const size_t dot = s.rfind('.');
  const size_t at = dot == std::string::npos ? s.size() : dot;
  const bool lower = at > 0 && std::islower(static_cast<unsigned char>(s[at - 1]));
  s.insert(at, 1, letterFor(e, lower));
  return s;
}

namespace {
// the language files of an edition (English names): texts, devices, ship classes, ranks, HUD, F11 help, small fish
constexpr const char* kLangFiles[] = {"TEXT\\TEXTS.TXT",  "TRN\\DEVICES.TXT",   "TRN\\PLAYER.TXT", "CITY\\RANKS.TXT",
                                      "CABIN\\ONSCREEN.TXT", "TRN\\KLPHELP.TXT", "TRN\\SM_FISH.TXT"};

bool nonEmpty(const Vfs& vfs, const std::string& name) {
  for (const std::string& n : {name, dollarName(name)})
    if (vfs.exists(n))
      if (auto d = vfs.read(n); d && !d->empty()) return true;
  return false;
}
}  // namespace

std::vector<Edition> editionsPresent(const Vfs& vfs) {
  // an edition counts when most of its language files are there and not empty (a German installation, for example,
  // holds an empty loose TEXT\Texts.txt)
  std::vector<Edition> out;
  for (Edition e : {Edition::English, Edition::Japanese, Edition::German}) {
    int n = 0;
    for (const char* f : kLangFiles) n += nonEmpty(vfs, editionFileName(f, e)) ? 1 : 0;
    if (n >= 4) out.push_back(e);
  }
  return out;
}

std::string EditionChoice::describe() const {
  std::string s = std::string(editionName(edition)) + " edition";
  const std::string file = editionFileName("TEXT\\TEXTS.TXT", edition);
  if (missing) s += " (its texts " + file + " are missing)";
  else if (overridden) s += " (chosen by the user)";
  else s += " (detected: " + file + ")";
  if (present.size() > 1) {
    s += "; the game data also contain";
    bool first = true;
    for (Edition e : present)
      if (e != edition) {
        s += std::string(first ? " " : ", ") + editionName(e);
        first = false;
      }
    s += " - choose with --lang en|de|ja";
  }
  return s;
}

EditionChoice chooseEdition(const Vfs& vfs, std::optional<Edition> wanted) {
  EditionChoice c;
  c.present = editionsPresent(vfs);
  if (wanted) {
    c.edition = *wanted;
    c.overridden = true;
  } else if (c.present.size() == 1) {
    c.edition = c.present.front();
  } else {
    c.edition = Edition::English;  // several (or none): the original's default without a language switch
  }
  c.missing = std::find(c.present.begin(), c.present.end(), c.edition) == c.present.end();
  return c;
}

}  // namespace sarac
