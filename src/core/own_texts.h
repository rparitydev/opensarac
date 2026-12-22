// OpenSARAC's own on-screen texts (lines the original does not have, e.g. the docking hint), one file per language:
// config/lang/<language>.cfg ("en", "de"), installed to share/opensarac/config/lang. The language follows the edition
// of the game data (core/edition.h: editionTextLanguage). Format (docs/formats/own_texts.md):
//   # comment
//   key = text with {1} {2} ... placeholders
// UTF-8; characters up to U+00FF are converted to the game fonts' code page (Windows-1252 / Latin-1). Keys missing in
// a language come from en.cfg; a key missing everywhere shows as "[key]".
#pragma once
#include <filesystem>
#include <initializer_list>
#include <map>
#include <string>
#include <vector>
#include <string_view>

namespace sarac {

class OwnTexts {
 public:
  // dir/en.cfg, then dir/<language>.cfg over it; false (with error) when the language's file cannot be read
  bool load(const std::filesystem::path& dir, std::string_view language, std::string* error = nullptr);
  // adds the lines of one file's content (later keys win); returns the number of keys read
  int addContent(std::string_view content);

  // the text of key with {1}.. replaced by args
  std::string get(std::string_view key, std::initializer_list<std::string> args = {}) const;
  std::string get(std::string_view key, const std::vector<std::string>& args) const;
  bool has(std::string_view key) const { return texts_.count(std::string(key)) != 0; }
  const std::string& language() const { return language_; }
  size_t size() const { return texts_.size(); }

 private:
  std::map<std::string, std::string> texts_;
  std::string language_;
};

// the directory of the own text files: the source tree's config/lang (development builds), else next to the program
// (../share/opensarac/config/lang, config/lang, ../config/lang, macOS app ../Resources/config/lang)
std::filesystem::path ownTextDir(const char* argv0);

}  // namespace sarac
