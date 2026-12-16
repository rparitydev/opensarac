#include "core/sprite.h"

#include <sstream>

#include "core/textfile.h"
#include "core/vfs.h"

namespace sarac {

std::optional<BiAnim> loadBi(const Vfs& vfs, std::string_view path) {
  auto lines = loadTextLines(vfs, path);
  if (!lines) return std::nullopt;
  std::string all;
  for (const std::string& l : *lines) all += l + " ";
  std::istringstream ss(all);
  BiAnim a;
  if (!(ss >> a.size)) return std::nullopt;
  const std::string p(path);
  const size_t slash = p.rfind('\\');
  const std::string dir = slash == std::string::npos ? "" : p.substr(0, slash + 1);
  for (std::string name; a.frames.size() < 100 && ss >> name;) {
    const std::string base = name.find('\\') == std::string::npos ? dir + name : name;
    for (const char* ext : {".CLZ", ".CCC"}) {
      auto d = vfs.read(base + ext);
      if (auto img = d ? decodeImage(base + ext, *d) : std::nullopt; img && img->bpp == 2) {
        img->updateKeyed();  // FUN_004942b0 at the image load (+0x28): texel 0 transparent for the copy operation
        a.frames.push_back(std::move(*img));
        break;
      }
    }
  }
  if (a.frames.empty()) return std::nullopt;
  return a;
}

}  // namespace sarac
