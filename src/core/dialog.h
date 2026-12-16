// Compiled dialogs (*.DLG -> e.g. "*.GL$"). Spec: docs/formats/dialogs.md
// Port of tools/dlgparse.py (validated on all 152 dialog files).
#pragma once
#include "core/edition.h"
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sarac {
class Vfs;

struct Rgb {
  uint8_t r = 255, g = 255, b = 255;
  uint16_t to565() const { return uint16_t((r >> 3) << 11 | (g >> 2) << 5 | (b >> 3)); }
};

struct Widget {
  char tag = 0;                    // original tag character ('d', 'g', 'i', ...)
  int id = 0, x = 0, y = 0, w = 0, h = 0;  // header (x/y/w/h may be -1 = auto)
  std::vector<int> fields;         // raw scalar fields in file order (semantics: dialogs.md)
  std::vector<std::string> texts;  // labels / lines / image names in file order
  // Interpreted (best effort, see dialogs.md):
  Rgb color;
  int fontHeight = 0;
  // embedded scroller of a text box (field 13 = 1, tag 'f' spec "bhhhhhbbbbbhsss", FUN_0055ef30): vertical, min, max,
  // step, page, length, colour r/g/b, +0x64, border, repeat ms; images up arrow / down arrow / slider
  std::vector<int> scrollFields;
  std::vector<std::string> scrollImages;
};

struct Dialog {
  int id = 0, x = 0, y = 0, w = 640, h = 480;
  std::string background;          // e.g. "DLG\\podlo" (without extension)
  int bgFlag1 = 0, bgFlag2 = 0;    // the two bytes after '[' (meaning unconfirmed)
  std::string mask;                // '^': 8-bit region mask, pixel value = button id (e.g. "DLG\\BUYSELL\\bsmask24")
  std::vector<Widget> widgets;
};

// Compiled name of a dialog in an edition (core/edition.h): ("DLG\\LOGIN\\ENTER.DLG", German) -> "...ENTER.GL$",
// English "...ENTER.DL$".
std::string localizedCompiledName(std::string_view name, Edition edition);

std::optional<Dialog> parseDialog(const std::vector<uint8_t>& data, std::string* error = nullptr);
// The edition's variant of the dialog (vfs.edition()); like FUN_00431040 the English ".D.." name is the fallback when
// the edition has no own variant of it.
std::optional<Dialog> loadDialog(const Vfs& vfs, std::string_view dlgName, std::string* error = nullptr);

}  // namespace sarac
