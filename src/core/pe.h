// Minimal PE32 reader, used to fetch data (cipher key) from the user's original SARAC.EXE.
#pragma once
#include <cstdint>
#include <filesystem>
#include <optional>
#include <vector>

namespace sarac {

class PeImage {
 public:
  static std::optional<PeImage> load(const std::filesystem::path& path);
  // Copies `n` bytes at virtual address `va`; false if out of range.
  bool readVa(uint32_t va, void* out, size_t n) const;

 private:
  struct Section {
    uint32_t va, vsize, rsize, rptr;
  };
  std::vector<uint8_t> data_;
  std::vector<Section> sections_;
};

}  // namespace sarac
