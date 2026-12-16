// Animated sprites OBJECT\\...\\*.BI$ (Mngr_obj.cpp, loader FUN_00494470, docs/formats/sprites.md): text file
// "<size> <frame> <frame> ..." - size in cm (+0x14, the default sprite size), up to 100 frame image names, relative to
// the directory of the .bi unless they contain a backslash (FUN_00492d00 loads the image).
#pragma once
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/image.h"

namespace sarac {
class Vfs;

struct BiAnim {
  int size = 0;               // +0x14
  std::vector<Image> frames;  // +0x20 (count +0x1C)
};

std::optional<BiAnim> loadBi(const Vfs& vfs, std::string_view path);

}  // namespace sarac
