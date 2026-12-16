// Virtual file system over the original ".ALL" containers. Spec: docs/formats/all_container.md
//
// Lookup order mirrors the original (FUN_00486e00): a loose file in the game directory wins,
// otherwise the archive entry; DAxx.ALL entries override DATA.ALL. Names are case-insensitive,
// separators '\\' or '/'.
#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

#include "core/pe.h"
#include <vector>

#include "core/crypto.h"
#include "core/edition.h"

namespace sarac {

class Vfs {
 public:
  // Opens DATA.ALL + DA00..DA99.ALL in `gameDir`; key is read from `gameDir/SARAC.EXE`.
  // Returns nullptr and sets `error` on failure.
  static std::unique_ptr<Vfs> open(const std::filesystem::path& gameDir, std::string* error);
  // A source without any game data (no archive, no SARAC.EXE): every read fails. The self test runs its data-free
  // sections with it when no game directory is given.
  static std::unique_ptr<Vfs> empty();

  std::optional<std::vector<uint8_t>> read(std::string_view name) const;
  bool exists(std::string_view name) const;
  // All archive entry names (original spelling), sorted.
  std::vector<std::string> list() const;

  const CipherKey& key() const { return key_; }
  // Reads data from the user's SARAC.EXE at a virtual address (tables that live only in the binary).
  bool readExe(uint32_t va, void* out, size_t n) const { return exe_ && exe_->readVa(va, out, n); }
  const std::filesystem::path& gameDir() const { return dir_; }

  // Language edition of the data (core/edition.h): detected in open() from the files present, set by the user's choice
  // (--lang, "Language =") with setEdition. Every language dependent name goes through local() / localSuffix().
  Edition edition() const { return edition_; }
  void setEdition(Edition e) { edition_ = e; }
  // "TEXT\\TEXTS.TXT" -> the edition's file ("TEXT\\TEXTS.GXT" for German)
  std::string local(std::string_view englishName) const { return editionFileName(englishName, edition_); }
  // "CABIN\\SARAC.CB$" -> "CABIN\\SARACG.CB$" for German
  std::string localSuffix(std::string_view englishName) const { return editionSuffixName(englishName, edition_); }

  static std::string normalize(std::string_view name);  // upper case, '\\' separators

 private:
  struct Entry {
    std::string name;
    int container;
    uint32_t offset, size;
  };
  std::filesystem::path dir_;
  CipherKey key_{};
  Edition edition_ = Edition::English;
  std::optional<PeImage> exe_;
  std::vector<std::filesystem::path> containers_;
  std::unordered_map<std::string, Entry> entries_;
  std::unordered_map<std::string, std::filesystem::path> looseFiles_;

  bool addContainer(const std::filesystem::path& p, std::string* error);
};

}  // namespace sarac
