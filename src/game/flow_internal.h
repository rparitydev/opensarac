#pragma once
// Internal to the front end (game/flow*.cpp): constants and helpers shared by its files.

#include <cstddef>
#include <cstdint>
#include <string>

#include "core/dialog.h"

namespace sarac::flow_detail {
inline constexpr int kKeyEscape = 27, kKeyReturn = 13, kKeyBackspace = 8;  // SDL keycodes for these keys
inline constexpr int kKeyDelete = 0x7F, kKeyF2 = 0x4000003B, kKeyF3 = 0x4000003C, kKeyUp = 0x40000052,
              kKeyDown = 0x40000051;  // SDL keycodes
inline constexpr size_t kMinPassword = 8, kMaxPasswordBytes = 200;  // as net::auth::validPassword (A303)

// UTF-8 -> cp1252 for the Latin-1 range (fonts are cp1252-indexed).
inline std::string utf8ToCp1252(const std::string& s) {
  std::string out;
  for (size_t i = 0; i < s.size(); ++i) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) {
      out += char(c);
    } else if ((c & 0xE0) == 0xC0 && i + 1 < s.size()) {
      const unsigned cp = (c & 0x1Fu) << 6 | (static_cast<unsigned char>(s[i + 1]) & 0x3Fu);
      if (cp < 0x100) out += char(cp);
      ++i;
    } else {
      while (i + 1 < s.size() && (static_cast<unsigned char>(s[i + 1]) & 0xC0) == 0x80) ++i;
    }
  }
  return out;
}
// Werft: FUN_0047a370 (mode DAT_005c9b6c = 0; SARAC_P.DLG in pirate cities)
inline const char* const kShipyardDialog = "DLG\\BUYSELL\\SARAC.DLG";
inline const char* const kMoneyDialog = "DLG\\BUYSELL\\BSMONEY.DLG";
inline const char* const kGMoneyDialog = "DLG\\CARGO\\GMONEY.DLG";  // sea: cargo 244 -> FUN_004785f0 (DAT_0062009c 2) -> FUN_004efc50  // FUN_00477370 (DAT_0062009c == 2) -> FUN_004f04b0
// Agententreff: FUN_004795e0 (CHAT_CIT.DLG; CHAT_PIR.DLG in pirate cities, see departmentFile)
inline const char* const kAgentsDialog = "DLG\\CHAT\\CHAT_CIT.DLG";
inline constexpr uint16_t rgb565(int r, int g, int b) { return uint16_t((r >> 3) << 11 | (g >> 2) << 5 | (b >> 3)); }
inline constexpr int kKeyList = 1, kKeyCombo = 2;  // key scheme dialog: the list and the combo box
// geometry of a combo box from its dialog fields (FUN_005671c0): label w h = fields 1 / 2; the arrow button right of
// the label and the list below it, both 1 px further when the label frame colour (+0x14E..+0x150, label bytes 7..9)
// is not black (FUN_00560a90); list rows = font height + 2 (FUN_00564d50), list width = label width
struct ComboGeo { int lw, lh, gap, sp; };
inline ComboGeo comboGeo(const Widget& w) {
  auto fld = [&](size_t i) { return i < w.fields.size() ? w.fields[i] : 0; };
  ComboGeo g{fld(1) > 0 ? fld(1) : 100, fld(2) > 0 ? fld(2) : 20, 0, fld(39)};
  g.gap = (fld(10) | fld(11) | fld(12)) != 0 ? 1 : 0;
  return g;
}
}  // namespace sarac::flow_detail
